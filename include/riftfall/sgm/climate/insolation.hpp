#pragma once

// Climate/insolation — top-of-atmosphere solar flux (PORT of
// tools/planet-gen/planetgen/climate/insolation.py, Спека Г §7.1).
//
// Formulas (verbatim from the Python reference):
//   delta = asin(sin(tilt) * sin(lambda_s))                 declination
//   H0    = acos(clip(-tan(phi)*tan(delta), -1, 1))         sunrise hour angle
//   Sbar  = (S0/pi) * (H0 sin phi sin delta
//                      + cos phi cos delta sin H0)         daily mean flux
//   Eccentricity modulates S0 -> S0 / (1 - e cos lambda_s)^2.
//   Tidal lock: Sbar = S0 * max(0, cos(phi-phi0) * cos(lambda-lambda0)).
//
// Months are 12 equal 30-degree astronomical sectors of solar longitude from
// the equinox; the monthly mean averages SAMPLES_PER_MONTH=8 mid-sector
// points (equal sectors => equal month weights; exact time for a circular
// orbit). Annual mean is the mean of the 12 monthly means.
//
// [G] Decisions / gaps:
// - Vector-first flat arrays: lat/lon/cell fields are std::vector<double>
//   (N,); monthly fields are month-major 12*N (index m*N + cell). The raster
//   monthly_grid (12, ny, nx) is the zonal monthly field broadcast over
//   longitude; the cell path monthlyFluxCells returns the same 12*N layout.
// - The pole/delta=0 floating-point corner (-tan(phi)*tan(delta) can be NaN
//   in the reference when an infinite tangent meets zero) is guarded: NaN
//   cos(H0) is replaced by 0 before clipping, giving H0 = pi/2 (half-day),
//   mathematically correct for delta = 0. On this double build tan(+-pi/2)
//   is finite, so the guard is defensive and does not change finite results.
// - OrbitConfig variants (monthly_flux_cells_orbit / annual_*_orbit /
//   insolation_cells_orbit / insolation_mesh_orbit) are NOT ported: they
//   depend on planetgen.orbit.OrbitConfig (time-weighted months, longitude of
//   perihelion, month_boundaries_days/month_weights), a separate module
//   outside this header-only std-only port and outside the allowed file set.
//   The fixed-sector path with (tilt, s0, ecc) covers non-OrbitConfig callers;
//   the orbit time-weighted calendar is a documented follow-up.
// - insolation_mesh is not ported as a separate adapter: CellGraph already
//   carries center_lat_deg / center_lon_deg, so callers use insolationCells
//   (or monthlyFluxCells) directly on graph centers.
// - Deterministic: pure functions, no RNG, no global state; month/sample and
//   cell iteration follow fixed index order.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::climate::insolation {

// --- Constants (Python climate/insolation.py) ---
inline constexpr double S0_DEFAULT = 1361.0; // W/m^2, Earth solar constant [A]
inline constexpr int MONTH_COUNT = 12;
inline constexpr double SECTOR_DEG = 30.0;   // astronomical month width [A]
inline constexpr int SAMPLES_PER_MONTH = 8;  // intra-sector day samples [G]

namespace detail {

// Scalar daily mean from already-radian lat/delta and modulated flux.
inline double dailyMeanRad(double latRad, double deltaRad, double flux) {
    double cosH0 = -std::tan(latRad) * std::tan(deltaRad);
    if (std::isnan(cosH0)) cosH0 = 0.0; // pole delta=0: inf*0 -> NaN guard
    cosH0 = clampValue(cosH0, -1.0, 1.0);
    const double h0 = std::acos(cosH0);
    return (flux / kPi) *
           (h0 * std::sin(latRad) * std::sin(deltaRad) +
            std::cos(latRad) * std::cos(deltaRad) * std::sin(h0));
}

// Validate + return cell lat/lon (same 1-D length, non-empty, finite, lat in
// [-90,90]). Longitude range is intentionally not checked (matches Python:
// tidal formula is periodic in lon).
inline void checkCellLatLon(const std::vector<double>& latDeg,
                            const std::vector<double>& lonDeg) {
    const int n = static_cast<int>(latDeg.size());
    if (n == 0) {
        throw std::invalid_argument("lat_deg/lon_deg: empty cell array");
    }
    if (static_cast<int>(lonDeg.size()) != n) {
        throw std::invalid_argument(
            "lat_deg/lon_deg: expected equal-length (N,) arrays");
    }
    double latMin = latDeg[0];
    double latMax = latDeg[0];
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const double la = latDeg[si];
        const double lo = lonDeg[si];
        if (!isFinite(la) || !isFinite(lo)) {
            throw std::invalid_argument("lat_deg/lon_deg: contains NaN/inf");
        }
        latMin = std::min(latMin, la);
        latMax = std::max(latMax, la);
    }
    if (latMin < -90.0 || latMax > 90.0) {
        throw std::invalid_argument("lat_deg: latitudes outside [-90, 90]");
    }
}

} // namespace detail

