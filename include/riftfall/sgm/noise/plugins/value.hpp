#pragma once

// Deterministic std-only value-noise / FBM plugin (spec v2.0 §6.2 builtin
// `value`, Both; §6.1/§6.7 plugin interface).
//
// Kernel: hash-lattice value noise on a 3D grid (lon/lat/z scaled by
// frequency) with smoothstep (t*t*(3 - 2*t)) interpolation between the 8
// lattice corners. Lattice values come from fnv1a64(domain) + splitmix64
// domain-separated by layer seed, lattice cell, and octave, so results are
// independent of process state, hash-table iteration order and floating-point
// platform quirks (only IEEE-754 double arithmetic is used).
//
// Parameter schema [G]: spec §6.3 gives no explicit YAML example for `value`,
// so it mirrors the uniform FBM schema of simplex/ridged_simplex/perlin:
//   frequency (cycles per coordinate unit, finite > 0), default 1.0
//   octaves   (FBM layers, > 0; evaluate clamps to [1, 8]), default 3
//   lacunarity (per-octave frequency multiplier, finite > 1), default 2.0
//   gain       (per-octave amplitude multiplier, finite in (0, 1)), default 0.5
//
// Output contract: evaluate() returns a finite float in [-1, 1]. Non-finite
// lon/lat/z coordinates return exactly 0.0f. Out-of-range fields fall back to
// the defaults above inside evaluate(), and octaves > 8 saturate at 8.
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
#include <cmath>
#include <cstdint>
#include <memory>
#include <string_view>

namespace riftfall::sgm::noise {

struct ValueParams : NoiseParams {
    double frequency = 1.0;   // lattice cycles per coordinate unit (> 0)
    int octaves = 3;          // FBM layers; evaluate clamps to [1, 8]
    double lacunarity = 2.0;  // per-octave frequency multiplier (> 1)
    double gain = 0.5;        // per-octave amplitude multiplier (0 < gain < 1)
};

namespace detail {

inline constexpr double kValueDefaultFrequency = 1.0;
inline constexpr double kValueDefaultLacunarity = 2.0;
inline constexpr double kValueDefaultGain = 0.5;
inline constexpr int kValueDefaultOctaves = 3;
inline constexpr int kValueMaxOctaves = 8;
inline constexpr double kValueMaxLattice = 1.0e9;

inline std::uint64_t valueMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline std::uint64_t valueLatticeHash(std::uint64_t layerSeed, std::int64_t ix,
                                      std::int64_t iy, std::int64_t iz,
                                      std::uint32_t octave) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::value";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = valueMix64(kDomain ^ layerSeed);
    h = valueMix64(h ^ (static_cast<std::uint64_t>(ix) * 0x9E3779B97F4A7C15ULL));
    h = valueMix64(h ^ (static_cast<std::uint64_t>(iy) * 0xC2B2AE3D27D4EB4FULL));
    h = valueMix64(h ^ (static_cast<std::uint64_t>(iz) * 0x165667B19E3779F9ULL));
    h = valueMix64(h ^ (static_cast<std::uint64_t>(octave) + 0x9E3779B97F4A7C15ULL));
    return h;
}

// Map hash to [-1, 1] using the top 53 bits (exactly representable in double).
inline double valueLatticeValue(std::uint64_t layerSeed, std::int64_t ix,
                                std::int64_t iy, std::int64_t iz,
                                std::uint32_t octave) noexcept {
    constexpr double kInv2Pow53 = 1.0 / 9007199254740992.0;
    const std::uint64_t h = valueLatticeHash(layerSeed, ix, iy, iz, octave);
    const double unit = static_cast<double>(h >> 11) * kInv2Pow53;  // [0, 1)
    return unit * 2.0 - 1.0;
}

inline double valueSmoothstep(double t) noexcept {
    return t * t * (3.0 - 2.0 * t);
}

inline double valueLerp(double a, double b, double t) noexcept {
    return a + t * (b - a);
}

inline double valueNoise3D(double x, double y, double z, std::uint64_t layerSeed,
                           std::uint32_t octave) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0.0;
    x = std::clamp(x, -kValueMaxLattice, kValueMaxLattice);
    y = std::clamp(y, -kValueMaxLattice, kValueMaxLattice);
    z = std::clamp(z, -kValueMaxLattice, kValueMaxLattice);

    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const double fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double u = valueSmoothstep(x - fx);
    const double v = valueSmoothstep(y - fy);
    const double w = valueSmoothstep(z - fz);

