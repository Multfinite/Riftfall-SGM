#pragma once

// Minimal std-only deterministic gradient (simplex-family) noise plugin for
// the M1 noise stack smoke path. NOT the final production simplex algorithm:
// M3/M4/M9 may replace the kernel with the canonical spec v2.0 implementation
// without changing the NoisePlugin ABI (id/parse_params/validate/evaluate/
// default_params/allowed_stages).
//
// Parameter schema (§6.3): frequency, octaves, lacunarity, gain.
// parse_params is an honest "requires yaml-cpp adapter" stub until C1/B1.
//
// Seam periodicity [G, W19] (spec §2 cylinder): the FBM kernel is sampled on
// the same cylindrical embedding as the `curl` plugin (Fix-R4):
//   x = cos(lon) * f,  y = sin(lon) * f,  z_axial = (lat + z) * f
// where f is the per-octave frequency (frequency * lacunarity^octave). The
// lon coordinate wraps around a circle of radius f (local arc length scale
// equals the old lon*f scale), lat is the axial coordinate and the auxiliary
// height z is folded additively into it. The field is therefore 2*pi-periodic
// and continuous across the lon seam; non-finite lon/lat/z -> 0.0f.

#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace riftfall::sgm::noise {

// Parameters owned by this plugin. The YAML adapter (C1/B1) constructs and
// populates this struct; defaults are valid for direct C++ use.
// Output contract: evaluate() returns a finite float in [-1, 1].
struct SimplexParams : NoiseParams {
    double frequency = 1.0;   // lattice cycles per coordinate unit (> 0)
    // evaluate(): octaves>0 -> std::min(octaves,8); octaves<=0 -> default 3.
    // frequency/lacunarity/gain invalid -> defaults as in code; output clamped to [-1,1].
    int octaves = 3;          // FBM layers, clamped to [1, 8] in evaluate
    double lacunarity = 2.0;  // per-octave frequency multiplier (> 1)
    double gain = 0.5;        // per-octave amplitude multiplier (0 < gain < 1)
};

namespace detail {

inline std::uint64_t simplexMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline std::uint64_t simplexLatticeHash(std::uint64_t layerSeed, std::int64_t ix,
                                        std::int64_t iy, std::int64_t iz,
                                        std::uint32_t octave) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::simplex";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = simplexMix64(kDomain ^ layerSeed);
    h = simplexMix64(h ^ (static_cast<std::uint64_t>(ix) * 0x9E3779B97F4A7C15ULL));
    h = simplexMix64(h ^ (static_cast<std::uint64_t>(iy) * 0xC2B2AE3D27D4EB4FULL));
    h = simplexMix64(h ^ (static_cast<std::uint64_t>(iz) * 0x165667B19E3779F9ULL));
    h = simplexMix64(h ^ (static_cast<std::uint64_t>(octave) + 0x9E3779B97F4A7C15ULL));
    return h;
}

