#pragma once

// REMAINDER (M1-B minimal scaffold, params aligned with spec v2.0 §6.2/§6.3):
// This is a MINIMAL oriented Gabor-like kernel for the M1 end-to-end plugin
// registration / stage-gating smoke path, NOT the production Gabor model from
// spec v2.0. Missing on purpose (deferred to B2 verbatim spec section / C1 YAML
// adapter): impulse-based Gabor convolution/impulse sampling, surface noise,
// per-impulse phase/amplitude/width distributions, noise_stack.yaml parsing
// (parse_params is an honest "requires yaml-cpp adapter" stub until C1/B1).
// No geophysical accuracy is claimed.
//
// Parameter schema aligned with §6.3 `fold_gabor`:
//   frequency: 0.02
//   anisotropy: 2.5
//   orientation: { source: connects_land, fallback: 0.0 }
// Internal kernel constants sigma/phase ([G], not YAML keys) keep minimal
// defaults so direct C++ construction and tests stay deterministic.
//
// The NoisePlugin ABI (id/parse_params/validate/evaluate/default_params/
// allowed_stages) is stable so the kernel can be replaced without touching
// core or tests.
//
// Seam periodicity [G, W19] (spec §2 cylinder): the oriented Gabor-like kernel
// is evaluated on a cylindrical chord embedding of the longitude so it is
// 2*pi-periodic and continuous across the lon seam (lon = 0/2pi). The window
// is centered at the seam (lon=0, lat=0) in the tangent basis of the cylinder:
//   t_lon = sin(lon)        (tangent coordinate along lon, ~ lon near lon=0)
//   t_lat = lat             (axial coordinate)
//   n     = 1 - cos(lon)    (inward chord distance, ~ lon^2/2 near lon=0,
//                            n = 2 at the antipode lon=pi)
//   u =  t_lon*cos(theta) + t_lat*sin(theta)
//   v = -t_lon*sin(theta) + t_lat*cos(theta)
//   cross = v * anisotropy
//   envelope = exp(-(u^2 + cross^2 + n^2) / (2*sigma^2))
//   carrier  = cos(2*pi*frequency*u + phase + seed_phase)
//   value    = envelope * carrier
// Near the seam (lon ~ 0) t_lon ~ lon and n^2 ~ lon^4/4, so this matches the
// original planar oriented Gabor (u = lon*cos+lat*sin) to first order, while
// n^2 suppresses the wrap-around ghost at the antipode. Orientation, phase,
// sigma and anisotropy semantics are unchanged; orientation resolution (source
// provider / fallback / deterministic seed angle) is unchanged. The auxiliary
// coordinate z is ignored, as before. Output: finite float in [-1, 1].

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
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr double kResolution = 65536.0;
    const std::uint64_t h = gaborMix64(kDomain ^ layerSeed) & 0xFFFFULL;
    return (static_cast<double>(h) / kResolution) * kTwoPi;
}

inline double gaborSeedPhase(std::uint64_t layerSeed) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::gabor::phase";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr double kResolution = 16777216.0;
    const std::uint64_t h = gaborMix64(kDomain ^ layerSeed) & 0xFFFFFFULL;
    return (static_cast<double>(h) / kResolution) * kTwoPi;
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

        // Orientation hook: a provider returning NaN/Inf (unavailable field or
        // plate orientation) falls back to the configured orientation.fallback;
        // an invalid fallback degrades to a deterministic layerSeed angle.
        const double provided = orientation.orientationAt(p, source);
        double theta = provided;
        if (!std::isfinite(theta)) theta = configuredFallback;
        if (!std::isfinite(theta)) theta = detail::gaborDefaultAngle(seed);

        const double ca = std::cos(theta);
        const double sa = std::sin(theta);
        // Cylindrical chord embedding (W19): periodic in lon. Near the seam
        // t_lon ~ lon, so the oriented window matches the planar Gabor to
        // first order; n^2 suppresses the wrap-around ghost at lon = pi.
        const double t_lon = std::sin(p.lon);
        const double t_lat = p.lat;
        const double n_chord = 1.0 - std::cos(p.lon);
        const double u = t_lon * ca + t_lat * sa;
        const double v = -t_lon * sa + t_lat * ca;
        // anisotropy > 1 stretches the envelope along the orientation axis.
        const double cross = v * anisotropy;
        const double envelope = std::exp(
            -(u * u + cross * cross + n_chord * n_chord) / (2.0 * sigma * sigma));
        constexpr double kTwoPi = 6.28318530717958647692;
        const double carrier =
            std::cos(kTwoPi * frequency * u + phase + detail::gaborSeedPhase(seed));
        const double value = envelope * carrier;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(GaborNoisePlugin)

} // namespace riftfall::sgm::noise