    const double c000 = valueLatticeValue(layerSeed, ix, iy, iz, octave);
    const double c100 = valueLatticeValue(layerSeed, ix + 1, iy, iz, octave);
    const double c010 = valueLatticeValue(layerSeed, ix, iy + 1, iz, octave);
    const double c110 = valueLatticeValue(layerSeed, ix + 1, iy + 1, iz, octave);
    const double c001 = valueLatticeValue(layerSeed, ix, iy, iz + 1, octave);
    const double c101 = valueLatticeValue(layerSeed, ix + 1, iy, iz + 1, octave);
    const double c011 = valueLatticeValue(layerSeed, ix, iy + 1, iz + 1, octave);
    const double c111 = valueLatticeValue(layerSeed, ix + 1, iy + 1, iz + 1, octave);

    const double x00 = valueLerp(c000, c100, u);
    const double x10 = valueLerp(c010, c110, u);
    const double x01 = valueLerp(c001, c101, u);
    const double x11 = valueLerp(c011, c111, u);
    return valueLerp(valueLerp(x00, x10, v), valueLerp(x01, x11, v), w);
}

} // namespace detail

class ValueNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "value"; }

    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::Both;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* vp = dynamic_cast<const ValueParams*>(&params);
        if (vp == nullptr) {
            return core::Result<void>::failure(
                "value: params type mismatch (expected ValueParams)");
        }
        if (!std::isfinite(vp->frequency) || !(vp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "value: frequency must be finite and > 0");
        }
        if (!(vp->octaves > 0)) {
            return core::Result<void>::failure("value: octaves must be > 0");
        }
        if (!std::isfinite(vp->lacunarity) || !(vp->lacunarity > 1.0)) {
            return core::Result<void>::failure(
                "value: lacunarity must be finite and > 1");
        }
        if (!std::isfinite(vp->gain) || !(vp->gain > 0.0) || !(vp->gain < 1.0)) {
            return core::Result<void>::failure(
                "value: gain must be finite and in (0, 1)");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<ValueParams>();
    }

    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& /*orientation*/) const override {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) || !std::isfinite(p.z))
            return 0.0f;
        const auto* vp = dynamic_cast<const ValueParams*>(&params);
        const double frequency =
            (vp && std::isfinite(vp->frequency) && vp->frequency > 0.0)
                ? vp->frequency : detail::kValueDefaultFrequency;
        const int octaves = (vp && vp->octaves > 0)
                                ? std::min(vp->octaves, detail::kValueMaxOctaves)
                                : detail::kValueDefaultOctaves;
        const double lacunarity =
            (vp && std::isfinite(vp->lacunarity) && vp->lacunarity > 1.0)
                ? vp->lacunarity : detail::kValueDefaultLacunarity;
        const double gain =
            (vp && std::isfinite(vp->gain) && vp->gain > 0.0 && vp->gain < 1.0)
                ? vp->gain : detail::kValueDefaultGain;

        double freq = frequency;
        double amp = 1.0;
        double sum = 0.0;
        double norm = 0.0;
        for (int o = 0; o < octaves; ++o) {
            // Cylindrical embedding (W19): periodic in lon, lat+z axial.
            const double radial = freq;
            sum += amp * detail::valueNoise3D(
                              std::cos(p.lon) * radial, std::sin(p.lon) * radial,
                              (p.lat + p.z) * radial, seed,
                              static_cast<std::uint32_t>(o));
            norm += amp;
            freq *= lacunarity;
            amp *= gain;
        }
        const double value = norm > 0.0 ? sum / norm : 0.0;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(ValueNoisePlugin)

} // namespace riftfall::sgm::noise
