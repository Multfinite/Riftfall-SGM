#pragma once

// Production Simplex noise plugin (spec v2.0 §6.2 builtin `simplex`, Both).
//
// Kernel [G, W20 — replaces the M1-B gradient-lattice FBM minimal scaffold]:
// canonical 2D/3D Simplex noise (Perlin/Gustavson) sampled per FBM octave on
// the cylindrical longitude embedding. No lattice-aligned separable FBM: each
// octave traverses a simplex cell (3 corners in 2D, 4 in 3D) with skew/unskew
// F2/G2 (2D) and F3/G3 (3D).
//
//   [G] 2D simplex:
//       F2 = (sqrt(3) - 1) / 2,  G2 = (3 - sqrt(3)) / 6
//       s = (x + y) * F2;  i = floor(x + s), j = floor(y + s)
//       t = (i + j) * G2;  x0 = x - (i - t), y0 = y - (j - t)
//       simplex corner order: (0,0), (i1,j1) [i1 = x0>y0 ? 1 : 0],
//       (1,1); offsets shifted by G2 / 2*G2
//       n_k = (0.5 - |r_k|^2)^4 * dot(g_k, r_k)  (0 when 0.5 - |r_k|^2 < 0)
//       value2D = 70 * (n0 + n1 + n2)
//       g_k: 8 canonical 2D gradients { (1,1), (-1,1), (1,-1), (-1,-1),
//                                        (1,0), (-1,0), (0,1), (0,-1) }
//   [G] 3D simplex:
//       F3 = 1/3,  G3 = 1/6
//       s = (x + y + z) * F3;  i,j,k = floor(x+s), floor(y+s), floor(z+s)
//       t = (i + j + k) * G3;  x0 = x - (i - t), ...
//       corner order: (0,0,0), (i1,j1,k1), (i2,j2,k2), (1,1,1) by the
//       standard rank ordering of (x0, y0, z0); offsets shifted by G3, 2*G3,
//       3*G3
//       n_k = (0.5 - |r_k|^2)^4 * dot(g_k, r_k)  (0 when 0.5 - |r_k|^2 < 0)
//       value3D = 32 * (n0 + n1 + n2 + n3)
//       g_k: 12 canonical 3D gradients (the classic cube-edge set:
//            (±1,±1,0), (±1,0,±1), (0,±1,±1))
//   [G] hash: deterministic splitmix64 of (FNV-1a domain tag "simplex",
//       layerSeed, integer simplex corner coordinates, octave); gradient
//       index = hash % 8 (2D) / hash % 12 (3D); no gradient table/permutation
//       state, so any integer coordinate maps directly (no 256 wrap). Input
//       coordinates are clamped to +/-1e9 before the int64 cast (finite
//       output guarantee).
//
//   [G] FBM (params §6.3: frequency, octaves, lacunarity, gain):
//       per octave o = 0..octaves-1:
//         f_o = frequency * lacunarity^o,  a_o = gain^o
//         radial = f_o
//         (x, y, z_axial) = (cos(lon) * radial, sin(lon) * radial,
//                            (lat + z) * radial)
//         sum += a_o * value3D(x, y, z_axial)
//       value = (sum / sum(a_o))   (normalized by the sum of amplitudes)
//       octaves <= 0 -> default 3; octaves > 8 -> 8; invalid
//       frequency/lacunarity/gain -> defaults (1.0 / 2.0 / 0.5).
//       Output clamped to [-1, 1]; non-finite lon/lat/z -> 0.0f.
//
// Seam periodicity [G, spec §2 cylinder]: per-octave cylindrical embedding
// (cos/sin of lon) makes the field exactly 2*pi-periodic and continuous across
// the lon seam; z is the auxiliary axial offset folded into lat as before.
// parse_params is an honest "requires yaml-cpp adapter" stub until C1/B1.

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

