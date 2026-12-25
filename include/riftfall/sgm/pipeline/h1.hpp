#pragma once

// M2/M3 integration: h1(p) = h_tect(p) + noise_stack(p) (spec v2.0 Stage 1,
// lines 252-263) backed by REAL PlateTectonics providers for the W2/W6/W10
// interfaces (MaskContext, SpatialMaskProvider, OrientationProvider).
//
// HEADER-ONLY / std-only: no .cpp, no flecs, no YAML. This is the pipeline
// glue layer where plate/** and noise/** are allowed to meet; neither
// subpackage depends on this header.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// PlateNoiseContext (multiple inheritance from noise::MaskContext,
// noise::SpatialMaskProvider, noise::OrientationProvider; all methods const;
// holds a non-owning pointer to PlateTectonics that must outlive it):
//
//   MaskContext (W2 seed_resolver.hpp):
//     plateIdAt(p)        = tect.plateAt(p) as uint64 (warp-aware, W10).
//                           Constant inside a plate, jumps across a boundary.
//                           SeedResolver applies the mask salt itself
//                           (value XOR salt); the provider returns the raw id.
//     plateMotionHashAt(p)= deterministic splitmix64 hash of (plate id,
//                           motionX bits, motionY bits) of plateAt(p). Constant
//                           within a plate, changes with motion. Never returns
//                           NO_SEED_MASK (collision remapped to 0).
//     chunkCoordHashAt(p) = hash of quantized (lon,lat) chunk indices
//                           qx = floor(wrapLon(lon) / chunkSizeRad),
//                           qy = floor(clampLat(lat) / chunkSizeRad).
//                           chunkSizeRad <= 0 or non-finite disables the hash
//                           (returns 0). Non-finite p => 0. Never
//                           NO_SEED_MASK.
//     fieldHashAt(f,p)    = 0 (no field resolver in M2; documented stub).
//     regionIdAt(p)       = plateIdAt(p) (region := plate in M2).
//
//   SpatialMaskProvider (W6 noise_evaluator.hpp):
//     plateIdAt(p)        same override satisfies both bases.
//     plateTypeAt(p)      = "oceanic" if plate.baseElev < mid, otherwise
//                           "continental"; mid = options.plateTypeMidElev when
//                           finite, else 0.5*(baseElevMin + baseElevMax) from
//                           tect.config(). Never empty for a valid plate.
//     distanceToBoundary(p, target): target is matched case-insensitively:
//                           "" | "any"   -> all boundary components;
//                           "convergent" -> Convergence::Convergent only;
//                           "divergent"  -> Convergence::Divergent only;
//                           "transform"  -> Convergence::Transform only.
//                           Result = minimum wrap-aware distance over matching
//                           components of tect.boundaries(), measured from p
//                           in p-space [G] W23: the stored polylines are the
//                           warped boundary contours (inverse warp of Voronoi
//                           edges when a warp is set), so NO warpPoint(p) is
//                           applied; matches tect.hTect/plateAt semantics.
//                           With identity/no warp the polylines are unwarped
//                           and this equals the previous measurement.
//                           Unknown target OR no matching component =>
//                           +infinity (W6 treats a non-finite distance as
//                           mask weight 0; an absent boundary class gives no
//                           contribution).
//     distanceToCoast(p)  = distanceToBoundary(p, "any") PROXY: M2 has no ocean
//                           / coast until h1 + seaLevel, so the nearest plate
//                           boundary is the only honest coast proxy; no ocean
//                           is invented. +infinity when no boundaries exist.
//     biomeAt(p)          = "" (biomes unavailable in M2; biome masks match
//                           nothing).
//     chunkCoordHashAt(p) same as MaskContext::chunkCoordHashAt.
//     fieldValueAt(f,p)   = 0.0 (no fields in M2).
//
//   OrientationProvider (W2 noise_plugin.hpp):
//     orientationAt(p, source), source matched case-insensitively:
//       "from_plates" | "connects_land" | "plate_motion"
//           -> atan2(motionY, motionX) of plateAt(p) (radians, finite; W10
//              plate motion magnitude is always >= 0.5*motionScale > 0).
//       "boundary" | "plate_boundary"
//           -> atan2(ny, nx) of the normal (from plateA to plateB, W10
//              boundaryNormal; geometric warped normal when a warp is set)
//              of the boundary component nearest to p in p-space (W23, no
//              warpPoint); ties resolved by first in boundaries() order.
//              NaN when no boundaries exist.
//       "default" -> 0.0.
//       anything else / empty -> quiet NaN (plugins apply their configured
//              fallback, e.g. Gabor orientation.fallback; see gabor.hpp).
//
// Explicit inputs / seeding [G] (W22; spec §8 and §9.2):
//   - `tect` (PlateTectonics) is built from the explicit
//     PlateTectonicsConfig::structureSeed (plate sites, motions, baseElev,
//     boundaries, convergence; hence the masks/orientation exposed here).
//     It never reads the noise stack generator_seed.
//   - `eval` (NoiseStackEvaluator) is built from a compiled plan
//     (CompiledPlan.generator_seed, YAML/params) and EvaluatorOptions
//     (seed_ctx / orientation / masks / resolved_warps).
//   - PlateNoiseContext depends only on `tect` and the explicit
//     PlateNoiseContextOptions{chunkSizeRad, plateTypeMidElev}; it has no
//     cache, no hidden seed and no global state (every method is a pure
//     function of its arguments + those explicit inputs).
//   Therefore: same (structureSeed, plan + generator_seed, options) =>
//   bit-identical h1; changing generator_seed at the same structureSeed
//   changes h1/evaluator output while the UNWARPED plate structure
//   (voronoi(), plates, plateAt/hTect when the warp hook is seed-independent
//   or absent) stays identical (spec §9.2 "same structure"); W23 full_pipeline
//   wires the curl warp seeded by generator_seed, so there the stored warped
//   contours also change with generator_seed while the unwarped Voronoi
//   geometry stays the same. Changing structureSeed changes the plate
//   structure, not the noise plan.
//
// H1Field (h1 = h_tect + noise_stack, spec lines 257-263):
//   evaluateBake(p)    = finite_float(hTect(p) + eval.evaluate_bake(p))
//   evaluateRuntime(p) = eval.evaluate_runtime(p)   (W6: full - bake)
//   evaluateFull(p)    = finite_float(hTect(p) + eval.evaluate_full_stack(p))
//   sampleBake(p)      = double(hTect(p)) + double(eval.evaluate_bake(p)) —
//                        the double-precision h1_bake sum used as the adaptive
//                        TIN height callback. evaluateBake(p) is this sum
//                        saturated/cast to float, so for finite inputs the two
//                        agree to float rounding.
//   B16 analog: evaluateBake + evaluateRuntime == evaluateFull up to float
//   rounding (hTect is added to the stack total in both; runtime is full-bake
//   computed in double by W6). stack.post is NOT applied here: call
//   eval.apply_stack_post(h) once on the final height (W12 convention).
//   Lifetime: H1Field holds non-owning pointers; tect and eval must outlive
//   it. H1Field does not own a PlateNoiseContext — pass the same context into
//   EvaluatorOptions (makeH1EvaluatorOptions does this; the context and the
//   resolved warp params must outlive the evaluator).

