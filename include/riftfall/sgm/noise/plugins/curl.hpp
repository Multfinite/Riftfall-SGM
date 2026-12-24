#pragma once

// Deterministic std-only curl domain-warp plugin (spec v2.0 §6.2 builtin
// `curl`, DomainWarpOnly; §6.3 curl_warp; §6.6 domain_warp; §6.7 rules 8-9).
//
// Stage contract (§6.2 / §6.7 rules 8-9):
//   allowed_stages() == core::StageMask::DomainWarpOnly
//   -> contains_warp() == true  (accepted in `domain_warp`)
//   -> contains(Bake) == false, contains(Runtime) == false (rejected in `layers`)
//
// Parameter schema (§6.3 curl_warp):
//   { frequency: 0.005, amplitude: 50.0 }
//   frequency: finite > 0, default 0.005
//   amplitude: finite (sign/magnitude unrestricted), default 50.0
//
// evaluate() contract [G]: NoisePlugin::evaluate returns a scalar, so this
// plugin evaluates a deterministic dimensionless curl stream-function
// potential psi at (lon, lat, z) scaled by `frequency`:
//   - a single-octave 3D gradient noise (hash-lattice gradients from
//     fnv1a64(domain) + splitmix64, quintic fade, trilinear lerp) with the
//     curl-specific domain separator, normalized to [-1, 1];
//   - cylindrical embedding, so psi is 2*pi-periodic and continuous across
//     the lon seam (Fix-R4 M2; spec §2 cylinder):
//       x = cos(lon) * frequency
//       y = sin(lon) * frequency
//       z_axial = (lat + z) * frequency
//     i.e. lon wraps around a circle of radius `frequency` (arc length
//     matches the old lon*frequency scale), lat is the axial coordinate and
//     the auxiliary height z is folded additively into that axial
//     coordinate (both keep the previous *frequency scale);
//   - finite float in [-1, 1]; non-finite lon/lat/z coordinates return 0.0f.
// The curl displacement vector (e.g. perpendicular gradient of psi) and the
// application of `amplitude` (displacement scale in coordinate units) are the
// domain_warp evaluator's responsibility (W6, [G]). `amplitude` is validated
// here but does NOT change evaluate()'s bounded scalar potential, so a large
// amplitude can never push evaluate() out of its range.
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

struct CurlParams : NoiseParams {
    double frequency = 0.005;  // warp field cycles per coordinate unit (> 0)
    double amplitude = 50.0;   // warp displacement scale (coordinate units), finite
};

