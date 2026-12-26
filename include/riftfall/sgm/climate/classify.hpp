#pragma once

// Port of planetgen/climate/classify.py (W28d). HEADER-ONLY, std-only.
// [G] Decisions:
//  - Raster (2D ny x nx) arrays are std::vector<std::vector<...>> (ny rows, nx cols);
//    monthly fields are std::vector of 12 such grids. Cell/mesh fields are flat (N,).
//  - Errors are thrown as std::invalid_argument (Python ValueError).
//  - Biomes table defaults to WHITTAKER_BIOMES when nullptr.
//  - Mesh smoothing uses CellGraph.neighbors when present; otherwise no smoothing.
//  - All formulas/constants copied from classify.py.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate {

inline constexpr int MONTH_COUNT = 12;

inline constexpr int GROUP_A = 1;
inline constexpr int GROUP_B = 2;
inline constexpr int GROUP_C = 3;
inline constexpr int GROUP_D = 4;
inline constexpr int GROUP_E = 5;

inline constexpr double WINTER_SHARE = 2.0 / 3.0;
inline constexpr double DRY_SUMMER_RATIO = 1.0 / 3.0;
inline constexpr double DRY_WINTER_RATIO = 1.0 / 10.0;
inline constexpr double DESERT_SHARE = 0.5;
inline constexpr double HOT_MONTH_C = 22.0;
inline constexpr double WARM_THRESHOLD_C = 10.0;
inline constexpr double COLD_LIMIT_C = -38.0;
inline constexpr double AF_DRIEST_MM = 60.0;
inline constexpr double AM_BASE_MM = 100.0;

inline constexpr double HARGREAVES_C = 0.0023;
inline constexpr double HARGREAVES_OFFSET_C = 17.8;
inline constexpr double DT_DIVISOR = 3.0;
inline constexpr double DT_MIN_K = 2.0;
inline constexpr double DT_MAX_K = 20.0;
inline constexpr double SOLAR_W_TO_MJ = 86400.0e-6;
inline constexpr double YEAR_DAYS = 365.25;
inline constexpr double DAYS_PER_MONTH = YEAR_DAYS / MONTH_COUNT;

inline constexpr double BIOME_T_SCALE_K = 50.0;
inline constexpr double BIOME_P_SCALE_MM = 3000.0;
inline constexpr double _TINY = 1.0e-9;

inline constexpr double MONTH0_NORTH = 4.0;
inline constexpr double MONTH0_SOUTH = 10.0;

inline constexpr int kClassifyDefaultBelts = 36;

struct Biome {
    int id = 0;
    std::string name;
    std::vector<std::pair<double, double>> points;
};

inline const std::vector<Biome>& whittakerBiomes() {
    static const std::vector<Biome> t = {
        {1, "TropicalRainForest", {{26.0, 2600.0}}},
        {2, "TropicalSeasonalForest", {{24.0, 1600.0}, {21.0, 1300.0}}},
        {3, "Savanna", {{23.0, 700.0}, {23.0, 1000.0}}},
        {4, "SubtropicalDesert", {{29.0, 80.0}}},
        {5, "WoodlandShrubland", {{17.0, 450.0}, {17.0, 650.0}}},
        {6, "TemperateRainForest", {{10.0, 2400.0}, {16.0, 2000.0}}},
        {7, "TemperateDeciduousForest", {{10.0, 900.0}, {10.0, 1300.0}}},
        {8, "TemperateGrassland", {{7.0, 400.0}, {7.0, 600.0}}},
        {9, "BorealForest", {{-2.0, 450.0}, {-2.0, 700.0}}},
        {10, "DesertScrub", {{14.0, 150.0}, {8.0, 100.0}}},
        {11, "Tundra", {{-4.0, 150.0}, {-1.0, 250.0}}},
        {12, "PolarIce", {{-16.0, 100.0}}},
    };
    return t;
}

inline std::map<int, std::string> koppenSubgroupLetters() {
    return {
        {1, "f"}, {2, "m"}, {3, "w"},
        {4, "Wh"}, {5, "Wk"}, {6, "Sh"}, {7, "Sk"},
        {8, "fa"}, {9, "fb"}, {10, "fc"}, {11, "fd"},
        {12, "sa"}, {13, "sb"}, {14, "sc"}, {15, "sd"},
        {16, "wa"}, {17, "wb"}, {18, "wc"}, {19, "wd"},
        {20, "T"}, {21, "F"},
    };
}

inline std::string koppen_str(int code) {
    code = code & 0xFF;
    int group = code >> 5;
    int sub = code & 0x1F;
    static const std::map<int, char> gl = {{1, 'A'}, {2, 'B'}, {3, 'C'}, {4, 'D'}, {5, 'E'}};
    auto git = gl.find(group);
    if (git == gl.end()) return "?";
    auto _ksl = koppenSubgroupLetters();
    auto sit = _ksl.find(sub);
    if (sit == _ksl.end()) return "?";
    std::string letters = sit->second;
    if (letters.size() == 2 && (letters[0] == 'W' || letters[0] == 'S')) {
        return std::string(1, git->second) + letters[0] + letters[1];
    }
    return std::string(1, git->second) + letters;
}

inline std::string biome_name(int biome_id) {
    for (const auto& b : whittakerBiomes()) {
        if (b.id == biome_id) return b.name;
    }
    return "?";
}

inline void requireFinite(const std::vector<double>& v, const std::string& name) {
    for (double x : v) if (!std::isfinite(x)) throw std::invalid_argument(name + ": NaN/inf");
}

inline std::vector<double> satVaporPressure(const std::vector<double>& t) {
    std::vector<double> out(t.size());
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (!std::isfinite(t[i])) throw std::invalid_argument("t_c: NaN/inf");
        double tsafe = t[i] < -240.0 ? -240.0 : t[i];
        double denom = 243.04 + tsafe;
        if (denom <= 0.0) denom = 1.0;
        double e = 611.2 * std::exp(17.625 * tsafe / denom);
        if (t[i] < -240.0) e = 0.0;
        out[i] = e;
    }
    return out;
}

