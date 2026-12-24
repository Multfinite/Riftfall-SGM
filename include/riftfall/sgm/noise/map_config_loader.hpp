#pragma once

// W17 / C1 — MapConfig loader (ParamValue -> W4 AST) + file compile helpers.
//
// HEADER-ONLY, std-only (no yaml-cpp, no flecs). This is the Milestone-1
// literal path: YAML fixtures/contradictions are loaded FROM FILES into the
// W4 MapConfig AST and compiled through the unchanged W4/W5/W6 stack.
//
// Pipeline:
//   yaml_subset::loadYamlFile(path)      -> ParamValue  (yaml_subset.hpp)
//   mapConfigFromParamValue(root, src)   -> MapConfig   (this file, strict)
//   compileMapFile(path, seed, options)  -> CompiledPlan (default hook =
//        parseBuiltinParams from plugin_params_adapter.hpp, default resolver
//        = relative to the file's parent directory)
//
// Both fixture document shapes are supported (§6.3 / §6.4) [G]:
//   - wrapper form: top-level mapping with a single `noise_stack` key whose
//     value is the config mapping (`base_noise_stack.yaml`). Sibling keys
//     alongside `noise_stack` are rejected.
//   - top-level form: `extends` / `map_id` / `noise_types` / ... directly at
//     the document root (`europa_noise_stack.yaml`).
//   If `noise_stack` is present it must be a mapping and is used as the body.
//
// Field decisions [G] (the spec leaves room):
//   - version: optional integer, default 2 when omitted (the §6.4 example has
//     no version). Any integer is stored; rule 1 (version == 2) is enforced by
//     the W4 compiler / W5 validator, not here.
//   - map_id: optional string, default "" (non-string fails; merge treats a
//     non-empty child map_id as an override).
//   - extends: optional string; stored even when empty (W4 rejects an empty
//     extends path).
//   - noise_types / override_noise_types / replace_noise_types: mapping
//     name -> { plugin, params }. `plugin` is required and non-empty for
//     noise_types and replace_noise_types, optional for override_noise_types
//     (an override may carry only `params`). `params` is optional; absent or
//     null => empty map. Unknown keys in a type entry are rejected. The
//     resulting vector is sorted by name (ParamValue::Map iteration order;
//     the W4 canonical form sorts anyway).
//   - layers: each layer requires a non-empty `id` and `type`; `stage`
//     defaults to `bake` when omitted (matches NoiseLayerSpec default and the
//     §6.4 override layer `ridge_boost`), else `bake`|`runtime`.
//     `seed` is a uint64 (number; see the uint64 note below). `seed_mask`
//     requires `type` (default|plate_id|plate_motion|chunk_coord|field|region);
//     `op` defaults to "xor" (membership xor|add|mul is enforced by W4/W5),
//     `salt` defaults to 0, `field` defaults to "". Unknown keys rejected.
//     `params` is optional; null means "not set" (no optional value, matching
//     W4 rule 10's null semantics); a non-null non-map fails.
//     `params_mode` ("replace"|"merge") and `params_mode_replace` (bool) are
//     both accepted; either set sets the same flag; a conflicting pair fails;
//     unknown params_mode strings fail. Default: merge (false).
//     `apply` is optional; default ApplySpec (mode Add, weight 1.0, no mask).
//     `apply.mode` maps to ApplyMode; `apply.weight` is a finite number
//     (range [0,1] is the evaluator's job); `apply.mask` parses a MaskSpec.
//     `post` (optional sequence) parses layer post ops (NoiseLayerSpec.post).
//     Any other layer key fails.
//   - domain_warp: sequence of { type: <non-empty string> } (the only key).
//   - post ops (stack `post` and layer `post`): mapping with required
//     non-empty `op` (string), optional `weight` (finite number, default 1.0),
//     and ALL OTHER keys copied verbatim into PostOpSpec.params (the W6
//     evaluator reads e.g. terrace steps/min/max, clamp min/max, pow exponent,
//     bump center/width/amplitude, smoothstep edge0/edge1 or min/max, scale
//     factor, bias bias and ignores unknown extras — "forward compatible").
//     A missing `op` fails; a non-map op item fails; `weight` non-number fails.
//   - masks (MaskSpec): a mapping with `type` (string, non-empty) OR a
//     composite shorthand key `all` / `any` / `not` / `blend` whose value is
//     the operand list (for `not` also a single nested mask mapping).
//     Composite operands come from `children` (or the alias `masks`; both at
//     once fail) as a sequence of nested masks; using `children` on a
//     non-composite type fails. The explicit form is
//     `{ type: all, children: [..] }`; the shorthand form is `{ all: [..] }`
//     (mixing `type` with a shorthand key fails). `falloff` is an optional
//     string (null => ""). Every remaining key (e.g. target/max_distance,
//     min/max, plate_id, biome(s), hash, name, weight) is copied into
//     MaskSpec.params. Composite arity/child presence and unknown mask type
//     names are NOT validated here (W6 create() rejects them; §6.6), the
//     loader only parses structure and preserves names.
//     [G] Note on `plate_type`: W6 reads params["type"] or params["types"],
//     but the structural mask key is also `type`, so a duplicate key is
//     impossible in YAML. Use `types: [<name>]` (single-entry sequence) for
//     plate_type masks; params["type"] is reachable only from hand-built ASTs.
//   - override_noise_stack / replace_noise_stack: mappings with optional
//     `layers`, `domain_warp`, `post` (same shapes as the plain sections).
//     A missing key is nullopt; an explicit empty sequence (`[]`) is present
//     and empty (clears the list in W4); a null value is treated as absent
//     ("not set") [G]. Unknown keys fail.
//   - strictness: unknown keys in every known section, wrong value types,
//     non-finite numbers and out-of-range / negative / non-integral uint64
//     values fail with `<source>: <path>: <message>` (path e.g.
//     `noise_stack.layers[1].apply.mask.type`).
//   - uint64 precision [G]: ParamValue numbers are double; seeds/salts are
//     converted from double with integrality, non-negativity and < 2^64
//     checks. Values up to 2^53 are exact; larger integers are rounded by the
//     YAML->double conversion (see yaml_subset.hpp).
//
// Extends / file compile [G]:
//   - `loadMapConfigFile(path)` = loadYamlFile + mapConfigFromParamValue with
//     the path as the diagnostic source name.
//   - `compileMapFile(path, generator_seed, options)`:
//       * parse hook: if `options.parse_params` is empty, installs
//         `parseBuiltinParams` (strict; allow_params_parse_failure untouched).
//       * extends resolver: if `options.extends_resolver` is empty, resolves
//         the `extends` string directly relative to the child file's parent
//         directory (`parent / extends`, lexically_normal). There is NO
//         fixture-name guessing/fallback (e.g. `../base/noise_stack.yaml` in
//         the europa fixture is a LOGICAL spec path; tests that use that
//         fixture pass an explicit resolver mapping it to
//         tests/fixtures/noise/base_noise_stack.yaml). Cycles are detected by
//         the W4 resolver chain (failure "extends cycle detected at '...'").
//       * a caller-provided resolver or parse hook always takes precedence.

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/plugin_params_adapter.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/noise/yaml_subset.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise {

namespace map_loader_detail {

inline std::string cfgError(std::string_view src, std::string_view path,
                            std::string_view msg) {
    std::string out = src.empty() ? std::string("map_config") : std::string(src);
    if (!path.empty()) {
        out += ": ";
        out += path;
    }
    out += ": ";
    out += msg;
    return out;
}

inline std::string joinPath(const std::string& base, std::string_view part) {
    std::string out = base;
    if (!out.empty()) out += '.';
    out += part;
    return out;
}

inline std::string indexPath(const std::string& base, std::size_t i) {
    return base + "[" + std::to_string(i) + "]";
}

inline core::Result<double> toFiniteNumber(const ParamValue& v,
                                           const std::string& src,
                                           const std::string& ctx) {
    using R = core::Result<double>;
    if (!v.is_number()) return R::failure(cfgError(src, ctx, "expected a number"));
    const double d = v.as_number();
    if (!std::isfinite(d))
        return R::failure(cfgError(src, ctx, "number must be finite"));
    return R::success(d);
}

inline core::Result<int> toInt(const ParamValue& v, const std::string& src,
                               const std::string& ctx) {
    using R = core::Result<int>;
    if (!v.is_number())
        return R::failure(cfgError(src, ctx, "expected an integer"));
    const double d = v.as_number();
    if (!std::isfinite(d) || std::floor(d) != d)
        return R::failure(cfgError(src, ctx, "expected an integer"));
    if (d < -2147483648.0 || d > 2147483647.0)
        return R::failure(cfgError(src, ctx, "integer is out of range"));
    return R::success(static_cast<int>(d));
}

inline core::Result<std::uint64_t> toUint64(const ParamValue& v,
                                            const std::string& src,
                                            const std::string& ctx) {
    using R = core::Result<std::uint64_t>;
    if (!v.is_number())
        return R::failure(
            cfgError(src, ctx, "expected a non-negative integer (uint64)"));
    const double d = v.as_number();
    if (!std::isfinite(d))
        return R::failure(cfgError(src, ctx, "number must be finite"));
    constexpr double kTwo64 = 18446744073709551616.0;  // 2^64, exact in binary64
    if (d < 0.0 || d >= kTwo64)
        return R::failure(cfgError(src, ctx, "value is out of uint64 range"));
    if (std::floor(d) != d)
        return R::failure(cfgError(src, ctx, "expected an integer value"));
    return R::success(static_cast<std::uint64_t>(d));
}

// --- Masks ------------------------------------------------------------------

inline core::Result<MaskSpec> parseMask(const ParamValue& v,
                                        const std::string& src,
                                        const std::string& ctx) {
    using R = core::Result<MaskSpec>;
    if (!v.is_map())
        return R::failure(cfgError(src, ctx, "mask must be a mapping"));
    const auto& m = v.as_map();

    const ParamValue* typeVal = v.find("type");
    const ParamValue* shorthandVal = nullptr;
    std::string shorthandKey;
    for (const char* key : {"all", "any", "not", "blend"}) {
        const ParamValue* sv = v.find(key);
        if (sv == nullptr) continue;
        if (shorthandVal != nullptr)
            return R::failure(cfgError(
                src, ctx, "mask has more than one composite shorthand key"));
        shorthandVal = sv;
        shorthandKey = key;
    }

    MaskSpec out;
    if (typeVal != nullptr) {
        if (shorthandVal != nullptr)
            return R::failure(cfgError(
                src, ctx,
                "mask mixes 'type' with composite shorthand '" + shorthandKey +
                    "'"));
        if (!typeVal->is_string())
            return R::failure(
                cfgError(src, joinPath(ctx, "type"), "expected a string"));
        out.type = typeVal->as_string();
        if (out.type.empty())
            return R::failure(
                cfgError(src, joinPath(ctx, "type"), "mask type must be non-empty"));
    } else if (shorthandVal != nullptr) {
        out.type = shorthandKey;
    } else {
        return R::failure(cfgError(src, ctx, "mask requires a 'type' key"));
    }

    if (const ParamValue* fv = v.find("falloff")) {
        if (fv->is_null()) {
            // keep default empty falloff
        } else if (fv->is_string()) {
            out.falloff = fv->as_string();
        } else {
            return R::failure(
                cfgError(src, joinPath(ctx, "falloff"), "expected a string"));
        }
    }

    const bool isComposite = out.type == "all" || out.type == "any" ||
                             out.type == "not" || out.type == "blend";

    const ParamValue* childrenVal = nullptr;
    std::string childrenKey;
    if (const ParamValue* cv = v.find("children")) {
        childrenVal = cv;
        childrenKey = "children";
    }
    if (const ParamValue* mv = v.find("masks")) {
        if (childrenVal != nullptr)
            return R::failure(cfgError(
                src, ctx, "mask specifies both 'children' and 'masks'"));
        childrenVal = mv;
        childrenKey = "masks";
    }
    if (shorthandVal != nullptr) {
        if (childrenVal != nullptr)
            return R::failure(cfgError(
                src, joinPath(ctx, shorthandKey),
                "composite shorthand cannot be combined with 'children'/'masks'"));
        childrenVal = shorthandVal;
        childrenKey = shorthandKey;
    }

    if (childrenVal != nullptr) {
        if (!isComposite)
            return R::failure(cfgError(src, joinPath(ctx, childrenKey),
                                       "mask type '" + out.type +
                                           "' does not take children"));
        const std::string cctx = joinPath(ctx, childrenKey);
        if (childrenVal->is_sequence()) {
            const auto& seq = childrenVal->as_sequence();
            for (std::size_t i = 0; i < seq.size(); ++i) {
                auto child = parseMask(seq[i], src, indexPath(cctx, i));
                if (!child.ok()) return R::failure(child.error());
                out.children.push_back(std::move(child).value());
            }
        } else if (childrenVal->is_map() && out.type == "not") {
            auto child = parseMask(*childrenVal, src, cctx);
            if (!child.ok()) return R::failure(child.error());
            out.children.push_back(std::move(child).value());
        } else {
            return R::failure(cfgError(
                src, cctx, out.type == "not"
                               ? "expected a mask mapping or a sequence of masks"
                               : "expected a sequence of masks"));
        }
    }

    ParamValue::Map params;
    for (const auto& [k, val] : m) {
        if (k == "type" || k == "falloff" || k == "children" || k == "masks")
            continue;
        if (shorthandVal != nullptr && k == shorthandKey) continue;
        params.emplace(k, val);
    }
    out.params = ParamValue::map(std::move(params));
    return R::success(std::move(out));
}

// --- Post ops ---------------------------------------------------------------

inline core::Result<PostOpSpec> parsePostOp(const ParamValue& v,
                                            const std::string& src,
                                            const std::string& ctx) {
    using R = core::Result<PostOpSpec>;
    if (!v.is_map())
        return R::failure(cfgError(src, ctx, "post op must be a mapping"));
    PostOpSpec out;
    const ParamValue* opVal = v.find("op");
    if (opVal == nullptr)
        return R::failure(cfgError(src, ctx, "post op requires an 'op' key"));
    if (!opVal->is_string())
        return R::failure(
            cfgError(src, joinPath(ctx, "op"), "expected a string"));
    out.op = opVal->as_string();
    if (out.op.empty())
        return R::failure(
            cfgError(src, joinPath(ctx, "op"), "post op name must be non-empty"));
    if (const ParamValue* wv = v.find("weight")) {
        if (!wv->is_null()) {
            auto w = toFiniteNumber(*wv, src, joinPath(ctx, "weight"));
            if (!w.ok()) return R::failure(w.error());
            out.weight = w.value();
        }
    }
    ParamValue::Map params;
    for (const auto& [k, val] : v.as_map()) {
        if (k == "op" || k == "weight") continue;
        params.emplace(k, val);
    }
    out.params = ParamValue::map(std::move(params));
    return R::success(std::move(out));
}

inline core::Result<std::vector<PostOpSpec>> parsePostList(
    const ParamValue& v, const std::string& src, const std::string& ctx) {
    using R = core::Result<std::vector<PostOpSpec>>;
    if (!v.is_sequence())
        return R::failure(cfgError(src, ctx, "post must be a sequence"));
    std::vector<PostOpSpec> out;
    const auto& seq = v.as_sequence();
    out.reserve(seq.size());
    for (std::size_t i = 0; i < seq.size(); ++i) {
        auto p = parsePostOp(seq[i], src, indexPath(ctx, i));
        if (!p.ok()) return R::failure(p.error());
        out.push_back(std::move(p).value());
    }
    return R::success(std::move(out));
}

// --- Seed mask --------------------------------------------------------------

inline core::Result<SeedMaskSpec> parseSeedMask(const ParamValue& v,
                                                const std::string& src,
                                                const std::string& ctx) {
    using R = core::Result<SeedMaskSpec>;
    if (!v.is_map())
        return R::failure(cfgError(src, ctx, "seed_mask must be a mapping"));
    SeedMaskSpec out;
    bool hasType = false;
    for (const auto& [k, val] : v.as_map()) {
        const std::string p = joinPath(ctx, k);
        if (k == "type") {
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            const auto t = parse_seed_mask_type(val.as_string());
            if (!t.has_value())
                return R::failure(cfgError(
                    src, p,
                    "unknown seed_mask type '" + val.as_string() +
                        "' (expected default|plate_id|plate_motion|chunk_coord|field|region)"));
            out.type = *t;
            hasType = true;
        } else if (k == "op") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            out.op = val.as_string();
        } else if (k == "salt") {
            if (val.is_null()) continue;
            auto u = toUint64(val, src, p);
            if (!u.ok()) return R::failure(u.error());
            out.salt = u.value();
        } else if (k == "field") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            out.field = val.as_string();
        } else {
            return R::failure(
                cfgError(src, ctx, "unknown key '" + k + "' in seed_mask"));
        }
    }
    if (!hasType)
        return R::failure(cfgError(src, ctx, "seed_mask requires a 'type' key"));
    return R::success(std::move(out));
}