namespace detail {

inline constexpr double kCurlDefaultFrequency = 0.005;
inline constexpr double kCurlDefaultAmplitude = 50.0;
inline constexpr double kCurlMaxLattice = 1.0e9;

inline std::uint64_t curlMix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

inline std::uint64_t curlLatticeHash(std::uint64_t layerSeed, std::int64_t ix,
                                     std::int64_t iy, std::int64_t iz,
                                     std::uint32_t component) noexcept {
    constexpr std::string_view kDomainStr = "riftfall::sgm::noise::curl";
    constexpr std::uint64_t kDomain = fnv1a64(kDomainStr.data(), kDomainStr.size());
    std::uint64_t h = curlMix64(kDomain ^ layerSeed);
    h = curlMix64(h ^ (static_cast<std::uint64_t>(ix) * 0x9E3779B97F4A7C15ULL));
    h = curlMix64(h ^ (static_cast<std::uint64_t>(iy) * 0xC2B2AE3D27D4EB4FULL));
    h = curlMix64(h ^ (static_cast<std::uint64_t>(iz) * 0x165667B19E3779F9ULL));
    h = curlMix64(h ^ (static_cast<std::uint64_t>(component) + 0x9E3779B97F4A7C15ULL));
    return h;
}

inline double curlGradDot(std::uint64_t h, double dx, double dy, double dz) noexcept {
    constexpr std::array<std::array<double, 3>, 12> kGrads{{
        {{1.0, 1.0, 0.0}},  {{-1.0, 1.0, 0.0}}, {{1.0, -1.0, 0.0}}, {{-1.0, -1.0, 0.0}},
        {{1.0, 0.0, 1.0}},  {{-1.0, 0.0, 1.0}}, {{1.0, 0.0, -1.0}}, {{-1.0, 0.0, -1.0}},
        {{0.0, 1.0, 1.0}},  {{0.0, -1.0, 1.0}}, {{0.0, 1.0, -1.0}}, {{0.0, -1.0, -1.0}}
    }};
    const auto& g = kGrads[static_cast<std::size_t>(h % kGrads.size())];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

inline double curlFade(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

inline double curlLerp(double a, double b, double t) noexcept {
    return a + t * (b - a);
}

inline double curlPotential3D(double x, double y, double z,
                              std::uint64_t layerSeed) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0.0;
    x = std::clamp(x, -kCurlMaxLattice, kCurlMaxLattice);
    y = std::clamp(y, -kCurlMaxLattice, kCurlMaxLattice);
    z = std::clamp(z, -kCurlMaxLattice, kCurlMaxLattice);

    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const double fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double tx = x - fx;
    const double ty = y - fy;
    const double tz = z - fz;
    const double u = curlFade(tx);
    const double v = curlFade(ty);
    const double w = curlFade(tz);

    const double c000 = curlGradDot(curlLatticeHash(layerSeed, ix, iy, iz, 0), tx, ty, tz);
    const double c100 = curlGradDot(curlLatticeHash(layerSeed, ix + 1, iy, iz, 0), tx - 1.0, ty, tz);
    const double c010 = curlGradDot(curlLatticeHash(layerSeed, ix, iy + 1, iz, 0), tx, ty - 1.0, tz);
    const double c110 = curlGradDot(curlLatticeHash(layerSeed, ix + 1, iy + 1, iz, 0), tx - 1.0, ty - 1.0, tz);
    const double c001 = curlGradDot(curlLatticeHash(layerSeed, ix, iy, iz + 1, 0), tx, ty, tz - 1.0);
    const double c101 = curlGradDot(curlLatticeHash(layerSeed, ix + 1, iy, iz + 1, 0), tx - 1.0, ty, tz - 1.0);
    const double c011 = curlGradDot(curlLatticeHash(layerSeed, ix, iy + 1, iz + 1, 0), tx, ty - 1.0, tz - 1.0);
    const double c111 = curlGradDot(curlLatticeHash(layerSeed, ix + 1, iy + 1, iz + 1, 0), tx - 1.0, ty - 1.0, tz - 1.0);

    const double x00 = curlLerp(c000, c100, u);
    const double x10 = curlLerp(c010, c110, u);
    const double x01 = curlLerp(c001, c101, u);
    const double x11 = curlLerp(c011, c111, u);
    return curlLerp(curlLerp(x00, x10, v), curlLerp(x01, x11, v), w);
}

} // namespace detail

class CurlNoisePlugin final : public NoisePlugin {
public:
    std::string_view id() const noexcept override { return "curl"; }

    core::StageMask allowed_stages() const noexcept override {
        return core::StageMask::DomainWarpOnly;
    }

    // Honest stub until the yaml-cpp adapter (C1/B1) lands.
    core::Result<ParamsPtr> parse_params(const YAML::Node&) const override {
        return core::Result<ParamsPtr>::failure(
            "parse_params requires yaml-cpp adapter (C1/B1)");
    }

    core::Result<void> validate(const Params& params) const override {
        const auto* cp = dynamic_cast<const CurlParams*>(&params);
        if (cp == nullptr) {
            return core::Result<void>::failure(
                "curl: params type mismatch (expected CurlParams)");
        }
        if (!std::isfinite(cp->frequency) || !(cp->frequency > 0.0)) {
            return core::Result<void>::failure(
                "curl: frequency must be finite and > 0");
        }
        if (!std::isfinite(cp->amplitude)) {
            return core::Result<void>::failure(
                "curl: amplitude must be finite");
        }
        return core::Result<void>::success();
    }

    ParamsPtr default_params() const override {
        return std::make_unique<CurlParams>();
    }

    // Range contract [G]: finite float in [-1, 1] stream-function potential;
    // non-finite coord -> 0.0f. `amplitude` is applied by W6 domain_warp.
    float evaluate(const Params& params, const core::CylCoord& p,
                   std::uint64_t seed,
                   const OrientationProvider& /*orientation*/) const override {
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) || !std::isfinite(p.z))
            return 0.0f;
        const auto* cp = dynamic_cast<const CurlParams*>(&params);
        const double frequency =
            (cp && std::isfinite(cp->frequency) && cp->frequency > 0.0)
                ? cp->frequency : detail::kCurlDefaultFrequency;
        // Cylindrical embedding: periodic in lon (2*pi), lat axial, z aux.
        const double psi = detail::curlPotential3D(
            std::cos(p.lon) * frequency, std::sin(p.lon) * frequency,
            (p.lat + p.z) * frequency, seed);
        const double value = psi * 0.5;
        if (!std::isfinite(value)) return 0.0f;
        return static_cast<float>(std::clamp(value, -1.0, 1.0));
    }
};

REGISTER_NOISE_PLUGIN(CurlNoisePlugin)

} // namespace riftfall::sgm::noise
