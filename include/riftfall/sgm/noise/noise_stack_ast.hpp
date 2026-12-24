#pragma once

// Noise stack AST (spec v2.0 §6.3, §6.4, §6.5, §6.6, §6.7).
//
// Pure std-only, header-only data model produced by the YAML adapter (C1/B1)
// and consumed by the stack compiler (this slice, W4).
//
// The core is deliberately YAML-library-free: `ParamValue` is a generic
// YAML-like value (null/bool/number/string/sequence/map) with deterministic
// map key ordering (std::map, bytewise sorted), so the compiler can compute a
// stable canonical serialization and `yaml_hash` without yaml-cpp.
//
// Scope note [G]:
// - String parsing helpers below (parse_stage / parse_apply_mode /
//   parse_seed_mask_type) are conveniences for C1/B1. The W4 compiler works on
//   already-typed AST values. Unknown mask/post/falloff names (§6.6) are NOT
//   validated here and are NOT part of the W5 validator's 11 rules (§6.7); the
//   AST stores them as strings/fields and preserves them. They remain C1/W6
//   remainder: C1 parses strings into enums, and the W6 evaluator rejects
//   unknown op/falloff/mask at evaluate/parse time.
// - `MaskSpec` carries §6.6 mask structure: `type`, optional `falloff`, raw
//   type-specific `params` (ParamValue) and composite `children`
//   (all/any: N operands, not: 1 operand, blend: 2 operands + params["weight"]).
// - `ApplySpec` models §6.6 apply modes (set/add/mul/blend/max/min/overlay),
//   weight and an optional spatial mask.
// - `PostOpSpec` models §6.6 post ops (invert/abs/ridge/pow/clamp/terrace/
//   bump/smoothstep/scale/bias): `op` name, `weight` in [0,1] (default 1.0),
//   and op-specific `params` (e.g. terrace.steps, clamp.min/max).
//
// Canonical serialization format [G] ("param-canon/2", used by yaml_hash):
//   Null      : `N;`
//   Bool      : `B1;` | `B0;`
//   Number    : `D<token>;` where <token> is a bit-exact IEEE-754 binary64
//                 encoding, independent of std::to_chars, libstdc++/MSVC and
//                 locale (required for cross-platform yaml_hash and the SHM
//                 bake/runtime hash):
//                   "nan"        any NaN (payload and sign normalized),
//                   "inf"        +infinity,
//                   "-inf"       -infinity,
//                   "x" + 16 lowercase hex digits of the big-endian uint64
//                                bit pattern for every finite double, with
//                                -0.0 normalized to +0.0 (so +0.0 and -0.0
//                                both encode as x0000000000000000).
//   String    : `S<len>:<bytes>;`  (decimal byte length + ':' + raw bytes + ';')
//   Sequence  : `L<count>:[` element... `]`     (elements in order)
//   Map       : `M<count>{` (key-encoded value-encoded)... `}` with keys
//               sorted bytewise by std::map<std::string> (declaration order
//               is therefore irrelevant); keys are encoded as String.
// Every encoding is prefix-free; counts add redundancy for tamper detection.

#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise {

// Generic YAML-like value for plugin-owned and mask/post parameters.
// Deterministic: map keys are always sorted (std::map<std::string, ...>).
class ParamValue {
public:
    enum class Type : std::uint8_t { Null, Bool, Number, String, Sequence, Map };

    using Sequence = std::vector<ParamValue>;
    using Map = std::map<std::string, ParamValue>;

    ParamValue() noexcept = default;

    static ParamValue null() { return ParamValue(); }

    static ParamValue boolean(bool v) {
        ParamValue p;
        p.type_ = Type::Bool;
        p.bool_ = v;
        return p;
    }

    static ParamValue number(double v) {
        ParamValue p;
        p.type_ = Type::Number;
        p.number_ = v;
        return p;
    }