// --- Apply ------------------------------------------------------------------

inline core::Result<ApplySpec> parseApply(const ParamValue& v,
                                          const std::string& src,
                                          const std::string& ctx) {
    using R = core::Result<ApplySpec>;
    if (!v.is_map())
        return R::failure(cfgError(src, ctx, "apply must be a mapping"));
    ApplySpec out;
    for (const auto& [k, val] : v.as_map()) {
        const std::string p = joinPath(ctx, k);
        if (k == "mode") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            const auto mode = parse_apply_mode(val.as_string());
            if (!mode.has_value())
                return R::failure(cfgError(
                    src, p,
                    "unknown apply mode '" + val.as_string() +
                        "' (expected set|add|mul|blend|max|min|overlay)"));
            out.mode = *mode;
        } else if (k == "weight") {
            if (val.is_null()) continue;
            auto w = toFiniteNumber(val, src, p);
            if (!w.ok()) return R::failure(w.error());
            out.weight = w.value();
        } else if (k == "mask") {
            if (val.is_null()) continue;
            auto m = parseMask(val, src, joinPath(ctx, "mask"));
            if (!m.ok()) return R::failure(m.error());
            out.mask = std::move(m).value();
        } else {
            return R::failure(
                cfgError(src, ctx, "unknown key '" + k + "' in apply"));
        }
    }
    return R::success(std::move(out));
}