inline double thermalEquatorLat(const std::vector<double>& zonal_t,
                               const std::vector<double>& lat_deg) {
    if (zonal_t.empty()) return 0.0;
    if (zonal_t.size() != lat_deg.size()) throw std::invalid_argument("thermalEquatorLat: size mismatch");
    double mn = zonal_t[0], mx = zonal_t[0];
    for (double x : zonal_t) { if (x < mn) mn = x; if (x > mx) mx = x; }
    if (mx - mn < 1.0e-9) return 0.0;
    std::size_t arg = 0;
    for (std::size_t i = 1; i < zonal_t.size(); ++i) if (zonal_t[i] > zonal_t[arg]) arg = i;
    return lat_deg[arg];
}
inline std::vector<std::vector<std::vector<double>>> monthlyPrecipClimatology(
    const std::vector<std::vector<double>>& precip_mm_year,
    const std::vector<std::vector<std::vector<double>>>& t_month) {
    if (precip_mm_year.empty()) throw std::invalid_argument("precip_mm_year: empty");
    int ny = (int)precip_mm_year.size();
    int nx = (int)precip_mm_year[0].size();
    for (int y = 0; y < ny; ++y) {
        if ((int)precip_mm_year[y].size() != nx) throw std::invalid_argument("precip_mm_year: ragged");
        for (int x = 0; x < nx; ++x) if (!std::isfinite(precip_mm_year[y][x])) throw std::invalid_argument("precip_mm_year: NaN/inf");
    }
    if ((int)t_month.size() != MONTH_COUNT) throw std::invalid_argument("t_month: need 12 months");
    int ncell = ny * nx;
    std::vector<double> pflat(ncell);
    std::vector<double> tflat(MONTH_COUNT * ncell);
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            pflat[y * nx + x] = precip_mm_year[y][x];
            for (int m = 0; m < MONTH_COUNT; ++m) {
                if ((int)t_month[m].size() != ny || (int)t_month[m][y].size() != nx)
                    throw std::invalid_argument("t_month: shape mismatch");
                if (!std::isfinite(t_month[m][y][x])) throw std::invalid_argument("t_month: NaN/inf");
                tflat[m * ncell + y * nx + x] = t_month[m][y][x];
            }
        }
    std::vector<double> eflat = satVaporPressure(tflat);
    std::vector<double> total(ncell, 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int c = 0; c < ncell; ++c) total[c] += eflat[m * ncell + c];
    std::vector<double> safe(ncell);
    for (int c = 0; c < ncell; ++c) safe[c] = std::max(total[c], _TINY);
    std::vector<double> w(MONTH_COUNT * ncell);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int c = 0; c < ncell; ++c) {
            double ww = eflat[m * ncell + c] / safe[c];
            if (ww < 1.0e-6) ww = 1.0e-6;
            w[m * ncell + c] = ww;
        }
    std::vector<double> wsum(ncell, 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int c = 0; c < ncell; ++c) wsum[c] += w[m * ncell + c];
    std::vector<double> out(MONTH_COUNT * ncell);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int c = 0; c < ncell; ++c) {
            out[m * ncell + c] = (w[m * ncell + c] / wsum[c]) * pflat[c];
        }
    std::vector<std::vector<std::vector<double>>> res(MONTH_COUNT,
        std::vector<std::vector<double>>(ny, std::vector<double>(nx, 0.0)));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                res[m][y][x] = out[m * ncell + y * nx + x];
    return res;
}

inline std::vector<std::vector<double>> monthlyPrecipClimatologyCells(
    const std::vector<double>& precip_mm_year,
    const std::vector<std::vector<double>>& t_month) {
    if (t_month.size() != (std::size_t)MONTH_COUNT) throw std::invalid_argument("t_month: need 12 months");
    int n = (int)precip_mm_year.size();
    if (n == 0) throw std::invalid_argument("precip_mm_year: empty");
    for (int i = 0; i < n; ++i) if (!std::isfinite(precip_mm_year[i])) throw std::invalid_argument("precip_mm_year: NaN/inf");
    for (int m = 0; m < MONTH_COUNT; ++m) {
        if ((int)t_month[m].size() != n) throw std::invalid_argument("t_month: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite(t_month[m][i])) throw std::invalid_argument("t_month: NaN/inf");
    }
    std::vector<double> tflat(MONTH_COUNT * n);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) tflat[m * n + i] = t_month[m][i];
    std::vector<double> eflat = satVaporPressure(tflat);
    std::vector<double> total(n, 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) total[i] += eflat[m * n + i];
    std::vector<double> safe(n);
    for (int i = 0; i < n; ++i) safe[i] = std::max(total[i], _TINY);
    std::vector<double> w(MONTH_COUNT * n);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) {
            double ww = eflat[m * n + i] / safe[i];
            if (ww < 1.0e-6) ww = 1.0e-6;
            w[m * n + i] = ww;
        }
    std::vector<double> wsum(n, 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) wsum[i] += w[m * n + i];
    std::vector<double> out(MONTH_COUNT * n);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) out[m * n + i] = (w[m * n + i] / wsum[i]) * precip_mm_year[i];
    std::vector<std::vector<double>> res(MONTH_COUNT, std::vector<double>(n));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) res[m][i] = out[m * n + i];
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) if (!std::isfinite(res[m][i])) throw std::invalid_argument("monthly_precip_climatology_cells: NaN/inf");
    return res;
}

