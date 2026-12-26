#pragma once

// W28c: PORT of tools/planet-gen/planetgen/climate/sampling.py to C++20.
//
// Raster input sampling onto polygonal cell centres (CellGraph, see
// climate/common.hpp). Raster convention matches the Python reference:
//   - raster is a regular grid of cell centres (ny, nx), row 0 = north,
//     lat centres strictly decreasing, lon centres strictly increasing with
//     span < 360 deg (longitude wraps around the seam);
//   - defaults: lat[j] = 90 - (j + 0.5) * 180 / ny,
//               lon[i] = -180 + (i + 0.5) * 360 / nx;
//   - nearest: midpoint boundaries, tie -> smaller row/column index, seam
//     tie -> column 0; latitude clamped to [-90, 90] before lookup;
//   - bilinear: four-cell bilinear interpolation with longitude wrap, pole
//     clamp (no extrapolation), constant field reproduced exactly;
//   - water mask: values must be exactly 0/1, nearest-neighbour, uint8 result
//     {0, 1}; optional lake overlays (ci, cj) = (column, row) set to 1
//     before sampling;
//   - inverseCheck: compare sampled values against raster at control points
//     (default: mesh cell centres), assigning a cell by nearest centre or a
//     caller-supplied lookup; report max/mean/RMS/relative error and match
//     counts;
//   - conservationReport: mesh (area-weighted) vs raster (lat-lon cell area
//     weighted) mean comparison.
//
// [G] simplifications vs Python:
//   - Python raises ValueError; C++ throws std::invalid_argument.
//   - Raster is a double-valued row-major struct (ny * nx). nearest sampling
//     therefore returns double (Python preserves the input dtype; the C++
//     contract uses double rasters and uint8 for the water mask). Boolean /
//     integer inputs are represented as 0.0 / 1.0 doubles.
//   - scalar/vector lat/lon broadcasting is provided via overloads for
//     rasterValuesAt and nearestCellIndices (scalar -> scalar/int, vector ->
//     vector; mixed scalar/vector broadcasts to vector).
//   - lakes are passed as std::vector<Lake> with Lake::cells of (ci, cj)
//     pairs (same semantics as the Python mapping with key "cells").
//   - cell_lookup is std::function<int(double, double)>; an empty function
//     means "use nearest centre". Integrality of the returned id is enforced
//     by the int return type at compile time.
//   - rasterAreaWeights returns the steradian weights (sum over a global
//     grid = 4*pi); multiply by radius^2 to get m^2 (sum = 4*pi*R^2).
//   - prepareGrid validates explicit/default centres and returns them.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate {

inline constexpr int kSamplingVersion = 1;
inline constexpr const char* kSamplingDefaultMethod = "bilinear";
inline constexpr double kLonPeriodDeg = 360.0;

struct Raster {
    int ny = 0;
    int nx = 0;
    std::vector<double> values; // row-major, ny * nx

    Raster() = default;
    Raster(int ny_, int nx_, std::vector<double> values_)
        : ny(ny_), nx(nx_), values(std::move(values_)) {}

    static Raster fromRows(const std::vector<std::vector<double>>& rows) {
        const int ny = static_cast<int>(rows.size());
        const int nx = ny > 0 ? static_cast<int>(rows[0].size()) : 0;
        std::vector<double> flat;
        flat.reserve(static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx));
        for (const auto& row : rows) {
            if (static_cast<int>(row.size()) != nx) {
                throw std::invalid_argument("raster: rows must have equal length");
            }
            for (double v : row) flat.push_back(v);
        }
        return Raster(ny, nx, std::move(flat));
    }

    double at(int j, int i) const {
        return values[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                      static_cast<std::size_t>(i)];
    }
    double& at(int j, int i) {
        return values[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                      static_cast<std::size_t>(i)];
    }
};

struct GridCenters {
    std::vector<double> lat;
    std::vector<double> lon;
};

struct Lake {
    std::vector<std::pair<int, int>> cells; // (ci, cj) = (column, row)
};

struct SampleInputs {
    std::vector<double> height_m;
    std::vector<std::uint8_t> is_water;
    std::vector<double> lat_deg;
    std::vector<double> lon_deg;
};