// Daily mean flux at latitude phi (deg) and solar longitude lambda_s (deg),
// with axial tilt, solar constant and eccentricity.
inline double dailyMeanFlux(double latDeg, double solarLonDeg, double tiltDeg,
                            double s0 = S0_DEFAULT, double ecc = 0.0) {
    const double lat = latDeg * kDegToRad;
    const double tiltRad = tiltDeg * kDegToRad;
    const double solarRad = solarLonDeg * kDegToRad;
    const double delta = std::asin(std::sin(tiltRad) * std::sin(solarRad));
    const double cosLon = std::cos(solarRad);
    const double denom = 1.0 - ecc * cosLon;
    const double flux = s0 / (denom * denom);
    return detail::dailyMeanRad(lat, delta, flux);
}

// Monthly mean flux by latitude. Returns 12*ny flat, month-major
// (out[m*ny + j]); zonal (independent of longitude) outside tidal lock.
inline std::vector<double> monthlyMeanFlux(
    const std::vector<double>& latDeg, double tiltDeg,
    double s0 = S0_DEFAULT, double ecc = 0.0,
    int samplesPerMonth = SAMPLES_PER_MONTH) {
    const int ny = static_cast<int>(latDeg.size());
    const double obl = std::sin(tiltDeg * kDegToRad);
    const double sectorRad = SECTOR_DEG * kDegToRad;

    std::vector<double> latRad(static_cast<std::size_t>(ny), 0.0);
    for (int j = 0; j < ny; ++j) {
        latRad[static_cast<std::size_t>(j)] =
            latDeg[static_cast<std::size_t>(j)] * kDegToRad;
    }

    std::vector<double> out(
        static_cast<std::size_t>(MONTH_COUNT) * static_cast<std::size_t>(ny),
        0.0);
    const double k = static_cast<double>(samplesPerMonth);

    for (int m = 0; m < MONTH_COUNT; ++m) {
        const double startLon = static_cast<double>(m) * sectorRad;
        for (int j = 0; j < ny; ++j) {
            const std::size_t si = static_cast<std::size_t>(j);
            double sum = 0.0;
            for (int s = 0; s < samplesPerMonth; ++s) {
                const double frac =
                    (static_cast<double>(s) + 0.5) / k;
                const double lon = startLon + sectorRad * frac;
                const double delta = std::asin(obl * std::sin(lon));
                const double denom = 1.0 - ecc * std::cos(lon);
                const double flux = s0 / (denom * denom);
                sum += detail::dailyMeanRad(latRad[si], delta, flux);
            }
            const std::size_t idx =
                static_cast<std::size_t>(m) * static_cast<std::size_t>(ny) + si;
            out[idx] = sum / k;
        }
    }
    return out;
}

// Annual mean flux by latitude (mean of the 12 monthly means), shape (ny,).
inline std::vector<double> annualMeanFlux(
    const std::vector<double>& latDeg, double tiltDeg,
    double s0 = S0_DEFAULT, double ecc = 0.0) {
    const int ny = static_cast<int>(latDeg.size());
    const std::vector<double> monthly =
        monthlyMeanFlux(latDeg, tiltDeg, s0, ecc);
    std::vector<double> annual(static_cast<std::size_t>(ny), 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int j = 0; j < ny; ++j) {
            const std::size_t si = static_cast<std::size_t>(j);
            annual[si] += monthly[static_cast<std::size_t>(m) *
                                     static_cast<std::size_t>(ny) +
                                 si];
        }
    }
    for (int j = 0; j < ny; ++j) {
        annual[static_cast<std::size_t>(j)] /=
            static_cast<double>(MONTH_COUNT);
    }
    return annual;
}

