#pragma once

// Noise stack evaluator (spec v2.0 §6.3-§6.7, §7, Appendix B B16).
//
// HEADER-ONLY (all definitions inline): the M1 offline build compiles each
// tests/test_*.cpp as its own TU via GLOB and does not compile library .cpp
// files without CMake changes; CMakeLists.txt is intentionally untouched.
//
// Consumes a CompiledPlan (W4) and produces the analytic height function:
//   evaluate_bake(p)       - Bake-stage layers only
//   evaluate_runtime(p)    - runtime contribution = full - bake
//   evaluate_full_stack(p) - every layer in plan order (h1 + detail)
//   apply_stack_post(h)    - stack.post applied once to the final height
// so that the §7 runtime formula holds:
//   h = apply_stack_post(evaluate_bake(p) + RBF(p) + evaluate_runtime(p))
// and Appendix B B16 (evaluate_bake + evaluate_runtime == full stack) holds
// for ANY apply.mode on runtime layers.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented, spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// Stage model (§6.1 inconsistency):
//   core::Stage has only Bake | Runtime. Spec §6.1 loosely says "stage: bake и
//   stage: both"; §6.3 only uses bake/runtime and the rule is "Both" is a
//   plugin capability (StageMask::Both), not a layer stage. A Both-capable
//   plugin is accepted on either layer stage (rule 8). evaluate_bake runs
//   layers with stage == Bake; evaluate_full_stack runs every layer in plan
//   order; evaluate_runtime(p) := evaluate_full_stack(p) - evaluate_bake(p)
//   (computed in double, returned as float). This makes B16 hold up to the
//   final float rounding of each returned contribution even when runtime
//   layers use mul/blend/max/min/overlay which depend on the accumulated bake
//   base. For pure add-detail runtime layers (§6.3) this is the ordinary
//   additive detail.
//
// stack.post (§6.6 "noise_stack.post — после всех слоёв"):
//   evaluate_bake / evaluate_runtime / evaluate_full_stack do NOT apply
//   plan.post, otherwise stack.post would be applied twice in
//   h = evaluate_bake + RBF + evaluate_runtime. Call apply_stack_post(h) ONCE
//   on the final height (W12 runtime). B16 is checked without stack.post.
//
// Layer semantics (order per §6.6: layer.post -> apply.mode):
//   lv = plugin->evaluate(params, p_eval, layer_seed, orientation); non-finite
//        plugin output is treated as 0.0.
//   lv = layer.post chain (each op weight-lerped, see below).
//   w_eff = clamp(apply.weight, 0, 1) * clamp(mask(p), 0, 1); mask absent or
//           "none" => 1.0. apply.weight must be finite in [0,1] (create()).
//   cur' = mode(cur, lv, w_eff):
//     set     : lv * w_eff                 (base is 0, w=1 => lv, w=0 => 0)
//     add     : cur + w_eff * lv
//     mul     : cur * lerp(1, lv, w_eff)   = cur * ((1-w) + w*lv)
//     blend   : lerp(cur, lv, w_eff)
//     max     : lerp(cur, max(cur, lv), w_eff)
//     min     : lerp(cur, min(cur, lv), w_eff)
//     overlay : lerp(cur, overlay01(cur, lv), w_eff), classic [0,1] overlay:
//               b < 0.5 ? 2*b*t : 1 - 2*(1-b)*(1-t)  (no clamping; extrapolates
//               continuously outside [0,1]).
//   A non-finite intermediate cur' falls back to the previous cur.
//
// Post ops (§6.6, 10 ops). Every op has weight w in [0,1] (default 1.0) and
// is weight-lerped: result = lerp(x, op(x), w) = x + w*(op(x) - x).
// A non-finite op(x) leaves x unchanged. Missing/non-numeric required params
// and unknown op names are create() failures (strict; no silent defaults;
// only explicitly optional params have documented defaults):
//   invert     : op(x) = -x                  (involution, scale-consistent)
//   abs        : op(x) = |x|
//   ridge      : op(x) = 1 - |x|             (no parameters)
//   pow        : op(x) = sign(x)*|x|^e, e = params.exponent (finite, > 0,
//                required); x == 0 => 0
//   clamp      : op(x) = clamp(x, min, max)  (min/max required, min <= max)
//   terrace    : op(x) = lo + floor((x-lo)/span * steps)/steps * span,
//                span = hi - lo; steps required (finite, >= 1);
//                lo = params.min and hi = params.max REQUIRED (finite,
//                hi > lo). [G] spec errata: the §6.3 example
//                {op: terrace, steps: 8, weight: 0.3} omits the range, which
//                would imply a [0,1] default and make terraces effectively
//                inert on height values 0..4000 (step 0.125). There is NO
//                default range: min/max are mandatory (height-scale) and
//                terrace without min/max is a create() failure.
//   bump       : op(x) = x + amp*exp(-0.5*((x-center)/width)^2);
//                center, width required (width > 0); optional amplitude
//                (default 1.0)
//   smoothstep : t = clamp((x - edge0)/(edge1 - edge0), 0, 1);
//                op(x) = t*t*(3 - 2t). edge0/edge1 required (aliases:
//                min/max), edge0 < edge1 required.
//   scale      : op(x) = x * params.factor (required)
//   bias       : op(x) = x + params.bias   (required; additive offset [G])
// Unknown extra params keys are ignored (forward compatible).
//
// Spatial masks (§6.6): 10 types + 4 composites. Mask weights are clamped to
// [0,1]. Spatial masks are evaluated at the ORIGINAL (pre-warp) coordinate.
//   none               : 1.0
//   plate_id           : provider.plateIdAt(p) == params.plate_id (or 'id')
//   plate_type         : provider.plateTypeAt(p) in {params.type} / params.types
//   distance_to_boundary: params.max_distance (>0 required), params.target
//                        (string, default "any"); x = clamp(d/max, 0, 1);
//                        weight = falloff(x)
//   distance_to_coast  : params.max_distance (>0 required); same falloff
//   elevation_range    : params.min/max (required, min <= max); input is the
//                        CURRENT ACCUMULATED stack value cur BEFORE this layer
//                        (0 before the first layer); inclusive range.
//   latitude           : params.min/max in DEGREES (required, min <= max);
//                        compared against p.lat converted to degrees (inclusive)
//   biome              : params.biome string or params.biomes string sequence
//   chunk_coord        : params.hash (number >= 0 or decimal string, required);
//                        provider.chunkCoordHashAt(p) == hash
//   field              : params.name (or 'field') string required; optional
//                        params.min/max (inclusive range); with no range
//                        mask = (value != 0) ? 1 : 0
//   all                : product of children (non-empty)
//   any                : max of children (non-empty)
//   not                : 1 - child (exactly one child)
//   blend              : lerp(child0, child1, weight); weight param optional
//                        default 0.5, must be in [0,1]
// Non-finite provider values yield mask 0 for distance/field kinds.
// Falloff (spec.falloff, default linear when empty; unknown name => create
// failure even on non-distance masks; applied only to distance masks), with
// x = clamp(d / max_distance, 0, 1):
//   linear     : 1 - x
//   quadratic  : (1 - x)^2
//   smoothstep : s=smoothstep(0,1,1-x) = s^2(3-2s), s = 1 - x
//   exp        : (exp(-4x) - exp(-4)) / (1 - exp(-4))   (normalized: 1 -> 0)
//
// Seed routing (§6.5, W5 SeedResolver):
//   layer_seed = SeedResolver(plan.generator_seed, options.seed_ctx)
//                .resolve(layer.seed_source, p_orig)
//   Seed is resolved from the ORIGINAL (pre-warp) coordinate so seed_mask
//   plate_id discontinuities follow the geological position; the plugin noise
//   itself is sampled at the WARPED coordinate p_eval. PassThrough/ConstantSeed
//   do not depend on the point. Null seed_ctx => pass-through sentinel
//   (W2 behavior).
//
// Domain warp (§6.3/§6.6, B14):
//   CompiledPlan.warps keeps only the named type; plugin + params + amplitude
//   are NOT in the plan. They are injected through EvaluatorOptions:
//     resolved_warps (matched by type) or resolve_warp(type) callback
//     (callback takes precedence). ResolvedWarp.amplitude is the displacement
//     amplitude in core::CylCoord units (radians) supplied by the adapter (e.g. read
//     from CurlParams::amplitude); the core never inspects plugin fields.
//   Missing/invalid resolution, null plugin/params, a plugin without
//   contains_warp() (rule 9), non-finite amplitude or plugin.validate failure
//   => create() failure.
//   Scalar potential psi(q) = plugin->evaluate(*params, q, generator_seed,
//   orientation) (non-finite psi treated as 0). Curl velocity field from
//   central finite differences with wrap-safe steps:
//     eps = 1e-4 radians; lon neighbours wrapped via wrapLon(lon +- eps),
//     lat neighbours clamped via clampLat(lat +- eps);
//     dpsi/dlon = (psi(lon+eps) - psi(lon-eps)) / (2*eps)
//     dpsi/dlat = (psi(lat+eps) - psi(lat-eps)) / (2*eps)
//     u_lon =  dpsi/dlat,  u_lat = -dpsi/dlon
//     dlon = clamp(amplitude * u_lon * 1.0, -0.5, +0.5)
//     dlat = clamp(amplitude * u_lat * 1.0, -0.5, +0.5)
//     lon' = wrapLon(lon + dlon), lat' = clampLat(lat + dlat), z unchanged.
//   Warps are applied in plan.warps order to BOTH bake and runtime evaluation
//   (same p_eval in full and bake runs). Non-finite gradient => zero
//   displacement for that warp. amplitude == 0 is a pure no-op: the warp
//   plugin is NOT called and the coordinate is passed through unchanged (no
//   wrapLon/clampLat, exactly like the no-warp path; coordinates are
//   expected canonical when a caller relies on canonical values).
//
// OrientationProvider:
//   options.orientation may be null; the default provider returns quiet NaN
//   for every point/source, so anisotropic plugins (gabor) fall back to their
//   configured orientation.fallback (and then their seed angle). Isotropic
//   plugins ignore it.
//
// SpatialMaskProvider:
//   options.masks may be null; the default provider returns deterministic
//   zeros/empty strings (plate id 0, distance 0, biome "", chunk hash 0,
//   field 0). Real flecs/CONNECTS-backed implementations are wired by the
//   runtime adapter (W12); tests pass fakes.
//
// Non-finite inputs:
//   evaluate_* with non-finite lon or lat returns 0.0f (finite) without
//   calling plugins; non-finite z is treated as 0.0 for evaluation; every
//   public evaluate_* and apply_stack_post result is guaranteed finite.
//
// Strict create() validation:
//   plan.layers non-empty; per layer: type_name non-empty, plugin non-null,
//   params parsed (has_value && get() != null; never default_params), plugin
//   allowed_stages().contains(stage), plugin.validate ok, apply.weight finite
//   in [0,1], SeedSourceKind::Mask op in {xor, add, mul}, every layer.post op
//   known + valid, apply.mask known + valid; every plan.post op known +
//   valid; every plan.warps entry resolved with non-null plugin/params,
//   contains_warp(), finite amplitude, validate ok.
//   Unknown mask/post/falloff/warp or seed mask op => failure (Fix-R3 F7,
//   Fix-R4 L5).

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise {

// Field/plate orientation default: returns NaN => plugins use their own
// configured fallback (see OrientationProvider contract in noise_plugin.hpp).
class FallbackOrientationProvider final : public OrientationProvider {
public:
    double orientationAt(const core::CylCoord&, std::string_view) const override {
        return std::numeric_limits<double>::quiet_NaN();
    }
};

inline const OrientationProvider& eval_default_orientation_provider() {
    static const FallbackOrientationProvider provider;
    return provider;
}

// Spatial data source for §6.6 masks. Spatial masks are evaluated at the
// original (pre-warp) coordinate. Default implementations are deterministic
// (0 / empty string); real data comes from the runtime adapter.
struct SpatialMaskProvider {
    virtual ~SpatialMaskProvider() = default;
    virtual std::uint64_t plateIdAt(const core::CylCoord&) const { return 0; }
    virtual std::string plateTypeAt(const core::CylCoord&) const { return {}; }
    virtual double distanceToBoundary(const core::CylCoord&,
                                      std::string_view /*target*/) const {
        return 0.0;
    }
    virtual double distanceToCoast(const core::CylCoord&) const { return 0.0; }
    virtual std::string biomeAt(const core::CylCoord&) const { return {}; }
    virtual std::uint64_t chunkCoordHashAt(const core::CylCoord&) const { return 0; }
    virtual double fieldValueAt(std::string_view /*field*/,
                                const core::CylCoord&) const {
        return 0.0;
    }
};

inline const SpatialMaskProvider& eval_default_spatial_mask_provider() {
    static const SpatialMaskProvider provider;
    return provider;
}

// Domain-warp resolution injected into the evaluator (CompiledPlan.warps
// carries only the type name; B14: core does not know plugin fields).
struct ResolvedWarp {
    std::string type;
    const NoisePlugin* plugin = nullptr;
    const NoiseParams* params = nullptr;
    double amplitude = 0.0;  // displacement amplitude in core::CylCoord units
};

struct EvaluatorOptions {
    const MaskContext* seed_ctx = nullptr;
    const OrientationProvider* orientation = nullptr;
    const SpatialMaskProvider* masks = nullptr;
    // Lookup table for plan.warps (matched by type) when resolve_warp is unset.
    std::vector<ResolvedWarp> resolved_warps;
    // Callback resolver; when set it takes precedence over resolved_warps.
    std::function<core::Result<ResolvedWarp>(std::string_view type)> resolve_warp;
};

namespace detail {

inline constexpr double kEvalWarpEpsilon = 1.0e-4;         // radians [G]
inline constexpr double kEvalWarpDisplacementScale = 1.0;  // [G]
inline constexpr double kEvalWarpMaxDisplacement = 0.5;    // radians/axis [G]
inline constexpr double kEvalExpFalloffK = 4.0;            // [G]

enum class EvalPostKind : std::uint8_t {
    Invert, Abs, Ridge, Pow, Clamp, Terrace, Bump, Smoothstep, Scale, Bias
};

struct EvalPostOp {
    EvalPostKind kind = EvalPostKind::Abs;
    double weight = 1.0;
    double a = 0.0;
    double b = 0.0;
    double c = 0.0;
};

enum class EvalFalloffKind : std::uint8_t { Linear, Quadratic, Smoothstep, Exp };

enum class EvalMaskKind : std::uint8_t {
    None, PlateId, PlateType, DistanceToBoundary, DistanceToCoast,
    ElevationRange, Latitude, Biome, ChunkCoord, Field, All, Any, Not, Blend
};

struct EvalMask {
    EvalMaskKind kind = EvalMaskKind::None;
    EvalFalloffKind falloff = EvalFalloffKind::Linear;
    double num0 = 0.0;  // max_distance | min | blend weight
    double num1 = 0.0;  // max
    bool has_min = false;
    bool has_max = false;
    std::uint64_t id = 0;           // plate_id / chunk hash
    std::string str0;               // target | field name
    std::vector<std::string> strs;  // plate_type / biome candidates
    std::vector<EvalMask> children;
};

struct EvalWarp {
    const NoisePlugin* plugin = nullptr;
    const NoiseParams* params = nullptr;
    double amplitude = 0.0;
};

struct EvalLayerProgram {
    bool has_mask = false;
    EvalMask mask;
    std::vector<EvalPostOp> post;
};

// --- Parameter extraction helpers (strict) --------------------------------

inline core::Result<double> eval_require_param_num(const ParamValue& params,
                                                   const char* key,
                                                   const std::string& where,
                                                   const std::string& what) {
    using R = core::Result<double>;
    const ParamValue* v = params.find(std::string(key));
    if (v == nullptr) {
        return R::failure(where + ": " + what + " requires numeric param '" +
                          std::string(key) + "'");
    }
    if (!v->is_number()) {
        return R::failure(where + ": " + what + " param '" + std::string(key) +
                          "' must be a number");
    }
    const double d = v->as_number();
    if (!std::isfinite(d)) {
        return R::failure(where + ": " + what + " param '" + std::string(key) +
                          "' must be finite");
    }
    return R::success(d);
}

inline core::Result<double> eval_optional_param_num(const ParamValue& params,
                                                    const char* key, double def,
                                                    const std::string& where,
                                                    const std::string& what) {
    using R = core::Result<double>;
    const ParamValue* v = params.find(std::string(key));
    if (v == nullptr) return R::success(def);
    if (!v->is_number()) {
        return R::failure(where + ": " + what + " param '" + std::string(key) +
                          "' must be a number");
    }
    const double d = v->as_number();
    if (!std::isfinite(d)) {
        return R::failure(where + ": " + what + " param '" + std::string(key) +
                          "' must be finite");
    }
    return R::success(d);
}

inline bool eval_parse_u64(std::string_view s, std::uint64_t& out) noexcept {
    if (s.empty()) return false;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (v > (0xFFFFFFFFFFFFFFFFULL - digit) / 10ULL) return false;
        v = v * 10ULL + digit;
    }
    out = v;
    return true;
}

inline core::Result<std::uint64_t> eval_param_u64(const ParamValue& params,
                                                  const char* key,
                                                  const std::string& where,
                                                  const std::string& what) {
    using R = core::Result<std::uint64_t>;
    const ParamValue* v = params.find(std::string(key));
    if (v == nullptr) {
        return R::failure(where + ": " + what + " requires param '" +
                          std::string(key) + "'");
    }
    if (v->is_number()) {
        const double d = v->as_number();
        if (!std::isfinite(d) || d < 0.0 || d >= 18446744073709551616.0) {
            return R::failure(where + ": " + what + " param '" + std::string(key) +
                              "' must be a finite non-negative number");
        }
        return R::success(static_cast<std::uint64_t>(d));
    }
    if (v->is_string()) {
        std::uint64_t out = 0;
        if (!eval_parse_u64(v->as_string(), out)) {
            return R::failure(where + ": " + what + " param '" + std::string(key) +
                              "' must be a decimal uint64 string");
        }
        return R::success(out);
    }
    return R::failure(where + ": " + what + " param '" + std::string(key) +
                      "' must be a number or decimal string");
}

// --- Falloff / mask compilation -------------------------------------------

inline core::Result<EvalFalloffKind> eval_parse_falloff(const std::string& name,
                                                        const std::string& where) {
    using R = core::Result<EvalFalloffKind>;
    if (name.empty() || name == "linear")
        return R::success(EvalFalloffKind::Linear);
    if (name == "quadratic") return R::success(EvalFalloffKind::Quadratic);
    if (name == "smoothstep") return R::success(EvalFalloffKind::Smoothstep);
    if (name == "exp") return R::success(EvalFalloffKind::Exp);
    return R::failure(where + ": unknown falloff '" + name + "'");
}

inline core::Result<EvalMask> eval_compile_mask(const MaskSpec& spec,
                                                const std::string& where) {
    using R = core::Result<EvalMask>;
    const std::string ctx = where + " (mask '" + spec.type + "')";

    auto fo = eval_parse_falloff(spec.falloff, ctx);
    if (!fo.ok()) return R::failure(fo.error());

    EvalMask out;
    out.falloff = fo.value();
    const std::string& t = spec.type;

    if (t == "none") {
        out.kind = EvalMaskKind::None;
        return R::success(std::move(out));
    }
    if (t == "plate_id") {
        out.kind = EvalMaskKind::PlateId;
        const ParamValue* v = spec.params.find("plate_id");
        const char* key = "plate_id";
        if (v == nullptr) {
            v = spec.params.find("id");
            key = "id";
        }
        if (v == nullptr) {
            return R::failure(ctx + ": requires numeric param 'plate_id' (or 'id')");
        }
        if (!v->is_number()) {
            return R::failure(ctx + ": param '" + std::string(key) +
                              "' must be a number");
        }
        const double d = v->as_number();
        if (!std::isfinite(d) || d < 0.0) {
            return R::failure(ctx + ": param '" + std::string(key) +
                              "' must be finite and >= 0");
        }
        if (std::floor(d) != d) {
            return R::failure(ctx + ": param '" + std::string(key) +
                              "' must be an integer");
        }
        if (d >= 18446744073709551616.0) {  // 2^64
            return R::failure(ctx + ": param '" + std::string(key) +
                              "' must be < 2^64");
        }
        out.id = static_cast<std::uint64_t>(d);
        return R::success(std::move(out));
    }
    if (t == "plate_type") {
        out.kind = EvalMaskKind::PlateType;
        const ParamValue* tv = spec.params.find("type");
        if (tv != nullptr) {
            if (!tv->is_string()) {
                return R::failure(ctx + ": param 'type' must be a string");
            }
            const std::string& s = tv->as_string();
            if (s.empty()) {
                return R::failure(ctx + ": param 'type' must be a non-empty string");
            }
            out.strs.push_back(s);
        }
        const ParamValue* tsv = spec.params.find("types");
        if (tsv != nullptr) {
            if (!tsv->is_sequence()) {
                return R::failure(ctx + ": param 'types' must be a sequence of strings");
            }
            for (const auto& item : tsv->as_sequence()) {
                if (!item.is_string()) {
                    return R::failure(ctx + ": param 'types' must contain only strings");
                }
                if (item.as_string().empty()) {
                    return R::failure(
                        ctx + ": param 'types' must contain only non-empty strings");
                }
                out.strs.push_back(item.as_string());
            }
        }
        if (out.strs.empty()) {
            return R::failure(ctx +
                              ": requires string param 'type' or non-empty string "
                              "sequence 'types'");
        }
        return R::success(std::move(out));
    }
    if (t == "distance_to_boundary") {
        out.kind = EvalMaskKind::DistanceToBoundary;
        auto md = eval_require_param_num(spec.params, "max_distance", ctx,
                                         "mask 'distance_to_boundary'");
        if (!md.ok()) return R::failure(md.error());
        if (!(md.value() > 0.0)) {
            return R::failure(ctx + ": param 'max_distance' must be > 0");
        }
        out.num0 = md.value();
        out.str0 = "any";
        const ParamValue* tgt = spec.params.find("target");
        if (tgt != nullptr) {
            if (!tgt->is_string()) {
                return R::failure(ctx + ": param 'target' must be a string");
            }
            if (!tgt->as_string().empty()) out.str0 = tgt->as_string();
        }
        return R::success(std::move(out));
    }
    if (t == "distance_to_coast") {
        out.kind = EvalMaskKind::DistanceToCoast;
        auto md = eval_require_param_num(spec.params, "max_distance", ctx,
                                         "mask 'distance_to_coast'");
        if (!md.ok()) return R::failure(md.error());
        if (!(md.value() > 0.0)) {
            return R::failure(ctx + ": param 'max_distance' must be > 0");
        }
        out.num0 = md.value();
        return R::success(std::move(out));
    }
    if (t == "elevation_range") {
        out.kind = EvalMaskKind::ElevationRange;
        auto lo = eval_require_param_num(spec.params, "min", ctx,
                                         "mask 'elevation_range'");
        if (!lo.ok()) return R::failure(lo.error());
        auto hi = eval_require_param_num(spec.params, "max", ctx,
                                         "mask 'elevation_range'");
        if (!hi.ok()) return R::failure(hi.error());
        if (lo.value() > hi.value()) {
            return R::failure(ctx + ": 'min' must be <= 'max'");
        }
        out.num0 = lo.value();
        out.num1 = hi.value();
        return R::success(std::move(out));
    }
    if (t == "latitude") {
        out.kind = EvalMaskKind::Latitude;
        auto lo = eval_require_param_num(spec.params, "min", ctx, "mask 'latitude'");
        if (!lo.ok()) return R::failure(lo.error());
        auto hi = eval_require_param_num(spec.params, "max", ctx, "mask 'latitude'");
        if (!hi.ok()) return R::failure(hi.error());
        if (lo.value() > hi.value()) {
            return R::failure(ctx + ": 'min' must be <= 'max'");
        }
        out.num0 = lo.value();
        out.num1 = hi.value();
        return R::success(std::move(out));
    }
    if (t == "biome") {
        out.kind = EvalMaskKind::Biome;
        const ParamValue* bv = spec.params.find("biome");
        if (bv != nullptr) {
            if (!bv->is_string()) {
                return R::failure(ctx + ": param 'biome' must be a string");
            }
            if (bv->as_string().empty()) {
                return R::failure(ctx + ": param 'biome' must be a non-empty string");
            }
            out.str0 = bv->as_string();
        }
        const ParamValue* bsv = spec.params.find("biomes");
        if (bsv != nullptr) {
            if (!bsv->is_sequence()) {
                return R::failure(ctx + ": param 'biomes' must be a sequence of strings");
            }
            for (const auto& item : bsv->as_sequence()) {
                if (!item.is_string()) {
                    return R::failure(ctx + ": param 'biomes' must contain only strings");
                }
                if (item.as_string().empty()) {
                    return R::failure(
                        ctx + ": param 'biomes' must contain only non-empty strings");
                }
                out.strs.push_back(item.as_string());
            }
        }
        if (out.str0.empty() && out.strs.empty()) {
            return R::failure(ctx +
                              ": requires string param 'biome' or non-empty string "
                              "sequence 'biomes'");
        }
        return R::success(std::move(out));
    }
    if (t == "chunk_coord") {
        out.kind = EvalMaskKind::ChunkCoord;
        auto h = eval_param_u64(spec.params, "hash", ctx, "mask 'chunk_coord'");
        if (!h.ok()) return R::failure(h.error());
        out.id = h.value();
        return R::success(std::move(out));
    }
    if (t == "field") {
        out.kind = EvalMaskKind::Field;
        const ParamValue* nv = spec.params.find("name");
        if (nv == nullptr) nv = spec.params.find("field");
        if (nv == nullptr) {
            return R::failure(ctx + ": requires string param 'name' (or 'field')");
        }
        if (!nv->is_string() || nv->as_string().empty()) {
            return R::failure(ctx + ": field name must be a non-empty string");
        }
        out.str0 = nv->as_string();
        const ParamValue* mn = spec.params.find("min");
        if (mn != nullptr) {
            if (!mn->is_number() || !std::isfinite(mn->as_number())) {
                return R::failure(ctx + ": param 'min' must be a finite number");
            }
            out.has_min = true;
            out.num0 = mn->as_number();
        }
        const ParamValue* mx = spec.params.find("max");
        if (mx != nullptr) {
            if (!mx->is_number() || !std::isfinite(mx->as_number())) {
                return R::failure(ctx + ": param 'max' must be a finite number");
            }
            out.has_max = true;
            out.num1 = mx->as_number();
        }
        if (out.has_min && out.has_max && out.num0 > out.num1) {
            return R::failure(ctx + ": 'min' must be <= 'max'");
        }
        return R::success(std::move(out));
    }
    if (t == "all" || t == "any") {
        out.kind = (t == "all") ? EvalMaskKind::All : EvalMaskKind::Any;
        if (spec.children.empty()) {
            return R::failure(ctx + ": requires at least one child mask");
        }
        for (std::size_t i = 0; i < spec.children.size(); ++i) {
            auto c = eval_compile_mask(
                spec.children[i],
                where + " mask '" + spec.type + "' child[" + std::to_string(i) + "]");
            if (!c.ok()) return R::failure(c.error());
            out.children.push_back(std::move(c.value()));
        }
        return R::success(std::move(out));
    }
    if (t == "not") {
        out.kind = EvalMaskKind::Not;
        if (spec.children.size() != 1) {
            return R::failure(ctx + ": requires exactly one child mask");
        }
        auto c = eval_compile_mask(spec.children[0], where + " mask 'not' child[0]");
        if (!c.ok()) return R::failure(c.error());
        out.children.push_back(std::move(c.value()));
        return R::success(std::move(out));
    }
    if (t == "blend") {
        out.kind = EvalMaskKind::Blend;
        if (spec.children.size() != 2) {
            return R::failure(ctx + ": requires exactly two child masks");
        }
        for (std::size_t i = 0; i < 2; ++i) {
            auto c = eval_compile_mask(
                spec.children[i],
                where + " mask 'blend' child[" + std::to_string(i) + "]");
            if (!c.ok()) return R::failure(c.error());
            out.children.push_back(std::move(c.value()));
        }
        out.num0 = 0.5;  // default blend weight
        const ParamValue* wv = spec.params.find("weight");
        if (wv != nullptr) {
            if (!wv->is_number()) {
                return R::failure(ctx + ": param 'weight' must be a number");
            }
            const double w = wv->as_number();
            if (!std::isfinite(w) || w < 0.0 || w > 1.0) {
                return R::failure(ctx + ": param 'weight' must be finite and in [0,1]");
            }
            out.num0 = w;
        }
        return R::success(std::move(out));
    }
    return R::failure(where + ": unknown mask type '" + t + "'");
}

// --- Post op compilation / evaluation --------------------------------------

inline core::Result<EvalPostOp> eval_compile_post(const PostOpSpec& spec,
                                                  const std::string& where) {
    using R = core::Result<EvalPostOp>;
    const std::string ctx = where + " (post '" + spec.op + "')";
    EvalPostOp out;
    if (!std::isfinite(spec.weight) || spec.weight < 0.0 || spec.weight > 1.0) {
        return R::failure(ctx + ": weight must be finite and in [0,1]");
    }
    out.weight = spec.weight;
    const std::string& op = spec.op;

    if (op == "invert") {
        out.kind = EvalPostKind::Invert;
        return R::success(out);
    }
    if (op == "abs") {
        out.kind = EvalPostKind::Abs;
        return R::success(out);
    }
    if (op == "ridge") {
        out.kind = EvalPostKind::Ridge;
        return R::success(out);
    }
    if (op == "pow") {
        auto e = eval_require_param_num(spec.params, "exponent", ctx, "post 'pow'");
        if (!e.ok()) return R::failure(e.error());
        if (!(e.value() > 0.0)) {
            return R::failure(ctx + ": param 'exponent' must be > 0");
        }
        out.kind = EvalPostKind::Pow;
        out.a = e.value();
        return R::success(out);
    }
    if (op == "clamp") {
        auto lo = eval_require_param_num(spec.params, "min", ctx, "post 'clamp'");
        if (!lo.ok()) return R::failure(lo.error());
        auto hi = eval_require_param_num(spec.params, "max", ctx, "post 'clamp'");
        if (!hi.ok()) return R::failure(hi.error());
        if (lo.value() > hi.value()) {
            return R::failure(ctx + ": 'min' must be <= 'max'");
        }
        out.kind = EvalPostKind::Clamp;
        out.a = lo.value();
        out.b = hi.value();
        return R::success(out);
    }
    if (op == "terrace") {
        auto st = eval_require_param_num(spec.params, "steps", ctx, "post 'terrace'");
        if (!st.ok()) return R::failure(st.error());
        if (!(st.value() >= 1.0)) {
            return R::failure(ctx + ": param 'steps' must be >= 1");
        }
        // [G] spec errata: range is mandatory for terrace (height-scale).
        auto lo = eval_require_param_num(spec.params, "min", ctx, "post 'terrace'");
        if (!lo.ok()) return R::failure(lo.error());
        auto hi = eval_require_param_num(spec.params, "max", ctx, "post 'terrace'");
        if (!hi.ok()) return R::failure(hi.error());
        if (!(hi.value() > lo.value())) {
            return R::failure(ctx + ": 'max' must be > 'min'");
        }
        out.kind = EvalPostKind::Terrace;
        out.a = st.value();
        out.b = lo.value();
        out.c = hi.value();
        return R::success(out);
    }
    if (op == "bump") {
        auto ct = eval_require_param_num(spec.params, "center", ctx, "post 'bump'");
        if (!ct.ok()) return R::failure(ct.error());
        auto wd = eval_require_param_num(spec.params, "width", ctx, "post 'bump'");
        if (!wd.ok()) return R::failure(wd.error());
        if (!(wd.value() > 0.0)) {
            return R::failure(ctx + ": param 'width' must be > 0");
        }
        auto am = eval_optional_param_num(spec.params, "amplitude", 1.0, ctx,
                                          "post 'bump'");
        if (!am.ok()) return R::failure(am.error());
        out.kind = EvalPostKind::Bump;
        out.a = ct.value();
        out.b = wd.value();
        out.c = am.value();
        return R::success(out);
    }
    if (op == "smoothstep") {
        const ParamValue* e0 = spec.params.find("edge0");
        const ParamValue* e1 = spec.params.find("edge1");
        if (e0 == nullptr && e1 == nullptr) {
            e0 = spec.params.find("min");
            e1 = spec.params.find("max");
        }
        if (e0 == nullptr || e1 == nullptr) {
            return R::failure(ctx +
                              ": requires numeric params 'edge0' and 'edge1' "
                              "(or 'min' and 'max')");
        }
        if (!e0->is_number() || !e1->is_number()) {
            return R::failure(ctx + ": 'edge0'/'edge1' must be numbers");
        }
        const double lo = e0->as_number();
        const double hi = e1->as_number();
        if (!std::isfinite(lo) || !std::isfinite(hi)) {
            return R::failure(ctx + ": 'edge0'/'edge1' must be finite");
        }
        if (!(lo < hi)) {
            return R::failure(ctx + ": 'edge0' must be < 'edge1'");
        }
        out.kind = EvalPostKind::Smoothstep;
        out.a = lo;
        out.b = hi;
        return R::success(out);
    }
    if (op == "scale") {
        auto f = eval_require_param_num(spec.params, "factor", ctx, "post 'scale'");
        if (!f.ok()) return R::failure(f.error());
        out.kind = EvalPostKind::Scale;
        out.a = f.value();
        return R::success(out);
    }
    if (op == "bias") {
        auto b = eval_require_param_num(spec.params, "bias", ctx, "post 'bias'");
        if (!b.ok()) return R::failure(b.error());
        out.kind = EvalPostKind::Bias;
        out.a = b.value();
        return R::success(out);
    }
    return R::failure(where + ": unknown post op '" + op + "'");
}

inline double eval_apply_post_op(const EvalPostOp& op, double x) {
    if (!std::isfinite(x)) x = 0.0;
    double y = x;
    switch (op.kind) {
        case EvalPostKind::Invert:
            y = -x;
            break;
        case EvalPostKind::Abs:
            y = std::abs(x);
            break;
        case EvalPostKind::Ridge:
            y = 1.0 - std::abs(x);
            break;
        case EvalPostKind::Pow:
            y = (x == 0.0) ? 0.0
                           : std::copysign(std::pow(std::abs(x), op.a), x);
            break;
        case EvalPostKind::Clamp:
            y = std::clamp(x, op.a, op.b);
            break;
        case EvalPostKind::Terrace: {
            const double span = op.c - op.b;
            if (span > 0.0 && std::isfinite(span)) {
                const double u = (x - op.b) / span;
                y = op.b + std::floor(u * op.a) / op.a * span;
            }
            break;
        }
        case EvalPostKind::Bump: {
            const double t = (x - op.a) / op.b;
            y = x + op.c * std::exp(-0.5 * t * t);
            break;
        }
        case EvalPostKind::Smoothstep: {
            const double t = std::clamp((x - op.a) / (op.b - op.a), 0.0, 1.0);
            y = t * t * (3.0 - 2.0 * t);
            break;
        }
        case EvalPostKind::Scale:
            y = x * op.a;
            break;
        case EvalPostKind::Bias:
            y = x + op.a;
            break;
    }
    if (!std::isfinite(y)) return x;
    if (op.weight <= 0.0) return x;
    if (op.weight >= 1.0) return y;
    return x * (1.0 - op.weight) + y * op.weight;
}

inline double eval_apply_falloff(EvalFalloffKind kind, double x) noexcept {
    const double t = std::clamp(x, 0.0, 1.0);
    switch (kind) {
        case EvalFalloffKind::Linear:
            return 1.0 - t;
        case EvalFalloffKind::Quadratic: {
            const double s = 1.0 - t;
            return s * s;
        }
        case EvalFalloffKind::Smoothstep: {
            const double s = 1.0 - t;
            return s * s * (3.0 - 2.0 * s);
        }
        case EvalFalloffKind::Exp: {
            const double k = kEvalExpFalloffK;
            const double e = std::exp(-k);
            const double d = std::exp(-k * t);
            const double denom = 1.0 - e;
            return denom > 0.0 ? (d - e) / denom : 0.0;
        }
    }
    return 1.0 - t;
}

inline double eval_apply_mode(double cur, double lv, ApplyMode mode,
                              double w) noexcept {
    double next = cur;
    switch (mode) {
        case ApplyMode::Set:
            next = lv * w;
            break;
        case ApplyMode::Add:
            next = cur + w * lv;
            break;
        case ApplyMode::Mul:
            next = cur * (1.0 - w + w * lv);
            break;
        case ApplyMode::Blend:
            next = cur + w * (lv - cur);
            break;
        case ApplyMode::Max:
            next = cur + w * (std::max(cur, lv) - cur);
            break;
        case ApplyMode::Min:
            next = cur + w * (std::min(cur, lv) - cur);
            break;
        case ApplyMode::Overlay: {
            const double ov = (cur < 0.5)
                                  ? 2.0 * cur * lv
                                  : 1.0 - 2.0 * (1.0 - cur) * (1.0 - lv);
            next = cur + w * (ov - cur);
            break;
        }
    }
    if (!std::isfinite(next)) return std::isfinite(cur) ? cur : 0.0;
    return next;
}

}  // namespace detail