// --- Layers -----------------------------------------------------------------

inline core::Result<NoiseLayerSpec> parseLayer(const ParamValue& v,
                                               const std::string& src,
                                               const std::string& ctx) {
    using R = core::Result<NoiseLayerSpec>;
    if (!v.is_map())
        return R::failure(cfgError(src, ctx, "layer must be a mapping"));
    NoiseLayerSpec out;
    bool hasId = false;
    bool hasType = false;
    std::optional<bool> modeStringFlag;
    std::optional<bool> modeReplaceFlag;
    for (const auto& [k, val] : v.as_map()) {
        const std::string p = joinPath(ctx, k);
        if (k == "id") {
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            out.id = val.as_string();
            hasId = true;
        } else if (k == "type") {
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            out.type = val.as_string();
            hasType = true;
        } else if (k == "stage") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(
                    cfgError(src, p, "expected a string (bake|runtime)"));
            const auto st = parse_stage(val.as_string());
            if (!st.has_value())
                return R::failure(cfgError(
                    src, p,
                    "unknown stage '" + val.as_string() +
                        "' (expected bake|runtime)"));
            out.stage = *st;
        } else if (k == "seed") {
            if (val.is_null()) continue;
            auto u = toUint64(val, src, p);
            if (!u.ok()) return R::failure(u.error());
            out.seed = u.value();
        } else if (k == "seed_mask") {
            if (val.is_null()) continue;
            auto sm = parseSeedMask(val, src, p);
            if (!sm.ok()) return R::failure(sm.error());
            out.seed_mask = std::move(sm).value();
        } else if (k == "params") {
            if (val.is_null()) continue;
            if (!val.is_map())
                return R::failure(
                    cfgError(src, p, "layer params must be a mapping"));
            out.params = val;
        } else if (k == "params_mode") {
            if (!val.is_string())
                return R::failure(cfgError(
                    src, p, "expected a string ('replace' or 'merge')"));
            bool replace = false;
            if (val.as_string() == "replace") {
                replace = true;
            } else if (val.as_string() == "merge") {
                replace = false;
            } else {
                return R::failure(cfgError(
                    src, p,
                    "unknown params_mode '" + val.as_string() +
                        "' (expected 'replace' or 'merge')"));
            }
            modeStringFlag = replace;
        } else if (k == "params_mode_replace") {
            if (!val.is_bool())
                return R::failure(cfgError(src, p, "expected a boolean"));
            modeReplaceFlag = val.as_bool();
        } else if (k == "apply") {
            if (val.is_null()) continue;
            auto a = parseApply(val, src, p);
            if (!a.ok()) return R::failure(a.error());
            out.apply = std::move(a).value();
        } else if (k == "post") {
            if (val.is_null()) continue;
            auto pl = parsePostList(val, src, p);
            if (!pl.ok()) return R::failure(pl.error());
            out.post = std::move(pl).value();
        } else {
            return R::failure(
                cfgError(src, ctx, "unknown key '" + k + "' in layer"));
        }
    }
    if (!hasId)
        return R::failure(cfgError(src, ctx, "layer requires an 'id'"));
    if (out.id.empty())
        return R::failure(
            cfgError(src, joinPath(ctx, "id"), "layer id must be non-empty"));
    if (!hasType)
        return R::failure(cfgError(src, ctx, "layer requires a 'type'"));
    if (out.type.empty())
        return R::failure(
            cfgError(src, joinPath(ctx, "type"), "layer type must be non-empty"));
    if (modeStringFlag.has_value() && modeReplaceFlag.has_value() &&
        *modeStringFlag != *modeReplaceFlag)
        return R::failure(cfgError(
            src, ctx, "conflicting params_mode and params_mode_replace"));
    if (modeStringFlag.has_value()) out.params_mode_replace = *modeStringFlag;
    else if (modeReplaceFlag.has_value()) out.params_mode_replace = *modeReplaceFlag;
    return R::success(std::move(out));
}