struct InverseCheckReport {
    int n_points = 0;
    std::string assignment;
    std::string method;
    std::string reference_method;
    double max_abs_error = 0.0;
    double mean_abs_error = 0.0;
    double rms_error = 0.0;
    double relative_max_error = 0.0;
    int exact_match_count = 0;
    int mismatch_count = 0;
    double exact_match_fraction = 1.0;
    double tol = 0.0;
    bool ok = false;
};

struct ConservationReport {
    double mesh_mean = 0.0;
    double raster_mean = 0.0;
    double abs_diff = 0.0;
    double rel_diff = 0.0;
    int n_cells = 0;
};

using CellLookupFn = std::function<int(double, double)>;

namespace sampling_detail {

inline double clampD(double x, double lo, double hi) noexcept {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

inline void checkMethod(std::string_view method) {
    if (method != "nearest" && method != "bilinear") {
        throw std::invalid_argument("method must be 'nearest' or 'bilinear'");
    }
}

inline void validateRaster(const Raster& raster, const char* name) {
    if (raster.ny < 2 || raster.nx < 2) {
        throw std::invalid_argument(std::string(name) + ": grid must have ny>=2 and nx>=2");
    }
    if (static_cast<int>(raster.values.size()) != raster.ny * raster.nx) {
        throw std::invalid_argument(std::string(name) + ": values size != ny * nx");
    }
    for (double v : raster.values) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument(std::string(name) + ": values must be finite (no NaN/inf)");
        }
    }
}

inline void validateLatCenters(const std::vector<double>& lat, int ny) {
    if (static_cast<int>(lat.size()) != ny) {
        throw std::invalid_argument("lat_centers: expected shape (ny,)");
    }
    for (double v : lat) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument("lat_centers: values must be finite");
        }
    }
    for (int j = 1; j < ny; ++j) {
        if (!(lat[static_cast<std::size_t>(j)] < lat[static_cast<std::size_t>(j - 1)])) {
            throw std::invalid_argument(
                "lat_centers: latitudes must strictly decrease (row 0 is north)");
        }
    }
    if (lat.front() > 90.0 || lat.back() < -90.0) {
        throw std::invalid_argument("lat_centers: centre latitudes must lie in [-90, 90]");
    }
}

inline void validateLonCenters(const std::vector<double>& lon, int nx) {
    if (static_cast<int>(lon.size()) != nx) {
        throw std::invalid_argument("lon_centers: expected shape (nx,)");
    }
    for (double v : lon) {
        if (!std::isfinite(v)) {
            throw std::invalid_argument("lon_centers: values must be finite");
        }
    }
    for (int i = 1; i < nx; ++i) {
        if (!(lon[static_cast<std::size_t>(i)] > lon[static_cast<std::size_t>(i - 1)])) {
            throw std::invalid_argument("lon_centers: longitudes must strictly increase");
        }
    }
    if (lon.back() - lon.front() >= kLonPeriodDeg) {
        throw std::invalid_argument(
            "lon_centers: longitude span must be < 360 deg (no duplicate seam longitude)");
    }
}

inline double wrapOffset(double lon, double lon0) noexcept {
    double x = std::fmod(lon - lon0, kLonPeriodDeg);
    if (x < 0.0) x += kLonPeriodDeg;
    if (x >= kLonPeriodDeg) x = 0.0;
    return x;
}

inline int nearestRow(double lat, const std::vector<double>& lat_c) {
    const int ny = static_cast<int>(lat_c.size());
    std::vector<double> cuts(static_cast<std::size_t>(ny - 1));
    for (int j = 0; j < ny - 1; ++j) {
        const double na = -lat_c[static_cast<std::size_t>(j)];
        const double nb = -lat_c[static_cast<std::size_t>(j + 1)];
        cuts[static_cast<std::size_t>(j)] = 0.5 * (na + nb);
    }
    const double lat_q = clampD(lat, -90.0, 90.0);
    const double target = -lat_q;
    int row = static_cast<int>(
        std::lower_bound(cuts.begin(), cuts.end(), target) - cuts.begin());
    row = std::max(0, std::min(row, ny - 1));
    return row;
}