#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"

namespace riftfall::sgm::pipeline {

namespace detail {

inline std::uint64_t h1SplitMix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

inline std::string h1LowerCase(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline float h1FiniteFloat(double v) noexcept {
    if (!std::isfinite(v)) return 0.0f;
    constexpr double kMaxFloat =
        static_cast<double>(std::numeric_limits<float>::max());
    if (v > kMaxFloat) return std::numeric_limits<float>::max();
    if (v < -kMaxFloat) return -std::numeric_limits<float>::max();
    return static_cast<float>(v);
}

// Default orientation provider for the curl plate warp: quiet NaN (curl is
// isotropic and ignores it; matches the W6 evaluator's default provider).
struct H1DefaultOrientationProvider final : noise::OrientationProvider {
    double orientationAt(const core::CylCoord& /*p*/,
                         std::string_view /*source*/) const override {
        return std::numeric_limits<double>::quiet_NaN();
    }
};

inline const H1DefaultOrientationProvider& h1DefaultOrientation() noexcept {
    static const H1DefaultOrientationProvider instance;
    return instance;
}

} // namespace detail

// ---------------------------------------------------------------------------
// Stage 0 plate-boundary curl warp helper [G] (W19 F3)
// ---------------------------------------------------------------------------
//
// PlateTectonics owns an injectable warp hook (plate_tectonics.hpp:
// setWarp(std::function<CylCoord(const CylCoord&)>) / clearWarp(); default
// identity; warpPoint applies warp THEN normalizes B5 and falls back to
// identity on a non-finite result). makeCurlPlateWarp() builds that hook from
// the W6 curl domain-warp plugin so the production pipeline / full integration
// actually wires the curl field into plate boundaries (before W19 the hook
// existed but was never connected in full_pipeline: warp == identity).
//
// Formulas [G] (mirror of the W6 evaluator apply_warps_/curl_warp semantics):
//   orientation: optional (curl ignores it); default = NaN provider.
//   p is canonicalized first: c = (wrapLon(p.lon), clampLat(p.lat), p.z).
//   scalar potential psi(q) = curlPlugin.evaluate(params, q, seed, orient);
//     non-finite psi treated as 0.0.
//   eps = 1e-4 rad (same as kEvalWarpEpsilon), wrap-safe steps:
//     lon neighbours wrapLon(c.lon +- eps), lat neighbours clampLat(c.lat +- eps)
//     dpsi_dlon = (psi(lon+eps) - psi(lon-eps)) / (2*eps)
//     dpsi_dlat = (psi(lat+eps) - psi(lat-eps)) / (2*eps)
//     u_lon =  dpsi_dlat;  u_lat = -dpsi_dlon   (perpendicular gradient)
//     dlon = clamp(amplitude * u_lon, -0.5, +0.5)
//     dlat = clamp(amplitude * u_lat, -0.5, +0.5)
//     warp(p) = (wrapLon(c.lon + dlon), clampLat(c.lat + dlat), p.z)
//   amplitude is in coordinate units (radians); for the fixture curl_warp
//   (frequency 0.005, amplitude 50) displacements are O(0.02..0.25) rad, i.e.
//   roughly 5-10% of a plate (recommendation, NOT enforced). The hard safety
//   bound is the +-0.5 rad clamp, identical to the W6 evaluator.
//   amplitude == 0 or non-finite -> identity warp (plugin not called); a
//   non-finite gradient/displacement -> identity for that query. The output is
//   always canonical (wrapLon/clampLat) and finite.
//   Periodicity: curl is 2*pi-periodic in lon (Fix-R4 cylindrical embedding),
//   c.lon is wrapped and neighbours are wrap-safe, so the warp is continuous
//   and periodic across the lon seam (lon=0 and lon=2pi give the same result).
//   Boundary polylines stored in PlateTectonics are WARPED in p-space (W23,
//   errata #8 CLOSED): setWarp() stores the inverse warp of the Voronoi edges
//   (preimage warp^{-1}(VoronoiEdge)); plateAt(p) stays Voronoi(warp(p)),
//   hTect/PlateNoiseContext evaluate distance to those warped contours in
//   p-space, and convergence is classified with the warped boundary normal.
//   With no warp (identity) boundaries stay unwarped and all behaviour is
//   unchanged.
//   Determinism: pure function of (p, params, amplitude, seed); no state.
//   Lifetime: when curlParams is a CurlParams (the builtin case) the helper
//   COPIES it into the returned std::function, so the warp stays valid after
//   the caller's params object moves/dies. For any other NoiseParams subclass
//   the helper captures a pointer and the caller must keep it alive together
//   with curlPlugin (builtin registry plugins are static). `seed` is typically
//   the plan generator_seed (same seed the W6 evaluator passes to the warp).
inline std::function<core::CylCoord(const core::CylCoord&)> makeCurlPlateWarp(
    const noise::NoisePlugin& curlPlugin, const noise::NoiseParams& curlParams,
    double amplitude, std::uint64_t seed = 0,
    const noise::OrientationProvider* orientation = nullptr) {
    const noise::CurlParams* concrete =
        dynamic_cast<const noise::CurlParams*>(&curlParams);
    const bool useCopy = concrete != nullptr;
    const noise::CurlParams copied =
        useCopy ? *concrete : noise::CurlParams{};
    const noise::NoiseParams* paramsPtr = &curlParams;
    return [&curlPlugin, paramsPtr, useCopy, copied, amplitude, seed,
            orientation](const core::CylCoord& p) -> core::CylCoord {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return p;
        if (!std::isfinite(amplitude) || amplitude == 0.0) return p;
        const noise::NoiseParams& params =
            useCopy ? static_cast<const noise::NoiseParams&>(copied) : *paramsPtr;
        const noise::OrientationProvider& orient =
            orientation != nullptr ? *orientation : detail::h1DefaultOrientation();
        auto psiAt = [&](const core::CylCoord& q) -> double {
            const float v = curlPlugin.evaluate(params, q, seed, orient);
            const double d = static_cast<double>(v);
            return std::isfinite(d) ? d : 0.0;
        };
        core::CylCoord c = p;
        c.lon = core::wrapLon(p.lon);
        c.lat = core::clampLat(p.lat);
        constexpr double eps = 1.0e-4;
        core::CylCoord lonP = c;
        lonP.lon = core::wrapLon(c.lon + eps);
        core::CylCoord lonM = c;
        lonM.lon = core::wrapLon(c.lon - eps);
        core::CylCoord latP = c;
        latP.lat = core::clampLat(c.lat + eps);
        core::CylCoord latM = c;
        latM.lat = core::clampLat(c.lat - eps);
        const double dpsiDlon = (psiAt(lonP) - psiAt(lonM)) / (2.0 * eps);
        const double dpsiDlat = (psiAt(latP) - psiAt(latM)) / (2.0 * eps);
        if (!std::isfinite(dpsiDlon) || !std::isfinite(dpsiDlat)) return c;
        const double uLon = dpsiDlat;
        const double uLat = -dpsiDlon;
        double dlon = amplitude * uLon;
        double dlat = amplitude * uLat;
        if (!std::isfinite(dlon) || !std::isfinite(dlat)) return c;
        constexpr double kMaxDisplacement = 0.5;
        dlon = std::clamp(dlon, -kMaxDisplacement, kMaxDisplacement);
        dlat = std::clamp(dlat, -kMaxDisplacement, kMaxDisplacement);
        core::CylCoord out;
        out.lon = core::wrapLon(c.lon + dlon);
        out.lat = core::clampLat(c.lat + dlat);
        out.z = p.z;
        return out;
    };
}

// All options are explicit [G] W22 (no hidden seed / global defaults beyond
// the two documented struct-default values below).
struct PlateNoiseContextOptions {
    // Chunk grid step in radians for chunkCoordHashAt; <= 0 or non-finite
    // disables chunk hashing (hash returns 0).
    double chunkSizeRad = 0.25;
    // Threshold between "oceanic" (baseElev < threshold) and "continental"
    // (baseElev >= threshold). NaN => midpoint of tect.config().baseElevMin/Max.
    double plateTypeMidElev = std::numeric_limits<double>::quiet_NaN();
};

class PlateNoiseContext final : public noise::MaskContext,
                                public noise::SpatialMaskProvider,
                                public noise::OrientationProvider {
public:
    explicit PlateNoiseContext(const plate::PlateTectonics& tect,
                               PlateNoiseContextOptions options = {})
        : tect_(&tect), options_(options) {}

    const plate::PlateTectonics& tectonics() const noexcept { return *tect_; }
    const PlateNoiseContextOptions& options() const noexcept { return options_; }

    // --- MaskContext ------------------------------------------------------

    std::uint64_t plateIdAt(const core::CylCoord& p) const override {
        return static_cast<std::uint64_t>(tect_->plateAt(p));
    }

    std::uint64_t plateMotionHashAt(const core::CylCoord& p) const override {
        const std::uint32_t pid = tect_->plateAt(p);
        const auto& plates = tect_->plates();
        if (pid >= plates.size()) return 0;
        const plate::Plate& pl = plates[pid];
        std::uint64_t h =
            detail::h1SplitMix64(0x504C4D4F54494FULL ^ static_cast<std::uint64_t>(pid));
        h = detail::h1SplitMix64(
            h ^ static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(pl.motionX)));
        h = detail::h1SplitMix64(
            h ^ static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(pl.motionY)));
        if (h == noise::NO_SEED_MASK) h = 0;
        return h;
    }

