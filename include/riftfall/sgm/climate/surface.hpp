#pragma once

// Port of tools/planet-gen/planetgen/climate/surface.py (W28s2).
// HEADER-ONLY / std-only. Deterministic, no RNG.
// Raster 2D grids are std::vector<std::vector<...>> (ny rows, nx cols);
// cell/mesh fields are flat (N,). Mesh uses climate::CellGraph (common.hpp).
// Python ValueError -> std::invalid_argument.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate {

// ── constants (same values as planetgen.climate.surface) ────────────────────
inline constexpr double kLapseKPerKm = 6.5;
inline constexpr double kLapseKPerM = kLapseKPerKm * 1.0e-3;
inline constexpr double kAOceanK = 1.5;
inline constexpr double kALandK = 18.0;
inline constexpr double kCoastScaleKm = 1500.0;
inline constexpr double kFCBase = 0.25;
inline constexpr double kFCSpan = 0.75;
inline constexpr double kFCExp = 0.7;
inline constexpr int kMonthCount = 12;
inline constexpr double kMonth0North = 4.0;
inline constexpr double kMonth0South = 10.0;

// Python-compatible constant names.
inline constexpr double LAPSE_K_PER_KM = kLapseKPerKm;
inline constexpr double LAPSE_K_PER_M = kLapseKPerM;
inline constexpr double A_OCEAN_K = kAOceanK;
inline constexpr double A_LAND_K = kALandK;
inline constexpr double COAST_SCALE_KM = kCoastScaleKm;
inline constexpr double F_C_BASE = kFCBase;
inline constexpr double F_C_SPAN = kFCSpan;
inline constexpr double F_C_EXP = kFCExp;
inline constexpr int SURFACE_MONTH_COUNT = kMonthCount;
inline constexpr double SURFACE_MONTH0_NORTH = kMonth0North;
inline constexpr double SURFACE_MONTH0_SOUTH = kMonth0South;

// ── result structs ──────────────────────────────────────────────────────────
struct SurfaceCorrectionsResult {
    std::vector<std::vector<double>> t_sfc;
    std::vector<std::vector<double>> a_season;
    std::vector<std::vector<double>> f_c;
    std::vector<std::vector<double>> d_coast_km;
    std::vector<std::vector<std::vector<double>>> t_month; // (12, ny, nx)
};

struct SurfaceCorrectionsCellsResult {
    std::vector<double> t_sfc;
    std::vector<double> a_season;
    std::vector<double> f_c;
    std::vector<double> d_coast_km;
    std::vector<std::vector<double>> t_month; // (12, N)
};

struct SurfaceCorrectionsMonthlyResult {
    std::vector<double> t_sfc;
    std::vector<std::vector<double>> t_month; // (12, N)
    std::vector<double> a_season;
};

namespace surface_detail {

inline void throwInvalid(const std::string& msg) { throw std::invalid_argument(msg); }

inline void validatePositive(double dx_km, double dy_km, double max_km) {
    if (!(dx_km > 0.0)) throw std::invalid_argument("dx_km must be positive");
    if (!(dy_km > 0.0)) throw std::invalid_argument("dy_km must be positive");
    if (!(max_km > 0.0)) throw std::invalid_argument("max_km must be positive");
}

inline void validateFiniteVec(const std::vector<double>& v, const char* name) {
    for (double x : v) if (!std::isfinite(x))
        throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
}

inline int meshNCells(const CellGraph& mesh) {
    std::size_t n = mesh.area_m2.size();
    n = std::max(n, mesh.center_lon_deg.size());
    n = std::max(n, mesh.center_lat_deg.size());
    n = std::max(n, mesh.neighbors.size());
    if (n == 0) throw std::invalid_argument("mesh: no cells");
    return static_cast<int>(n);
}

} // namespace surface_detail

// ── coast_distance_km (2D raster) ───────────────────────────────────────────
inline std::vector<std::vector<double>> coast_distance_km(
    const std::vector<std::vector<bool>>& is_water,
    double dx_km, double dy_km, double max_km = kCoastScaleKm) {
    if (is_water.empty()) throw std::invalid_argument("is_water: empty grid");
    const int ny = static_cast<int>(is_water.size());
    const int nx = static_cast<int>(is_water[0].size());
    if (nx < 1) throw std::invalid_argument("is_water: nx must be >= 1");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(is_water[j].size()) != nx)
            throw std::invalid_argument("is_water: ragged rows");
    }
    surface_detail::validatePositive(dx_km, dy_km, max_km);

    std::vector<std::vector<double>> dist(
        ny, std::vector<double>(nx, std::numeric_limits<double>::infinity()));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            if (is_water[j][i]) dist[j][i] = 0.0;

    const int steps = static_cast<int>(std::ceil(max_km / std::min(dx_km, dy_km))) + 2;
    const double diag_km = std::hypot(dx_km, dy_km);
    struct Off { int sj; int si; double w; };
    const Off offs[8] = {
        {0, 1, dx_km}, {0, -1, dx_km},
        {1, 0, dy_km}, {-1, 0, dy_km},
        {1, 1, diag_km}, {1, -1, diag_km},
        {-1, 1, diag_km}, {-1, -1, diag_km}
    };

    for (int step = 0; step < steps; ++step) {
        for (const auto& off : offs) {
            std::vector<std::vector<double>> cand = dist;
            for (int j = 0; j < ny; ++j) {
                for (int i = 0; i < nx; ++i) {
                    int sj = (j + off.sj) % ny; if (sj < 0) sj += ny;
                    int si = (i + off.si) % nx; if (si < 0) si += nx;
                    double src = dist[sj][si];
                    if (std::isfinite(src)) {
                        double c = src + off.w;
                        if (c < cand[j][i]) cand[j][i] = c;
                    }
                }
            }
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i)
                    if (cand[j][i] < dist[j][i]) dist[j][i] = cand[j][i];
        }
    }
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            if (dist[j][i] > max_km) dist[j][i] = max_km;
            if (!std::isfinite(dist[j][i])) dist[j][i] = max_km;
        }
    return dist;
}