inline int nearestCol(double lon, const std::vector<double>& lon_c) {
    const int nx = static_cast<int>(lon_c.size());
    const double lon0 = lon_c[0];
    const double x = wrapOffset(lon, lon0);
    std::vector<double> cuts(static_cast<std::size_t>(nx - 1));
    for (int i = 0; i < nx - 1; ++i) {
        cuts[static_cast<std::size_t>(i)] =
            0.5 * (lon_c[static_cast<std::size_t>(i)] +
                   lon_c[static_cast<std::size_t>(i + 1)]) - lon0;
    }
    const double wrap_cut = 0.5 * (lon_c.back() + lon_c[0] + kLonPeriodDeg) - lon0;
    int col = static_cast<int>(
        std::lower_bound(cuts.begin(), cuts.end(), x) - cuts.begin());
    if (x < cuts[0] || x >= wrap_cut) col = 0;
    col = std::max(0, std::min(col, nx - 1));
    return col;
}

inline double bilinearValue(const Raster& raster, double lat, double lon,
                            const std::vector<double>& lat_c,
                            const std::vector<double>& lon_c) {
    const int ny = raster.ny;
    const int nx = raster.nx;
    const double lat_q = clampD(lat, -90.0, 90.0);
    std::vector<double> neg_lat(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        neg_lat[static_cast<std::size_t>(j)] = -lat_c[static_cast<std::size_t>(j)];
    }
    const double y = -lat_q;
    int k = static_cast<int>(
                std::upper_bound(neg_lat.begin(), neg_lat.end(), y) - neg_lat.begin()) - 1;
    k = std::max(0, std::min(k, ny - 2));
    const double denom_lat =
        neg_lat[static_cast<std::size_t>(k + 1)] - neg_lat[static_cast<std::size_t>(k)];
    const double fy = clampD((y - neg_lat[static_cast<std::size_t>(k)]) / denom_lat, 0.0, 1.0);

    const double lon0 = lon_c[0];
    const double x = wrapOffset(lon, lon0);
    std::vector<double> centers_ext(static_cast<std::size_t>(nx + 1));
    for (int i = 0; i < nx; ++i) {
        centers_ext[static_cast<std::size_t>(i)] = lon_c[static_cast<std::size_t>(i)] - lon0;
    }
    centers_ext[static_cast<std::size_t>(nx)] = kLonPeriodDeg;
    int c = static_cast<int>(
                std::upper_bound(centers_ext.begin(), centers_ext.end(), x) -
                centers_ext.begin()) - 1;
    c = std::max(0, std::min(c, nx - 1));
    const double denom_lon =
        centers_ext[static_cast<std::size_t>(c + 1)] - centers_ext[static_cast<std::size_t>(c)];
    const double fx = clampD((x - centers_ext[static_cast<std::size_t>(c)]) / denom_lon, 0.0, 1.0);
    const int col0 = c % nx;
    const int col1 = (c + 1) % nx;

    const int row_n = k;
    const int row_s = k + 1;
    const double v0n = raster.at(row_n, col0);
    const double v1n = raster.at(row_n, col1);
    const double v0s = raster.at(row_s, col0);
    const double v1s = raster.at(row_s, col1);
    const double north = v0n * (1.0 - fx) + v1n * fx;
    const double south = v0s * (1.0 - fx) + v1s * fx;
    return north * (1.0 - fy) + south * fy;
}

} // namespace sampling_detail

// ── grid convention and validation ──────────────────────────────────────────

inline std::vector<double> defaultLatCenters(int ny) {
    if (ny < 2) throw std::invalid_argument("ny must be >= 2");
    std::vector<double> out(static_cast<std::size_t>(ny));
    const double step = 180.0 / static_cast<double>(ny);
    for (int j = 0; j < ny; ++j) {
        out[static_cast<std::size_t>(j)] =
            90.0 - (static_cast<double>(j) + 0.5) * step;
    }
    return out;
}

inline std::vector<double> defaultLonCenters(int nx) {
    if (nx < 2) throw std::invalid_argument("nx must be >= 2");
    std::vector<double> out(static_cast<std::size_t>(nx));
    const double step = kLonPeriodDeg / static_cast<double>(nx);
    for (int i = 0; i < nx; ++i) {
        out[static_cast<std::size_t>(i)] =
            -180.0 + (static_cast<double>(i) + 0.5) * step;
    }
    return out;
}

inline GridCenters prepareGrid(int ny, int nx, const std::vector<double>* lat_centers = nullptr,
                               const std::vector<double>* lon_centers = nullptr) {
    if (ny < 2) throw std::invalid_argument("ny must be >= 2");
    if (nx < 2) throw std::invalid_argument("nx must be >= 2");
    GridCenters out;
    if (lat_centers == nullptr) {
        out.lat = defaultLatCenters(ny);
    } else {
        sampling_detail::validateLatCenters(*lat_centers, ny);
        out.lat = *lat_centers;
    }
    if (lon_centers == nullptr) {
        out.lon = defaultLonCenters(nx);
    } else {
        sampling_detail::validateLonCenters(*lon_centers, nx);
        out.lon = *lon_centers;
    }
    return out;
}