inline core::Result<std::vector<NoiseLayerSpec>> parseLayerList(
    const ParamValue& v, const std::string& src, const std::string& ctx) {
    using R = core::Result<std::vector<NoiseLayerSpec>>;
    if (!v.is_sequence())
        return R::failure(cfgError(src, ctx, "layers must be a sequence"));
    std::vector<NoiseLayerSpec> out;
    const auto& seq = v.as_sequence();
    out.reserve(seq.size());
    for (std::size_t i = 0; i < seq.size(); ++i) {
        auto l = parseLayer(seq[i], src, indexPath(ctx, i));
        if (!l.ok()) return R::failure(l.error());
        out.push_back(std::move(l).value());
    }
    return R::success(std::move(out));
}

// --- Noise types / domain warp / patches -----------------------------------

inline core::Result<std::vector<NoiseTypeSpec>> parseNoiseTypes(
    const ParamValue& v, const std::string& src, const std::string& ctx,
    bool requirePlugin) {
    using R = core::Result<std::vector<NoiseTypeSpec>>;
    if (!v.is_map())
        return R::failure(
            cfgError(src, ctx, "expected a mapping of noise types"));
    std::vector<NoiseTypeSpec> out;
    for (const auto& [name, tv] : v.as_map()) {
        const std::string p = joinPath(ctx, name);
        if (name.empty())
            return R::failure(
                cfgError(src, ctx, "noise type name must be non-empty"));
        if (!tv.is_map())
            return R::failure(
                cfgError(src, p, "noise type must be a mapping"));
        NoiseTypeSpec spec;
        spec.name = name;
        spec.params = ParamValue::map();
        bool hasPlugin = false;
        for (const auto& [k, val] : tv.as_map()) {
            const std::string kp = joinPath(p, k);
            if (k == "plugin") {
                if (!val.is_string())
                    return R::failure(cfgError(src, kp, "expected a string"));
                spec.plugin = val.as_string();
                hasPlugin = true;
            } else if (k == "params") {
                if (val.is_null()) continue;
                if (!val.is_map())
                    return R::failure(
                        cfgError(src, kp, "params must be a mapping"));
                spec.params = val;
            } else {
                return R::failure(
                    cfgError(src, p, "unknown key '" + k + "' in noise type"));
            }
        }
        if (requirePlugin && (!hasPlugin || spec.plugin.empty()))
            return R::failure(
                cfgError(src, p, "noise type requires a non-empty 'plugin'"));
        out.push_back(std::move(spec));
    }
    return R::success(std::move(out));
}