    std::uint64_t chunkCoordHashAt(const core::CylCoord& p) const override {
        return chunkHash(p);
    }

    std::uint64_t fieldHashAt(std::string_view /*field*/,
                              const core::CylCoord& /*p*/) const override {
        return 0;
    }

    std::uint64_t regionIdAt(const core::CylCoord& p) const override {
        return plateIdAt(p);
    }

    // --- SpatialMaskProvider ---------------------------------------------

    std::string plateTypeAt(const core::CylCoord& p) const override {
        const std::uint32_t pid = tect_->plateAt(p);
        const auto& plates = tect_->plates();
        if (pid >= plates.size()) return {};
        const double mid = midElev();
        return static_cast<double>(plates[pid].baseElev) < mid ? "oceanic"
                                                               : "continental";
    }

    double distanceToBoundary(const core::CylCoord& p,
                              std::string_view target) const override {
        const std::string t = detail::h1LowerCase(target);
        bool all = false;
        plate::Convergence want = plate::Convergence::Transform;
        if (t.empty() || t == "any") {
            all = true;
        } else if (t == "convergent") {
            want = plate::Convergence::Convergent;
        } else if (t == "divergent") {
            want = plate::Convergence::Divergent;
        } else if (t == "transform") {
            want = plate::Convergence::Transform;
        } else {
            // Unknown target: no contribution (W6 maps non-finite distance to
            // mask weight 0) [G].
            return std::numeric_limits<double>::infinity();
        }
        // W23: stored boundary polylines are already warped in p-space; measure
        // from p directly (no warpPoint(p)).
        double best = std::numeric_limits<double>::infinity();
        for (const auto& b : tect_->boundaries()) {
            if (!all && b.convergence != want) continue;
            const double d = tect_->distanceToBoundary(p, b);
            if (d < best) best = d;
        }
        return best;
    }

