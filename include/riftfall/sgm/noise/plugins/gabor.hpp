#pragma once

// REMAINDER (M1-B minimal scaffold):
// This is a MINIMAL oriented Gabor-like kernel for the M1 end-to-end plugin
// registration / stage-gating smoke path, NOT the production Gabor model from
// spec v2.0. Missing on purpose (deferred to B2 verbatim spec section / M1-C YAML
// adapter): impulse-based Gabor convolution/impulse sampling, surface noise,
// per-impulse phase/amplitude/width distributions, noise_stack.yaml parameter
// schema and parameter validation rules. No geophysical accuracy is claimed.
// The NoisePlugin ABI (id/allowedStages/evaluate/validate) is stable so the
// kernel can be replaced without touching core or tests.

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace riftfall::sgm::noise {

// Plugin-owned parameters with safe defaults for direct C++ use.
// Output contract: evaluate() returns a finite float in [-1, 1].
struct GaborParams : NoiseParams {
    double frequency = 2.0;   // carrier cycles per coordinate unit (> 0)
    double sigma = 0.5;       // Gaussian envelope stddev (> 0)
    double aspect = 1.0;      // cross-orientation envelope stretch (> 0)
    double phase = 0.0;       // explicit carrier phase offset in radians
    // Passed as `source` to OrientationProvider::orientationAt(coord, source).
    std::string orientationSource = "default";
};

namespace detail {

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

class GaborNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "gabor"; }
    // Bake-only: anisotropic orientation is resolved at bake time; runtime
    // chunks consume the baked height field, not the Gabor kernel directly.
    NoiseStage allowedStages() const noexcept override { return NoiseStage::Bake; }

    float evaluate(const NoiseParams& params, const NoiseCoord& p,
                   std::uint64_t layerSeed,
                   const OrientationProvider& orientation) const override {
        const auto* gp = dynamic_cast<const GaborParams*>(&params);
        const double frequency = (gp && std::isfinite(gp->frequency) && gp->frequency > 0.0)
                                     ? gp->frequency : 2.0;
        const double sigma = (gp && std::isfinite(gp->sigma) && gp->sigma > 0.0)
                                 ? gp->sigma : 0.5;
        const double aspect = (gp && std::isfinite(gp->aspect) && gp->aspect > 0.0)
                                  ? gp->aspect : 1.0;
        const double phase = (gp && std::isfinite(gp->phase)) ? gp->phase : 0.0;
        const std::string_view source = gp ? std::string_view(gp->orientationSource)
                                           : std::string_view("default");

        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) return 0.0f;

        // Orientation hook: a provider returning NaN/Inf (unavailable field or
        // plate orientation) falls back to a deterministic layerSeed angle.
        const double provided = orientation.orientationAt(p, source);
        const double theta = std::isfinite(provided)
                                 ? provided
                                 : detail::gaborDefaultAngle(layerSeed);
        const double ca = std::cos(theta);
        const double sa = std::sin(theta);
        const double u = p.lon * ca + p.lat * sa;
        const double v = -p.lon * sa + p.lat * ca;
        const double cross = v * aspect;
        const double envelope = std::exp(-(u * u + cross * cross) / (2.0 * sigma * sigma));
        constexpr double kTwoPi = 6.28318530717958647692;
        const double carrier =
            std::cos(kTwoPi * frequency * u + phase + detail::gaborSeedPhase(layerSeed));
        return static_cast<float>(std::clamp(envelope * carrier, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(GaborNoisePlugin)

} // namespace riftfall::sgm::noise