inline core::Result<std::vector<DomainWarpSpec>> parseDomainWarpList(
    const ParamValue& v, const std::string& src, const std::string& ctx) {
    using R = core::Result<std::vector<DomainWarpSpec>>;
    if (!v.is_sequence())
        return R::failure(cfgError(src, ctx, "domain_warp must be a sequence"));
    std::vector<DomainWarpSpec> out;
    const auto& seq = v.as_sequence();
    out.reserve(seq.size());
    for (std::size_t i = 0; i < seq.size(); ++i) {
        const std::string p = indexPath(ctx, i);
        if (!seq[i].is_map())
            return R::failure(
                cfgError(src, p, "domain_warp entry must be a mapping"));
        DomainWarpSpec spec;
        bool hasType = false;
        for (const auto& [k, val] : seq[i].as_map()) {
            if (k == "type") {
                if (!val.is_string())
                    return R::failure(
                        cfgError(src, joinPath(p, k), "expected a string"));
                spec.type = val.as_string();
                hasType = true;
            } else {
                return R::failure(cfgError(
                    src, p, "unknown key '" + k + "' in domain_warp entry"));
            }
        }
        if (!hasType || spec.type.empty())
            return R::failure(cfgError(
                src, p, "domain_warp entry requires a non-empty 'type'"));
        out.push_back(std::move(spec));
    }
    return R::success(std::move(out));
}