inline double simplexGradDot(std::uint64_t h, double dx, double dy, double dz) noexcept {
    // 12 canonical 3D lattice gradients (2D is the z = 0 slice).
    constexpr std::array<std::array<double, 3>, 12> kGrads{{
        {{1.0, 1.0, 0.0}},  {{-1.0, 1.0, 0.0}}, {{1.0, -1.0, 0.0}}, {{-1.0, -1.0, 0.0}},
        {{1.0, 0.0, 1.0}},  {{-1.0, 0.0, 1.0}}, {{1.0, 0.0, -1.0}}, {{-1.0, 0.0, -1.0}},
        {{0.0, 1.0, 1.0}},  {{0.0, -1.0, 1.0}}, {{0.0, 1.0, -1.0}}, {{0.0, -1.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

inline double simplexFade(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

inline double simplexLerp(double a, double b, double t) noexcept {
    return a + t * (b - a);
}

inline double simplexGradient3D(double x, double y, double z, std::uint64_t layerSeed,
                                std::uint32_t octave) noexcept {
    // Defensive range: prevents UB on int64 cast and keeps evaluate() finite.
    constexpr double kMaxLattice = 1.0e9;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0.0;
    x = std::clamp(x, -kMaxLattice, kMaxLattice);
    y = std::clamp(y, -kMaxLattice, kMaxLattice);
    z = std::clamp(z, -kMaxLattice, kMaxLattice);

    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const double fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double tx = x - fx;
    const double ty = y - fy;
    const double tz = z - fz;
    const double u = simplexFade(tx);
    const double v = simplexFade(ty);
    const double w = simplexFade(tz);

    const double c000 = simplexGradDot(simplexLatticeHash(layerSeed, ix, iy, iz, octave), tx, ty, tz);
    const double c100 = simplexGradDot(simplexLatticeHash(layerSeed, ix + 1, iy, iz, octave), tx - 1.0, ty, tz);
    const double c010 = simplexGradDot(simplexLatticeHash(layerSeed, ix, iy + 1, iz, octave), tx, ty - 1.0, tz);
    const double c110 = simplexGradDot(simplexLatticeHash(layerSeed, ix + 1, iy + 1, iz, octave), tx - 1.0, ty - 1.0, tz);
    const double c001 = simplexGradDot(simplexLatticeHash(layerSeed, ix, iy, iz + 1, octave), tx, ty, tz - 1.0);
    const double c101 = simplexGradDot(simplexLatticeHash(layerSeed, ix + 1, iy, iz + 1, octave), tx - 1.0, ty, tz - 1.0);
    const double c011 = simplexGradDot(simplexLatticeHash(layerSeed, ix, iy + 1, iz + 1, octave), tx, ty - 1.0, tz - 1.0);
    const double c111 = simplexGradDot(simplexLatticeHash(layerSeed, ix + 1, iy + 1, iz + 1, octave), tx - 1.0, ty - 1.0, tz - 1.0);

    const double x00 = simplexLerp(c000, c100, u);
    const double x10 = simplexLerp(c010, c110, u);
    const double x01 = simplexLerp(c001, c101, u);
    const double x11 = simplexLerp(c011, c111, u);
    return simplexLerp(simplexLerp(x00, x10, v), simplexLerp(x01, x11, v), w);
}

} // namespace detail

class SimplexNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "simplex"; }

    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::Both;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* sp = dynamic_cast<const SimplexParams*>(&params);
        if (sp == nullptr) {
            return core::Result<void>::failure(
                "simplex: params type mismatch (expected SimplexParams)");
        }
        if (!std::isfinite(sp->frequency) || !(sp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "simplex: frequency must be finite and > 0");
        }
        if (!(sp->octaves > 0)) {
            return core::Result<void>::failure("simplex: octaves must be > 0");
        }
        if (!std::isfinite(sp->lacunarity) || !(sp->lacunarity > 1.0)) {
            return core::Result<void>::failure(
                "simplex: lacunarity must be finite and > 1");
        }
        if (!std::isfinite(sp->gain) || !(sp->gain > 0.0) || !(sp->gain < 1.0)) {
            return core::Result<void>::failure(
                "simplex: gain must be finite and in (0, 1)");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<SimplexParams>();
    }

    // `seed` is the value computed by SeedResolver; orientation is unused
    // by this isotropic plugin but remains part of the fixed NoisePlugin ABI.
    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& /*orientation*/) const override {
        const auto* sp = dynamic_cast<const SimplexParams*>(&params);
        // Safe defaults when the caller passes base NoiseParams or a wrong
        // subclass, or an out-of-range field value.
        const double frequency =
            (sp && std::isfinite(sp->frequency) && sp->frequency > 0.0)
                ? sp->frequency : 1.0;
        const int octaves = (sp && sp->octaves > 0) ? std::min(sp->octaves, 8) : 3;
        const double lacunarity =
            (sp && std::isfinite(sp->lacunarity) && sp->lacunarity > 1.0)
                ? sp->lacunarity : 2.0;
        const double gain =
            (sp && std::isfinite(sp->gain) && sp->gain > 0.0 && sp->gain < 1.0)
                ? sp->gain : 0.5;

        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) || !std::isfinite(p.z))
            return 0.0f;
        double freq = frequency;
        double amp = 1.0;
        double sum = 0.0;
        double norm = 0.0;
        for (int o = 0; o < octaves; ++o) {
            // Cylindrical embedding (W19): periodic in lon, lat+z axial.
            const double radial = freq;
            sum += amp * detail::simplexGradient3D(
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

REGISTER_NOISE_PLUGIN(SimplexNoisePlugin)

} // namespace riftfall::sgm::noise