// ── seasonality_fraction ─────────────────────────────────────────────────────
inline double seasonality_fraction(double d_coast_km) {
    double d = std::min(d_coast_km, kCoastScaleKm);
    if (d < 0.0) d = 0.0;
    double fc = kFCBase + kFCSpan * std::pow(d / kCoastScaleKm, kFCExp);
    if (fc > 1.0) fc = 1.0;
    if (fc < 0.0) fc = 0.0;
    return fc;
}
inline std::vector<double> seasonality_fraction(const std::vector<double>& d) {
    std::vector<double> out(d.size());
    for (std::size_t i = 0; i < d.size(); ++i) out[i] = seasonality_fraction(d[i]);
    return out;
}
inline std::vector<std::vector<double>> seasonality_fraction(
    const std::vector<std::vector<double>>& d) {
    std::vector<std::vector<double>> out(d.size());
    for (std::size_t j = 0; j < d.size(); ++j) out[j] = seasonality_fraction(d[j]);
    return out;
}

// ── seasonal_amplitude_k ─────────────────────────────────────────────────────
inline double seasonal_amplitude_k(double f_c) {
    return kAOceanK + (kALandK - kAOceanK) * f_c;
}
inline std::vector<double> seasonal_amplitude_k(const std::vector<double>& f) {
    std::vector<double> out(f.size());
    for (std::size_t i = 0; i < f.size(); ++i) out[i] = seasonal_amplitude_k(f[i]);
    return out;
}
inline std::vector<std::vector<double>> seasonal_amplitude_k(
    const std::vector<std::vector<double>>& f) {
    std::vector<std::vector<double>> out(f.size());
    for (std::size_t j = 0; j < f.size(); ++j) out[j] = seasonal_amplitude_k(f[j]);
    return out;
}

// ── monthly_temperatures (2D raster) ────────────────────────────────────────
inline std::vector<std::vector<std::vector<double>>> monthly_temperatures(
    const std::vector<std::vector<double>>& t_sfc,
    const std::vector<std::vector<double>>& a_season,
    const std::vector<double>& lat_deg) {
    if (t_sfc.empty()) throw std::invalid_argument("t_sfc: empty grid");
    const int ny = static_cast<int>(t_sfc.size());
    const int nx = static_cast<int>(t_sfc[0].size());
    if (nx < 1) throw std::invalid_argument("t_sfc: nx must be >= 1");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(t_sfc[j].size()) != nx)
            throw std::invalid_argument("t_sfc: ragged rows");
        if (static_cast<int>(a_season.size()) != ny ||
            static_cast<int>(a_season[j].size()) != nx)
            throw std::invalid_argument("t_sfc/a_season: shapes must match");
    }
    if (static_cast<int>(lat_deg.size()) != ny)
        throw std::invalid_argument("lat_deg: shape mismatch with grid height");
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        if (!std::isfinite(t_sfc[j][i]) || !std::isfinite(a_season[j][i]))
            throw std::invalid_argument("t_sfc/a_season: contains NaN/inf");
    }
    for (int j = 0; j < ny; ++j) if (!std::isfinite(lat_deg[j]))
        throw std::invalid_argument("lat_deg: contains NaN/inf");

    std::vector<double> m0(ny);
    for (int j = 0; j < ny; ++j) {
        int hs = (lat_deg[j] < 0.0) ? -1 : 1; // hemisphereSign: lat>=0 -> +1
        m0[j] = (hs >= 0) ? kMonth0North : kMonth0South;
    }

    std::vector<std::vector<std::vector<double>>> out(
        kMonthCount, std::vector<std::vector<double>>(ny, std::vector<double>(nx, 0.0)));
    for (int m = 0; m < kMonthCount; ++m) {
        for (int j = 0; j < ny; ++j) {
            double phase = std::cos(2.0 * kPi * (static_cast<double>(m) - m0[j]) / kMonthCount);
            for (int i = 0; i < nx; ++i) {
                double v = t_sfc[j][i] + a_season[j][i] * phase;
                if (!std::isfinite(v)) throw std::invalid_argument("result contains NaN/inf");
                out[m][j][i] = v;
            }
        }
    }
    return out;
}