// Relative lat-lon cell areas (steradians) as a row-major (ny * nx) vector.
// Sum over a global grid is 4*pi; multiply by R^2 for square metres
// (4*pi*R^2).
inline std::vector<double> rasterAreaWeights(int ny, int nx, const std::vector<double>& lat_c,
                                             const std::vector<double>& lon_c) {
    if (ny < 2 || nx < 2) {
        throw std::invalid_argument("rasterAreaWeights: ny>=2 and nx>=2 required");
    }
    sampling_detail::validateLatCenters(lat_c, ny);
    sampling_detail::validateLonCenters(lon_c, nx);

    std::vector<double> lat_e(static_cast<std::size_t>(ny + 1));
    lat_e[0] = std::min(90.0, lat_c[0] + 0.5 * (lat_c[0] - lat_c[1]));
    for (int j = 1; j < ny; ++j) {
        lat_e[static_cast<std::size_t>(j)] =
            0.5 * (lat_c[static_cast<std::size_t>(j - 1)] + lat_c[static_cast<std::size_t>(j)]);
    }
    lat_e[static_cast<std::size_t>(ny)] =
        std::max(-90.0, lat_c[static_cast<std::size_t>(ny - 1)] -
                           0.5 * (lat_c[static_cast<std::size_t>(ny - 2)] -
                                  lat_c[static_cast<std::size_t>(ny - 1)]));
    std::vector<double> w_row(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        w_row[static_cast<std::size_t>(j)] =
            std::sin(lat_e[static_cast<std::size_t>(j)] * kDegToRad) -
            std::sin(lat_e[static_cast<std::size_t>(j + 1)] * kDegToRad);
        if (w_row[static_cast<std::size_t>(j)] <= 0.0) {
            throw std::invalid_argument(
                "lat_centers: could not build positive latitude weights");
        }
    }

    std::vector<double> lon_off(static_cast<std::size_t>(nx));
    for (int i = 0; i < nx; ++i) {
        lon_off[static_cast<std::size_t>(i)] = lon_c[static_cast<std::size_t>(i)] - lon_c[0];
    }
    std::vector<double> w_col(static_cast<std::size_t>(nx));
    for (int i = 0; i < nx; ++i) {
        const double prev_c = (i == 0 ? lon_off[static_cast<std::size_t>(nx - 1)] - kLonPeriodDeg
                                      : lon_off[static_cast<std::size_t>(i - 1)]);
        const double next_c = (i == nx - 1 ? lon_off[0] + kLonPeriodDeg
                                           : lon_off[static_cast<std::size_t>(i + 1)]);
        const double right_edge = 0.5 * (lon_off[static_cast<std::size_t>(i)] + next_c);
        const double left_edge = 0.5 * (prev_c + lon_off[static_cast<std::size_t>(i)]);
        w_col[static_cast<std::size_t>(i)] = (right_edge - left_edge) * kDegToRad;
        if (w_col[static_cast<std::size_t>(i)] <= 0.0) {
            throw std::invalid_argument("lon_centers: could not build positive column widths");
        }
    }

    std::vector<double> out(static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            out[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                static_cast<std::size_t>(i)] =
                w_row[static_cast<std::size_t>(j)] * w_col[static_cast<std::size_t>(i)];
        }
    }
    return out;
}

// ── raster lookup at arbitrary coordinates ──────────────────────────────────