// Tidal-locked illumination at cell centers:
// S0 * max(0, cos(phi-phi0) * cos(lambda-lambda0)), shape (N,).
inline std::vector<double> tidalLockedCells(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    double phi0Deg = 0.0, double lam0Deg = 0.0,
    double s0 = S0_DEFAULT) {
    detail::checkCellLatLon(latDeg, lonDeg);
    const int n = static_cast<int>(latDeg.size());
    const double phi0 = phi0Deg * kDegToRad;
    const double lam0 = lam0Deg * kDegToRad;
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        const double phi = latDeg[si] * kDegToRad;
        const double lam = lonDeg[si] * kDegToRad;
        const double cosDphi = std::cos(phi - phi0);
        const double cosDlam = std::cos(lam - lam0);
        const double prod = cosDphi * cosDlam;
        out[si] = s0 * std::max(0.0, prod);
    }
    return out;
}

// Tidal-locked illumination on a full lat x lon raster (outer product of the
// latitude and longitude vectors), shape ny*nx row-major (j = lat row,
// i = lon col). Mirrors Python tidal_locked_grid. The reference performs no
// cell-coordinate validation here (pure broadcast), so none is added.
inline std::vector<double> tidalLockedGrid(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    double phi0Deg = 0.0, double lam0Deg = 0.0,
    double s0 = S0_DEFAULT) {
    const int ny = static_cast<int>(latDeg.size());
    const int nx = static_cast<int>(lonDeg.size());
    const double phi0 = phi0Deg * kDegToRad;
    const double lam0 = lam0Deg * kDegToRad;
    std::vector<double> out(
        static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx), 0.0);
    for (int j = 0; j < ny; ++j) {
        const double phi =
            latDeg[static_cast<std::size_t>(j)] * kDegToRad;
        const double cosDphi = std::cos(phi - phi0);
        for (int i = 0; i < nx; ++i) {
            const double lam =
                lonDeg[static_cast<std::size_t>(i)] * kDegToRad;
            const double cosDlam = std::cos(lam - lam0);
            const double prod = cosDphi * cosDlam;
            out[static_cast<std::size_t>(j * nx + i)] =
                s0 * std::max(0.0, prod);
        }
    }
    return out;
}

// Monthly mean flux by cell, shape 12*N month-major. Without tidal lock this
// is the zonal calculation at each center latitude (lon ignored); with
// tidal_lock the permanent substellar illumination is repeated all 12 months.
inline std::vector<double> monthlyFluxCells(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    double tiltDeg, double s0 = S0_DEFAULT, double ecc = 0.0,
    bool tidalLock = false, double phi0Deg = 0.0, double lam0Deg = 0.0,
    int samplesPerMonth = SAMPLES_PER_MONTH) {
    detail::checkCellLatLon(latDeg, lonDeg);
    const int n = static_cast<int>(latDeg.size());
    if (tidalLock) {
        const std::vector<double> annual =
            tidalLockedCells(latDeg, lonDeg, phi0Deg, lam0Deg, s0);
        std::vector<double> out(
            static_cast<std::size_t>(MONTH_COUNT) *
                static_cast<std::size_t>(n),
            0.0);
        for (int m = 0; m < MONTH_COUNT; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                out[static_cast<std::size_t>(m) *
                        static_cast<std::size_t>(n) +
                    si] = annual[si];
            }
        }
        return out;
    }
    return monthlyMeanFlux(latDeg, tiltDeg, s0, ecc, samplesPerMonth);
}

