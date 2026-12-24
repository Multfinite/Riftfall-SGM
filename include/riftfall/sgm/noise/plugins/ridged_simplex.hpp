#pragma once

// Deterministic std-only ridged simplex-family noise plugin (spec v2.0 §6.2
// builtin `ridged_simplex`, Both; §6.3 micro_ridges; §6.7 plugin interface).
//
// Parameter schema (§6.3 micro_ridges):
//   { frequency: 0.01, octaves: 5, lacunarity: 2.0, gain: 0.5 }
// Defaults for direct C++ construction mirror simplex/perlin/value:
//   frequency 1.0, octaves 3, lacunarity 2.0, gain 0.5.
//
// Kernel: each FBM octave evaluates a deterministic 3D gradient noise value
// (hash-lattice gradients from fnv1a64 domain + splitmix64, fade/lerp, the
// same simplex-like gradient table as the `simplex` plugin but with its own
// domain separator), folds it into a ridge and squares it:
//   n      = gradient noise value
//   ridge  = 1 - |clamp(n, -1, 1)|        in [0, 1]
//   octave = ridge * ridge                in [0, 1]
// The weighted octave average is normalized by the sum of amplitudes.
//
// Range contract [G]: spec §6.2 does not fix a range for ridged_simplex.
// Chosen and documented here: evaluate() returns a finite float in [0, 1]
// (0 = valley/no ridge, 1 = ridge crest), which is the natural domain of
// 1 - |n| folded ridges and matches the `ridge` post-op usage. Non-finite
// lon/lat/z coordinates return exactly 0.0f. Out-of-range fields fall back to
// the defaults in evaluate(); octaves > 8 saturate at 8.
//
// Seam periodicity [G, W19] (spec §2 cylinder): each octave is sampled on the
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

struct RidgedSimplexParams : NoiseParams {
    double frequency = 1.0;   // lattice cycles per coordinate unit (> 0)
    int octaves = 3;          // FBM layers; evaluate clamps to [1, 8]
    double lacunarity = 2.0;  // per-octave frequency multiplier (> 1)
    double gain = 0.5;        // per-octave amplitude multiplier (0 < gain < 1)
};

namespace detail {

inline constexpr double kRidgedDefaultFrequency = 1.0;
inline constexpr double kRidgedDefaultLacunarity = 2.0;
inline constexpr double kRidgedDefaultGain = 0.5;
inline constexpr int kRidgedDefaultOctaves = 3;
inline constexpr int kRidgedMaxOctaves = 8;
inline constexpr double kRidgedMaxLattice = 1.0e9;

inline std::uint64_t ridgedMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline std::uint64_t ridgedLatticeHash(std::uint64_t layerSeed, std::int64_t ix,
                                       std::int64_t iy, std::int64_t iz,
                                       std::uint32_t octave) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::ridged_simplex";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = ridgedMix64(kDomain ^ layerSeed);
    h = ridgedMix64(h ^ (static_cast<std::uint64_t>(ix) * 0x9E3779B97F4A7C15ULL));
    h = ridgedMix64(h ^ (static_cast<std::uint64_t>(iy) * 0xC2B2AE3D27D4EB4FULL));
    h = ridgedMix64(h ^ (static_cast<std::uint64_t>(iz) * 0x165667B19E3779F9ULL));
    h = ridgedMix64(h ^ (static_cast<std::uint64_t>(octave) + 0x9E3779B97F4A7C15ULL));
    return h;
}

