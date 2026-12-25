#pragma once

// Production sparse-convolution Gabor noise plugin (spec v2.0 §6.2 builtin
// `gabor`, BakeOnly; §6.3 `fold_gabor` params). [G, W20 — replaces the M1-B
// single-window minimal scaffold; owner task "Заменить"].
//
// This is a genuine Gabor noise (Lagarias-style sparse convolution): the field
// is the normalized sum of Gabor kernels centred at deterministic sparse
// impulses placed on a jittered lattice on the cylinder, NOT one localized
// window. Each cell contributes at most one impulse whose position offset,
// signed weight and phase are derived from hash(cell, seed); a query sums all
// impulses in the cells around it (neighbourhood bounded deterministically).
//
//   Parameters (§6.3):
//     frequency  > 0 finite : carrier cycles per coordinate unit (u axis)
//     anisotropy > 0 finite : envelope aspect; anisotropy > 1 stretches the
//                             kernel along the orientation axis (u) and
//                             narrows it across (v)
//     orientation { source, fallback } : OrientationProvider::orientationAt(p,
//                             source) supplies theta (radians); non-finite ->
//                             orientation.fallback; non-finite fallback ->
//                             deterministic layer-seed angle
//     sigma      > 0 finite : [G] Gaussian envelope stddev (bandwidth)
//     phase      finite     : [G] added carrier phase offset (radians)
//   Output: finite float in [-1, 1]; non-finite lon/lat -> 0.0f.
//
// [G] Lattice / impulses / kernel (all formulas fixed by this header):
//   cell       = 1.5 * sigma                     (square lattice cell size)
//   M          = clamp(round(2*pi / cell), 1, 65536)
//   dlon = dlat = 2*pi / M                       (cell angular sizes; M lon
//                                                 cells wrap around the circle)
//   query cell : a0 = floor(wrap(lon) / dlon) in [0, M), b0 = floor(lat / dlat)
//   neighbourhood: da in [-na, na], db in [-nb, nb] around (a0, b0), with
//     scaleMin = min(1, anisotropy)
//     tail radius R = kTail * sigma / scaleMin, kTail = 5.3
//       (Gaussian tail at the neighbourhood boundary in the scaled metric
//        rho >= 5.3 -> exp(-rho^2/2) <= 8e-7; far impulse set is negligible)
//     na = clamp(ceil(R / dlon), 1, 8), nb = clamp(ceil(R / dlat), 1, 8)
//     (typical sigma=0.5, anisotropy>=1 -> na=nb=4; lon cells wrap modulo M:
//      a = ((a0 + da) mod M + M) mod M; when 2*na+1 >= M every lon cell is
//      visited exactly once, so there are no wrap duplicates; at most 17x17).
//   per cell (a, b): h = cellHash(seed, a, b) (splitmix64 of FNV-1a domain
//     "gabor::cell" ^ seed ^ cell coordinates); four independent uniforms
//     r1..r4 in [0,1) from h:
//       impulse position: lon_i = (a + 0.5 + (r1 - 0.5)) * dlon   in [a*dlon,
//                                                            (a+1)*dlon)
//                         lat_i = (b + 0.5 + (r2 - 0.5)) * dlat
//       signed weight:    w_i = 2*r3 - 1   in [-1, 1)
//       impulse phase:    phi_i = 2*pi*r4
//   query -> impulse difference on the cylinder:
//     dlon = wrapSigned(p.lon - lon_i)  in [-pi, pi]  (seam-safe)
//     dlat = p.lat - lat_i
//   rotated frame (theta from the orientation provider):
//     u =  dlon*cos(theta) + dlat*sin(theta)
//     v = -dlon*sin(theta) + dlat*cos(theta)
//   Gabor kernel (envelope * carrier):
//     rho^2 = (u/sigma)^2 + (anisotropy*v/sigma)^2
//           = (u^2 + (anisotropy*v)^2) / sigma^2
//     envelope E_i = exp(-rho^2/2)
//       (= exp(-pi*(a^2 u^2 + b^2 v^2)), a = 1/(sqrt(2*pi)*sigma),
//        b = a*anisotropy; equals exp(-(u^2 + (anisotropy*v)^2)/(2*sigma^2)))
//     carrier  C_i = cos(2*pi*frequency*u + phi_i + phase)
//     term         = w_i * E_i * C_i
//   energy normalization and range:
//     value = clamp( sum_i term_i / sqrt( sum_i E_i^2 ), -1, 1 )
//     (0.0f when sum_i E_i^2 == 0; clamped to [-1,1]); the normalized sum has
//     a stable O(1) scale independent of the local impulse count.
//
// Seam periodicity [G, spec §2 cylinder]: lon cells wrap modulo M and dlon is
// the shortest signed angular difference, so every impulse contribution is
// 2*pi-periodic in lon and continuous across the lon seam. The neighbourhood
// radius covers the Gaussian tail down to <= 8e-7 in the scaled metric in
// every direction, so the set of contributing impulses changes smoothly across
// cell boundaries (no truncation jump; default sigma=0.5 tail radius ~2.65 rad
// < pi, far from the antipode). Auxiliary z is ignored (as before).
// Orientation is queried once per evaluate() with params.orientation.source;
// fallback semantics unchanged.
// parse_params is an honest "requires yaml-cpp adapter" stub until C1/B1.

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace riftfall::sgm::noise {

namespace detail {

inline constexpr double kGaborDefaultFrequency = 2.0;   // cycles / coordinate unit
inline constexpr double kGaborDefaultAnisotropy = 1.0;  // isotropic envelope
inline constexpr double kGaborDefaultSigma = 0.5;       // [G] envelope stddev
inline constexpr double kGaborDefaultPhase = 0.0;       // [G] carrier phase offset

// [G] sparse-convolution lattice constants (see header comment).
inline constexpr double kGaborCellScale = 1.5;   // cell = 1.5 * sigma
inline constexpr double kGaborTailSigmas = 5.3;  // Gaussian tail radius (sigma units)
inline constexpr int kGaborMaxCellOffset = 8;    // cap: 17x17 cells max
inline constexpr int kGaborMaxLonCells = 65536;  // cap on cells around lon

inline constexpr double kGaborTwoPi = 6.28318530717958647692;

inline std::uint64_t gaborMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline double gaborDefaultAngle(std::uint64_t layerSeed) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::gabor::angle";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    constexpr double kResolution = 65536.0;
    const std::uint64_t h = gaborMix64(kDomain ^ layerSeed) & 0xFFFFULL;
    return (static_cast<double>(h) / kResolution) * kGaborTwoPi;
}

// Signed shortest angular difference in [-pi, pi] on the cylinder.
inline double gaborWrapSigned(double d) noexcept {
    d -= kGaborTwoPi * std::round(d / kGaborTwoPi);
    return d;
}

// Canonical longitude in [0, 2*pi).
inline double gaborWrapLon(double lon) noexcept {
    double w = std::fmod(lon, kGaborTwoPi);
    if (w < 0.0) w += kGaborTwoPi;
    return w;
}

inline std::uint64_t gaborCellHash(std::uint64_t layerSeed, std::int64_t cellLon,
                                   std::int64_t cellLat) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::gabor::cell";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = gaborMix64(kDomain ^ layerSeed);
    h = gaborMix64(h ^ (static_cast<std::uint64_t>(cellLon) * 0x9E3779B97F4A7C15ULL));
    h = gaborMix64(h ^ (static_cast<std::uint64_t>(cellLat) * 0xC2B2AE3D27D4EB4FULL));
    return h;
}