// ── surface_corrections (2D raster) ─────────────────────────────────────────
inline SurfaceCorrectionsResult surface_corrections(
    const std::vector<std::vector<double>>& temperature_c,
    const std::vector<std::vector<double>>& height_m,
    const std::vector<std::vector<bool>>& is_water,
    const std::vector<double>& lat_deg,
    double radius = kEarthRadiusM) {
    if (temperature_c.empty()) throw std::invalid_argument("temperature_c: empty grid");
    const int ny = static_cast<int>(temperature_c.size());
    const int nx = static_cast<int>(temperature_c[0].size());
    if (nx < 2 || ny < 2) throw std::invalid_argument("temperature_c: grid must be >=2x2");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(temperature_c[j].size()) != nx)
            throw std::invalid_argument("temperature_c: ragged rows");
    }
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i)
        if (!std::isfinite(temperature_c[j][i]))
            throw std::invalid_argument("temperature_c: contains NaN/inf");
    if (static_cast<int>(height_m.size()) != ny)
        throw std::invalid_argument("height_m: shape mismatch");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(height_m[j].size()) != nx)
            throw std::invalid_argument("height_m: shape mismatch");
        for (int i = 0; i < nx; ++i)
            if (!std::isfinite(height_m[j][i]))
                throw std::invalid_argument("height_m: contains NaN/inf");
    }
    if (static_cast<int>(is_water.size()) != ny)
        throw std::invalid_argument("is_water: shape mismatch");
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(is_water[j].size()) != nx)
            throw std::invalid_argument("is_water: shape mismatch");
    }
    if (static_cast<int>(lat_deg.size()) != ny)
        throw std::invalid_argument("lat_deg: shape mismatch");
    for (int j = 0; j < ny; ++j) if (!std::isfinite(lat_deg[j]))
        throw std::invalid_argument("lat_deg: contains NaN/inf");
    if (!(radius > 0.0)) throw std::invalid_argument("radius <= 0");

    double dx_km = 2.0 * kPi * radius / static_cast<double>(nx) / 1000.0;
    double dy_km = kPi * radius / static_cast<double>(ny) / 1000.0;

    auto d_coast = coast_distance_km(is_water, dx_km, dy_km, kCoastScaleKm);
    auto f_c = seasonality_fraction(d_coast);
    auto a_season = seasonal_amplitude_k(f_c);

    std::vector<std::vector<double>> t_sfc(ny, std::vector<double>(nx, 0.0));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            t_sfc[j][i] = temperature_c[j][i] - kLapseKPerM * std::max(height_m[j][i], 0.0);

    auto t_month = monthly_temperatures(t_sfc, a_season, lat_deg);

    return SurfaceCorrectionsResult{std::move(t_sfc), std::move(a_season), std::move(f_c), std::move(d_coast), std::move(t_month)};
}

// overloads: scalar height / scalar water
inline SurfaceCorrectionsResult surface_corrections(
    const std::vector<std::vector<double>>& temperature_c,
    double height_m,
    const std::vector<std::vector<bool>>& is_water,
    const std::vector<double>& lat_deg,
    double radius = kEarthRadiusM) {
    int ny = temperature_c.size();
    int nx = temperature_c.empty() ? 0 : temperature_c[0].size();
    std::vector<std::vector<double>> h(ny, std::vector<double>(nx, height_m));
    return surface_corrections(temperature_c, h, is_water, lat_deg, radius);
}
inline SurfaceCorrectionsResult surface_corrections(
    const std::vector<std::vector<double>>& temperature_c,
    const std::vector<std::vector<double>>& height_m,
    bool is_water,
    const std::vector<double>& lat_deg,
    double radius = kEarthRadiusM) {
    int ny = temperature_c.size();
    int nx = temperature_c.empty() ? 0 : temperature_c[0].size();
    std::vector<std::vector<bool>> w(ny, std::vector<bool>(nx, is_water));
    return surface_corrections(temperature_c, height_m, w, lat_deg, radius);
}
inline SurfaceCorrectionsResult surface_corrections(
    const std::vector<std::vector<double>>& temperature_c,
    double height_m,
    bool is_water,
    const std::vector<double>& lat_deg,
    double radius = kEarthRadiusM) {
    int ny = temperature_c.size();
    int nx = temperature_c.empty() ? 0 : temperature_c[0].size();
    std::vector<std::vector<double>> h(ny, std::vector<double>(nx, height_m));
    std::vector<std::vector<bool>> w(ny, std::vector<bool>(nx, is_water));
    return surface_corrections(temperature_c, h, w, lat_deg, radius);
}

// ── coast_distance_cells (flat mesh graph) ──────────────────────────────────
inline std::vector<double> coast_distance_cells(
    const std::vector<bool>& is_water,
    const std::vector<int>& edges_ab_flat,
    const std::vector<double>& edge_length_m,
    double max_km = kCoastScaleKm) {
    if (is_water.empty()) throw std::invalid_argument("is_water: empty array");
    const int n = static_cast<int>(is_water.size());
    if (!std::isfinite(max_km) || !(max_km > 0.0))
        throw std::invalid_argument("max_km must be finite > 0");
    if (edges_ab_flat.size() % 2 != 0)
        throw std::invalid_argument("edges_ab: expected (E,2) flattened");
    const int e_count = static_cast<int>(edges_ab_flat.size() / 2);
    if (static_cast<int>(edge_length_m.size()) != e_count)
        throw std::invalid_argument("edge_length_m: shape mismatch");
    for (int i = 0; i < e_count; ++i) {
        if (!std::isfinite(edge_length_m[i]))
            throw std::invalid_argument("edge_length_m: contains NaN/inf");
        if (!(edge_length_m[i] > 0.0))
            throw std::invalid_argument("edge_length_m: lengths must be > 0");
    }
    // validate indices
    for (int i = 0; i < e_count; ++i) {
        int a = edges_ab_flat[2*i];
        int b = edges_ab_flat[2*i+1];
        if (a < 0 || b < 0 || a >= n || b >= n)
            throw std::invalid_argument("edges_ab: cell index out of range");
        if (a == b) throw std::invalid_argument("edges_ab: self-loop not allowed");
    }

    std::vector<std::vector<std::pair<int,double>>> adj(n);
    for (int i = 0; i < e_count; ++i) {
        int a = edges_ab_flat[2*i];
        int b = edges_ab_flat[2*i+1];
        double w = edge_length_m[i];
        adj[a].push_back({b, w});
        adj[b].push_back({a, w});
    }

    const double limit_m = max_km * 1000.0;
    std::vector<double> dist(n, std::numeric_limits<double>::infinity());
    // min-heap
    std::vector<std::pair<double,int>> heap;
    for (int i = 0; i < n; ++i) {
        if (is_water[i]) {
            dist[i] = 0.0;
            heap.push_back({0.0, i});
        }
    }
    std::make_heap(heap.begin(), heap.end(), std::greater<std::pair<double,int>>());
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), std::greater<std::pair<double,int>>());
        auto [d_u, u] = heap.back();
        heap.pop_back();
        if (d_u > dist[u]) continue;
        if (d_u > limit_m) break;
        for (auto& [v, w] : adj[u]) {
            double nd = d_u + w;
            if (nd <= limit_m && nd < dist[v]) {
                dist[v] = nd;
                heap.push_back({nd, v});
                std::push_heap(heap.begin(), heap.end(), std::greater<std::pair<double,int>>());
            }
        }
    }
    std::vector<double> out(n);
    for (int i = 0; i < n; ++i) {
        double km = dist[i] / 1000.0;
        if (!std::isfinite(km)) km = max_km;
        if (km > max_km) km = max_km;
        out[i] = km;
    }
    return out;
}

