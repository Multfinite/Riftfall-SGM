#pragma once

// Shared climate constants + minimal cell-graph view (W28, lead inline
// HYAI-DEL-01: only the common type seam, all algorithms are delegated).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. The vector-first climate stack
// (climate/*, vector_regions/*) works on plain typed arrays and a minimal
// GraphView; the DomainGraph -> CellGraph conversion lives in
// vector_regions/domain_graph.hpp.
//
// Units: coordinates in cell/domain structs follow the Python reference
// (climate/* uses degrees for lon/lat; trig functions convert to radians).
// The existing tectonic/TIN core (`core/cyl_coord.hpp`) uses radians; these
// subsystems are separate and never mix radian/degree values silently.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace riftfall::sgm::climate {

inline constexpr double kPi = std::numbers::pi;
inline constexpr double kTwoPi = 2.0 * std::numbers::pi;
inline constexpr double kEarthRadiusM = 6'371'000.0;
inline constexpr double kDegToRad = kPi / 180.0;
inline constexpr double kRadToDeg = 180.0 / kPi;

inline bool isFinite(double x) noexcept { return std::isfinite(x); }

inline double clampValue(double x, double lo, double hi) noexcept {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

// Wrap longitude in degrees into [-180, 180).
inline double wrapLonDeg(double lon) noexcept {
    if (!std::isfinite(lon)) return lon;
    double w = std::fmod(lon + 180.0, 360.0);
    if (w < 0.0) w += 360.0;
    double out = w - 180.0;
    if (out >= 180.0) out -= 360.0;
    return out;
}

// Minimal finite-volume cell graph used by climate/solver, climate/wind,
// climate/ocean and vector_regions wrappers. It mirrors the attributes the
// Python reference reads from Mesh/DomainGraph (cells + edges).
struct CellGraph {
    double radius_m = kEarthRadiusM;
    std::vector<double> area_m2;          // n cells
    std::vector<double> center_lon_deg;   // n cells
    std::vector<double> center_lat_deg;   // n cells
    std::vector<int> edge_a;              // n_edges, a < b canonical
    std::vector<int> edge_b;              // n_edges
    std::vector<double> edge_length_m;    // n_edges (centroid distance)
    std::vector<double> edge_shared_m;    // n_edges (shared boundary length)
    std::vector<std::vector<int>> neighbors; // optional (n), sorted unique

    int nCells() const noexcept { return static_cast<int>(area_m2.size()); }
    int nEdges() const noexcept { return static_cast<int>(edge_a.size()); }
};

// Deterministic area-weighted spherical centroid helper: given lon/lat in
// degrees and weights, returns normalized unit xyz. Used by geometry helpers.
struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline Vec3 lonLatToXyz(double lon_deg, double lat_deg) noexcept {
    const double lon = lon_deg * kDegToRad;
    const double lat = lat_deg * kDegToRad;
    const double cl = std::cos(lat);
    return Vec3{cl * std::cos(lon), cl * std::sin(lon), std::sin(lat)};
}

inline double haversineM(double lon1_deg, double lat1_deg, double lon2_deg,
                         double lat2_deg, double radius_m) noexcept {
    const double p1 = lat1_deg * kDegToRad;
    const double p2 = lat2_deg * kDegToRad;
    const double dphi = (lat2_deg - lat1_deg) * kDegToRad;
    const double dl = (lon2_deg - lon1_deg) * kDegToRad;
    const double a = std::sin(dphi * 0.5) * std::sin(dphi * 0.5) +
                     std::cos(p1) * std::cos(p2) * std::sin(dl * 0.5) * std::sin(dl * 0.5);
    return 2.0 * radius_m * std::asin(std::min(1.0, std::sqrt(a)));
}

} // namespace riftfall::sgm::climate