    static ParamValue string(std::string v) {
        ParamValue p;
        p.type_ = Type::String;
        p.string_ = std::move(v);
        return p;
    }

    static ParamValue sequence(Sequence v = {}) {
        ParamValue p;
        p.type_ = Type::Sequence;
        p.sequence_ = std::move(v);
        return p;
    }

    static ParamValue map(Map v = {}) {
        ParamValue p;
        p.type_ = Type::Map;
        p.map_ = std::move(v);
        return p;
    }

    Type type() const noexcept { return type_; }
    bool is_null() const noexcept { return type_ == Type::Null; }
    bool is_bool() const noexcept { return type_ == Type::Bool; }
    bool is_number() const noexcept { return type_ == Type::Number; }
    bool is_string() const noexcept { return type_ == Type::String; }
    bool is_sequence() const noexcept { return type_ == Type::Sequence; }
    bool is_map() const noexcept { return type_ == Type::Map; }

    // Value accessors. Return the stored member when the type matches,
    // otherwise the member's default (false / 0.0 / empty).
    bool as_bool() const noexcept { return type_ == Type::Bool ? bool_ : false; }
    double as_number() const noexcept { return type_ == Type::Number ? number_ : 0.0; }
    const std::string& as_string() const noexcept { return string_; }
    const Sequence& as_sequence() const noexcept { return sequence_; }
    const Map& as_map() const noexcept { return map_; }

    Sequence& as_sequence() noexcept { return sequence_; }
    Map& as_map() noexcept { return map_; }
    std::string& as_string() noexcept { return string_; }

    // Map lookup helpers (nullptr / false when this value is not a map or the
    // key is absent).
    const ParamValue* find(const std::string& key) const noexcept {
        if (type_ != Type::Map) return nullptr;
        const auto it = map_.find(key);
        return it == map_.end() ? nullptr : &it->second;
    }

    bool contains(const std::string& key) const noexcept {
        return find(key) != nullptr;
    }

    // Convenience builder: guarantees map type and returns the slot for `key`.
    ParamValue& operator[](const std::string& key) {
        if (type_ != Type::Map) {
            type_ = Type::Map;
            bool_ = false;
            number_ = 0.0;
            string_.clear();
            sequence_.clear();
            map_.clear();
        }
        return map_[key];
    }

    bool operator==(const ParamValue& other) const = default;

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    Sequence sequence_;
    Map map_;
};

// ---------------------------------------------------------------------------
// Canonical scalar / ParamValue serialization ("param-canon/2").
// ---------------------------------------------------------------------------

// Bit-exact IEEE-754 binary64 token (no to_chars/locale dependence):
//   NaN -> "nan" (all payloads/signs canonicalized), +/-inf -> "inf"/"-inf",
//   every finite double -> "x" + 16 lowercase hex digits of the big-endian
//   uint64 bit pattern; -0.0 is normalized to +0.0.
inline std::string canonical_number_text(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0.0 ? "-inf" : "inf";
    static_assert(sizeof(std::uint64_t) == sizeof(double),
                  "canonical_number_text requires IEEE-754 binary64");
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    if (bits == 0x8000000000000000ULL) bits = 0;  // normalize -0.0 to +0.0
    constexpr char kHex[] = "0123456789abcdef";
    std::string out(17, ' ');
    out[0] = 'x';
    for (int i = 0; i < 16; ++i) {
        out[static_cast<std::size_t>(16 - i)] =
            kHex[static_cast<std::size_t>((bits >> (4 * i)) & 0xFU)];
    }
    return out;
}