// Noise stack evaluator (spec §6.7 / §7). Move-only; owns the CompiledPlan.
class NoiseStackEvaluator {
public:
    using CreateResult = core::Result<NoiseStackEvaluator>;

    // Strict construction: validates layers, plugins, params, stages, post
    // ops, masks, falloffs and domain-warp resolution (see file header).
    static CreateResult create(CompiledPlan plan, EvaluatorOptions options = {}) {
        using R = CreateResult;
        if (plan.layers.empty()) {
            return R::failure("noise_evaluator: plan has no layers");
        }

        NoiseStackEvaluator ev;
        ev.plan_ = std::move(plan);
        ev.orientation_ = options.orientation;
        ev.masks_ = options.masks;
        ev.seed_resolver_ = SeedResolver(ev.plan_.generator_seed, options.seed_ctx);
        ev.programs_.resize(ev.plan_.layers.size());

        for (std::size_t i = 0; i < ev.plan_.layers.size(); ++i) {
            const CompiledLayer& layer = ev.plan_.layers[i];
            const std::string where = "layer '" + layer.id + "'";

            if (layer.type_name.empty()) {
                return R::failure("noise_evaluator: " + where +
                                  ": type_name is empty");
            }
            if (layer.plugin == nullptr) {
                return R::failure("noise_evaluator: " + where + ": plugin is null");
            }
            if (!layer.params.has_value() || layer.params->get() == nullptr) {
                return R::failure(
                    "noise_evaluator: " + where +
                    ": params not parsed; C1 parse hook must populate params");
            }
            if (!layer.plugin->allowed_stages().contains(layer.stage)) {
                return R::failure(
                    "noise_evaluator: " + where + ": plugin '" +
                    std::string(layer.plugin->id()) +
                    "' is not allowed at stage '" +
                    std::string(stage_to_string(layer.stage)) + "'");
            }
            {
                const auto valid = layer.plugin->validate(*layer.params->get());
                if (!valid.ok()) {
                    return R::failure("noise_evaluator: " + where + ": plugin '" +
                                      std::string(layer.plugin->id()) +
                                      "' validate failed: " + valid.error());
                }
            }
            if (!std::isfinite(layer.apply.weight) || layer.apply.weight < 0.0 ||
                layer.apply.weight > 1.0) {
                return R::failure("noise_evaluator: " + where +
                                  ": apply.weight must be finite and in [0,1]");
            }
            if (layer.seed_source.kind == SeedSourceKind::Mask) {
                const std::string& op = layer.seed_source.mask.op;
                if (op != "xor" && op != "add" && op != "mul") {
                    return R::failure("noise_evaluator: " + where +
                                      ": seed_mask op '" + op +
                                      "' is invalid (expected xor|add|mul)");
                }
            }
            if (layer.apply.mask.has_value()) {
                auto cm = detail::eval_compile_mask(*layer.apply.mask,
                                                    where + " apply.mask");
                if (!cm.ok()) {
                    return R::failure("noise_evaluator: " + cm.error());
                }
                ev.programs_[i].has_mask = true;
                ev.programs_[i].mask = std::move(cm.value());
            }
            for (std::size_t k = 0; k < layer.post.size(); ++k) {
                auto cp = detail::eval_compile_post(
                    layer.post[k],
                    where + " post[" + std::to_string(k) + "]");
                if (!cp.ok()) {
                    return R::failure("noise_evaluator: " + cp.error());
                }
                ev.programs_[i].post.push_back(std::move(cp.value()));
            }
        }

        for (std::size_t k = 0; k < ev.plan_.post.size(); ++k) {
            auto cp = detail::eval_compile_post(
                ev.plan_.post[k], "stack post[" + std::to_string(k) + "]");
            if (!cp.ok()) {
                return R::failure("noise_evaluator: " + cp.error());
            }
            ev.stack_post_.push_back(std::move(cp.value()));
        }

        for (const auto& w : ev.plan_.warps) {
            const std::string where = "domain_warp '" + w.type + "'";
            ResolvedWarp rw;
            bool found = false;
            if (options.resolve_warp) {
                auto res = options.resolve_warp(w.type);
                if (!res.ok()) {
                    return R::failure("noise_evaluator: " + where + ": " +
                                      res.error());
                }
                rw = res.value();
                found = true;
            } else {
                for (const auto& cand : options.resolved_warps) {
                    if (cand.type == w.type) {
                        rw = cand;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                return R::failure(
                    "noise_evaluator: " + where +
                    ": no resolved warp provided (resolved_warps/resolve_warp)");
            }
            if (rw.plugin == nullptr) {
                return R::failure("noise_evaluator: " + where +
                                  ": resolved plugin is null");
            }
            if (rw.params == nullptr) {
                return R::failure("noise_evaluator: " + where +
                                  ": resolved params are null");
            }
            if (!rw.plugin->allowed_stages().contains_warp()) {
                return R::failure("noise_evaluator: " + where + ": plugin '" +
                                  std::string(rw.plugin->id()) +
                                  "' is not allowed as domain warp");
            }
            if (!std::isfinite(rw.amplitude)) {
                return R::failure("noise_evaluator: " + where +
                                  ": amplitude must be finite");
            }
            {
                const auto valid = rw.plugin->validate(*rw.params);
                if (!valid.ok()) {
                    return R::failure("noise_evaluator: " + where + ": plugin '" +
                                      std::string(rw.plugin->id()) +
                                      "' validate failed: " + valid.error());
                }
            }
            detail::EvalWarp cw;
            cw.plugin = rw.plugin;
            cw.params = rw.params;
            cw.amplitude = rw.amplitude;
            ev.warps_.push_back(cw);
        }

        return R::success(std::move(ev));
    }

    // Bake-stage layers only (stage == Bake), in plan order.
    float evaluate_bake(const core::CylCoord& p) const {
        return finite_float_(eval_stack_double_(p, false));
    }

    // Full pass over every layer in plan order (h1 + detail, B16).
    float evaluate_full_stack(const core::CylCoord& p) const {
        return finite_float_(eval_stack_double_(p, true));
    }

    // Runtime contribution: full - bake (computed in double, returned as
    // float), so bake + runtime matches full up to final float rounding for
    // any apply.mode (B16).
    float evaluate_runtime(const core::CylCoord& p) const {
        const double full = eval_stack_double_(p, true);
        const double bake = eval_stack_double_(p, false);
        return finite_float_(full - bake);
    }

    // Applies stack.post ONCE to the final height h (evaluate_* do not).
    float apply_stack_post(float h) const {
        double v = std::isfinite(h) ? static_cast<double>(h) : 0.0;
        for (const auto& op : stack_post_) v = detail::eval_apply_post_op(op, v);
        return finite_float_(v);
    }

    const CompiledPlan& plan() const noexcept { return plan_; }
    std::size_t layer_count() const noexcept { return plan_.layers.size(); }
    std::size_t warp_count() const noexcept { return warps_.size(); }

    NoiseStackEvaluator(const NoiseStackEvaluator&) = delete;
    NoiseStackEvaluator& operator=(const NoiseStackEvaluator&) = delete;
    NoiseStackEvaluator(NoiseStackEvaluator&&) noexcept = default;
    NoiseStackEvaluator& operator=(NoiseStackEvaluator&&) noexcept = default;

private:
    NoiseStackEvaluator() = default;

    static float finite_float_(double v) noexcept {
        if (!std::isfinite(v)) return 0.0f;
        // A finite double above FLT_MAX saturates to +-FLT_MAX instead of
        // turning into 0.0f (which would silently drop large finite results).
        constexpr double kMaxFloat =
            static_cast<double>(std::numeric_limits<float>::max());
        if (v > kMaxFloat) return std::numeric_limits<float>::max();
        if (v < -kMaxFloat) return -std::numeric_limits<float>::max();
        return static_cast<float>(v);
    }

    const OrientationProvider& orientation_ref_() const noexcept {
        return orientation_ != nullptr ? *orientation_
                                       : eval_default_orientation_provider();
    }

    const SpatialMaskProvider& masks_ref_() const noexcept {
        return masks_ != nullptr ? *masks_ : eval_default_spatial_mask_provider();
    }

    core::CylCoord apply_warps_(const core::CylCoord& p) const {
        if (warps_.empty()) return p;
        core::CylCoord c = p;
        const OrientationProvider& orient = orientation_ref_();
        for (const auto& w : warps_) {
            // amplitude == 0: pure no-op, no plugin call, coordinate untouched
            // (no wrapLon/clampLat) [G].
            if (w.amplitude == 0.0) continue;
            const double eps = detail::kEvalWarpEpsilon;
            auto psiAt = [&](const core::CylCoord& q) -> double {
                const float v = w.plugin->evaluate(*w.params, q,
                                                   plan_.generator_seed, orient);
                return std::isfinite(v) ? static_cast<double>(v) : 0.0;
            };
            core::CylCoord lon_p = c;
            lon_p.lon = core::wrapLon(c.lon + eps);
            core::CylCoord lon_m = c;
            lon_m.lon = core::wrapLon(c.lon - eps);
            core::CylCoord lat_p = c;
            lat_p.lat = core::clampLat(c.lat + eps);
            core::CylCoord lat_m = c;
            lat_m.lat = core::clampLat(c.lat - eps);

            const double dpsi_dlon = (psiAt(lon_p) - psiAt(lon_m)) / (2.0 * eps);
            const double dpsi_dlat = (psiAt(lat_p) - psiAt(lat_m)) / (2.0 * eps);
            if (!std::isfinite(dpsi_dlon) || !std::isfinite(dpsi_dlat)) continue;

            const double u_lon = dpsi_dlat;
            const double u_lat = -dpsi_dlon;
            double dlon = w.amplitude * u_lon * detail::kEvalWarpDisplacementScale;
            double dlat = w.amplitude * u_lat * detail::kEvalWarpDisplacementScale;
            if (!std::isfinite(dlon) || !std::isfinite(dlat)) continue;
            const double lim = detail::kEvalWarpMaxDisplacement;
            dlon = std::clamp(dlon, -lim, lim);
            dlat = std::clamp(dlat, -lim, lim);
            c.lon = core::wrapLon(c.lon + dlon);
            c.lat = core::clampLat(c.lat + dlat);
        }
        return c;
    }

    double eval_mask_(const detail::EvalMask& m, const core::CylCoord& p,
                      double cur) const {
        const SpatialMaskProvider& prov = masks_ref_();
        double out = 0.0;
        switch (m.kind) {
            case detail::EvalMaskKind::None:
                out = 1.0;
                break;
            case detail::EvalMaskKind::PlateId:
                out = prov.plateIdAt(p) == m.id ? 1.0 : 0.0;
                break;
            case detail::EvalMaskKind::PlateType: {
                const std::string t = prov.plateTypeAt(p);
                bool match = false;
                for (const auto& cand : m.strs) {
                    if (cand == t) {
                        match = true;
                        break;
                    }
                }
                out = match ? 1.0 : 0.0;
                break;
            }
            case detail::EvalMaskKind::DistanceToBoundary: {
                const double d = prov.distanceToBoundary(p, m.str0);
                if (!std::isfinite(d)) {
                    out = 0.0;
                    break;
                }
                out = detail::eval_apply_falloff(
                    m.falloff, std::clamp(d / m.num0, 0.0, 1.0));
                break;
            }
            case detail::EvalMaskKind::DistanceToCoast: {
                const double d = prov.distanceToCoast(p);
                if (!std::isfinite(d)) {
                    out = 0.0;
                    break;
                }
                out = detail::eval_apply_falloff(
                    m.falloff, std::clamp(d / m.num0, 0.0, 1.0));
                break;
            }
            case detail::EvalMaskKind::ElevationRange:
                out = (cur >= m.num0 && cur <= m.num1) ? 1.0 : 0.0;
                break;
            case detail::EvalMaskKind::Latitude: {
                constexpr double kRadToDeg = 180.0 / core::kPi;
                const double deg = p.lat * kRadToDeg;
                out = (deg >= m.num0 && deg <= m.num1) ? 1.0 : 0.0;
                break;
            }
            case detail::EvalMaskKind::Biome: {
                const std::string b = prov.biomeAt(p);
                bool match = !m.str0.empty() && b == m.str0;
                for (const auto& cand : m.strs) {
                    if (cand == b) {
                        match = true;
                        break;
                    }
                }
                out = match ? 1.0 : 0.0;
                break;
            }
            case detail::EvalMaskKind::ChunkCoord:
                out = prov.chunkCoordHashAt(p) == m.id ? 1.0 : 0.0;
                break;
            case detail::EvalMaskKind::Field: {
                const double v = prov.fieldValueAt(m.str0, p);
                if (!std::isfinite(v)) {
                    out = 0.0;
                    break;
                }
                if (m.has_min || m.has_max) {
                    bool ok = true;
                    if (m.has_min && v < m.num0) ok = false;
                    if (m.has_max && v > m.num1) ok = false;
                    out = ok ? 1.0 : 0.0;
                } else {
                    out = (v != 0.0) ? 1.0 : 0.0;
                }
                break;
            }
            case detail::EvalMaskKind::All: {
                double acc = 1.0;
                for (const auto& c : m.children) acc *= eval_mask_(c, p, cur);
                out = acc;
                break;
            }
            case detail::EvalMaskKind::Any: {
                double acc = 0.0;
                for (const auto& c : m.children) {
                    acc = std::max(acc, eval_mask_(c, p, cur));
                }
                out = acc;
                break;
            }
            case detail::EvalMaskKind::Not:
                out = 1.0 - eval_mask_(m.children[0], p, cur);
                break;
            case detail::EvalMaskKind::Blend: {
                const double a = eval_mask_(m.children[0], p, cur);
                const double b = eval_mask_(m.children[1], p, cur);
                out = a + (b - a) * m.num0;
                break;
            }
        }
        if (!std::isfinite(out)) return 0.0;
        return std::clamp(out, 0.0, 1.0);
    }

    double eval_stack_double_(const core::CylCoord& p_in,
                              bool include_runtime) const {
        if (!std::isfinite(p_in.lon) || !std::isfinite(p_in.lat)) return 0.0;
        core::CylCoord p_orig = p_in;
        if (!std::isfinite(p_orig.z)) p_orig.z = 0.0;
        const core::CylCoord p_eval = apply_warps_(p_orig);
        const OrientationProvider& orient = orientation_ref_();

        double cur = 0.0;
        for (std::size_t i = 0; i < plan_.layers.size(); ++i) {
            const CompiledLayer& layer = plan_.layers[i];
            if (!include_runtime && layer.stage == core::Stage::Runtime) continue;
            const detail::EvalLayerProgram& prog = programs_[i];

            const std::uint64_t layer_seed =
                seed_resolver_.resolve(layer.seed_source, p_orig);
            double lv = static_cast<double>(layer.plugin->evaluate(
                *layer.params->get(), p_eval, layer_seed, orient));
            if (!std::isfinite(lv)) lv = 0.0;
            for (const auto& op : prog.post) lv = detail::eval_apply_post_op(op, lv);

            double mw = 1.0;
            if (prog.has_mask) mw = eval_mask_(prog.mask, p_orig, cur);
            double w = std::clamp(layer.apply.weight, 0.0, 1.0) * mw;
            if (!std::isfinite(w)) w = 0.0;
            cur = detail::eval_apply_mode(cur, lv, layer.apply.mode, w);
        }
        return cur;
    }

    CompiledPlan plan_;
    std::vector<detail::EvalLayerProgram> programs_;
    std::vector<detail::EvalPostOp> stack_post_;
    std::vector<detail::EvalWarp> warps_;
    const OrientationProvider* orientation_ = nullptr;
    const SpatialMaskProvider* masks_ = nullptr;
    SeedResolver seed_resolver_{0, nullptr};
};

}  // namespace riftfall::sgm::noise
