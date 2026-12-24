#pragma once

// Core cylindrical coordinate for the vector-first generator (spec v2.0,
// Appendix A / §4.1 / §4.3 / §5, invariant B5).
//
// Cylinder topology CYLINDER_ANTIPODAL_1B: every operation is periodic in
// longitude. Angles are radians:
//   lon in [0, 2*pi)  - periodic; wrap() normalizes modulo 2*pi
//   lat in [-pi/2, pi/2] - NOT periodic; wrap() clamps out-of-range values
//   z - auxiliary value (height / elevation); not part of the cylindrical
//       metric, so distanceTo() ignores it and antipode() carries it unchanged.
//
// Decision [G] (documented, not a spec verbatim): out-of-range lat is clamped
// to the poles rather than wrapped, because latitude has no periodic meaning on
// a cylinder; antipode() keeps z unchanged because z is auxiliary.

#include <cmath>
#include <cstdint>
#include <numbers>

namespace riftfall::sgm::core {

inline constexpr double kPi = std::numbers::pi;
inline constexpr double kHalfPi = 0.5 * std::numbers::pi;
inline constexpr double kTwoPi = 2.0 * std::numbers::pi;

// Periodic longitude normalization into [0, 2*pi).
// NaN/Inf are returned unchanged (no recovery is defined for non-finite input).
// Idempotent: wrapLon(wrapLon(x)) == wrapLon(x) for finite x.
inline double wrapLon(double lon) noexcept {
    if (!std::isfinite(lon)) return lon;
    lon = std::fmod(lon, kTwoPi);
    if (lon < 0.0) lon += kTwoPi;
    // Guard against rounding up to exactly 2*pi (e.g. -1e-20 + 2*pi).
    if (lon >= kTwoPi) lon = 0.0;
    // Normalize -0.0 to +0.0 so wrapped output is canonical.
    if (lon == 0.0) lon = 0.0;
    return lon;
}

// Clamp latitude into [-pi/2, pi/2]. NaN propagates unchanged.
inline double clampLat(double lat) noexcept {
    if (lat > kHalfPi) return kHalfPi;
    if (lat < -kHalfPi) return -kHalfPi;
    return lat;
}

struct CylCoord {
    double lon = 0.0;  // radians, canonical range [0, 2*pi) after wrap()
    double lat = 0.0;  // radians, canonical range [-pi/2, pi/2] after wrap()
    double z = 0.0;    // auxiliary (height/elevation), not in cylindrical metric

    // Normalize lon into [0, 2*pi) and clamp lat into [-pi/2, pi/2].
    // z is untouched. Invariant B5 (lon in [0, 2*pi)) holds after this call.
    void wrap() noexcept {
        lon = wrapLon(lon);
        lat = clampLat(lat);
    }

    // Antipodal point on the cylinder: lon + pi (wrapped into [0, 2*pi)),
    // lat negated (with the same clamping normalization). z is carried
    // unchanged [G]: z is auxiliary and is not part of the cylinder metric.
    // The result is already normalized; antipode().antipode() == *this
    // up to floating-point rounding for finite inputs.
    CylCoord antipode() const noexcept {
        CylCoord r;
        r.lon = wrapLon(lon + kPi);
        r.lat = -clampLat(lat);
        r.z = z;
        return r;
    }

    // Cylindrical metric (spec §5):
    //   sqrt(dlon^2 + dlat^2), dlon = min(|lon1-lon2|, 2*pi - |lon1-lon2|)
    // Longitude differences are reduced modulo 2*pi, so the result is
    // invariant to adding any multiple of 2*pi to either longitude and
    // symmetric: a.distanceTo(b) == b.distanceTo(a). z is not included.
    double distanceTo(const CylCoord& o) const noexcept {
        const double raw = std::fmod(std::abs(o.lon - lon), kTwoPi);
        const double dlon = raw > kPi ? kTwoPi - raw : raw;
        const double dlat = std::abs(o.lat - lat);
        return std::sqrt(dlon * dlon + dlat * dlat);
    }

    // Convenience constructor from degrees. Longitude is wrapped and latitude
    // is clamped, so the returned coordinate is already canonical.
    static CylCoord fromDegrees(double lonDeg, double latDeg, double zAux = 0.0) noexcept {
        CylCoord r;
        r.lon = wrapLon(lonDeg * (kPi / 180.0));
        r.lat = clampLat(latDeg * (kPi / 180.0));
        r.z = zAux;
        return r;
    }
};

} // namespace riftfall::sgm::core