// nested edges overload
inline std::vector<double> coast_distance_cells(
    const std::vector<bool>& is_water,
    const std::vector<std::vector<int>>& edges_ab,
    const std::vector<double>& edge_length_m,
    double max_km = kCoastScaleKm) {
    std::vector<int> flat;
    flat.reserve(edges_ab.size() * 2);
    for (const auto& row : edges_ab) {
        if (row.size() != 2) throw std::invalid_argument("edges_ab: expected (E,2)");
        flat.push_back(row[0]);
        flat.push_back(row[1]);
    }
    return coast_distance_cells(is_water, flat, edge_length_m, max_km);
}

// ── _mesh_edges_arrays ──────────────────────────────────────────────────────
inline std::pair<std::vector<std::vector<int>>, std::vector<double>>
_mesh_edges_arrays(const CellGraph& mesh, int n_cells) {
    if (n_cells <= 0) throw std::invalid_argument("n_cells must be > 0");
    if (mesh.edge_a.size() != mesh.edge_b.size() ||
        mesh.edge_a.size() != mesh.edge_length_m.size())
        throw std::invalid_argument("mesh edges: size mismatch");
    const int e_count = static_cast<int>(mesh.edge_a.size());
    std::vector<std::vector<int>> ab(e_count, std::vector<int>(2));
    std::vector<double> lens(e_count);
    for (int i = 0; i < e_count; ++i) {
        int a = mesh.edge_a[i];
        int b = mesh.edge_b[i];
        double l = mesh.edge_length_m[i];
        if (a < 0 || b < 0 || a >= n_cells || b >= n_cells)
            throw std::invalid_argument("mesh.edges: index out of range");
        if (a == b) throw std::invalid_argument("mesh.edges: self-loop not allowed");
        if (!std::isfinite(l) || !(l > 0.0))
            throw std::invalid_argument("mesh.edges: length must be finite > 0");
        ab[i][0] = a;
        ab[i][1] = b;
        lens[i] = l;
    }
    return {std::move(ab), std::move(lens)};
}

// ── coast_distance_mesh ──────────────────────────────────────────────────────
inline std::vector<double> coast_distance_mesh(
    const CellGraph& mesh,
    const std::vector<bool>& is_water,
    double max_km = kCoastScaleKm) {
    int n = surface_detail::meshNCells(mesh);
    if (static_cast<int>(is_water.size()) != n)
        throw std::invalid_argument("is_water: shape mismatch with mesh");
    // build flat edges
    std::vector<int> flat;
    flat.reserve(mesh.edge_a.size() * 2);
    for (std::size_t i = 0; i < mesh.edge_a.size(); ++i) {
        flat.push_back(mesh.edge_a[i]);
        flat.push_back(mesh.edge_b[i]);
    }
    std::vector<double> lens = mesh.edge_length_m;
    return coast_distance_cells(is_water, flat, lens, max_km);
}

// overload uint8/char water for mesh
inline std::vector<double> coast_distance_mesh(
    const CellGraph& mesh,
    const std::vector<std::uint8_t>& is_water,
    double max_km = kCoastScaleKm) {
    std::vector<bool> w(is_water.size());
    for (std::size_t i = 0; i < is_water.size(); ++i) w[i] = (is_water[i] != 0);
    return coast_distance_mesh(mesh, w, max_km);
}