// Independent uniform [0, 1) stream from a cell hash (salt selects the stream).
inline double gaborRand01(std::uint64_t cellHash, std::uint64_t salt) noexcept {
    const std::uint64_t x =
        gaborMix64(cellHash ^ (salt * 0x9E3779B97F4A7C15ULL + 0xD1B54A32D192ED03ULL));
    return static_cast<double>(x >> 11) * (1.0 / 9007199254740992.0);
}

} // namespace detail

// §6.3 `orientation: { source: ..., fallback: ... }`.
// `source` is passed verbatim to OrientationProvider::orientationAt().
// `fallback` (radians) is used when the provider returns a non-finite value
// (orientation source unavailable for this point).
struct GaborOrientationSpec {
    std::string source = "default";
    double fallback = 0.0;
};

// Plugin-owned parameters with safe defaults for direct C++ use.
// Output contract: evaluate() returns a finite float in [-1, 1].
struct GaborParams : NoiseParams {
    // §6.3 spec keys.
    double frequency = detail::kGaborDefaultFrequency;  // > 0, finite
    double anisotropy = detail::kGaborDefaultAnisotropy; // > 0, finite; envelope stretch across orientation
    GaborOrientationSpec orientation{};
    // [G] internal kernel constants (not YAML keys in §6.3); validated too.
    double sigma = detail::kGaborDefaultSigma;  // envelope stddev > 0
    double phase = detail::kGaborDefaultPhase;  // carrier phase offset (radians)
};

class GaborNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "gabor"; }

    // Bake-only (§6.2 builtins): anisotropic orientation is resolved at bake
    // time; runtime chunks consume the baked height field, not the Gabor kernel.
    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::BakeOnly;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands: no YAML API is
    // guessed and yaml-cpp is not linked into the std-only noise core.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* gp = dynamic_cast<const GaborParams*>(&params);
        if (gp == nullptr) {
            return core::Result<void>::failure(
                "gabor: params type mismatch (expected GaborParams)");
        }
        if (!std::isfinite(gp->frequency) || !(gp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "gabor: frequency must be finite and > 0");
        }
        if (!std::isfinite(gp->anisotropy) || !(gp->anisotropy > 0.0)) {
            return core::Result<void>::failure(
                "gabor: anisotropy must be finite and > 0");
        }
        if (!std::isfinite(gp->orientation.fallback)) {
            return core::Result<void>::failure(
                "gabor: orientation.fallback must be finite");
        }
        if (!std::isfinite(gp->sigma) || !(gp->sigma > 0.0)) {
            return core::Result<void>::failure(
                "gabor: sigma must be finite and > 0");
        }
        if (!std::isfinite(gp->phase)) {
            return core::Result<void>::failure("gabor: phase must be finite");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<GaborParams>();
    }

    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& orientation) const override {
        const auto* gp = dynamic_cast<const GaborParams*>(&params);
        // Safe defaults when the caller passes base NoiseParams or a wrong
        // subclass, or an out-of-range field value.
        const double frequency =
            (gp && std::isfinite(gp->frequency) && gp->frequency > 0.0)
                ? gp->frequency
                : detail::kGaborDefaultFrequency;
        const double anisotropy =
            (gp && std::isfinite(gp->anisotropy) && gp->anisotropy > 0.0)
                ? gp->anisotropy
                : detail::kGaborDefaultAnisotropy;
        const double sigma =
            (gp && std::isfinite(gp->sigma) && gp->sigma > 0.0)
                ? gp->sigma
                : detail::kGaborDefaultSigma;
        const double phase = (gp && std::isfinite(gp->phase))
                                 ? gp->phase
                                 : detail::kGaborDefaultPhase;
        const std::string_view source =
            gp ? std::string_view(gp->orientation.source)
               : std::string_view("default");
        const double configuredFallback =
            (gp && std::isfinite(gp->orientation.fallback))
                ? gp->orientation.fallback
                : 0.0;

        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return 0.0f;
        // Defensive bound for the int64 cell-index cast on absurd finite lat
        // (physical lat is in [-pi/2, pi/2]; huge values stay finite).
        const double latQuery = std::clamp(p.lat, -1.0e6, 1.0e6);

        // Orientation hook: a provider returning NaN/Inf (unavailable field or
        // plate orientation) falls back to the configured orientation.fallback;
        // an invalid fallback degrades to a deterministic layerSeed angle.
        const double provided = orientation.orientationAt(p, source);
        double theta = provided;
        if (!std::isfinite(theta)) theta = configuredFallback;
        if (!std::isfinite(theta)) theta = detail::gaborDefaultAngle(seed);
        const double ca = std::cos(theta);
        const double sa = std::sin(theta);

        // [G] Lattice geometry (see header comment).
        const double cell = detail::kGaborCellScale * sigma;
        int lonCells = 1;
        if (std::isfinite(cell) && cell > 0.0) {
            const double mReal = detail::kGaborTwoPi / cell;
            if (mReal >= 1.0) {
                if (mReal >= static_cast<double>(detail::kGaborMaxLonCells)) {
                    lonCells = detail::kGaborMaxLonCells;
                } else {
                    lonCells = static_cast<int>(std::llround(mReal));
                    if (lonCells < 1) lonCells = 1;
                    if (lonCells > detail::kGaborMaxLonCells)
                        lonCells = detail::kGaborMaxLonCells;
                }
            }
        }
        const double dlon = detail::kGaborTwoPi / static_cast<double>(lonCells);
        const double dlat = dlon;

        // Tail radius in the scaled metric: rho = |scaled vector| >= scaleMin
        // * euclid / sigma, where scaleMin = min(1, anisotropy). Cover the
        // Euclidean radius R so every impulse with non-negligible envelope is
        // included in all orientations.
        const double scaleMin = anisotropy < 1.0 ? anisotropy : 1.0;
        double wide = 1.0 / scaleMin;
        if (!std::isfinite(wide) || wide > 1.0e6) wide = 1.0e6;
        const double support = detail::kGaborTailSigmas * sigma * wide;

        auto cellOffsetCount = [&](double cellSize) noexcept -> int {
            const double ratio = support / cellSize;
            if (!(ratio > 0.0)) return 1;
            if (!(ratio < static_cast<double>(detail::kGaborMaxCellOffset))) {
                if (ratio >= static_cast<double>(detail::kGaborMaxCellOffset))
                    return detail::kGaborMaxCellOffset;
                return 1;  // NaN guard
            }
            int n = static_cast<int>(std::ceil(ratio));
            if (n < 1) n = 1;
            if (n > detail::kGaborMaxCellOffset) n = detail::kGaborMaxCellOffset;
            return n;
        };
        const int na = cellOffsetCount(dlon);
        const int nb = cellOffsetCount(dlat);

        const double lonWrapped = detail::gaborWrapLon(p.lon);
        std::int64_t a0 = static_cast<std::int64_t>(std::floor(lonWrapped / dlon));
        if (a0 < 0) a0 = 0;
        if (a0 >= lonCells) a0 = static_cast<std::int64_t>(lonCells) - 1;
        const std::int64_t b0 =
            static_cast<std::int64_t>(std::floor(latQuery / dlat));

        const double invSigma = 1.0 / sigma;
        const double anisoOverSigma = anisotropy * invSigma;

        double sum = 0.0;
        double energy = 0.0;  // sum of E_i^2
        auto accumulateCell = [&](std::int64_t a, std::int64_t b) {
            const std::uint64_t h = detail::gaborCellHash(seed, a, b);
            const double jitterLon = detail::gaborRand01(h, 1) - 0.5;
            const double jitterLat = detail::gaborRand01(h, 2) - 0.5;
            const double weight = 2.0 * detail::gaborRand01(h, 3) - 1.0;
            const double impulsePhase =
                detail::kGaborTwoPi * detail::gaborRand01(h, 4);

            const double lonImpulse =
                (static_cast<double>(a) + 0.5 + jitterLon) * dlon;
            const double latImpulse =
                (static_cast<double>(b) + 0.5 + jitterLat) * dlat;

            const double dLon = detail::gaborWrapSigned(lonWrapped - lonImpulse);
            const double dLat = latQuery - latImpulse;
            const double u = dLon * ca + dLat * sa;
            const double v = -dLon * sa + dLat * ca;

            // rho^2 = (u/sigma)^2 + (anisotropy*v/sigma)^2;
            // envelope = exp(-rho^2 / 2).
            const double su = u * invSigma;
            const double sv = v * anisoOverSigma;
            const double rho2 = su * su + sv * sv;
            const double env = std::exp(-0.5 * rho2);
            if (!(env > 0.0)) return;

            const double carrier =
                std::cos(detail::kGaborTwoPi * frequency * u + impulsePhase +
                         phase);
            sum += weight * env * carrier;
            energy += env * env;
        };

        const std::int64_t lonCellCount = static_cast<std::int64_t>(lonCells);
        if (2 * na + 1 >= lonCells) {
            // Small cylinder: visit every lon cell exactly once (no wrap
            // duplicates).
            for (std::int64_t a = 0; a < lonCellCount; ++a) {
                for (int db = -nb; db <= nb; ++db) {
                    accumulateCell(a, b0 + db);
                }
            }
        } else {
            for (int da = -na; da <= na; ++da) {
                std::int64_t a = (a0 + da) % lonCellCount;
                if (a < 0) a += lonCellCount;
                for (int db = -nb; db <= nb; ++db) {
                    accumulateCell(a, b0 + db);
                }
            }
        }
        if (!(energy > 0.0)) return 0.0f;
        const double value = sum / std::sqrt(energy);
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(GaborNoisePlugin)

} // namespace riftfall::sgm::noise