inline std::vector<double> rasterValuesAt(const Raster& raster,
                                          const std::vector<double>& lat,
                                          const std::vector<double>& lon,
                                          std::string_view method = kSamplingDefaultMethod,
                                          const std::vector<double>* lat_centers = nullptr,
                                          const std::vector<double>* lon_centers = nullptr) {
    sampling_detail::checkMethod(method);
    sampling_detail::validateRaster(raster, "raster");
    const GridCenters grid = prepareGrid(raster.ny, raster.nx, lat_centers, lon_centers);
    if (lat.size() != lon.size()) {
        throw std::invalid_argument("lat/lon: coordinate arrays must have the same length");
    }
    for (std::size_t k = 0; k < lat.size(); ++k) {
        if (!std::isfinite(lat[k]) || !std::isfinite(lon[k])) {
            throw std::invalid_argument("lat/lon: coordinates must be finite");
        }
    }
    std::vector<double> out(lat.size(), 0.0);
    if (method == "nearest") {
        for (std::size_t k = 0; k < lat.size(); ++k) {
            const int row = sampling_detail::nearestRow(lat[k], grid.lat);
            const int col = sampling_detail::nearestCol(lon[k], grid.lon);
            out[k] = raster.at(row, col);
        }
    } else {
        for (std::size_t k = 0; k < lat.size(); ++k) {
            out[k] = sampling_detail::bilinearValue(raster, lat[k], lon[k], grid.lat, grid.lon);
        }
    }
    return out;
}

inline double rasterValuesAt(const Raster& raster, double lat, double lon,
                             std::string_view method = kSamplingDefaultMethod,
                             const std::vector<double>* lat_centers = nullptr,
                             const std::vector<double>* lon_centers = nullptr) {
    return rasterValuesAt(raster, std::vector<double>{lat}, std::vector<double>{lon}, method,
                          lat_centers, lon_centers)[0];
}

inline std::vector<double> rasterValuesAt(const Raster& raster, double lat,
                                          const std::vector<double>& lon,
                                          std::string_view method = kSamplingDefaultMethod,
                                          const std::vector<double>* lat_centers = nullptr,
                                          const std::vector<double>* lon_centers = nullptr) {
    return rasterValuesAt(raster, std::vector<double>(lon.size(), lat), lon, method, lat_centers,
                          lon_centers);
}

inline std::vector<double> rasterValuesAt(const Raster& raster, const std::vector<double>& lat,
                                          double lon,
                                          std::string_view method = kSamplingDefaultMethod,
                                          const std::vector<double>* lat_centers = nullptr,
                                          const std::vector<double>* lon_centers = nullptr) {
    return rasterValuesAt(raster, lat, std::vector<double>(lat.size(), lon), method, lat_centers,
                          lon_centers);
}

// ── mesh centre coordinates ─────────────────────────────────────────────────

inline std::pair<std::vector<double>, std::vector<double>> meshCenterLatlon(
    const CellGraph& mesh) {
    const int n = mesh.nCells();
    if (n == 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(mesh.center_lat_deg.size()) != n ||
        static_cast<int>(mesh.center_lon_deg.size()) != n) {
        throw std::invalid_argument("mesh: center_lat/center_lon arrays must have length n_cells");
    }
    std::vector<double> lat(static_cast<std::size_t>(n));
    std::vector<double> lon(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double la = mesh.center_lat_deg[ii];
        const double lo = mesh.center_lon_deg[ii];
        if (!std::isfinite(la) || !std::isfinite(lo)) {
            throw std::invalid_argument("mesh.cells: center_lat/center_lon not finite");
        }
        if (la < -90.0 || la > 90.0) {
            throw std::invalid_argument("mesh.cells: center_lat outside [-90, 90]");
        }
        lat[ii] = la;
        lon[ii] = lo;
    }
    return {lat, lon};
}

inline int nearestCellIndices(const CellGraph& mesh, double lat, double lon) {
    if (!std::isfinite(lat) || !std::isfinite(lon)) {
        throw std::invalid_argument("lat/lon: coordinates must be finite");
    }
    const auto centers = meshCenterLatlon(mesh);
    const int n = static_cast<int>(centers.first.size());
    const Vec3 p = lonLatToXyz(lon, lat);
    const std::array<double, 3> pv = {p.x, p.y, p.z};
    int best_idx = 0;
    double best_dot = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < n; ++i) {
        const Vec3 c = lonLatToXyz(centers.second[static_cast<std::size_t>(i)],
                                   centers.first[static_cast<std::size_t>(i)]);
        const double d = pv[0] * c.x + pv[1] * c.y + pv[2] * c.z;
        if (d > best_dot) {
            best_dot = d;
            best_idx = i;
        }
    }
    return best_idx;
}