inline double thermalEquatorLatCells(
    const std::vector<std::vector<double>>& t_month,
    const std::vector<double>& lat_deg,
    const std::vector<double>* areas = nullptr,
    int belts = kClassifyDefaultBelts) {
    if (t_month.size() != (std::size_t)MONTH_COUNT) throw std::invalid_argument("t_month: need 12 months");
    int n = (int)lat_deg.size();
    if (n == 0) throw std::invalid_argument("t_month: empty cells");
    for (int m = 0; m < MONTH_COUNT; ++m) {
        if ((int)t_month[m].size() != n) throw std::invalid_argument("t_month: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite(t_month[m][i])) throw std::invalid_argument("t_month: NaN/inf");
    }
    for (int i = 0; i < n; ++i) if (!std::isfinite(lat_deg[i])) throw std::invalid_argument("lat_deg: NaN/inf");
    if (n > 0 && (*std::min_element(lat_deg.begin(), lat_deg.end()) < -90.0 ||
                  *std::max_element(lat_deg.begin(), lat_deg.end()) > 90.0))
        throw std::invalid_argument("lat_deg: out of range");
    std::vector<double> w(n, 1.0);
    if (areas) {
        if ((int)areas->size() != n) throw std::invalid_argument("areas: shape mismatch");
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite((*areas)[i])) throw std::invalid_argument("areas: NaN/inf");
            if ((*areas)[i] <= 0.0) throw std::invalid_argument("areas: must be >0");
            w[i] = (*areas)[i];
        }
    }
    if (belts < 2) throw std::invalid_argument("belts: >=2");
    int b = belts;
    std::vector<double> mat(n, 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (int m = 0; m < MONTH_COUNT; ++m) s += t_month[m][i];
        mat[i] = s / MONTH_COUNT;
    }
    auto beltIndex = [&](double lat) {
        int idx = (int)std::floor((90.0 - lat) * ((double)b / 180.0));
        if (idx < 0) idx = 0;
        if (idx > b - 1) idx = b - 1;
        return idx;
    };
    std::vector<double> num(b, 0.0), den(b, 0.0);
    for (int i = 0; i < n; ++i) {
        int idx = beltIndex(lat_deg[i]);
        num[idx] += mat[i] * w[i];
        den[idx] += w[i];
    }
    int active = 0;
    for (int k = 0; k < b; ++k) if (den[k] > 0.0) ++active;
    if (active <= 1) return 0.0;
    std::vector<double> z(b, -1e300);
    for (int k = 0; k < b; ++k) {
        if (den[k] > 0.0) z[k] = num[k] / den[k];
    }
    double mx = -1e300, mn = 1e300;
    for (int k = 0; k < b; ++k) if (den[k] > 0.0) { if (z[k] > mx) mx = z[k]; if (z[k] < mn) mn = z[k]; }
    if (mx - mn < 1.0e-9) return 0.0;
    int arg = -1;
    for (int k = 0; k < b; ++k) {
        if (den[k] <= 0.0) continue;
        if (arg == -1 || z[k] > z[arg]) arg = k;
    }
    double center = 90.0 - ((double)arg + 0.5) * (180.0 / (double)b);
    return center;
}

inline std::vector<std::vector<double>> smooth3x3Grid(const std::vector<std::vector<double>>& f) {
    int ny = (int)f.size();
    int nx = ny ? (int)f[0].size() : 0;
    std::vector<std::vector<double>> cols(ny, std::vector<double>(nx + 2));
    for (int y = 0; y < ny; ++y) {
        cols[y][0] = f[y][nx - 1];
        for (int x = 0; x < nx; ++x) cols[y][x + 1] = f[y][x];
        cols[y][nx + 1] = f[y][0];
    }
    std::vector<std::vector<double>> rows(ny + 2, std::vector<double>(nx + 2));
    for (int x = 0; x < nx + 2; ++x) {
        rows[0][x] = cols[0][x];
        rows[ny + 1][x] = cols[ny - 1][x];
    }
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx + 2; ++x) rows[y + 1][x] = cols[y][x];
    std::vector<std::vector<double>> out(ny, std::vector<double>(nx, 0.0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x)
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di)
                    out[y][x] += rows[y + 1 + dj][x + 1 + di];
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) out[y][x] /= 9.0;
    return out;
}

inline std::vector<double> smoothCells(const std::vector<double>& field,
                                       const std::vector<std::vector<int>>& neighbors) {
    int n = (int)field.size();
    if (n == 0) throw std::invalid_argument("field: empty");
    for (int i = 0; i < n; ++i) if (!std::isfinite(field[i])) throw std::invalid_argument("field: NaN/inf");
    if ((int)neighbors.size() != n) throw std::invalid_argument("neighbors: length mismatch");
    std::vector<double> out(n);
    for (int i = 0; i < n; ++i) {
        double total = field[i];
        int count = 1;
        std::set<int> seen;
        std::vector<int> row = neighbors[i];
        for (int raw : row) {
            int j = raw;
            if (j < 0 || j >= n) throw std::invalid_argument("neighbors: index out of range");
            if (j == i) throw std::invalid_argument("neighbors: self");
            if (seen.count(j)) throw std::invalid_argument("neighbors: duplicate");
            seen.insert(j);
            total += field[j];
            ++count;
        }
        out[i] = total / count;
        if (!std::isfinite(out[i])) throw std::invalid_argument("smooth_cells: NaN/inf");
    }
    return out;
}

inline std::vector<std::vector<double>> smoothCellsStack(
    const std::vector<std::vector<double>>& field,
    const std::vector<std::vector<int>>& neighbors) {
    int mcount = (int)field.size();
    std::vector<std::vector<double>> res(mcount);
    for (int m = 0; m < mcount; ++m) res[m] = smoothCells(field[m], neighbors);
    return res;
}
inline std::vector<std::vector<uint8_t>> nearestBiomeGrid(
    const std::vector<std::vector<double>>& t_year,
    const std::vector<std::vector<double>>& p_year,
    const std::vector<Biome>& biomes) {
    int ny = (int)t_year.size();
    int nx = ny ? (int)t_year[0].size() : 0;
    std::vector<std::vector<uint8_t>> best(ny, std::vector<uint8_t>(nx, 0));
    std::vector<std::vector<double>> bestD(ny, std::vector<double>(nx, 1e300));
    std::vector<Biome> bs = biomes;
    std::sort(bs.begin(), bs.end(), [](const Biome&a, const Biome&b){ return a.id < b.id; });
    for (const auto& biome : bs) {
        for (const auto& pt : biome.points) {
            double tref = pt.first, pref = pt.second;
            for (int y = 0; y < ny; ++y) {
                for (int x = 0; x < nx; ++x) {
                    double dt = (t_year[y][x] - tref) / BIOME_T_SCALE_K;
                    double dp = (p_year[y][x] - pref) / BIOME_P_SCALE_MM;
                    double d = dt * dt + dp * dp;
                    if (d < bestD[y][x] - _TINY) {
                        best[y][x] = (uint8_t)biome.id;
                        bestD[y][x] = d;
                    }
                }
            }
        }
    }
    return best;
}

