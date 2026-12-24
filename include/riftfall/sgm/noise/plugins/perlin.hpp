#pragma once

// Deterministic std-only classic Perlin gradient noise plugin (spec v2.0 §6.2
// builtin `perlin`, Both; §6.7 plugin interface).
//
// Kernel: classic 3D Perlin noise on a hash lattice (lon/lat/z scaled by
// frequency): 12 canonical improved-Perlin gradients per corner (its z = const
// slice is the 2D 8-direction slice on the x/y plane), quintic fade
// t*t*t*(t*(t*6 - 15) + 10), trilinear lerp between the 8 corners. Corner
// gradients are selected by fnv1a64(domain) + splitmix64 domain-separated by
// layer seed, lattice cell and octave. FBM accumulates octaves with lacunarity
// and gain and normalizes by the amplitude sum.
//
// Parameter schema [G]: spec §6.3 gives no explicit YAML example for `perlin`,
// so it mirrors the uniform FBM schema of simplex/value/ridged_simplex:
//   frequency (cycles per coordinate unit, finite > 0), default 1.0
//   octaves   (> 0; evaluate clamps to [1, 8]), default 3
//   lacunarity (per-octave frequency multiplier, finite > 1), default 2.0
//   gain       (per-octave amplitude multiplier, finite in (0, 1)), default 0.5
//
// Output contract: evaluate() returns a finite float in [-1, 1]. Non-finite
// lon/lat/z coordinates return exactly 0.0f. Out-of-range fields fall back to
// the defaults in evaluate(); octaves > 8 saturate at 8.
//
// Seam periodicity [G, W19] (spec §2 cylinder): the kernel is sampled on the
// same cylindrical embedding as the `curl` plugin (Fix-R4):
//   x = cos(lon) * f,  y = sin(lon) * f,  z_axial = (lat + z) * f
// where f is the per-octave frequency (frequency * lacunarity^octave). Local
// arc length scale on the lon circle equals the old lon*f scale; lat is axial
// and the auxiliary height z is folded additively into it (curl convention).
// The field is 2*pi-periodic and continuous across the lon seam.
//
// parse_params is an honest "requires yaml-cpp adapter (C1/B1)" stub until the
// YAML adapter lands; yaml-cpp is not linked into the std-only noise core.

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string_view>