inline std::vector<int> nearestCellIndices(const CellGraph& mesh,
                                           const std::vector<double>& lat,
                                           const std::vector<double>& lon) {
    if (lat.size() != lon.size()) {
        throw std::invalid_argument("lat/lon: coordinate arrays must have the same length");
    }
    for (std::size_t k = 0; k < lat.size(); ++k) {
        if (!std::isfinite(lat[k]) || !std::isfinite(lon[k])) {
            throw std::invalid_argument("lat/lon: coordinates must be finite");
        }
    }
    const auto centers = meshCenterLatlon(mesh);
    const int n = static_cast<int>(centers.first.size());
    std::vector<std::array<double, 3>> cxyz(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const Vec3 c = lonLatToXyz(centers.second[static_cast<std::size_t>(i)],
                                   centers.first[static_cast<std::size_t>(i)]);
        cxyz[static_cast<std::size_t>(i)] = {c.x, c.y, c.z};
    }
    std::vector<int> out(lat.size(), 0);
    for (std::size_t k = 0; k < lat.size(); ++k) {
        const Vec3 p = lonLatToXyz(lon[k], lat[k]);
        int best_idx = 0;
        double best_dot = -std::numeric_limits<double>::infinity();
        for (int i = 0; i < n; ++i) {
            const auto& c = cxyz[static_cast<std::size_t>(i)];
            const double d = p.x * c[0] + p.y * c[1] + p.z * c[2];
            if (d > best_dot) {
                best_dot = d;
                best_idx = i;
            }
        }
        out[k] = best_idx;
    }
    return out;
}

inline std::vector<int> nearestCellIndices(const CellGraph& mesh, double lat,
                                           const std::vector<double>& lon) {
    return nearestCellIndices(mesh, std::vector<double>(lon.size(), lat), lon);
}

inline std::vector<int> nearestCellIndices(const CellGraph& mesh, const std::vector<double>& lat,
                                           double lon) {
    return nearestCellIndices(mesh, lat, std::vector<double>(lat.size(), lon));
}

// ── sampling onto mesh cells ────────────────────────────────────────────────

inline std::vector<double> sampleRaster(const CellGraph& mesh, const Raster& raster,
                                        std::string_view method = kSamplingDefaultMethod,
                                        const std::vector<double>* lat_centers = nullptr,
                                        const std::vector<double>* lon_centers = nullptr) {
    sampling_detail::checkMethod(method);
    const auto centers = meshCenterLatlon(mesh);
    return rasterValuesAt(raster, centers.first, centers.second, method, lat_centers, lon_centers);
}

inline std::vector<double> sampleNearest(const CellGraph& mesh, const Raster& raster,
                                         const std::vector<double>* lat_centers = nullptr,
                                         const std::vector<double>* lon_centers = nullptr) {
    return sampleRaster(mesh, raster, "nearest", lat_centers, lon_centers);
}

inline std::vector<double> sampleBilinear(const CellGraph& mesh, const Raster& raster,
                                          const std::vector<double>* lat_centers = nullptr,
                                          const std::vector<double>* lon_centers = nullptr) {
    return sampleRaster(mesh, raster, "bilinear", lat_centers, lon_centers);
}

inline std::vector<std::uint8_t> sampleWaterMask(const CellGraph& mesh, const Raster& water,
                                                 const std::vector<Lake>* lakes = nullptr,
                                                 const std::vector<double>* lat_centers = nullptr,
                                                 const std::vector<double>* lon_centers = nullptr) {
    sampling_detail::validateRaster(water, "water");
    const int ny = water.ny;
    const int nx = water.nx;
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx), 0);
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const double v = water.at(j, i);
            if (!(v == 0.0 || v == 1.0)) {
                throw std::invalid_argument("water: mask must contain only 0/1 values");
            }
            mask[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                 static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>(v != 0.0 ? 1 : 0);
        }
    }
    if (lakes != nullptr) {
        for (const Lake& lake : *lakes) {
            for (const auto& item : lake.cells) {
                const int ci = item.first;
                const int cj = item.second;
                if (ci < 0 || ci >= nx || cj < 0 || cj >= ny) {
                    throw std::invalid_argument("lakes: cell index out of grid bounds");
                }
                mask[static_cast<std::size_t>(cj) * static_cast<std::size_t>(nx) +
                     static_cast<std::size_t>(ci)] = 1u;
            }
        }
    }
    const auto centers = meshCenterLatlon(mesh);
    const GridCenters grid = prepareGrid(ny, nx, lat_centers, lon_centers);
    std::vector<std::uint8_t> out(centers.first.size(), 0);
    for (std::size_t k = 0; k < centers.first.size(); ++k) {
        const int row = sampling_detail::nearestRow(centers.first[k], grid.lat);
        const int col = sampling_detail::nearestCol(centers.second[k], grid.lon);
        out[k] = mask[static_cast<std::size_t>(row) * static_cast<std::size_t>(nx) +
                      static_cast<std::size_t>(col)];
    }
    return out;
}