inline void append_canonical_param(std::string& out, const ParamValue& v) {
    switch (v.type()) {
        case ParamValue::Type::Null:
            out += "N;";
            break;
        case ParamValue::Type::Bool:
            out += v.as_bool() ? "B1;" : "B0;";
            break;
        case ParamValue::Type::Number:
            out += 'D';
            out += canonical_number_text(v.as_number());
            out += ';';
            break;
        case ParamValue::Type::String: {
            const std::string& s = v.as_string();
            out += 'S';
            out += std::to_string(s.size());
            out += ':';
            out.append(s);
            out += ';';
            break;
        }
        case ParamValue::Type::Sequence: {
            const auto& seq = v.as_sequence();
            out += 'L';
            out += std::to_string(seq.size());
            out += ":[";
            for (const auto& item : seq) append_canonical_param(out, item);
            out += ']';
            break;
        }
        case ParamValue::Type::Map: {
            const auto& m = v.as_map();
            out += 'M';
            out += std::to_string(m.size());
            out += '{';
            for (const auto& [key, val] : m) {
                out += 'S';
                out += std::to_string(key.size());
                out += ':';
                out.append(key);
                out += ';';
                append_canonical_param(out, val);
            }
            out += '}';
            break;
        }
    }
}

inline std::string canonical_serialize(const ParamValue& v) {
    std::string out;
    append_canonical_param(out, v);
    return out;
}

// ---------------------------------------------------------------------------
// Enum <-> string helpers (C1/B1 convenience, spec v2.0 §6.3/§6.5/§6.6).
// ---------------------------------------------------------------------------

inline std::string_view stage_to_string(core::Stage s) noexcept {
    return s == core::Stage::Runtime ? "runtime" : "bake";
}

inline std::optional<core::Stage> parse_stage(std::string_view s) {
    if (s == "bake") return core::Stage::Bake;
    if (s == "runtime") return core::Stage::Runtime;
    return std::nullopt;
}

// §6.6 apply.mode. Default for an omitted mode in a layer is Add (never Set:
// Set is accepted by the compiler only on the first layer).
enum class ApplyMode : std::uint8_t { Set, Add, Mul, Blend, Max, Min, Overlay };

inline std::string_view apply_mode_to_string(ApplyMode m) noexcept {
    switch (m) {
        case ApplyMode::Set: return "set";
        case ApplyMode::Add: return "add";
        case ApplyMode::Mul: return "mul";
        case ApplyMode::Blend: return "blend";
        case ApplyMode::Max: return "max";
        case ApplyMode::Min: return "min";
        case ApplyMode::Overlay: return "overlay";
    }
    return "add";
}

inline std::optional<ApplyMode> parse_apply_mode(std::string_view s) {
    if (s == "set") return ApplyMode::Set;
    if (s == "add") return ApplyMode::Add;
    if (s == "mul") return ApplyMode::Mul;
    if (s == "blend") return ApplyMode::Blend;
    if (s == "max") return ApplyMode::Max;
    if (s == "min") return ApplyMode::Min;
    if (s == "overlay") return ApplyMode::Overlay;
    return std::nullopt;
}

inline std::string_view seed_mask_type_to_string(SeedMaskType t) noexcept {
    switch (t) {
        case SeedMaskType::Default: return "default";
        case SeedMaskType::PlateId: return "plate_id";
        case SeedMaskType::PlateMotion: return "plate_motion";
        case SeedMaskType::ChunkCoord: return "chunk_coord";
        case SeedMaskType::Field: return "field";
        case SeedMaskType::Region: return "region";
    }
    return "default";
}