// Annual mean flux by cell (mean of 12 months), shape (N,).
inline std::vector<double> annualFluxCells(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    double tiltDeg, double s0 = S0_DEFAULT, double ecc = 0.0,
    bool tidalLock = false, double phi0Deg = 0.0, double lam0Deg = 0.0,
    int samplesPerMonth = SAMPLES_PER_MONTH) {
    const int n = static_cast<int>(latDeg.size());
    const std::vector<double> monthly = monthlyFluxCells(
        latDeg, lonDeg, tiltDeg, s0, ecc, tidalLock, phi0Deg, lam0Deg,
        samplesPerMonth);
    std::vector<double> annual(static_cast<std::size_t>(n), 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            annual[si] += monthly[static_cast<std::size_t>(m) *
                                      static_cast<std::size_t>(n) +
                                  si];
        }
    }
    for (int i = 0; i < n; ++i) {
        annual[static_cast<std::size_t>(i)] /=
            static_cast<double>(MONTH_COUNT);
    }
    return annual;
}

// INSOLATION stage by cells: annual (N,) and monthly (12*N).
struct InsolationCellsResult {
    std::vector<double> annual;
    std::vector<double> monthly;
};

inline InsolationCellsResult insolationCells(
    const std::vector<double>& latDeg,
    const std::vector<double>& lonDeg,
    double tiltDeg, double s0 = S0_DEFAULT, double ecc = 0.0,
    bool tidalLock = false, double phi0Deg = 0.0, double lam0Deg = 0.0,
    int samplesPerMonth = SAMPLES_PER_MONTH) {
    const int n = static_cast<int>(latDeg.size());
    InsolationCellsResult res;
    res.monthly = monthlyFluxCells(
        latDeg, lonDeg, tiltDeg, s0, ecc, tidalLock, phi0Deg, lam0Deg,
        samplesPerMonth);
    res.annual.assign(static_cast<std::size_t>(n), 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t si = static_cast<std::size_t>(i);
            res.annual[si] += res.monthly[static_cast<std::size_t>(m) *
                                              static_cast<std::size_t>(n) +
                                          si];
        }
    }
    for (int i = 0; i < n; ++i) {
        res.annual[static_cast<std::size_t>(i)] /=
            static_cast<double>(MONTH_COUNT);
    }
    return res;
}

// Area-weighted (cos phi) mean of a zonal field (one value per latitude).
inline double areaMeanZonal(const std::vector<double>& zonal,
                            const std::vector<double>& latDeg) {
    const int ny = static_cast<int>(latDeg.size());
    if (static_cast<int>(zonal.size()) != ny) {
        throw std::invalid_argument("areaMeanZonal: zonal/lat size mismatch");
    }
    double totalWeight = 0.0;
    double numerator = 0.0;
    for (int j = 0; j < ny; ++j) {
        const std::size_t si = static_cast<std::size_t>(j);
        const double w = std::cos(latDeg[si] * kDegToRad);
        totalWeight += w;
        numerator += zonal[si] * w;
    }
    if (totalWeight <= 0.0) {
        throw std::invalid_argument(
            "areaMeanZonal: sum of cos(lat) weights is zero (degenerate grid)");
    }
    return numerator / totalWeight;
}

// Area-weighted (cos phi) mean of a full flat ny*nx grid.
inline double areaMeanGrid(const std::vector<double>& grid,
                           const std::vector<double>& latDeg,
                           int ny, int nx) {
    const int n = ny * nx;
    if (ny <= 0 || nx <= 0) {
        throw std::invalid_argument("areaMeanGrid: ny/nx must be > 0");
    }
    if (static_cast<int>(grid.size()) != n) {
        throw std::invalid_argument("areaMeanGrid: grid size != ny*nx");
    }
    if (static_cast<int>(latDeg.size()) != ny) {
        throw std::invalid_argument("areaMeanGrid: lat size != ny");
    }
    double totalWeight = 0.0;
    double numerator = 0.0;
    for (int j = 0; j < ny; ++j) {
        const double w =
            std::cos(latDeg[static_cast<std::size_t>(j)] * kDegToRad);
        for (int i = 0; i < nx; ++i) {
            const std::size_t idx =
                static_cast<std::size_t>(j * nx + i);
            totalWeight += w;
            numerator += grid[idx] * w;
        }
    }
    if (totalWeight <= 0.0) {
        throw std::invalid_argument(
            "areaMeanGrid: sum of cos(lat) weights is zero (degenerate grid)");
    }
    return numerator / totalWeight;
}

} // namespace riftfall::sgm::climate::insolation