inline std::vector<double> sampleLatitude(const CellGraph& mesh) {
    return meshCenterLatlon(mesh).first;
}

inline std::vector<double> sampleLongitude(const CellGraph& mesh) {
    return meshCenterLatlon(mesh).second;
}

inline SampleInputs sampleInputs(const CellGraph& mesh, const Raster& height, const Raster& water,
                                 const std::vector<Lake>* lakes = nullptr,
                                 std::string_view height_method = kSamplingDefaultMethod,
                                 const std::vector<double>* lat_centers = nullptr,
                                 const std::vector<double>* lon_centers = nullptr) {
    sampling_detail::checkMethod(height_method);
    sampling_detail::validateRaster(height, "height_m");
    sampling_detail::validateRaster(water, "water");
    if (height.ny != water.ny || height.nx != water.nx) {
        throw std::invalid_argument("height_m and water shapes must match");
    }
    SampleInputs out;
    out.height_m = sampleRaster(mesh, height, height_method, lat_centers, lon_centers);
    out.is_water = sampleWaterMask(mesh, water, lakes, lat_centers, lon_centers);
    out.lat_deg = sampleLatitude(mesh);
    out.lon_deg = sampleLongitude(mesh);
    return out;
}

// ── inverse check and mean conservation ─────────────────────────────────────

inline InverseCheckReport inverseCheck(const CellGraph& mesh, const std::vector<double>& values,
                                       const Raster& raster,
                                       std::string_view method = "nearest",
                                       const std::vector<double>* lat = nullptr,
                                       const std::vector<double>* lon = nullptr,
                                       const CellLookupFn& cell_lookup = CellLookupFn(),
                                       const std::vector<double>* lat_centers = nullptr,
                                       const std::vector<double>* lon_centers = nullptr,
                                       const std::string* reference_method = nullptr,
                                       double tol = 0.0) {
    sampling_detail::checkMethod(method);
    std::string ref_method(method);
    if (reference_method != nullptr) ref_method = *reference_method;
    sampling_detail::checkMethod(ref_method);
    if (!(tol >= 0.0)) throw std::invalid_argument("tol must be >= 0");

    const int n_cells = mesh.nCells();
    if (n_cells == 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(values.size()) != n_cells) {
        throw std::invalid_argument("values: length != number of cells");
    }
    for (double v : values) {
        if (!std::isfinite(v)) throw std::invalid_argument("values: values must be finite");
    }
    const auto centers = meshCenterLatlon(mesh);

    std::vector<double> pts_lat;
    std::vector<double> pts_lon;
    if (lat == nullptr && lon == nullptr) {
        pts_lat = centers.first;
        pts_lon = centers.second;
    } else {
        if (lat == nullptr || lon == nullptr) {
            throw std::invalid_argument("lat and lon must be provided together");
        }
        if (lat->size() != lon->size()) {
            throw std::invalid_argument("lat and lon must have the same length");
        }
        for (std::size_t k = 0; k < lat->size(); ++k) {
            if (!std::isfinite((*lat)[k]) || !std::isfinite((*lon)[k])) {
                throw std::invalid_argument("lat/lon control points must be finite");
            }
            if ((*lat)[k] < -90.0 || (*lat)[k] > 90.0) {
                throw std::invalid_argument("control point lat outside [-90, 90]");
            }
        }
        pts_lat = *lat;
        pts_lon = *lon;
    }
    const int k = static_cast<int>(pts_lat.size());

    std::vector<int> idx(static_cast<std::size_t>(k), 0);
    std::string assignment;
    if (static_cast<bool>(cell_lookup)) {
        for (int t = 0; t < k; ++t) {
            const std::size_t tt = static_cast<std::size_t>(t);
            const int id = cell_lookup(pts_lat[tt], pts_lon[tt]);
            if (id < 0 || id >= n_cells) {
                throw std::invalid_argument("cell_lookup returned id outside [0, n_cells)");
            }
            idx[tt] = id;
        }
        assignment = "cell_lookup";
    } else {
        idx = nearestCellIndices(mesh, pts_lat, pts_lon);
        assignment = "nearest_center";
    }

    const std::vector<double> ref = rasterValuesAt(raster, pts_lat, pts_lon, ref_method,
                                                   lat_centers, lon_centers);

    InverseCheckReport out;
    out.n_points = k;
    out.assignment = assignment;
    out.method = std::string(method);
    out.reference_method = ref_method;
    out.tol = tol;
    if (k == 0) {
        out.max_abs_error = 0.0;
        out.mean_abs_error = 0.0;
        out.rms_error = 0.0;
        out.relative_max_error = 0.0;
        out.exact_match_count = 0;
        out.mismatch_count = 0;
        out.exact_match_fraction = 1.0;
        out.ok = (0.0 <= tol);
        return out;
    }

    double max_abs = 0.0;
    double sum_abs = 0.0;
    double sum_sq = 0.0;
    double max_ref_abs = 0.0;
    int exact = 0;
    for (int t = 0; t < k; ++t) {
        const std::size_t tt = static_cast<std::size_t>(t);
        const double diff = values[static_cast<std::size_t>(idx[tt])] - ref[tt];
        const double ad = std::fabs(diff);
        if (ad > max_abs) max_abs = ad;
        sum_abs += ad;
        sum_sq += diff * diff;
        const double ar = std::fabs(ref[tt]);
        if (ar > max_ref_abs) max_ref_abs = ar;
        if (diff == 0.0) ++exact;
    }
    const double kd = static_cast<double>(k);
    out.max_abs_error = max_abs;
    out.mean_abs_error = sum_abs / kd;
    out.rms_error = std::sqrt(sum_sq / kd);
    out.relative_max_error = max_ref_abs > 0.0 ? max_abs / max_ref_abs : 0.0;
    out.exact_match_count = exact;
    out.mismatch_count = k - exact;
    out.exact_match_fraction = static_cast<double>(exact) / kd;
    out.ok = (max_abs <= tol);
    return out;
}