inline double ridgedGradDot(std::uint64_t h, double dx, double dy, double dz) noexcept {
    // 12 canonical 3D lattice gradients (2D is the z = 0 slice).
    constexpr std::array<std::array<double, 3>, 12> kGrads{{
        {{1.0, 1.0, 0.0}},  {{-1.0, 1.0, 0.0}}, {{1.0, -1.0, 0.0}}, {{-1.0, -1.0, 0.0}},
        {{1.0, 0.0, 1.0}},  {{-1.0, 0.0, 1.0}}, {{1.0, 0.0, -1.0}}, {{-1.0, 0.0, -1.0}},
        {{0.0, 1.0, 1.0}},  {{0.0, -1.0, 1.0}}, {{0.0, 1.0, -1.0}}, {{0.0, -1.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

inline double ridgedFade(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

inline double ridgedLerp(double a, double b, double t) noexcept {
    return a + t * (b - a);
}

inline double ridgedGradient3D(double x, double y, double z, std::uint64_t layerSeed,
                               std::uint32_t octave) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0.0;
    x = std::clamp(x, -kRidgedMaxLattice, kRidgedMaxLattice);
    y = std::clamp(y, -kRidgedMaxLattice, kRidgedMaxLattice);
    z = std::clamp(z, -kRidgedMaxLattice, kRidgedMaxLattice);

    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const double fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double tx = x - fx;
    const double ty = y - fy;
    const double tz = z - fz;
    const double u = ridgedFade(tx);
    const double v = ridgedFade(ty);
    const double w = ridgedFade(tz);

    const double c000 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix, iy, iz, octave), tx, ty, tz);
    const double c100 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix + 1, iy, iz, octave), tx - 1.0, ty, tz);
    const double c010 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix, iy + 1, iz, octave), tx, ty - 1.0, tz);
    const double c110 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix + 1, iy + 1, iz, octave), tx - 1.0, ty - 1.0, tz);
    const double c001 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix, iy, iz + 1, octave), tx, ty, tz - 1.0);
    const double c101 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix + 1, iy, iz + 1, octave), tx - 1.0, ty, tz - 1.0);
    const double c011 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix, iy + 1, iz + 1, octave), tx, ty - 1.0, tz - 1.0);
    const double c111 = ridgedGradDot(ridgedLatticeHash(layerSeed, ix + 1, iy + 1, iz + 1, octave), tx - 1.0, ty - 1.0, tz - 1.0);

    const double x00 = ridgedLerp(c000, c100, u);
    const double x10 = ridgedLerp(c010, c110, u);
    const double x01 = ridgedLerp(c001, c101, u);
    const double x11 = ridgedLerp(c011, c111, u);
    return ridgedLerp(ridgedLerp(x00, x10, v), ridgedLerp(x01, x11, v), w);
}

} // namespace detail

class RidgedSimplexNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "ridged_simplex"; }

    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::Both;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* rp = dynamic_cast<const RidgedSimplexParams*>(&params);
        if (rp == nullptr) {
            return core::Result<void>::failure(
                "ridged_simplex: params type mismatch (expected RidgedSimplexParams)");
        }
        if (!std::isfinite(rp->frequency) || !(rp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "ridged_simplex: frequency must be finite and > 0");
        }
        if (!(rp->octaves > 0)) {
            return core::Result<void>::failure(
                "ridged_simplex: octaves must be > 0");
        }
        if (!std::isfinite(rp->lacunarity) || !(rp->lacunarity > 1.0)) {
            return core::Result<void>::failure(
                "ridged_simplex: lacunarity must be finite and > 1");
        }
        if (!std::isfinite(rp->gain) || !(rp->gain > 0.0) || !(rp->gain < 1.0)) {
            return core::Result<void>::failure(
                "ridged_simplex: gain must be finite and in (0, 1)");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<RidgedSimplexParams>();
    }

    // Range contract [G]: finite float in [0, 1]; non-finite coord -> 0.0f.
    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& /*orientation*/) const override {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) || !std::isfinite(p.z))
            return 0.0f;
        const auto* rp = dynamic_cast<const RidgedSimplexParams*>(&params);
        const double frequency =
            (rp && std::isfinite(rp->frequency) && rp->frequency > 0.0)
                ? rp->frequency : detail::kRidgedDefaultFrequency;
        const int octaves = (rp && rp->octaves > 0)
                                ? std::min(rp->octaves, detail::kRidgedMaxOctaves)
                                : detail::kRidgedDefaultOctaves;
        const double lacunarity =
            (rp && std::isfinite(rp->lacunarity) && rp->lacunarity > 1.0)
                ? rp->lacunarity : detail::kRidgedDefaultLacunarity;
        const double gain =
            (rp && std::isfinite(rp->gain) && rp->gain > 0.0 && rp->gain < 1.0)
                ? rp->gain : detail::kRidgedDefaultGain;

        double freq = frequency;
        double amp = 1.0;
        double sum = 0.0;
        double norm = 0.0;
        for (int o = 0; o < octaves; ++o) {
            // Cylindrical embedding (W19): periodic in lon, lat+z axial.
            const double radial = freq;
            const double n = detail::ridgedGradient3D(
                std::cos(p.lon) * radial, std::sin(p.lon) * radial,
                (p.lat + p.z) * radial, seed, static_cast<std::uint32_t>(o));
            const double ridge = 1.0 - std::abs(std::clamp(n, -1.0, 1.0));
            sum += amp * (ridge * ridge);  // octave in [0, 1]
            norm += amp;
            freq *= lacunarity;
            amp *= gain;
        }
        const double value = norm > 0.0 ? sum / norm : 0.0;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, 0.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(RidgedSimplexNoisePlugin)

} // namespace riftfall::sgm::noise