inline std::vector<uint8_t> nearestBiomeCells(
    const std::vector<double>& t_year,
    const std::vector<double>& p_year,
    const std::vector<Biome>& biomes) {
    int n = (int)t_year.size();
    std::vector<uint8_t> best(n, 0);
    std::vector<double> bestD(n, 1e300);
    std::vector<Biome> bs = biomes;
    std::sort(bs.begin(), bs.end(), [](const Biome&a, const Biome&b){ return a.id < b.id; });
    for (const auto& biome : bs) {
        for (const auto& pt : biome.points) {
            double tref = pt.first, pref = pt.second;
            for (int i = 0; i < n; ++i) {
                double dt = (t_year[i] - tref) / BIOME_T_SCALE_K;
                double dp = (p_year[i] - pref) / BIOME_P_SCALE_MM;
                double d = dt * dt + dp * dp;
                if (d < bestD[i] - _TINY) {
                    best[i] = (uint8_t)biome.id;
                    bestD[i] = d;
                }
            }
        }
    }
    return best;
}

struct ClassifyResult {
    int ny = 0, nx = 0;
    std::vector<std::vector<uint8_t>> koppen;
    std::vector<std::vector<uint8_t>> biome_id;
    std::vector<std::vector<uint8_t>> aridity;
    std::vector<std::vector<double>> t_max;
    std::vector<std::vector<double>> t_min;
    std::vector<std::vector<double>> mat;
    std::vector<std::vector<double>> p_ann;
    std::vector<std::vector<double>> p_th;
    double thermal_equator_lat = 0.0;
};