// ── monthly_temperatures_cells ───────────────────────────────────────────────
inline std::vector<std::vector<double>> monthly_temperatures_cells(
    const std::vector<double>& t_sfc,
    const std::vector<double>& a_season,
    const std::vector<double>& lat_deg) {
    if (t_sfc.empty()) throw std::invalid_argument("t_sfc: empty array");
    const int n = static_cast<int>(t_sfc.size());
    if (static_cast<int>(a_season.size()) != n)
        throw std::invalid_argument("t_sfc/a_season: shapes must match");
    if (static_cast<int>(lat_deg.size()) != n)
        throw std::invalid_argument("lat_deg: shape mismatch");
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(t_sfc[i]) || !std::isfinite(a_season[i]))
            throw std::invalid_argument("t_sfc/a_season: contains NaN/inf");
    }
    for (int i = 0; i < n; ++i) if (!std::isfinite(lat_deg[i]))
        throw std::invalid_argument("lat_deg: contains NaN/inf");
    for (int i = 0; i < n; ++i) {
        if (lat_deg[i] < -90.0 || lat_deg[i] > 90.0)
            throw std::invalid_argument("lat_deg: out of range");
    }

    std::vector<double> m0(n);
    for (int i = 0; i < n; ++i) {
        int hs = (lat_deg[i] < 0.0) ? -1 : 1;
        m0[i] = (hs >= 0) ? kMonth0North : kMonth0South;
    }

    std::vector<std::vector<double>> out(kMonthCount, std::vector<double>(n, 0.0));
    for (int m = 0; m < kMonthCount; ++m) {
        for (int i = 0; i < n; ++i) {
            double phase = std::cos(2.0 * kPi * (static_cast<double>(m) - m0[i]) / kMonthCount);
            double v = t_sfc[i] + a_season[i] * phase;
            if (!std::isfinite(v)) throw std::invalid_argument("result contains NaN/inf");
            out[m][i] = v;
        }
    }
    return out;
}

// ── surface_corrections_cells ────────────────────────────────────────────────
// core: flat vectors, d_coast pointer optional, flat edges pointer optional
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>* d_coast_km = nullptr,
    const std::vector<int>* edges_ab_flat = nullptr,
    const std::vector<double>* edge_length_m = nullptr,
    double max_km = kCoastScaleKm) {
    if (temperature_c.empty()) throw std::invalid_argument("temperature_c: empty array");
    const int n = static_cast<int>(temperature_c.size());
    for (int i = 0; i < n; ++i) if (!std::isfinite(temperature_c[i]))
        throw std::invalid_argument("temperature_c: contains NaN/inf");
    if (static_cast<int>(height_m.size()) != n)
        throw std::invalid_argument("height_m: shape mismatch");
    for (int i = 0; i < n; ++i) if (!std::isfinite(height_m[i]))
        throw std::invalid_argument("height_m: contains NaN/inf");
    if (static_cast<int>(is_water.size()) != n)
        throw std::invalid_argument("is_water: shape mismatch");
    if (static_cast<int>(lat_deg.size()) != n)
        throw std::invalid_argument("lat_deg: shape mismatch");
    for (int i = 0; i < n; ++i) if (!std::isfinite(lat_deg[i]))
        throw std::invalid_argument("lat_deg: contains NaN/inf");
    for (int i = 0; i < n; ++i) {
        if (lat_deg[i] < -90.0 || lat_deg[i] > 90.0)
            throw std::invalid_argument("lat_deg: out of range");
    }
    if (!std::isfinite(max_km) || !(max_km > 0.0))
        throw std::invalid_argument("max_km must be finite > 0");

    std::vector<double> d_coast;
    if (d_coast_km != nullptr) {
        if (static_cast<int>(d_coast_km->size()) != n)
            throw std::invalid_argument("d_coast_km: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite((*d_coast_km)[i]))
            throw std::invalid_argument("d_coast_km: contains NaN/inf");
        for (int i = 0; i < n; ++i) if ((*d_coast_km)[i] < 0.0)
            throw std::invalid_argument("d_coast_km: negative distance");
        d_coast = *d_coast_km;
        for (int i = 0; i < n; ++i) if (d_coast[i] > max_km) d_coast[i] = max_km;
    } else if (edges_ab_flat != nullptr && edge_length_m != nullptr) {
        d_coast = coast_distance_cells(is_water, *edges_ab_flat, *edge_length_m, max_km);
    } else {
        throw std::invalid_argument("surface_corrections_cells: need d_coast_km or edges");
    }

    auto f_c = seasonality_fraction(d_coast);
    auto a_season = seasonal_amplitude_k(f_c);

    std::vector<double> t_sfc(n);
    for (int i = 0; i < n; ++i)
        t_sfc[i] = temperature_c[i] - kLapseKPerM * std::max(height_m[i], 0.0);

    auto t_month = monthly_temperatures_cells(t_sfc, a_season, lat_deg);

    SurfaceCorrectionsCellsResult res{std::move(t_sfc), std::move(a_season), std::move(f_c), std::move(d_coast), std::move(t_month)};
    // finite check
    for (auto& v : {res.t_sfc, res.a_season, res.f_c, res.d_coast_km}) for (double x : v) if (!std::isfinite(x)) throw std::invalid_argument("result contains NaN/inf");
    for (auto& row : res.t_month) for (double x : row) if (!std::isfinite(x)) throw std::invalid_argument("result contains NaN/inf");
    return res;
}

// overload: d_coast vector (by value)
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>& d_coast_km,
    double max_km = kCoastScaleKm) {
    return surface_corrections_cells(temperature_c, height_m, is_water, lat_deg, &d_coast_km, nullptr, nullptr, max_km);
}
// overload: edges nested (by value) + lengths
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>& lat_deg,
    const std::vector<std::vector<int>>& edges_ab,
    const std::vector<double>& edge_length_m,
    double max_km = kCoastScaleKm) {
    std::vector<int> flat;
    flat.reserve(edges_ab.size() * 2);
    for (const auto& row : edges_ab) {
        if (row.size() != 2) throw std::invalid_argument("edges_ab: expected (E,2)");
        flat.push_back(row[0]);
        flat.push_back(row[1]);
    }
    return surface_corrections_cells(temperature_c, height_m, is_water, lat_deg, nullptr, &flat, &edge_length_m, max_km);
}