// 12 canonical 3D gradients (cube-edge set).
inline double simplexGradDot3D(std::uint64_t h, double dx, double dy, double dz) noexcept {
    constexpr std::array<std::array<double, 3>, 12> kGrads{{
        {{1.0, 1.0, 0.0}},  {{-1.0, 1.0, 0.0}}, {{1.0, -1.0, 0.0}}, {{-1.0, -1.0, 0.0}},
        {{1.0, 0.0, 1.0}},  {{-1.0, 0.0, 1.0}}, {{1.0, 0.0, -1.0}}, {{-1.0, 0.0, -1.0}},
        {{0.0, 1.0, 1.0}},  {{0.0, -1.0, 1.0}}, {{0.0, 1.0, -1.0}}, {{0.0, -1.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

// 8 canonical 2D gradients (diagonals + axes).
inline double simplexGradDot2D(std::uint64_t h, double dx, double dy) noexcept {
    constexpr std::array<std::array<double, 2>, 8> kGrads{{
        {{1.0, 1.0}},  {{-1.0, 1.0}}, {{1.0, -1.0}}, {{-1.0, -1.0}},
        {{1.0, 0.0}},  {{-1.0, 0.0}}, {{0.0, 1.0}},  {{0.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy;
}

// Canonical 2D simplex noise [G]: scaled to ~[-1, 1] (constant 70).
inline double simplexNoise2D(double xin, double yin, std::uint64_t layerSeed,
                             std::uint32_t octave) noexcept {
    if (!std::isfinite(xin) || !std::isfinite(yin)) return 0.0;
    constexpr double kMaxLattice = 1.0e9;
    xin = std::clamp(xin, -kMaxLattice, kMaxLattice);
    yin = std::clamp(yin, -kMaxLattice, kMaxLattice);

    constexpr double kSqrt3 = 1.73205080756887729353;
    constexpr double kF2 = 0.5 * (kSqrt3 - 1.0);
    constexpr double kG2 = (3.0 - kSqrt3) / 6.0;

    const double s = (xin + yin) * kF2;
    const double fi = std::floor(xin + s);
    const double fj = std::floor(yin + s);
    const auto i = static_cast<std::int64_t>(fi);
    const auto j = static_cast<std::int64_t>(fj);
    const double t = (fi + fj) * kG2;
    const double x0 = xin - (fi - t);
    const double y0 = yin - (fj - t);

    std::int64_t i1 = 0;
    std::int64_t j1 = 1;
    if (x0 > y0) {
        i1 = 1;
        j1 = 0;
    }

    const double x1 = x0 - static_cast<double>(i1) + kG2;
    const double y1 = y0 - static_cast<double>(j1) + kG2;
    const double x2 = x0 - 1.0 + 2.0 * kG2;
    const double y2 = y0 - 1.0 + 2.0 * kG2;

    double n = 0.0;
    double t0 = 0.5 - x0 * x0 - y0 * y0;
    if (t0 > 0.0) {
        t0 *= t0;
        n += t0 * t0 * simplexGradDot2D(
                           simplexLatticeHash(layerSeed, i, j, 0, octave), x0, y0);
    }
    double t1 = 0.5 - x1 * x1 - y1 * y1;
    if (t1 > 0.0) {
        t1 *= t1;
        n += t1 * t1 * simplexGradDot2D(
                           simplexLatticeHash(layerSeed, i + i1, j + j1, 0, octave),
                           x1, y1);
    }
    double t2 = 0.5 - x2 * x2 - y2 * y2;
    if (t2 > 0.0) {
        t2 *= t2;
        n += t2 * t2 * simplexGradDot2D(
                           simplexLatticeHash(layerSeed, i + 1, j + 1, 0, octave),
                           x2, y2);
    }
    return 70.0 * n;
}

// Canonical 3D simplex noise [G]: scaled to ~[-1, 1] (constant 32).
inline double simplexNoise3D(double xin, double yin, double zin, std::uint64_t layerSeed,
                             std::uint32_t octave) noexcept {
    if (!std::isfinite(xin) || !std::isfinite(yin) || !std::isfinite(zin)) return 0.0;
    constexpr double kMaxLattice = 1.0e9;
    xin = std::clamp(xin, -kMaxLattice, kMaxLattice);
    yin = std::clamp(yin, -kMaxLattice, kMaxLattice);
    zin = std::clamp(zin, -kMaxLattice, kMaxLattice);

    constexpr double kF3 = 1.0 / 3.0;
    constexpr double kG3 = 1.0 / 6.0;

    const double s = (xin + yin + zin) * kF3;
    const double fi = std::floor(xin + s);
    const double fj = std::floor(yin + s);
    const double fk = std::floor(zin + s);
    const auto i = static_cast<std::int64_t>(fi);
    const auto j = static_cast<std::int64_t>(fj);
    const auto k = static_cast<std::int64_t>(fk);
    const double t = (fi + fj + fk) * kG3;
    const double x0 = xin - (fi - t);
    const double y0 = yin - (fj - t);
    const double z0 = zin - (fk - t);

    // Rank the simplex deltas to find the middle two corners.
    std::int64_t i1 = 0;
    std::int64_t j1 = 0;
    std::int64_t k1 = 0;
    std::int64_t i2 = 0;
    std::int64_t j2 = 0;
    std::int64_t k2 = 0;
    if (x0 >= y0) {
        if (y0 >= z0) {
            i1 = 1; j1 = 0; k1 = 0;
            i2 = 1; j2 = 1; k2 = 0;
        } else if (x0 >= z0) {
            i1 = 1; j1 = 0; k1 = 0;
            i2 = 1; j2 = 0; k2 = 1;
        } else {
            i1 = 0; j1 = 0; k1 = 1;
            i2 = 1; j2 = 0; k2 = 1;
        }
    } else {
        if (y0 < z0) {
            i1 = 0; j1 = 0; k1 = 1;
            i2 = 0; j2 = 1; k2 = 1;
        } else if (x0 < z0) {
            i1 = 0; j1 = 1; k1 = 0;
            i2 = 0; j2 = 1; k2 = 1;
        } else {
            i1 = 0; j1 = 1; k1 = 0;
            i2 = 1; j2 = 1; k2 = 0;
        }
    }

    const double x1 = x0 - static_cast<double>(i1) + kG3;
    const double y1 = y0 - static_cast<double>(j1) + kG3;
    const double z1 = z0 - static_cast<double>(k1) + kG3;
    const double x2 = x0 - static_cast<double>(i2) + 2.0 * kG3;
    const double y2 = y0 - static_cast<double>(j2) + 2.0 * kG3;
    const double z2 = z0 - static_cast<double>(k2) + 2.0 * kG3;
    const double x3 = x0 - 1.0 + 3.0 * kG3;
    const double y3 = y0 - 1.0 + 3.0 * kG3;
    const double z3 = z0 - 1.0 + 3.0 * kG3;

    double n = 0.0;
    double t0 = 0.5 - x0 * x0 - y0 * y0 - z0 * z0;
    if (t0 > 0.0) {
        t0 *= t0;
        n += t0 * t0 * simplexGradDot3D(
                           simplexLatticeHash(layerSeed, i, j, k, octave), x0, y0, z0);
    }
    double t1 = 0.5 - x1 * x1 - y1 * y1 - z1 * z1;
    if (t1 > 0.0) {
        t1 *= t1;
        n += t1 * t1 * simplexGradDot3D(
                           simplexLatticeHash(layerSeed, i + i1, j + j1, k + k1, octave),
                           x1, y1, z1);
    }
    double t2 = 0.5 - x2 * x2 - y2 * y2 - z2 * z2;
    if (t2 > 0.0) {
        t2 *= t2;
        n += t2 * t2 * simplexGradDot3D(
                           simplexLatticeHash(layerSeed, i + i2, j + j2, k + k2, octave),
                           x2, y2, z2);
    }
    double t3 = 0.5 - x3 * x3 - y3 * y3 - z3 * z3;
    if (t3 > 0.0) {
        t3 *= t3;
        n += t3 * t3 * simplexGradDot3D(
                           simplexLatticeHash(layerSeed, i + 1, j + 1, k + 1, octave),
                           x3, y3, z3);
    }
    return 32.0 * n;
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
            sum += amp * detail::simplexNoise3D(
                              std::cos(p.lon) * radial, std::sin(p.lon) * radial,
                              (p.lat + p.z) * radial, seed,
                              static_cast<std::uint32_t>(o));
            norm += amp;
            freq *= lacunarity;
            amp *= gain;
        }
        const double value = norm > 0.0 ? (sum / norm) : 0.0;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(SimplexNoisePlugin)

} // namespace riftfall::sgm::noise