inline ConservationReport conservationReport(const CellGraph& mesh,
                                             const std::vector<double>& values,
                                             const Raster& raster,
                                             const std::vector<double>* lat_centers = nullptr,
                                             const std::vector<double>* lon_centers = nullptr) {
    const int n = mesh.nCells();
    if (n == 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(values.size()) != n) {
        throw std::invalid_argument("values: wrong shape, expected (n_cells,)");
    }
    for (double v : values) {
        if (!std::isfinite(v)) throw std::invalid_argument("values: values must be finite");
    }
    if (static_cast<int>(mesh.area_m2.size()) != n) {
        throw std::invalid_argument("mesh: area_m2 length != n_cells");
    }
    std::vector<double> areas(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double a = mesh.area_m2[static_cast<std::size_t>(i)];
        if (!std::isfinite(a) || a <= 0.0) {
            throw std::invalid_argument("mesh.cells: area_m2 must be finite > 0");
        }
        areas[static_cast<std::size_t>(i)] = a;
    }
    sampling_detail::validateRaster(raster, "raster");
    const GridCenters grid = prepareGrid(raster.ny, raster.nx, lat_centers, lon_centers);

    double sum_va = 0.0;
    double sum_a = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        sum_va += values[ii] * areas[ii];
        sum_a += areas[ii];
    }
    const double mesh_mean = sum_va / sum_a;
    const std::vector<double> weights =
        rasterAreaWeights(raster.ny, raster.nx, grid.lat, grid.lon);
    double wsum = 0.0;
    double sum_vw = 0.0;
    for (std::size_t k = 0; k < weights.size(); ++k) {
        wsum += weights[k];
        sum_vw += raster.values[k] * weights[k];
    }
    if (!std::isfinite(wsum) || wsum <= 0.0) {
        throw std::invalid_argument("conservation_report: raster weight sum <= 0");
    }
    const double raster_mean = sum_vw / wsum;
    const double abs_diff = std::fabs(mesh_mean - raster_mean);
    const double scale = std::max(std::fabs(raster_mean), 1e-12);
    ConservationReport out;
    out.mesh_mean = mesh_mean;
    out.raster_mean = raster_mean;
    out.abs_diff = abs_diff;
    out.rel_diff = abs_diff / scale;
    out.n_cells = n;
    return out;
}

} // namespace riftfall::sgm::climate