// scalar height/is_water overloads
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    double height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>* d_coast_km = nullptr,
    const std::vector<int>* edges_ab_flat = nullptr,
    const std::vector<double>* edge_length_m = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<double> h(temperature_c.size(), height_m);
    return surface_corrections_cells(temperature_c, h, is_water, lat_deg, d_coast_km, edges_ab_flat, edge_length_m, max_km);
}
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    bool is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>* d_coast_km = nullptr,
    const std::vector<int>* edges_ab_flat = nullptr,
    const std::vector<double>* edge_length_m = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<bool> w(temperature_c.size(), is_water);
    return surface_corrections_cells(temperature_c, height_m, w, lat_deg, d_coast_km, edges_ab_flat, edge_length_m, max_km);
}
inline SurfaceCorrectionsCellsResult surface_corrections_cells(
    const std::vector<double>& temperature_c,
    double height_m,
    bool is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>* d_coast_km = nullptr,
    const std::vector<int>* edges_ab_flat = nullptr,
    const std::vector<double>* edge_length_m = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<double> h(temperature_c.size(), height_m);
    std::vector<bool> w(temperature_c.size(), is_water);
    return surface_corrections_cells(temperature_c, h, w, lat_deg, d_coast_km, edges_ab_flat, edge_length_m, max_km);
}

// ── surface_corrections_mesh ─────────────────────────────────────────────────
inline SurfaceCorrectionsCellsResult surface_corrections_mesh(
    const CellGraph& mesh,
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>* d_coast_km = nullptr,
    double max_km = kCoastScaleKm) {
    int n = surface_detail::meshNCells(mesh);
    if (static_cast<int>(temperature_c.size()) != n) throw std::invalid_argument("temperature_c: size mismatch with mesh");
    if (static_cast<int>(height_m.size()) != n)
        throw std::invalid_argument("height_m: shape mismatch");
    // lat from mesh
    std::vector<double> lat;
    if (static_cast<int>(mesh.center_lat_deg.size()) == n) lat = mesh.center_lat_deg;
    else throw std::invalid_argument("mesh: center_lat_deg size mismatch");
    for (int i = 0; i < n; ++i) if (!std::isfinite(lat[i]) || lat[i] < -90.0 || lat[i] > 90.0)
        throw std::invalid_argument("mesh: invalid center_lat");
    if (d_coast_km != nullptr) {
        return surface_corrections_cells(temperature_c, height_m, is_water, lat, d_coast_km, nullptr, nullptr, max_km);
    }
    // extract edges
    auto [ab, lens] = _mesh_edges_arrays(mesh, n);
    std::vector<int> flat;
    flat.reserve(ab.size()*2);
    for (auto& row : ab) { flat.push_back(row[0]); flat.push_back(row[1]); }
    return surface_corrections_cells(temperature_c, height_m, is_water, lat, nullptr, &flat, &lens, max_km);
}

// scalar height/water overloads for mesh
inline SurfaceCorrectionsCellsResult surface_corrections_mesh(
    const CellGraph& mesh,
    const std::vector<double>& temperature_c,
    double height_m,
    const std::vector<bool>& is_water,
    const std::vector<double>* d_coast_km = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<double> h(temperature_c.size(), height_m);
    return surface_corrections_mesh(mesh, temperature_c, h, is_water, d_coast_km, max_km);
}
inline SurfaceCorrectionsCellsResult surface_corrections_mesh(
    const CellGraph& mesh,
    const std::vector<double>& temperature_c,
    const std::vector<double>& height_m,
    bool is_water,
    const std::vector<double>* d_coast_km = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<bool> w(temperature_c.size(), is_water);
    return surface_corrections_mesh(mesh, temperature_c, height_m, w, d_coast_km, max_km);
}
inline SurfaceCorrectionsCellsResult surface_corrections_mesh(
    const CellGraph& mesh,
    const std::vector<double>& temperature_c,
    double height_m,
    bool is_water,
    const std::vector<double>* d_coast_km = nullptr,
    double max_km = kCoastScaleKm) {
    std::vector<double> h(temperature_c.size(), height_m);
    std::vector<bool> w(temperature_c.size(), is_water);
    return surface_corrections_mesh(mesh, temperature_c, h, w, d_coast_km, max_km);
}