namespace riftfall::sgm::noise {

struct PerlinParams : NoiseParams {
    double frequency = 1.0;   // lattice cycles per coordinate unit (> 0)
    int octaves = 3;          // FBM layers; evaluate clamps to [1, 8]
    double lacunarity = 2.0;  // per-octave frequency multiplier (> 1)
    double gain = 0.5;        // per-octave amplitude multiplier (0 < gain < 1)
};

namespace detail {

inline constexpr double kPerlinDefaultFrequency = 1.0;
inline constexpr double kPerlinDefaultLacunarity = 2.0;
inline constexpr double kPerlinDefaultGain = 0.5;
inline constexpr int kPerlinDefaultOctaves = 3;
inline constexpr int kPerlinMaxOctaves = 8;
inline constexpr double kPerlinMaxLattice = 1.0e9;

inline std::uint64_t perlinMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline std::uint64_t perlinLatticeHash(std::uint64_t layerSeed, std::int64_t ix,
                                       std::int64_t iy, std::int64_t iz,
                                       std::uint32_t octave) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::perlin";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = perlinMix64(kDomain ^ layerSeed);
    h = perlinMix64(h ^ (static_cast<std::uint64_t>(ix) * 0x9E3779B97F4A7C15ULL));
    h = perlinMix64(h ^ (static_cast<std::uint64_t>(iy) * 0xC2B2AE3D27D4EB4FULL));
    h = perlinMix64(h ^ (static_cast<std::uint64_t>(iz) * 0x165667B19E3779F9ULL));
    h = perlinMix64(h ^ (static_cast<std::uint64_t>(octave) + 0x9E3779B97F4A7C15ULL));
    return h;
}

inline double perlinGradDot(std::uint64_t h, double dx, double dy, double dz) noexcept {
    // 12 canonical 3D Perlin gradients; the z = const slice yields the 8-direction
    // 2D gradient set on the x/y plane.
    constexpr std::array<std::array<double, 3>, 12> kGrads{{
        {{1.0, 1.0, 0.0}},  {{-1.0, 1.0, 0.0}}, {{1.0, -1.0, 0.0}}, {{-1.0, -1.0, 0.0}},
        {{1.0, 0.0, 1.0}},  {{-1.0, 0.0, 1.0}}, {{1.0, 0.0, -1.0}}, {{-1.0, 0.0, -1.0}},
        {{0.0, 1.0, 1.0}},  {{0.0, -1.0, 1.0}}, {{0.0, 1.0, -1.0}}, {{0.0, -1.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

inline double perlinFade(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

inline double perlinLerp(double a, double b, double t) noexcept {
    return a + t * (b - a);
}

inline double perlinNoise3D(double x, double y, double z, std::uint64_t layerSeed,
                            std::uint32_t octave) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0.0;
    x = std::clamp(x, -kPerlinMaxLattice, kPerlinMaxLattice);
    y = std::clamp(y, -kPerlinMaxLattice, kPerlinMaxLattice);
    z = std::clamp(z, -kPerlinMaxLattice, kPerlinMaxLattice);

    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const double fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double tx = x - fx;
    const double ty = y - fy;
    const double tz = z - fz;
    const double u = perlinFade(tx);
    const double v = perlinFade(ty);
    const double w = perlinFade(tz);

    const double c000 = perlinGradDot(perlinLatticeHash(layerSeed, ix, iy, iz, octave), tx, ty, tz);
    const double c100 = perlinGradDot(perlinLatticeHash(layerSeed, ix + 1, iy, iz, octave), tx - 1.0, ty, tz);
    const double c010 = perlinGradDot(perlinLatticeHash(layerSeed, ix, iy + 1, iz, octave), tx, ty - 1.0, tz);
    const double c110 = perlinGradDot(perlinLatticeHash(layerSeed, ix + 1, iy + 1, iz, octave), tx - 1.0, ty - 1.0, tz);
    const double c001 = perlinGradDot(perlinLatticeHash(layerSeed, ix, iy, iz + 1, octave), tx, ty, tz - 1.0);
    const double c101 = perlinGradDot(perlinLatticeHash(layerSeed, ix + 1, iy, iz + 1, octave), tx - 1.0, ty, tz - 1.0);
    const double c011 = perlinGradDot(perlinLatticeHash(layerSeed, ix, iy + 1, iz + 1, octave), tx, ty - 1.0, tz - 1.0);
    const double c111 = perlinGradDot(perlinLatticeHash(layerSeed, ix + 1, iy + 1, iz + 1, octave), tx - 1.0, ty - 1.0, tz - 1.0);

    const double x00 = perlinLerp(c000, c100, u);
    const double x10 = perlinLerp(c010, c110, u);
    const double x01 = perlinLerp(c001, c101, u);
    const double x11 = perlinLerp(c011, c111, u);
    return perlinLerp(perlinLerp(x00, x10, v), perlinLerp(x01, x11, v), w);
}

} // namespace detail

class PerlinNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "perlin"; }

    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::Both;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* pp = dynamic_cast<const PerlinParams*>(&params);
        if (pp == nullptr) {
            return core::Result<void>::failure(
                "perlin: params type mismatch (expected PerlinParams)");
        }
        if (!std::isfinite(pp->frequency) || !(pp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "perlin: frequency must be finite and > 0");
        }
        if (!(pp->octaves > 0)) {
            return core::Result<void>::failure("perlin: octaves must be > 0");
        }
        if (!std::isfinite(pp->lacunarity) || !(pp->lacunarity > 1.0)) {
            return core::Result<void>::failure(
                "perlin: lacunarity must be finite and > 1");
        }
        if (!std::isfinite(pp->gain) || !(pp->gain > 0.0) || !(pp->gain < 1.0)) {
            return core::Result<void>::failure(
                "perlin: gain must be finite and in (0, 1)");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<PerlinParams>();
    }

    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& /*orientation*/) const override {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) || !std::isfinite(p.z))
            return 0.0f;
        const auto* pp = dynamic_cast<const PerlinParams*>(&params);
        const double frequency =
            (pp && std::isfinite(pp->frequency) && pp->frequency > 0.0)
                ? pp->frequency : detail::kPerlinDefaultFrequency;
        const int octaves = (pp && pp->octaves > 0)
                                ? std::min(pp->octaves, detail::kPerlinMaxOctaves)
                                : detail::kPerlinDefaultOctaves;
        const double lacunarity =
            (pp && std::isfinite(pp->lacunarity) && pp->lacunarity > 1.0)
                ? pp->lacunarity : detail::kPerlinDefaultLacunarity;
        const double gain =
            (pp && std::isfinite(pp->gain) && pp->gain > 0.0 && pp->gain < 1.0)
                ? pp->gain : detail::kPerlinDefaultGain;

        double freq = frequency;
        double amp = 1.0;
        double sum = 0.0;
        double norm = 0.0;
        for (int o = 0; o < octaves; ++o) {
            // Cylindrical embedding (W19): periodic in lon, lat+z axial.
            const double radial = freq;
            sum += amp * detail::perlinNoise3D(
                              std::cos(p.lon) * radial, std::sin(p.lon) * radial,
                              (p.lat + p.z) * radial, seed,
                              static_cast<std::uint32_t>(o));
            norm += amp;
            freq *= lacunarity;
            amp *= gain;
        }
        const double value = norm > 0.0 ? (sum / norm) * 0.5 : 0.0;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(PerlinNoisePlugin)

} // namespace riftfall::sgm::noise