    // M2 proxy: nearest plate boundary (no ocean/coast exists yet) [G].
    double distanceToCoast(const core::CylCoord& p) const override {
        return distanceToBoundary(p, "any");
    }

    std::string biomeAt(const core::CylCoord& /*p*/) const override { return {}; }

    double fieldValueAt(std::string_view /*field*/,
                        const core::CylCoord& /*p*/) const override {
        return 0.0;
    }

    // --- OrientationProvider ---------------------------------------------

    double orientationAt(const core::CylCoord& p,
                         std::string_view source) const override {
        const std::string s = detail::h1LowerCase(source);
        const double kNaN = std::numeric_limits<double>::quiet_NaN();
        if (s == "from_plates" || s == "connects_land" || s == "plate_motion") {
            const std::uint32_t pid = tect_->plateAt(p);
            const auto& plates = tect_->plates();
            if (pid >= plates.size()) return kNaN;
            const double mx = static_cast<double>(plates[pid].motionX);
            const double my = static_cast<double>(plates[pid].motionY);
            if (!std::isfinite(mx) || !std::isfinite(my)) return kNaN;
            return std::atan2(my, mx);
        }
        if (s == "boundary" || s == "plate_boundary") {
            // W23: p-space distance to warped boundaries (no warpPoint).
            double best = std::numeric_limits<double>::infinity();
            const plate::PlateBoundary* bestB = nullptr;
            for (const auto& b : tect_->boundaries()) {
                const double d = tect_->distanceToBoundary(p, b);
                if (d < best) {
                    best = d;
                    bestB = &b;
                }
            }
            if (bestB == nullptr || !std::isfinite(best)) return kNaN;
            const auto n = tect_->boundaryNormal(*bestB);
            if (!std::isfinite(n.first) || !std::isfinite(n.second)) return kNaN;
            return std::atan2(n.second, n.first);
        }
        if (s == "default") return 0.0;
        return kNaN;
    }

private:
    double midElev() const noexcept {
        if (std::isfinite(options_.plateTypeMidElev)) return options_.plateTypeMidElev;
        const auto& c = tect_->config();
        return 0.5 * (static_cast<double>(c.baseElevMin) +
                      static_cast<double>(c.baseElevMax));
    }