// ── surface_corrections_monthly_cells ────────────────────────────────────────
inline SurfaceCorrectionsMonthlyResult surface_corrections_monthly_cells(
    const std::vector<double>& t_annual,
    const std::vector<std::vector<double>>& t_month,
    const std::vector<double>& height_m,
    double lapse_k_per_km = 6.5) {
    if (t_annual.empty()) throw std::invalid_argument("t_annual: empty array");
    const int n = static_cast<int>(t_annual.size());
    for (int i = 0; i < n; ++i) if (!std::isfinite(t_annual[i]))
        throw std::invalid_argument("t_annual: contains NaN/inf");
    if (static_cast<int>(t_month.size()) != 12)
        throw std::invalid_argument("t_month: expected 12 months");
    for (int m = 0; m < 12; ++m) {
        if (static_cast<int>(t_month[m].size()) != n)
            throw std::invalid_argument("t_month: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite(t_month[m][i]))
            throw std::invalid_argument("t_month: contains NaN/inf");
    }
    if (static_cast<int>(height_m.size()) != n)
        throw std::invalid_argument("height_m: shape mismatch");
    for (int i = 0; i < n; ++i) if (!std::isfinite(height_m[i]))
        throw std::invalid_argument("height_m: contains NaN/inf");
    double lapse = lapse_k_per_km;
    if (!std::isfinite(lapse) || !(lapse > 0.0))
        throw std::invalid_argument("lapse_k_per_km must be finite > 0");

    std::vector<double> corr(n);
    for (int i = 0; i < n; ++i) corr[i] = (lapse * 1.0e-3) * std::max(height_m[i], 0.0);

    std::vector<double> t_sfc(n);
    for (int i = 0; i < n; ++i) t_sfc[i] = t_annual[i] - corr[i];

    std::vector<std::vector<double>> t_month_out(12, std::vector<double>(n));
    for (int m = 0; m < 12; ++m)
        for (int i = 0; i < n; ++i)
            t_month_out[m][i] = t_month[m][i] - corr[i];

    std::vector<double> a_season(n, 0.0);
    for (int i = 0; i < n; ++i) {
        double mx = t_month_out[0][i];
        double mn = t_month_out[0][i];
        for (int m = 1; m < 12; ++m) {
            mx = std::max(mx, t_month_out[m][i]);
            mn = std::min(mn, t_month_out[m][i]);
        }
        a_season[i] = 0.5 * (mx - mn);
    }

    return SurfaceCorrectionsMonthlyResult{std::move(t_sfc), std::move(t_month_out), std::move(a_season)};
}

// scalar height overload
inline SurfaceCorrectionsMonthlyResult surface_corrections_monthly_cells(
    const std::vector<double>& t_annual,
    const std::vector<std::vector<double>>& t_month,
    double height_m,
    double lapse_k_per_km = 6.5) {
    std::vector<double> h(t_annual.size(), height_m);
    return surface_corrections_monthly_cells(t_annual, t_month, h, lapse_k_per_km);
}

// ── surface_corrections_monthly_mesh ─────────────────────────────────────────
inline SurfaceCorrectionsMonthlyResult surface_corrections_monthly_mesh(
    const CellGraph& mesh,
    const std::vector<double>& t_annual,
    const std::vector<std::vector<double>>& t_month,
    const std::vector<double>& height_m,
    double lapse_k_per_km = 6.5) {
    int n = surface_detail::meshNCells(mesh);
    if (static_cast<int>(t_annual.size()) != n)
        throw std::invalid_argument("t_annual: size mismatch with mesh");
    if (static_cast<int>(t_month.size()) != 12)
        throw std::invalid_argument("t_month: expected 12 months");
    for (int m = 0; m < 12; ++m) {
        if (static_cast<int>(t_month[m].size()) != n)
            throw std::invalid_argument("t_month: shape mismatch");
    }
    return surface_corrections_monthly_cells(t_annual, t_month, height_m, lapse_k_per_km);
}
inline SurfaceCorrectionsMonthlyResult surface_corrections_monthly_mesh(
    const CellGraph& mesh,
    const std::vector<double>& t_annual,
    const std::vector<std::vector<double>>& t_month,
    double height_m,
    double lapse_k_per_km = 6.5) {
    std::vector<double> h(t_annual.size(), height_m);
    return surface_corrections_monthly_mesh(mesh, t_annual, t_month, h, lapse_k_per_km);
}

// ── camelCase aliases ───────────────────────────────────────────────────────
inline auto coastDistanceKm(const std::vector<std::vector<bool>>& a, double b, double c, double d = kCoastScaleKm) { return coast_distance_km(a,b,c,d); }
inline auto seasonalityFraction(double x) { return seasonality_fraction(x); }
inline auto seasonalityFraction(const std::vector<double>& x) { return seasonality_fraction(x); }
inline auto seasonalityFraction(const std::vector<std::vector<double>>& x) { return seasonality_fraction(x); }
inline auto seasonalAmplitudeK(double x) { return seasonal_amplitude_k(x); }
inline auto seasonalAmplitudeK(const std::vector<double>& x) { return seasonal_amplitude_k(x); }
inline auto seasonalAmplitudeK(const std::vector<std::vector<double>>& x) { return seasonal_amplitude_k(x); }
inline auto monthlyTemperatures(const std::vector<std::vector<double>>& a, const std::vector<std::vector<double>>& b, const std::vector<double>& c) { return monthly_temperatures(a,b,c); }
inline auto surfaceCorrections(const std::vector<std::vector<double>>& a, const std::vector<std::vector<double>>& b, const std::vector<std::vector<bool>>& c, const std::vector<double>& d, double e = kEarthRadiusM) { return surface_corrections(a,b,c,d,e); }
inline auto surfaceCorrections(const std::vector<std::vector<double>>& a, double b, const std::vector<std::vector<bool>>& c, const std::vector<double>& d, double e = kEarthRadiusM) { return surface_corrections(a,b,c,d,e); }
inline auto surfaceCorrections(const std::vector<std::vector<double>>& a, const std::vector<std::vector<double>>& b, bool c, const std::vector<double>& d, double e = kEarthRadiusM) { return surface_corrections(a,b,c,d,e); }
inline auto surfaceCorrections(const std::vector<std::vector<double>>& a, double b, bool c, const std::vector<double>& d, double e = kEarthRadiusM) { return surface_corrections(a,b,c,d,e); }

inline auto coastDistanceCells(const std::vector<bool>& a, const std::vector<int>& b, const std::vector<double>& c, double d = kCoastScaleKm) { return coast_distance_cells(a,b,c,d); }
inline auto coastDistanceCells(const std::vector<bool>& a, const std::vector<std::vector<int>>& b, const std::vector<double>& c, double d = kCoastScaleKm) { return coast_distance_cells(a,b,c,d); }
inline auto coastDistanceMesh(const CellGraph& a, const std::vector<bool>& b, double c = kCoastScaleKm) { return coast_distance_mesh(a,b,c); }
inline auto coastDistanceMesh(const CellGraph& a, const std::vector<std::uint8_t>& b, double c = kCoastScaleKm) { return coast_distance_mesh(a,b,c); }
inline auto monthlyTemperaturesCells(const std::vector<double>& a, const std::vector<double>& b, const std::vector<double>& c) { return monthly_temperatures_cells(a,b,c); }

// surface_corrections_cells camelCase with many overloads (delegate via templates? explicit)
inline auto surfaceCorrectionsCells(const std::vector<double>& a, const std::vector<double>& b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<double>* e = nullptr, const std::vector<int>* f = nullptr, const std::vector<double>* g = nullptr, double h = kCoastScaleKm) {
    return surface_corrections_cells(a,b,c,d,e,f,g,h);
}
inline auto surfaceCorrectionsCells(const std::vector<double>& a, double b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<double>* e = nullptr, const std::vector<int>* f = nullptr, const std::vector<double>* g = nullptr, double h = kCoastScaleKm) {
    return surface_corrections_cells(a,b,c,d,e,f,g,h);
}
inline auto surfaceCorrectionsCells(const std::vector<double>& a, const std::vector<double>& b, bool c, const std::vector<double>& d,
    const std::vector<double>* e = nullptr, const std::vector<int>* f = nullptr, const std::vector<double>* g = nullptr, double h = kCoastScaleKm) {
    return surface_corrections_cells(a,b,c,d,e,f,g,h);
}
inline auto surfaceCorrectionsCells(const std::vector<double>& a, double b, bool c, const std::vector<double>& d,
    const std::vector<double>* e = nullptr, const std::vector<int>* f = nullptr, const std::vector<double>* g = nullptr, double h = kCoastScaleKm) {
    return surface_corrections_cells(a,b,c,d,e,f,g,h);
}

// d_coast vector (by value) camelCase
inline auto surfaceCorrectionsCells(const std::vector<double>& a, const std::vector<double>& b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<double>& e, double f = kCoastScaleKm) {
    return surface_corrections_cells(a, b, c, d, e, f);
}
inline auto surfaceCorrectionsCells(const std::vector<double>& a, double b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<double>& e, double f = kCoastScaleKm) {
    std::vector<double> hv(a.size(), b);
    return surface_corrections_cells(a, hv, c, d, e, f);
}
// edges nested camelCase
inline auto surfaceCorrectionsCells(const std::vector<double>& a, const std::vector<double>& b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<std::vector<int>>& e, const std::vector<double>& f, double g = kCoastScaleKm) {
    return surface_corrections_cells(a, b, c, d, e, f, g);
}
inline auto surfaceCorrectionsCells(const std::vector<double>& a, double b, const std::vector<bool>& c, const std::vector<double>& d,
    const std::vector<std::vector<int>>& e, const std::vector<double>& f, double g = kCoastScaleKm) {
    std::vector<double> hv(a.size(), b);
    return surface_corrections_cells(a, hv, c, d, e, f, g);
}

inline auto surfaceCorrectionsMesh(const CellGraph& a, const std::vector<double>& b, const std::vector<double>& c, const std::vector<bool>& d,
    const std::vector<double>* e = nullptr, double f = kCoastScaleKm) {
    return surface_corrections_mesh(a,b,c,d,e,f);
}
inline auto surfaceCorrectionsMesh(const CellGraph& a, const std::vector<double>& b, double c, const std::vector<bool>& d,
    const std::vector<double>* e = nullptr, double f = kCoastScaleKm) {
    return surface_corrections_mesh(a,b,c,d,e,f);
}
inline auto surfaceCorrectionsMesh(const CellGraph& a, const std::vector<double>& b, const std::vector<double>& c, bool d,
    const std::vector<double>* e = nullptr, double f = kCoastScaleKm) {
    return surface_corrections_mesh(a,b,c,d,e,f);
}
inline auto surfaceCorrectionsMesh(const CellGraph& a, const std::vector<double>& b, double c, bool d,
    const std::vector<double>* e = nullptr, double f = kCoastScaleKm) {
    return surface_corrections_mesh(a,b,c,d,e,f);
}

inline auto surfaceCorrectionsMonthlyCells(const std::vector<double>& a, const std::vector<std::vector<double>>& b, const std::vector<double>& c, double d = 6.5) {
    return surface_corrections_monthly_cells(a,b,c,d);
}
inline auto surfaceCorrectionsMonthlyCells(const std::vector<double>& a, const std::vector<std::vector<double>>& b, double c, double d = 6.5) {
    return surface_corrections_monthly_cells(a,b,c,d);
}
inline auto surfaceCorrectionsMonthlyMesh(const CellGraph& a, const std::vector<double>& b, const std::vector<std::vector<double>>& c, const std::vector<double>& d, double e = 6.5) {
    return surface_corrections_monthly_mesh(a,b,c,d,e);
}
inline auto surfaceCorrectionsMonthlyMesh(const CellGraph& a, const std::vector<double>& b, const std::vector<std::vector<double>>& c, double d, double e = 6.5) {
    return surface_corrections_monthly_mesh(a,b,c,d,e);
}

// snake_case alias for _mesh_edges_arrays already defined.

} // namespace riftfall::sgm::climate