inline core::Result<NoiseStackPatch> parsePatch(const ParamValue& v,
                                                const std::string& src,
                                                const std::string& ctx) {
    using R = core::Result<NoiseStackPatch>;
    if (!v.is_map())
        return R::failure(
            cfgError(src, ctx, "noise stack patch must be a mapping"));
    NoiseStackPatch out;
    for (const auto& [k, val] : v.as_map()) {
        const std::string p = joinPath(ctx, k);
        if (k == "layers") {
            if (val.is_null()) continue;
            auto l = parseLayerList(val, src, p);
            if (!l.ok()) return R::failure(l.error());
            out.layers = std::move(l).value();
        } else if (k == "domain_warp") {
            if (val.is_null()) continue;
            auto d = parseDomainWarpList(val, src, p);
            if (!d.ok()) return R::failure(d.error());
            out.domain_warp = std::move(d).value();
        } else if (k == "post") {
            if (val.is_null()) continue;
            auto pl = parsePostList(val, src, p);
            if (!pl.ok()) return R::failure(pl.error());
            out.post = std::move(pl).value();
        } else {
            return R::failure(cfgError(
                src, ctx, "unknown key '" + k + "' in noise stack patch"));
        }
    }
    return R::success(std::move(out));
}

inline core::Result<MapConfig> parseMapConfig(const ParamValue& root,
                                              const std::string& src) {
    using R = core::Result<MapConfig>;
    if (!root.is_map())
        return R::failure(cfgError(
            src, "",
            "top-level document must be a mapping (or a mapping with a "
            "'noise_stack' key)"));

    const ParamValue* body = &root;
    std::string prefix;
    if (const ParamValue* ns = root.find("noise_stack")) {
        if (!ns->is_map())
            return R::failure(
                cfgError(src, "noise_stack", "expected a mapping"));
        for (const auto& [k, val] : root.as_map()) {
            (void)val;
            if (k != "noise_stack")
                return R::failure(cfgError(
                    src, "",
                    "unknown top-level key '" + k +
                        "' alongside 'noise_stack'"));
        }
        body = ns;
        prefix = "noise_stack";
    }

    MapConfig cfg;  // version defaults to 2 (MapConfig default)
    for (const auto& [k, val] : body->as_map()) {
        const std::string p = joinPath(prefix, k);
        if (k == "version") {
            auto n = toInt(val, src, p);
            if (!n.ok()) return R::failure(n.error());
            cfg.version = n.value();
        } else if (k == "map_id") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            cfg.map_id = val.as_string();
        } else if (k == "extends") {
            if (val.is_null()) continue;
            if (!val.is_string())
                return R::failure(cfgError(src, p, "expected a string"));
            cfg.extends = val.as_string();
        } else if (k == "noise_types") {
            if (val.is_null()) continue;
            auto t = parseNoiseTypes(val, src, p, true);
            if (!t.ok()) return R::failure(t.error());
            cfg.noise_types = std::move(t).value();
        } else if (k == "override_noise_types") {
            if (val.is_null()) continue;
            auto t = parseNoiseTypes(val, src, p, false);
            if (!t.ok()) return R::failure(t.error());
            cfg.override_noise_types = std::move(t).value();
        } else if (k == "replace_noise_types") {
            if (val.is_null()) continue;
            auto t = parseNoiseTypes(val, src, p, true);
            if (!t.ok()) return R::failure(t.error());
            cfg.replace_noise_types = std::move(t).value();
        } else if (k == "domain_warp") {
            if (val.is_null()) continue;
            auto d = parseDomainWarpList(val, src, p);
            if (!d.ok()) return R::failure(d.error());
            cfg.domain_warp = std::move(d).value();
        } else if (k == "layers") {
            if (val.is_null()) continue;
            auto l = parseLayerList(val, src, p);
            if (!l.ok()) return R::failure(l.error());
            cfg.layers = std::move(l).value();
        } else if (k == "post") {
            if (val.is_null()) continue;
            auto pl = parsePostList(val, src, p);
            if (!pl.ok()) return R::failure(pl.error());
            cfg.post = std::move(pl).value();
        } else if (k == "override_noise_stack") {
            if (val.is_null()) continue;
            auto pt = parsePatch(val, src, p);
            if (!pt.ok()) return R::failure(pt.error());
            cfg.override_noise_stack = std::move(pt).value();
        } else if (k == "replace_noise_stack") {
            if (val.is_null()) continue;
            auto pt = parsePatch(val, src, p);
            if (!pt.ok()) return R::failure(pt.error());
            cfg.replace_noise_stack = std::move(pt).value();
        } else {
            return R::failure(
                cfgError(src, prefix, "unknown top-level key '" + k + "'"));
        }
    }
    return R::success(std::move(cfg));
}

}  // namespace map_loader_detail