    std::uint64_t chunkHash(const core::CylCoord& p) const noexcept {
        const double cs = options_.chunkSizeRad;
        if (!std::isfinite(cs) || !(cs > 0.0)) return 0;
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return 0;
        const double qx = std::floor(core::wrapLon(p.lon) / cs);
        const double qy = std::floor(core::clampLat(p.lat) / cs);
        constexpr double kLimit = 9.0e18;
        if (!std::isfinite(qx) || !std::isfinite(qy) || std::fabs(qx) > kLimit ||
            std::fabs(qy) > kLimit) {
            return 0;
        }
        const std::int64_t ix = static_cast<std::int64_t>(qx);
        const std::int64_t iy = static_cast<std::int64_t>(qy);
        std::uint64_t h = detail::h1SplitMix64(0x4348554E4BULL);
        h = detail::h1SplitMix64(h ^ static_cast<std::uint64_t>(ix));
        h = detail::h1SplitMix64(h ^ static_cast<std::uint64_t>(iy));
        if (h == noise::NO_SEED_MASK) h = 0;
        return h;
    }

    const plate::PlateTectonics* tect_ = nullptr;
    PlateNoiseContextOptions options_{};
};

// h1(p) = h_tect(p) + noise_stack(p) (spec Stage 1, lines 252-263).
// Non-owning: `tect` and `eval` must outlive this object.
// Explicit inputs [G] W22: `tect` comes from structureSeed, `eval` from the
// plan's generator_seed + EvaluatorOptions; same (structureSeed,
// plan+generator_seed, options) => bitwise identical h1 (no hidden inputs).
class H1Field {
public:
    H1Field(const plate::PlateTectonics& tect,
            const noise::NoiseStackEvaluator& eval)
        : tect_(&tect), eval_(&eval) {}