struct ClassifyCellsResult {
    std::vector<uint8_t> koppen;
    std::vector<uint8_t> biome_id;
    std::vector<uint8_t> aridity;
    std::vector<double> t_max;
    std::vector<double> t_min;
    std::vector<double> mat;
    std::vector<double> p_ann;
    std::vector<double> p_th;
    double thermal_equator_lat = 0.0;
};
inline ClassifyResult classify(
    const std::vector<std::vector<std::vector<double>>>& t_month,
    const std::vector<std::vector<double>>& precip_mm_year,
    const std::vector<double>& lat_deg,
    const std::vector<std::vector<std::vector<double>>>& sbar_month,
    const std::vector<std::vector<std::vector<double>>>* precip_month = nullptr,
    const std::vector<Biome>* biomes = nullptr) {
    if (precip_mm_year.empty()) throw std::invalid_argument("precip_mm_year: empty");
    int ny = (int)precip_mm_year.size();
    int nx = (int)precip_mm_year[0].size();
    for (int y = 0; y < ny; ++y) {
        if ((int)precip_mm_year[y].size() != nx) throw std::invalid_argument("precip_mm_year: ragged");
        for (int x = 0; x < nx; ++x) if (!std::isfinite(precip_mm_year[y][x])) throw std::invalid_argument("precip_mm_year: NaN/inf");
    }
    if ((int)lat_deg.size() != ny) throw std::invalid_argument("lat_deg: shape mismatch");
    for (int y = 0; y < ny; ++y) if (!std::isfinite(lat_deg[y])) throw std::invalid_argument("lat_deg: NaN/inf");
    if ((int)t_month.size() != MONTH_COUNT) throw std::invalid_argument("t_month: need 12 months");
    if ((int)sbar_month.size() != MONTH_COUNT) throw std::invalid_argument("sbar_month: need 12 months");
    for (int m = 0; m < MONTH_COUNT; ++m) {
        if ((int)t_month[m].size() != ny) throw std::invalid_argument("t_month: shape mismatch");
        if ((int)sbar_month[m].size() != ny) throw std::invalid_argument("sbar_month: shape mismatch");
        for (int y = 0; y < ny; ++y) {
            if ((int)t_month[m][y].size() != nx) throw std::invalid_argument("t_month: shape mismatch");
            if ((int)sbar_month[m][y].size() != nx) throw std::invalid_argument("sbar_month: shape mismatch");
            for (int x = 0; x < nx; ++x) {
                if (!std::isfinite(t_month[m][y][x])) throw std::invalid_argument("t_month: NaN/inf");
                if (!std::isfinite(sbar_month[m][y][x])) throw std::invalid_argument("sbar_month: NaN/inf");
            }
        }
    }
    std::vector<std::vector<double>> p_ann(ny, std::vector<double>(nx));
    for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) p_ann[y][x] = precip_mm_year[y][x];
    std::vector<std::vector<double>> p_ann_s = smooth3x3Grid(p_ann);
    std::vector<std::vector<std::vector<double>>> p_m;
    if (precip_month) {
        if ((int)precip_month->size() != MONTH_COUNT) throw std::invalid_argument("precip_month: need 12 months");
        p_m = *precip_month;
        for (int m = 0; m < MONTH_COUNT; ++m) {
            if ((int)p_m[m].size() != ny) throw std::invalid_argument("precip_month: shape mismatch");
            for (int y = 0; y < ny; ++y) {
                if ((int)p_m[m][y].size() != nx) throw std::invalid_argument("precip_month: shape mismatch");
                for (int x = 0; x < nx; ++x) if (!std::isfinite(p_m[m][y][x])) throw std::invalid_argument("precip_month: NaN/inf");
            }
        }
    } else {
        p_m = monthlyPrecipClimatology(precip_mm_year, t_month);
    }
    std::vector<std::vector<std::vector<double>>> t_s(MONTH_COUNT);
    std::vector<std::vector<std::vector<double>>> p_s(MONTH_COUNT);
    for (int m = 0; m < MONTH_COUNT; ++m) {
        t_s[m] = smooth3x3Grid(t_month[m]);
        p_s[m] = smooth3x3Grid(p_m[m]);
    }
    std::vector<std::vector<double>> mat(ny, std::vector<double>(nx, 0.0));
    std::vector<std::vector<double>> t_max(ny, std::vector<double>(nx, -1e300));
    std::vector<std::vector<double>> t_min(ny, std::vector<double>(nx, 1e300));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            double s = 0.0;
            for (int m = 0; m < MONTH_COUNT; ++m) {
                s += t_s[m][y][x];
                if (t_s[m][y][x] > t_max[y][x]) t_max[y][x] = t_s[m][y][x];
                if (t_s[m][y][x] < t_min[y][x]) t_min[y][x] = t_s[m][y][x];
            }
            mat[y][x] = s / MONTH_COUNT;
        }
    std::vector<double> zonal(ny, 0.0);
    for (int y = 0; y < ny; ++y) {
        double s = 0.0;
        for (int m = 0; m < MONTH_COUNT; ++m)
            for (int x = 0; x < nx; ++x) s += t_s[m][y][x];
        zonal[y] = s / (MONTH_COUNT * nx);
    }
    double lat_te = thermalEquatorLat(zonal, lat_deg);
    std::vector<double> m0(ny);
    for (int y = 0; y < ny; ++y) m0[y] = (lat_deg[y] > lat_te) ? MONTH0_NORTH : MONTH0_SOUTH;
    std::vector<std::vector<std::vector<char>>> summer(MONTH_COUNT,
        std::vector<std::vector<char>>(ny, std::vector<char>(nx, 0)));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int y = 0; y < ny; ++y) {
            double phase = std::cos(2.0 * kPi * ((double)m - m0[y]) / MONTH_COUNT);
            for (int x = 0; x < nx; ++x) summer[m][y][x] = phase > 0.0 ? 1 : 0;
        }
    std::vector<std::vector<double>> p_winter(ny, std::vector<double>(nx, 0.0));
    std::vector<std::vector<double>> p_summer(ny, std::vector<double>(nx, 0.0));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                if (summer[m][y][x]) p_summer[y][x] += p_s[m][y][x];
                else p_winter[y][x] += p_s[m][y][x];
            }
    std::vector<std::vector<double>> frac_w(ny, std::vector<double>(nx, 0.0));
    std::vector<std::vector<double>> frac_s(ny, std::vector<double>(nx, 0.0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            double safe = std::max(p_ann_s[y][x], _TINY);
            if (p_ann_s[y][x] > _TINY) {
                frac_w[y][x] = p_winter[y][x] / safe;
                frac_s[y][x] = p_summer[y][x] / safe;
            }
        }
    std::vector<std::vector<double>> p_th(ny, std::vector<double>(nx, 0.0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            if (frac_w[y][x] >= WINTER_SHARE) p_th[y][x] = 2.0 * mat[y][x];
            else if (frac_s[y][x] >= WINTER_SHARE) p_th[y][x] = 2.0 * mat[y][x] + 28.0;
            else p_th[y][x] = 2.0 * mat[y][x] + 14.0;
        }
    std::vector<std::vector<uint8_t>> group(ny, std::vector<uint8_t>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            bool is_b = p_ann_s[y][x] < p_th[y][x];
            uint8_t g;
            if (is_b) g = GROUP_B;
            else if (mat[y][x] >= 18.0) g = GROUP_A;
            else if (t_min[y][x] > -3.0) g = GROUP_C;
            else if (t_max[y][x] >= 10.0) g = GROUP_D;
            else g = GROUP_E;
            group[y][x] = g;
        }
    const double BIG = 1.0e30;
    std::vector<std::vector<double>> p_dry(ny, std::vector<double>(nx, 1e300));
    std::vector<std::vector<double>> p_dry_summer(ny, std::vector<double>(nx, BIG));
    std::vector<std::vector<double>> p_wet_winter(ny, std::vector<double>(nx, -BIG));
    std::vector<std::vector<double>> p_dry_winter(ny, std::vector<double>(nx, BIG));
    std::vector<std::vector<double>> p_wet_summer(ny, std::vector<double>(nx, -BIG));
    std::vector<std::vector<int>> n_hot(ny, std::vector<int>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            double mn = p_s[0][y][x];
            for (int m = 1; m < MONTH_COUNT; ++m) if (p_s[m][y][x] < mn) mn = p_s[m][y][x];
            p_dry[y][x] = mn;
            double ds = BIG;
            for (int m = 0; m < MONTH_COUNT; ++m) if (summer[m][y][x]) if (p_s[m][y][x] < ds) ds = p_s[m][y][x];
            p_dry_summer[y][x] = ds;
            double ww = -BIG;
            for (int m = 0; m < MONTH_COUNT; ++m) if (!summer[m][y][x]) if (p_s[m][y][x] > ww) ww = p_s[m][y][x];
            p_wet_winter[y][x] = ww;
            double dw = BIG;
            for (int m = 0; m < MONTH_COUNT; ++m) if (!summer[m][y][x]) if (p_s[m][y][x] < dw) dw = p_s[m][y][x];
            p_dry_winter[y][x] = dw;
            double ws = -BIG;
            for (int m = 0; m < MONTH_COUNT; ++m) if (summer[m][y][x]) if (p_s[m][y][x] > ws) ws = p_s[m][y][x];
            p_wet_summer[y][x] = ws;
            int cnt = 0;
            for (int m = 0; m < MONTH_COUNT; ++m) if (t_s[m][y][x] > WARM_THRESHOLD_C) ++cnt;
            n_hot[y][x] = cnt;
        }
    std::vector<std::vector<char>> s_cond(ny, std::vector<char>(nx, 0));
    std::vector<std::vector<char>> w_cond(ny, std::vector<char>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            s_cond[y][x] = (p_dry_summer[y][x] < DRY_SUMMER_RATIO * p_wet_winter[y][x]) ? 1 : 0;
            w_cond[y][x] = (p_dry_winter[y][x] < DRY_WINTER_RATIO * p_wet_summer[y][x]) ? 1 : 0;
        }
    std::vector<std::vector<int>> third(ny, std::vector<int>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            if (t_max[y][x] >= HOT_MONTH_C) third[y][x] = 0;
            else if (n_hot[y][x] >= 4) third[y][x] = 1;
            else if (t_min[y][x] > COLD_LIMIT_C) third[y][x] = 2;
            else third[y][x] = 3;
        }
    const int SUB_SA = 12, SUB_WA = 16, SUB_FA = 8;
    std::vector<std::vector<int>> cd_base(ny, std::vector<int>(nx, SUB_FA));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            if (s_cond[y][x]) cd_base[y][x] = SUB_SA;
            else if (w_cond[y][x]) cd_base[y][x] = SUB_WA;
            else cd_base[y][x] = SUB_FA;
        }
    std::vector<std::vector<int>> sub_cd(ny, std::vector<int>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) sub_cd[y][x] = cd_base[y][x] + third[y][x];
    const int SUB_F=1,SUB_M=2,SUB_W=3,SUB_WH=4,SUB_WK=5,SUB_SH=6,SUB_SK=7,SUB_T=20,SUB_EF=21;
    std::vector<std::vector<uint8_t>> sub(ny, std::vector<uint8_t>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            bool is_a = group[y][x] == GROUP_A;
            bool is_b = group[y][x] == GROUP_B;
            bool is_e = group[y][x] == GROUP_E;
            int val = sub_cd[y][x];
            if (is_a) {
                if (p_dry[y][x] >= AF_DRIEST_MM) val = SUB_F;
                else if (p_dry[y][x] >= AM_BASE_MM - p_ann_s[y][x] / 25.0) val = SUB_M;
                else val = SUB_W;
            } else if (is_b) {
                if (p_ann_s[y][x] < DESERT_SHARE * p_th[y][x]) {
                    if (mat[y][x] >= 18.0) val = SUB_WH; else val = SUB_WK;
                } else {
                    if (mat[y][x] >= 18.0) val = SUB_SH; else val = SUB_SK;
                }
            } else if (is_e) {
                if (t_max[y][x] > 0.0) val = SUB_T; else val = SUB_EF;
            }
            sub[y][x] = (uint8_t)val;
        }
    std::vector<std::vector<uint8_t>> koppen(ny, std::vector<uint8_t>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) koppen[y][x] = (uint8_t)((group[y][x] << 5) | sub[y][x]);
    const std::vector<Biome>& table = biomes ? *biomes : whittakerBiomes();
    std::vector<std::vector<uint8_t>> biome_id = nearestBiomeGrid(mat, p_ann_s, table);
    std::vector<std::vector<std::vector<double>>> raG(MONTH_COUNT, std::vector<std::vector<double>>(ny, std::vector<double>(nx)));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) raG[m][y][x] = sbar_month[m][y][x] * SOLAR_W_TO_MJ;
    std::vector<std::vector<double>> dt_h(ny, std::vector<double>(nx));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            double v = (t_max[y][x] - t_min[y][x]) / DT_DIVISOR;
            if (v < DT_MIN_K) v = DT_MIN_K;
            if (v > DT_MAX_K) v = DT_MAX_K;
            dt_h[y][x] = v;
        }
    std::vector<std::vector<double>> pet_year(ny, std::vector<double>(nx, 0.0));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                double clipped = t_s[m][y][x] + HARGREAVES_OFFSET_C;
                if (clipped < 0.0) clipped = 0.0;
                double pd = HARGREAVES_C * raG[m][y][x] * clipped * std::sqrt(dt_h[y][x]);
                pet_year[y][x] += pd;
            }
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) pet_year[y][x] *= DAYS_PER_MONTH;
    std::vector<std::vector<uint8_t>> aridity(ny, std::vector<uint8_t>(nx, 0));
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            double safe_pet = std::max(pet_year[y][x], _TINY);
            double a = 100.0 * p_ann_s[y][x] / safe_pet;
            if (a < 0) { a = 0; } if (a > 255) { a = 255; } (void)0;
            uint8_t av = (uint8_t)std::lround(a);
            if (pet_year[y][x] <= _TINY) av = 255;
            aridity[y][x] = av;
        }
    ClassifyResult res;
    res.ny = ny; res.nx = nx;
    res.koppen = koppen;
    res.biome_id = biome_id;
    res.aridity = aridity;
    res.t_max = t_max;
    res.t_min = t_min;
    res.mat = mat;
    res.p_ann = p_ann_s;
    res.p_th = p_th;
    res.thermal_equator_lat = lat_te;
    return res;
}inline ClassifyCellsResult classifyCells(
    const std::vector<std::vector<double>>& t_month,
    const std::vector<double>& precip_mm_year,
    const std::vector<double>& lat_deg,
    const std::vector<std::vector<double>>& sbar_month,
    const std::vector<std::vector<double>>* precip_month = nullptr,
    const std::vector<Biome>* biomes = nullptr,
    const std::vector<std::vector<int>>* neighbors = nullptr,
    const std::vector<double>* areas = nullptr) {
    if (t_month.size() != (std::size_t)MONTH_COUNT) throw std::invalid_argument("t_month: need 12 months");
    int n = (int)precip_mm_year.size();
    if (n == 0) throw std::invalid_argument("precip_mm_year: empty");
    for (int i = 0; i < n; ++i) if (!std::isfinite(precip_mm_year[i])) throw std::invalid_argument("precip_mm_year: NaN/inf");
    if ((int)lat_deg.size() != n) throw std::invalid_argument("lat_deg: shape mismatch");
    for (int i = 0; i < n; ++i) if (!std::isfinite(lat_deg[i])) throw std::invalid_argument("lat_deg: NaN/inf");
    if (n > 0 && (*std::min_element(lat_deg.begin(), lat_deg.end()) < -90.0 ||
                   *std::max_element(lat_deg.begin(), lat_deg.end()) > 90.0))
        throw std::invalid_argument("lat_deg: out of range");
    for (int m = 0; m < MONTH_COUNT; ++m) {
        if ((int)t_month[m].size() != n) throw std::invalid_argument("t_month: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite(t_month[m][i])) throw std::invalid_argument("t_month: NaN/inf");
    }
    if (sbar_month.size() != (std::size_t)MONTH_COUNT) throw std::invalid_argument("sbar_month: need 12 months");
    for (int m = 0; m < MONTH_COUNT; ++m) {
        if ((int)sbar_month[m].size() != n) throw std::invalid_argument("sbar_month: shape mismatch");
        for (int i = 0; i < n; ++i) if (!std::isfinite(sbar_month[m][i])) throw std::invalid_argument("sbar_month: NaN/inf");
    }
    if (neighbors) {
        smoothCells(precip_mm_year, *neighbors);
    }
    std::vector<double> p_ann;
    std::vector<std::vector<double>> t_s;
    if (neighbors) {
        p_ann = smoothCells(precip_mm_year, *neighbors);
        t_s = smoothCellsStack(t_month, *neighbors);
    } else {
        p_ann = precip_mm_year;
        t_s = t_month;
    }
    std::vector<std::vector<double>> p_m;
    if (precip_month) {
        if (precip_month->size() != (std::size_t)MONTH_COUNT) throw std::invalid_argument("precip_month: need 12 months");
        p_m = *precip_month;
        for (int m = 0; m < MONTH_COUNT; ++m) {
            if ((int)p_m[m].size() != n) throw std::invalid_argument("precip_month: shape mismatch");
            for (int i = 0; i < n; ++i) if (!std::isfinite(p_m[m][i])) throw std::invalid_argument("precip_month: NaN/inf");
        }
    } else {
        p_m = monthlyPrecipClimatologyCells(precip_mm_year, t_month);
    }
    std::vector<std::vector<double>> p_s;
    if (neighbors) p_s = smoothCellsStack(p_m, *neighbors);
    else p_s = p_m;
    std::vector<double> mat(n, 0.0), t_max(n, -1e300), t_min(n, 1e300);
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (int m = 0; m < MONTH_COUNT; ++m) {
            s += t_s[m][i];
            if (t_s[m][i] > t_max[i]) t_max[i] = t_s[m][i];
            if (t_s[m][i] < t_min[i]) t_min[i] = t_s[m][i];
        }
        mat[i] = s / MONTH_COUNT;
    }
    double lat_te = thermalEquatorLatCells(t_s, lat_deg, areas);
    std::vector<double> m0(n);
    for (int i = 0; i < n; ++i) m0[i] = (lat_deg[i] > lat_te) ? MONTH0_NORTH : MONTH0_SOUTH;
    std::vector<std::vector<char>> summer(MONTH_COUNT, std::vector<char>(n, 0));
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) {
            double phase = std::cos(2.0 * kPi * ((double)m - m0[i]) / MONTH_COUNT);
            summer[m][i] = phase > 0.0 ? 1 : 0;
        }
    std::vector<double> p_winter(n, 0.0), p_summer(n, 0.0);
    for (int m = 0; m < MONTH_COUNT; ++m)
        for (int i = 0; i < n; ++i) {
            if (summer[m][i]) p_summer[i] += p_s[m][i];
            else p_winter[i] += p_s[m][i];
        }
    std::vector<double> frac_w(n, 0.0), frac_s(n, 0.0);
    for (int i = 0; i < n; ++i) {
        double safe = std::max(p_ann[i], _TINY);
        if (p_ann[i] > _TINY) {
            frac_w[i] = p_winter[i] / safe;
            frac_s[i] = p_summer[i] / safe;
        }
    }
    std::vector<double> p_th(n, 0.0);
    for (int i = 0; i < n; ++i) {
        if (frac_w[i] >= WINTER_SHARE) p_th[i] = 2.0 * mat[i];
        else if (frac_s[i] >= WINTER_SHARE) p_th[i] = 2.0 * mat[i] + 28.0;
        else p_th[i] = 2.0 * mat[i] + 14.0;
    }
    std::vector<uint8_t> group(n, 0);
    for (int i = 0; i < n; ++i) {
        bool is_b = p_ann[i] < p_th[i];
        uint8_t g;
        if (is_b) g = GROUP_B;
        else if (mat[i] >= 18.0) g = GROUP_A;
        else if (t_min[i] > -3.0) g = GROUP_C;
        else if (t_max[i] >= 10.0) g = GROUP_D;
        else g = GROUP_E;
        group[i] = g;
    }
    const double BIG = 1.0e30;
    std::vector<double> p_dry(n, 1e300), p_dry_summer(n, BIG), p_wet_winter(n, -BIG),
        p_dry_winter(n, BIG), p_wet_summer(n, -BIG);
    std::vector<int> n_hot(n, 0);
    for (int i = 0; i < n; ++i) {
        double mn = p_s[0][i];
        for (int m = 1; m < MONTH_COUNT; ++m) if (p_s[m][i] < mn) mn = p_s[m][i];
        p_dry[i] = mn;
        double ds = BIG;
        for (int m = 0; m < MONTH_COUNT; ++m) if (summer[m][i]) if (p_s[m][i] < ds) ds = p_s[m][i];
        p_dry_summer[i] = ds;
        double ww = -BIG;
        for (int m = 0; m < MONTH_COUNT; ++m) if (!summer[m][i]) if (p_s[m][i] > ww) ww = p_s[m][i];
        p_wet_winter[i] = ww;
        double dw = BIG;
        for (int m = 0; m < MONTH_COUNT; ++m) if (!summer[m][i]) if (p_s[m][i] < dw) dw = p_s[m][i];
        p_dry_winter[i] = dw;
        double ws = -BIG;
        for (int m = 0; m < MONTH_COUNT; ++m) if (summer[m][i]) if (p_s[m][i] > ws) ws = p_s[m][i];
        p_wet_summer[i] = ws;
        int cnt = 0;
        for (int m = 0; m < MONTH_COUNT; ++m) if (t_s[m][i] > WARM_THRESHOLD_C) ++cnt;
        n_hot[i] = cnt;
    }
    std::vector<char> s_cond(n, 0), w_cond(n, 0);
    for (int i = 0; i < n; ++i) {
        s_cond[i] = (p_dry_summer[i] < DRY_SUMMER_RATIO * p_wet_winter[i]) ? 1 : 0;
        w_cond[i] = (p_dry_winter[i] < DRY_WINTER_RATIO * p_wet_summer[i]) ? 1 : 0;
    }
    std::vector<int> third(n, 0);
    for (int i = 0; i < n; ++i) {
        if (t_max[i] >= HOT_MONTH_C) third[i] = 0;
        else if (n_hot[i] >= 4) third[i] = 1;
        else if (t_min[i] > COLD_LIMIT_C) third[i] = 2;
        else third[i] = 3;
    }
    const int SUB_SA = 12, SUB_WA = 16, SUB_FA = 8;
    std::vector<int> cd_base(n, SUB_FA);
    for (int i = 0; i < n; ++i) {
        if (s_cond[i]) cd_base[i] = SUB_SA;
        else if (w_cond[i]) cd_base[i] = SUB_WA;
        else cd_base[i] = SUB_FA;
    }
    std::vector<int> sub_cd(n, 0);
    for (int i = 0; i < n; ++i) sub_cd[i] = cd_base[i] + third[i];
    const int SUB_F=1,SUB_M=2,SUB_W=3,SUB_WH=4,SUB_WK=5,SUB_SH=6,SUB_SK=7,SUB_T=20,SUB_EF=21;
    std::vector<uint8_t> sub(n, 0);
    for (int i = 0; i < n; ++i) {
        bool is_a = group[i] == GROUP_A;
        bool is_b = group[i] == GROUP_B;
        bool is_e = group[i] == GROUP_E;
        int val = sub_cd[i];
        if (is_a) {
            if (p_dry[i] >= AF_DRIEST_MM) val = SUB_F;
            else if (p_dry[i] >= AM_BASE_MM - p_ann[i] / 25.0) val = SUB_M;
            else val = SUB_W;
        } else if (is_b) {
            if (p_ann[i] < DESERT_SHARE * p_th[i]) {
                if (mat[i] >= 18.0) val = SUB_WH; else val = SUB_WK;
            } else {
                if (mat[i] >= 18.0) val = SUB_SH; else val = SUB_SK;
            }
        } else if (is_e) {
            if (t_max[i] > 0.0) val = SUB_T; else val = SUB_EF;
        }
        sub[i] = (uint8_t)val;
    }
    std::vector<uint8_t> koppen(n);
    for (int i = 0; i < n; ++i) koppen[i] = (uint8_t)((group[i] << 5) | sub[i]);
    const std::vector<Biome>& table = biomes ? *biomes : whittakerBiomes();
    std::vector<uint8_t> biome_id = nearestBiomeCells(mat, p_ann, table);
    std::vector<double> pet_year(n, 0.0);
    std::vector<double> dt_h(n);
    for (int i = 0; i < n; ++i) {
        double v = (t_max[i] - t_min[i]) / DT_DIVISOR;
        if (v < DT_MIN_K) v = DT_MIN_K;
        if (v > DT_MAX_K) v = DT_MAX_K;
        dt_h[i] = v;
    }
    for (int m = 0; m < MONTH_COUNT; ++m) {
        for (int i = 0; i < n; ++i) {
            double ra = sbar_month[m][i] * SOLAR_W_TO_MJ;
            double clipped = t_s[m][i] + HARGREAVES_OFFSET_C;
            if (clipped < 0.0) clipped = 0.0;
            double pd = HARGREAVES_C * ra * clipped * std::sqrt(dt_h[i]);
            pet_year[i] += pd;
        }
    }
    for (int i = 0; i < n; ++i) pet_year[i] *= DAYS_PER_MONTH;
    std::vector<uint8_t> aridity(n, 0);
    for (int i = 0; i < n; ++i) {
        double safe_pet = std::max(pet_year[i], _TINY);
        double a = 100.0 * p_ann[i] / safe_pet;
        if (a < 0) { a = 0; } if (a > 255) { a = 255; } (void)0;
        uint8_t av = (uint8_t)std::lround(a);
        if (pet_year[i] <= _TINY) av = 255;
        aridity[i] = av;
    }
    ClassifyCellsResult res;
    res.koppen = koppen;
    res.biome_id = biome_id;
    res.aridity = aridity;
    res.t_max = t_max;
    res.t_min = t_min;
    res.mat = mat;
    res.p_ann = p_ann;
    res.p_th = p_th;
    res.thermal_equator_lat = lat_te;
    return res;
}

