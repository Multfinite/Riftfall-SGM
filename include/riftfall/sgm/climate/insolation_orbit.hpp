#pragma once

// Climate/insolation_orbit - orbit-aware insolation on cell graphs (PORT of
// tools/planet-gen/planetgen/climate/insolation.py orbit block:
// monthly_flux_cells_orbit / annual_flux_cells_orbit /
// insolation_cells_orbit / insolation_mesh_orbit).
//
// Uses OrbitConfig (time-weighted equal-time months, Kepler eccentricity,
// obliquity, longitude of perihelion) instead of the fixed-sector (tilt,s0,ecc)
// path in insolation.hpp. When tidal_lock is true the permanent substellar
// illumination is used (S0 = orbit.solarConstantWm2) repeated for all 12 months,
// identical to the fixed-sector tidal_lock branch.
//
// [G] Decisions / gaps:
// - C++ std-only header-only inline port; does not modify insolation.hpp.
// - month-major flat 12*N layout (index m*N + i), matching insolation.hpp.
// - insolation_mesh_orbit accepts a CellGraph (climate vector-first mesh seam)
//   and reads center_lat_deg/center_lon_deg; this is the C++ equivalent of the
//   Python mesh_center_latlon(mesh) adapter.
// - Returns OrbitInsolationCellsResult with month_boundaries_days/month_weights
//   sourced from the OrbitConfig (Python returns a dict with those keys).
// - Validation (lat/lon shape/finite/range) delegated to insolation::detail::
//   checkCellLatLon; orbit/config validation delegated to OrbitConfig.
// - Deterministic: pure functions, no RNG, no global state.

#include "riftfall/sgm/climate/insolation.hpp"
#include "riftfall/sgm/climate/orbit.hpp"

#include <cstddef>
#include <vector>

namespace riftfall::sgm::climate::insolation {

struct OrbitInsolationCellsResult {
    std::vector<double> annual;              // (N)
    std::vector<double> monthly;             // (12*N), month-major
    std::vector<double> monthBoundariesDays; // (13)
    std::vector<double> monthWeights;        // (12)
};

inline std::vector<double> monthlyFluxCellsOrbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    detail::checkCellLatLon(latDeg, lonDeg);
    const int n = static_cast<int>(latDeg.size());
    if (tidalLock) {
        const std::vector<double> annual =
            tidalLockedCells(latDeg, lonDeg, phi0Deg, lam0Deg,
                             orbit.solarConstantWm2);
        std::vector<double> out(
            static_cast<std::size_t>(MONTH_COUNT) * static_cast<std::size_t>(n),
            0.0);
        for (int m = 0; m < MONTH_COUNT; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                out[static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + si] =
                    annual[si];
            }
        }
        return out;
    }
    return orbit.monthlyMeanFlux(latDeg, samplesPerMonth);
}
inline std::vector<double> monthly_flux_cells_orbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    return monthlyFluxCellsOrbit(latDeg, lonDeg, orbit, tidalLock, phi0Deg, lam0Deg,
                                 samplesPerMonth);
}

inline std::vector<double> annualFluxCellsOrbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    const int n = static_cast<int>(latDeg.size());
    const std::vector<double> monthly = monthlyFluxCellsOrbit(
        latDeg, lonDeg, orbit, tidalLock, phi0Deg, lam0Deg, samplesPerMonth);
    std::vector<double> annual(static_cast<std::size_t>(n), 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            annual[si] += monthly[static_cast<std::size_t>(m) *
                                      static_cast<std::size_t>(n) +
                                  si];
        }
    }
    const double invM = 1.0 / static_cast<double>(MONTH_COUNT);
    for (int i = 0; i < n; ++i) {
        annual[static_cast<std::size_t>(i)] *= invM;
    }
    return annual;
}
inline std::vector<double> annual_flux_cells_orbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    return annualFluxCellsOrbit(latDeg, lonDeg, orbit, tidalLock, phi0Deg, lam0Deg,
                                samplesPerMonth);
}

inline OrbitInsolationCellsResult insolationCellsOrbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    const int n = static_cast<int>(latDeg.size());
    OrbitInsolationCellsResult res;
    res.monthly = monthlyFluxCellsOrbit(latDeg, lonDeg, orbit, tidalLock, phi0Deg,
                                        lam0Deg, samplesPerMonth);
    res.annual.assign(static_cast<std::size_t>(n), 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            res.annual[si] += res.monthly[static_cast<std::size_t>(m) *
                                              static_cast<std::size_t>(n) +
                                          si];
        }
    }
    const double invM = 1.0 / static_cast<double>(MONTH_COUNT);
    for (int i = 0; i < n; ++i) {
        res.annual[static_cast<std::size_t>(i)] *= invM;
    }
    res.monthBoundariesDays = orbit.monthBoundariesDays();
    res.monthWeights = orbit.monthWeights();
    return res;
}
inline OrbitInsolationCellsResult insolation_cells_orbit(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    return insolationCellsOrbit(latDeg, lonDeg, orbit, tidalLock, phi0Deg, lam0Deg,
                                samplesPerMonth);
}

// Mesh adapter: reads cell center lat/lon from a CellGraph (C++ equivalent of
// Python sampling.mesh_center_latlon(mesh)). Accepts CellGraph (the climate
// vector-first mesh seam) — convenient and consistent with climate/* callers.
inline OrbitInsolationCellsResult insolationMeshOrbit(
    const CellGraph& graph,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    const int n = graph.nCells();
    if (n == 0) {
        throw std::invalid_argument("mesh: cell list is empty");
    }
    if (static_cast<int>(graph.center_lat_deg.size()) != n ||
        static_cast<int>(graph.center_lon_deg.size()) != n) {
        throw std::invalid_argument(
            "mesh: center_lat/center_lon arrays must have length n_cells");
    }
    std::vector<double> lat(static_cast<std::size_t>(n), 0.0);
    std::vector<double> lon(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        lat[si] = graph.center_lat_deg[si];
        lon[si] = graph.center_lon_deg[si];
    }
    return insolationCellsOrbit(lat, lon, orbit, tidalLock, phi0Deg, lam0Deg,
                                samplesPerMonth);
}
inline OrbitInsolationCellsResult insolation_mesh_orbit(
    const CellGraph& graph,
    const OrbitConfig& orbit,
    bool tidalLock = false,
    double phi0Deg = 0.0,
    double lam0Deg = 0.0,
    int samplesPerMonth = 8) {
    return insolationMeshOrbit(graph, orbit, tidalLock, phi0Deg, lam0Deg,
                               samplesPerMonth);
}

} // namespace riftfall::sgm::climate::insolation