    const plate::PlateTectonics& tectonics() const noexcept { return *tect_; }
    const noise::NoiseStackEvaluator& evaluator() const noexcept { return *eval_; }

    // h1_bake(p) = h_tect(p) + bake-stage layers (float).
    float evaluateBake(const core::CylCoord& p) const {
        return detail::h1FiniteFloat(sampleBake(p));
    }

    // Runtime stack contribution (W6: full - bake; no h_tect here).
    float evaluateRuntime(const core::CylCoord& p) const {
        return eval_->evaluate_runtime(p);
    }

    // h1(p) + detail(p) = h_tect(p) + full stack (float).
    float evaluateFull(const core::CylCoord& p) const {
        const double sum = static_cast<double>(tect_->hTect(p)) +
                           static_cast<double>(eval_->evaluate_full_stack(p));
        return detail::h1FiniteFloat(sum);
    }

    // Double-precision h1_bake sum, used as the adaptive TIN height callback.
    double sampleBake(const core::CylCoord& p) const {
        return static_cast<double>(tect_->hTect(p)) +
               static_cast<double>(eval_->evaluate_bake(p));
    }

private:
    const plate::PlateTectonics* tect_ = nullptr;
    const noise::NoiseStackEvaluator* eval_ = nullptr;
};

// Convenience: EvaluatorOptions wired to a single PlateNoiseContext for seed
// masks, spatial masks and orientation. `ctx` (and any resolved warp params)
// must outlive the created evaluator.
inline noise::EvaluatorOptions makeH1EvaluatorOptions(
    const PlateNoiseContext& ctx,
    std::vector<noise::ResolvedWarp> resolved_warps = {}) {
    noise::EvaluatorOptions o;
    o.seed_ctx = &ctx;
    o.orientation = &ctx;
    o.masks = &ctx;
    o.resolved_warps = std::move(resolved_warps);
    return o;
}

} // namespace riftfall::sgm::pipeline