inline ClassifyCellsResult classifyMesh(
    const CellGraph& mesh,
    const std::vector<std::vector<double>>& t_month,
    const std::vector<double>& precip_mm_year,
    const std::vector<std::vector<double>>& sbar_month,
    const std::vector<std::vector<double>>* precip_month = nullptr,
    const std::vector<Biome>* biomes = nullptr,
    bool smooth = true) {
    int n = mesh.nCells();
    if (n == 0) throw std::invalid_argument("mesh: empty cells");
    if ((int)mesh.area_m2.size() != n) throw std::invalid_argument("mesh: area_m2 size mismatch");
    if ((int)mesh.center_lat_deg.size() != n) throw std::invalid_argument("mesh: center_lat_deg size mismatch");
    std::vector<double> areas(n);
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(mesh.area_m2[i]) || mesh.area_m2[i] <= 0.0)
            throw std::invalid_argument("mesh: area_m2 invalid");
        areas[i] = mesh.area_m2[i];
    }
    std::vector<std::vector<int>>* nbrPtr = nullptr;
    std::vector<std::vector<int>> nbrs;
    if (smooth && !mesh.neighbors.empty()) {
        if ((int)mesh.neighbors.size() != n) throw std::invalid_argument("mesh: neighbors size mismatch");
        nbrs = mesh.neighbors;
        nbrPtr = &nbrs;
    }
    const std::vector<double>* areasPtr = &areas;
    return classifyCells(t_month, precip_mm_year, mesh.center_lat_deg, sbar_month,
                        precip_month, biomes, nbrPtr, areasPtr);
}

inline std::map<std::string, std::string> koppen_legend(const std::vector<int>& codes) {
    std::map<std::string, std::string> out;
    if (codes.empty()) return out;
    std::set<int> uniq;
    for (int c : codes) uniq.insert(c);
    for (int c : uniq) out[std::to_string(c)] = koppen_str(c);
    return out;
}

inline std::map<std::string, std::string> biome_legend(
    const std::vector<int>& biome_ids,
    const std::vector<Biome>* biomes = nullptr) {
    std::map<std::string, std::string> out;
    if (biome_ids.empty()) return out;
    const std::vector<Biome>& table = biomes ? *biomes : whittakerBiomes();
    std::map<int, std::string> names;
    for (const auto& b : table) names[b.id] = b.name;
    std::set<int> uniq;
    for (int v : biome_ids) uniq.insert(v);
    for (int v : uniq) {
        auto it = names.find(v);
        out[std::to_string(v)] = (it == names.end()) ? std::string("?") : it->second;
    }
    return out;
}

} // namespace riftfall::sgm::climate