// Convert a parsed YAML-subset ParamValue document into a W4 MapConfig.
// `sourceName` prefixes diagnostics (e.g. the file path). See the file header
// for the supported shapes and [G] field decisions.
inline core::Result<MapConfig> mapConfigFromParamValue(
    const ParamValue& root, std::string_view sourceName = "") {
    return map_loader_detail::parseMapConfig(root, std::string(sourceName));
}

// Load + convert a map config file.
inline core::Result<MapConfig> loadMapConfigFile(const std::filesystem::path& path) {
    using R = core::Result<MapConfig>;
    auto doc = yaml_subset::loadYamlFile(path);
    if (!doc.ok()) return R::failure(doc.error());
    auto cfg = mapConfigFromParamValue(doc.value(), path.string());
    if (!cfg.ok()) return R::failure(cfg.error());
    return cfg;
}

inline core::Result<MapConfig> loadMapConfigFile(const std::string& path) {
    return loadMapConfigFile(std::filesystem::path(path));
}

inline core::Result<MapConfig> loadMapConfigFile(const char* path) {
    return loadMapConfigFile(std::filesystem::path(path != nullptr ? path : ""));
}

// Load a map config file and compile it end-to-end.
// Defaults installed only when the caller left them empty:
//   - parse_params      -> parseBuiltinParams (strict adapter)
//   - extends_resolver  -> resolves `extends` relative to the file's parent
//                          directory (parent / extends, lexically_normal)
inline core::Result<CompiledPlan> compileMapFile(
    const std::filesystem::path& path, std::uint64_t generator_seed,
    CompileOptions options = {}) {
    using R = core::Result<CompiledPlan>;
    auto cfg = loadMapConfigFile(path);
    if (!cfg.ok()) return R::failure(cfg.error());
    CompileOptions opts = std::move(options);
    if (!opts.parse_params) opts.parse_params = parseBuiltinParams;
    if (!opts.extends_resolver) {
        const std::filesystem::path dir = path.parent_path();
        opts.extends_resolver =
            [dir](const std::string& rel) -> core::Result<MapConfig> {
            if (rel.empty())
                return core::Result<MapConfig>::failure("extends path is empty");
            const std::filesystem::path target(rel);
            const std::filesystem::path full =
                target.is_absolute() ? target : (dir / target);
            return loadMapConfigFile(full.lexically_normal());
        };
    }
    return NoiseStackCompiler::compile(cfg.value(), opts, generator_seed);
}

}  // namespace riftfall::sgm::noise