inline std::optional<SeedMaskType> parse_seed_mask_type(std::string_view s) {
    if (s == "default") return SeedMaskType::Default;
    if (s == "plate_id") return SeedMaskType::PlateId;
    if (s == "plate_motion") return SeedMaskType::PlateMotion;
    if (s == "chunk_coord") return SeedMaskType::ChunkCoord;
    if (s == "field") return SeedMaskType::Field;
    if (s == "region") return SeedMaskType::Region;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// AST structures (§6.3 / §6.4 / §6.6 / §6.7).
// ---------------------------------------------------------------------------

// Spatial mask (§6.6). `type` is one of:
//   none, plate_id, plate_type, distance_to_boundary, distance_to_coast,
//   elevation_range, latitude, biome, chunk_coord, field,
//   all, any, not, blend (composite; operands in `children`).
// `falloff` is empty or one of linear/quadratic/smoothstep/exp.
// Type-specific fields live in `params` (e.g. target/max_distance for
// distance_to_boundary, min/max for elevation_range, weight for blend).
struct MaskSpec {
    std::string type = "none";
    std::string falloff;
    ParamValue params = ParamValue::map();
    std::vector<MaskSpec> children;
};

// Apply step of a layer (§6.3/§6.6). Default mode is Add; the first layer in
// the stack must explicitly use Set (§6.7 rule 2).
struct ApplySpec {
    ApplyMode mode = ApplyMode::Add;
    double weight = 1.0;
    std::optional<MaskSpec> mask;
};

// Post operation (§6.6): invert, abs, ridge, pow, clamp, terrace, bump,
// smoothstep, scale, bias. `weight` in [0,1] (default 1.0 = full strength);
// op-specific fields in `params` (e.g. terrace: {"steps": 8},
// clamp: {"min": 0, "max": 4000}).
struct PostOpSpec {
    std::string op;
    double weight = 1.0;
    ParamValue params = ParamValue::map();
};

// Named noise type (§6.3 `noise_types.<name>`): plugin id + plugin-owned params.
struct NoiseTypeSpec {
    std::string name;
    std::string plugin;
    ParamValue params = ParamValue::map();
};

// Domain warp entry (§6.3 `domain_warp: [{ type: curl_warp }]`) — references a
// named noise type whose plugin must allow DomainWarp (§6.7 rule 9).
struct DomainWarpSpec {
    std::string type;
};

// Layer spec (§6.3 `layers[]`).
// - `type` references a named noise type (never `plugin`/`params` definitions).
// - `seed` and `seed_mask` are mutually exclusive (§6.5, rule 5).
// - `params` is a partial override of the type params (recursive merge; a
//   null or empty-map overlay is a no-op); with
//   `params_mode_replace == true` it fully replaces type params and must be
//   present as a non-null map (§6.7 rule 10).
// - `apply` applies after `post` (§6.6 order: layer.post -> apply.mode).
struct NoiseLayerSpec {
    std::string id;
    std::string type;
    core::Stage stage = core::Stage::Bake;
    std::optional<std::uint64_t> seed;
    std::optional<SeedMaskSpec> seed_mask;
    std::optional<ParamValue> params;
    bool params_mode_replace = false;
    ApplySpec apply;
    std::vector<PostOpSpec> post;
};

// Body of `override_noise_stack:` / `replace_noise_stack:` (§6.4). Every
// member is optional so "key absent" is distinct from "present but empty".
struct NoiseStackPatch {
    std::optional<std::vector<NoiseLayerSpec>> layers;
    std::optional<std::vector<DomainWarpSpec>> domain_warp;
    std::optional<std::vector<PostOpSpec>> post;
};

// Map configuration (§6.3/§6.4/§6.7).
//
// Merge channels (§6.4) are applied by NoiseStackCompiler::merge in this order:
//   extends -> noise_types -> override_noise_types -> replace_noise_types
//   -> (plain layers/domain_warp/post when no extends) -> override_noise_stack
//   -> replace_noise_stack.
// A merged MapConfig has `extends`, `override_*`, `replace_*` cleared and
// `noise_types` sorted by name.
struct MapConfig {
    int version = 2;
    std::string map_id;
    std::optional<std::string> extends;
    std::vector<NoiseTypeSpec> noise_types;
    std::vector<NoiseTypeSpec> override_noise_types;
    std::vector<NoiseTypeSpec> replace_noise_types;
    std::vector<DomainWarpSpec> domain_warp;
    std::vector<NoiseLayerSpec> layers;
    std::vector<PostOpSpec> post;
    std::optional<NoiseStackPatch> override_noise_stack;
    std::optional<NoiseStackPatch> replace_noise_stack;
};

} // namespace riftfall::sgm::noise
