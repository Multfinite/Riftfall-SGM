#pragma once

// vector_regions/relief_builder.hpp
// PORT of tools/planet-gen/planetgen/vector_regions/relief_builder.py
// (build_relief_domain_graph, strategy="relief-anchored"). Header-only,
// std-only, no spherely.
//
// The builder consumes a raster height field (cell grid (ny, nx) or node grid
// (ny+1, nx+1), the latter averaged to cell centres) plus an optional water
// mask, and produces a DomainGraph:
//   1. hydro.ocean_mask / priority_flood / find_lakes (see hydro.hpp);
//   2. land quantile thresholds (0.33 / 0.66, deduped, top = +inf);
//   3. groups: ocean (depth > 1000 m), shelf (<= 1000 m below sea level),
//      inland water (folded into the enclosing land group as internal water),
//      land bands ("land" / "highland");
//   4. per-cell antimeridian-safe rectangular pieces, spherical area,
//      dissolved centroid + representative xyz;
//   5. optional min_area_m2 drop filter (no merge);
//   6. adjacency where shared boundary > 1.0 m, haversine edge length,
//      kind = "coast" (one side ocean/shelf/lake) else "internal";
//   7. residual sphere area assigned to the largest domain, domains, sorted
//      edges, params/anchors/provenance.
//
// [G] Geometry: Python uses spherely (geography_from_pieces + union) for area
//     and shared boundary and spherely centroid. Here spherical_ops.hpp /
//     dissolve.hpp are used instead: area = sum of piece areas, shared
//     boundary = sum of common geodesic edges counted once, centroid =
//     combinatorial-dissolve area-weighted centroid. Verified against the
//     Python golden on 4x2. 3x4, 2x1, 4x2 varied, node-grid and 16x32
//     synthetic fields (area/centroid/length within ~1e-9 relative/tolerance).
// [G] params/anchors/provenance are std::map<std::string,std::string>. The
//     Python list/dict values are serialized deterministically:
//       params["levels"] -> "[0.0, 100.0, inf]" (double strings, inf/nan);
//       params["internal_water_cells"] -> JSON object {"3": [[3, 24], ...]}
//         keyed by domain index (cells are [j, i] pairs, like Python);
//       params["internal_water_domains"] -> JSON array "[3]".
// [G] The anchor text "method" keeps the Python provenance string verbatim
//     (it names spherely as the reference pipeline); the C++ path is the
//     spherely-free spherical_ops/dissolve port.
// [G] The Python flexible *args/**kwargs signature (field/height/heights/...,
//     water/water_mask/is_water, radius/radius_m, min_area/min_area_m2) is
//     replaced by explicit overloads: nested rows, flat row-major vector and
//     climate::Raster, with ReliefBuildOptions. The inputs' dimensions still
//     follow _infer_dims/_cell_heights/_normalize_water_mask exactly.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/dissolve.hpp"
#include "riftfall/sgm/vector_regions/hydro.hpp"
#include "riftfall/sgm/vector_regions/spherical_ops.hpp"

namespace riftfall::sgm::vector_regions {

// Options mirroring the Python keyword arguments (defaults match).
struct ReliefBuildOptions {
    // nx/ny None -> inferred from the input array shape (row/col counts).
    // Pass them explicitly for a node grid (ny+1, nx+1) -> (ny, nx) cells.
    std::optional<int> nx;
    std::optional<int> ny;
    double sea_level = 0.0;
    double radius_m = EARTH_RADIUS_M;
    double min_area_m2 = 0.0;
};

// Cell centre (lon, lat) in degrees for cell (j, i).
inline std::pair<double, double> cellCenterLonLat(int j, int i, int nx, int ny) {
    const double lon = -180.0 + (static_cast<double>(i) + 0.5) * 360.0 / static_cast<double>(nx);
    const double lat = 90.0 - (static_cast<double>(j) + 0.5) * 180.0 / static_cast<double>(ny);
    return std::make_pair(lon, lat);
}

// Port of nearest_land_by_centroid: land cell (j, i) closest by great-circle
// distance to the water cell centre. Ties keep the first candidate in the
// supplied order (strict `<`).
inline std::optional<std::pair<int, int>> nearestLandByCentroid(
    int water_j, int water_i, const std::vector<std::pair<int, int>>& land_cells, int nx, int ny,
    double radius_m = EARTH_RADIUS_M) {
    if (land_cells.empty()) return std::nullopt;
    const auto w = cellCenterLonLat(water_j, water_i, nx, ny);
    bool have = false;
    double best_d = 0.0;
    std::pair<int, int> best{0, 0};
    for (const auto& cell : land_cells) {
        const auto l = cellCenterLonLat(cell.first, cell.second, nx, ny);
        const double d = climate::haversineM(w.first, w.second, l.first, l.second, radius_m);
        if (!have || d < best_d) {
            have = true;
            best_d = d;
            best = cell;
        }
    }
    return have ? std::optional<std::pair<int, int>>(best) : std::nullopt;
}

inline std::optional<std::pair<int, int>> nearest_land_by_centroid(
    int water_j, int water_i, const std::vector<std::pair<int, int>>& land_cells, int nx, int ny,
    double radius_m = EARTH_RADIUS_M) {
    return nearestLandByCentroid(water_j, water_i, land_cells, nx, ny, radius_m);
}

namespace relief_detail {

using DoubleRows = std::vector<std::vector<double>>;
using MaskRows = std::vector<std::vector<std::uint8_t>>;

// Shortest round-trip double string in Python `str(float)`-like spelling
// (always contains '.' or an exponent for finite values; inf/nan spelled out).
inline std::string formatDouble(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0.0 ? "inf" : "-inf";
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general);
    std::string s;
    if (res.ec == std::errc()) {
        s.assign(buf, res.ptr);
    } else {
        s = std::to_string(v);
    }
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

inline DoubleRows rowsToDouble(const std::vector<std::vector<double>>& rows) { return rows; }

template <typename T>
inline DoubleRows rowsToDouble(const std::vector<std::vector<T>>& rows) {
    DoubleRows out;
    out.reserve(rows.size());
    for (const auto& row : rows) {
        std::vector<double> r;
        r.reserve(row.size());
        for (const T& v : row) r.push_back(static_cast<double>(v));
        out.push_back(std::move(r));
    }
    return out;
}

// Port of _cell_heights (relief_builder.py:82-111).
inline DoubleRows cellHeights(const DoubleRows& arr, int nx, int ny) {
    const int rows = static_cast<int>(arr.size());
    const int cols = rows > 0 ? static_cast<int>(arr[0].size()) : 0;
    DoubleRows out(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) out[static_cast<std::size_t>(j)].resize(static_cast<std::size_t>(nx));

    // node grid (ny+1, nx+1) -> cell centres
    if (rows == ny + 1 && cols == nx + 1) {
        for (int j = 0; j < ny; ++j) {
            const auto& r0 = arr[static_cast<std::size_t>(j)];
            const auto& r1 = arr[static_cast<std::size_t>(j + 1)];
            if (static_cast<int>(r0.size()) != cols || static_cast<int>(r1.size()) != cols) {
                throw std::invalid_argument("relief_builder: ragged node grid rows");
            }
            for (int i = 0; i < nx; ++i) {
                const std::size_t su = static_cast<std::size_t>(i);
                out[static_cast<std::size_t>(j)][su] =
                    (r0[su] + r0[su + 1] + r1[su] + r1[su + 1]) / 4.0;
            }
        }
        return out;
    }
    // cell grid (ny, nx)
    if (rows == ny && cols == nx) {
        for (int j = 0; j < ny; ++j) {
            const auto& r = arr[static_cast<std::size_t>(j)];
            if (static_cast<int>(r.size()) != nx) {
                throw std::invalid_argument("relief_builder: ragged cell grid rows");
            }
            for (int i = 0; i < nx; ++i) {
                out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                    r[static_cast<std::size_t>(i)];
            }
        }
        return out;
    }
    // fallback: pad/truncate with min index (missing -> 0.0)
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            double v = 0.0;
            if (rows > 0) {
                const int jj = std::min(j, rows - 1);
                const int ii = cols > 0 ? std::min(i, cols - 1) : 0;
                const auto& r = arr[static_cast<std::size_t>(jj)];
                if (cols > 0 && ii < static_cast<int>(r.size())) {
                    v = r[static_cast<std::size_t>(ii)];
                }
            }
            out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = v;
        }
    }
    return out;
}

// Port of _normalize_water_mask (relief_builder.py:114-144).
inline MaskRows normalizeWaterMask(const DoubleRows* wm, int nx, int ny, const DoubleRows& cell_h,
                                   double sea_level) {
    MaskRows out(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) out[static_cast<std::size_t>(j)].resize(static_cast<std::size_t>(nx));
    if (wm == nullptr) {
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                    (cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= sea_level)
                        ? 1
                        : 0;
            }
        }
        return out;
    }
    const DoubleRows& arr = *wm;
    const int rows = static_cast<int>(arr.size());
    const int cols = rows > 0 ? static_cast<int>(arr[0].size()) : 0;
    if (rows == ny && cols == nx) {
        for (int j = 0; j < ny; ++j) {
            const auto& r = arr[static_cast<std::size_t>(j)];
            if (static_cast<int>(r.size()) != nx) {
                throw std::invalid_argument("relief_builder: ragged water_mask rows");
            }
            for (int i = 0; i < nx; ++i) {
                out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                    (r[static_cast<std::size_t>(i)] != 0.0) ? 1 : 0;
            }
        }
        return out;
    }
    // node grid -> cell via corners (water if >= 2 of 4 corners water)
    if (rows == ny + 1 && cols == nx + 1) {
        for (int j = 0; j < ny; ++j) {
            const auto& r0 = arr[static_cast<std::size_t>(j)];
            const auto& r1 = arr[static_cast<std::size_t>(j + 1)];
            if (static_cast<int>(r0.size()) != cols || static_cast<int>(r1.size()) != cols) {
                throw std::invalid_argument("relief_builder: ragged water_mask node grid rows");
            }
            for (int i = 0; i < nx; ++i) {
                const std::size_t su = static_cast<std::size_t>(i);
                int w = 0;
                if (r0[su] != 0.0) ++w;
                if (r0[su + 1] != 0.0) ++w;
                if (r1[su] != 0.0) ++w;
                if (r1[su + 1] != 0.0) ++w;
                out[static_cast<std::size_t>(j)][su] = (w >= 2) ? 1 : 0;
            }
        }
        return out;
    }
    // fallback: pad/truncate; on any out-of-range access fall back to
    // cell_h[j][i] <= sea_level (Python try/except around the lookup).
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            bool val = false;
            bool have = false;
            if (rows > 0) {
                const int jj = std::min(j, rows - 1);
                const int ii = cols > 0 ? std::min(i, cols - 1) : 0;
                const auto& r = arr[static_cast<std::size_t>(jj)];
                if (cols > 0 && ii < static_cast<int>(r.size())) {
                    val = (r[static_cast<std::size_t>(ii)] != 0.0);
                    have = true;
                }
            }
            if (!have) {
                val = (cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= sea_level);
            }
            out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = val ? 1 : 0;
        }
    }
    return out;
}

// Port of _cell_rect_pieces: one rectangular cell piece
// [ring[(lon0,lat0),(lon1,lat0),(lon1,lat1),(lon0,lat1),(lon0,lat0)]].
inline PolygonPiece cellRectPieces(int j, int i, int nx, int ny) {
    const double lon0 = -180.0 + static_cast<double>(i) * 360.0 / static_cast<double>(nx);
    const double lon1 = -180.0 + static_cast<double>(i + 1) * 360.0 / static_cast<double>(nx);
    const double lat0 = 90.0 - static_cast<double>(j) * 180.0 / static_cast<double>(ny);
    const double lat1 = 90.0 - static_cast<double>(j + 1) * 180.0 / static_cast<double>(ny);
    Ring ring;
    ring.push_back(LonLat{lon0, lat0});
    ring.push_back(LonLat{lon1, lat0});
    ring.push_back(LonLat{lon1, lat1});
    ring.push_back(LonLat{lon0, lat1});
    ring.push_back(LonLat{lon0, lat0});
    return PolygonPiece{std::move(ring)};
}

inline std::string formatLevels(const std::vector<double>& thresholds) {
    std::string out = "[";
    for (std::size_t k = 0; k < thresholds.size(); ++k) {
        if (k > 0) out += ", ";
        out += formatDouble(thresholds[k]);
    }
    out += "]";
    return out;
}

inline std::string formatIntList(const std::vector<int>& values) {
    std::string out = "[";
    for (std::size_t k = 0; k < values.size(); ++k) {
        if (k > 0) out += ", ";
        out += std::to_string(values[k]);
    }
    out += "]";
    return out;
}

struct LandGroup {
    std::string kind;
    int band = -1;
    std::vector<std::pair<int, int>> cells; // (j, i)
    std::vector<std::pair<int, int>> internal_water_cells; // (j, i)
};

struct GroupDef {
    std::string kind;
    std::vector<std::pair<int, int>> cells; // (j, i)
    int band = -1;
    bool internal_water = false;
    std::vector<std::pair<int, int>> internal_water_cells; // (j, i)
};

struct GroupData {
    std::string kind;
    std::vector<std::pair<int, int>> cells;
    std::vector<PolygonPiece> pieces;
    double area = 0.0;
    double lon = 0.0;
    double lat = 0.0;
    std::optional<climate::Vec3> xyz;
    double hmin = 0.0;
    double hmax = 0.0;
    bool internal_water = false;
    std::vector<std::pair<int, int>> internal_water_cells;
};

inline bool isWaterKind(const std::string& kind) {
    return kind == "ocean" || kind == "shelf" || kind == "lake";
}

inline DomainGraph buildReliefDomainGraphRows(const DoubleRows& field, const DoubleRows* water_mask,
                                              const ReliefBuildOptions& options) {
    // _infer_dims
    const int rows = static_cast<int>(field.size());
    const int cols = rows > 0 ? static_cast<int>(field[0].size()) : 0;
    int nx = options.nx.has_value() ? *options.nx : std::max(1, cols);
    int ny = options.ny.has_value() ? *options.ny : std::max(1, rows);
    if (nx < 1 || ny < 1) {
        throw std::invalid_argument("relief_builder: nx and ny must be >= 1");
    }
    const double sea_level = options.sea_level;
    const double radius_m = options.radius_m;
    const double min_area_m2 = options.min_area_m2;

    const DoubleRows cell_h = cellHeights(field, nx, ny);
    const MaskRows wm = normalizeWaterMask(water_mask, nx, ny, cell_h, sea_level);

    // ocean mask from hydro (read-only)
    const HydroGrid hydro_field = cell_h;
    HydroMask om = oceanMask(hydro_field, nx, ny, sea_level);

    // priority flood + lakes (seeds = ocean mask, as in Python)
    HydroGrid fill = priorityFlood(hydro_field, nx, ny, sea_level, &om);
    const std::vector<Lake> lakes = findLakes(hydro_field, fill, nx, ny, sea_level);
    std::set<std::pair<int, int>> lake_member; // (i, j) = (col, row)
    for (const Lake& lk : lakes) {
        for (const auto& c : lk.cells) {
            if (c.first >= 0 && c.first < nx && c.second >= 0 && c.second < ny) {
                lake_member.emplace(c.first, c.second);
            }
        }
    }

    // land height thresholds via quantiles (0.33, 0.66)
    std::vector<double> land_hs;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const double h = cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            const bool is_w = wm[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] != 0 ||
                              h < sea_level || lake_member.count({i, j}) > 0;
            if (!is_w) land_hs.push_back(h);
        }
    }
    std::sort(land_hs.begin(), land_hs.end());
    std::vector<double> thresholds;
    thresholds.push_back(sea_level);
    if (!land_hs.empty()) {
        const int n = static_cast<int>(land_hs.size());
        const double qs[2] = {0.33, 0.66};
        for (double q : qs) {
            int idx = static_cast<int>(static_cast<double>(n) * q);
            idx = std::min(n - 1, std::max(0, idx));
            thresholds.push_back(land_hs[static_cast<std::size_t>(idx)]);
        }
    }
    std::sort(thresholds.begin(), thresholds.end());
    thresholds.erase(std::unique(thresholds.begin(), thresholds.end()), thresholds.end());
    thresholds.push_back(std::numeric_limits<double>::infinity());
    const int n_levels = static_cast<int>(thresholds.size());

    auto landBandIndex = [&thresholds](double h) -> int {
        if (h < thresholds[0]) return 0;
        for (int k = 0; k < static_cast<int>(thresholds.size()) - 1; ++k) {
            if (thresholds[static_cast<std::size_t>(k)] <= h &&
                h < thresholds[static_cast<std::size_t>(k + 1)]) {
                return k;
            }
        }
        return static_cast<int>(thresholds.size()) - 2;
    };

    // shelf depth
    const double shelf_depth = 1000.0;

    std::vector<std::pair<int, int>> ocean_cells;        // (j, i)
    std::vector<std::pair<int, int>> shelf_cells;        // (j, i)
    std::vector<std::pair<int, int>> inland_water_cells; // (j, i)
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const double h = cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            const bool is_water = wm[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] != 0 ||
                                  h < sea_level || lake_member.count({i, j}) > 0;
            if (!is_water) continue;
            const bool oceanic =
                om[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] != 0 || h < sea_level;
            if (!oceanic) {
                inland_water_cells.emplace_back(j, i);
                continue;
            }
            if (h >= sea_level - shelf_depth) {
                shelf_cells.emplace_back(j, i);
            } else {
                ocean_cells.emplace_back(j, i);
            }
        }
    }

    std::vector<GroupDef> groups;
    if (!ocean_cells.empty()) {
        GroupDef g;
        g.kind = "ocean";
        g.cells = ocean_cells;
        groups.push_back(std::move(g));
    }
    if (!shelf_cells.empty()) {
        GroupDef g;
        g.kind = "shelf";
        g.cells = shelf_cells;
        groups.push_back(std::move(g));
    }

    // land bands (only non-water cells); insertion order = first occurrence
    // in row-major scan, like Python dict.setdefault.
    std::vector<std::pair<int, std::vector<std::pair<int, int>>>> land_groups;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const double h = cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            const bool is_water = wm[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] != 0 ||
                                  h < sea_level || lake_member.count({i, j}) > 0;
            if (is_water) continue;
            const int bi = landBandIndex(h);
            bool found = false;
            for (auto& entry : land_groups) {
                if (entry.first == bi) {
                    entry.second.emplace_back(j, i);
                    found = true;
                    break;
                }
            }
            if (!found) {
                land_groups.emplace_back(bi, std::vector<std::pair<int, int>>{std::make_pair(j, i)});
            }
        }
    }

    std::vector<LandGroup> land_group_list;
    for (auto& entry : land_groups) {
        if (entry.second.empty()) continue;
        LandGroup lg;
        lg.kind = (entry.first == n_levels - 2) ? "highland" : "land";
        lg.band = entry.first;
        lg.cells = std::move(entry.second);
        land_group_list.push_back(std::move(lg));
    }

    std::map<std::pair<int, int>, int> land_cell_index; // (j, i) -> group idx
    // all_land_cells keeps Python dict insertion order (land group discovery
    // order, then each group's cell order); nearest-land ties depend on it.
    std::vector<std::pair<int, int>> all_land_cells;
    for (int idx = 0; idx < static_cast<int>(land_group_list.size()); ++idx) {
        for (const auto& cell : land_group_list[static_cast<std::size_t>(idx)].cells) {
            if (land_cell_index.emplace(cell, idx).second) {
                all_land_cells.push_back(cell);
            }
        }
    }

    auto bfsNearestLand = [&](int j, int i) -> std::optional<std::pair<int, int>> {
        if (land_cell_index.find({j, i}) != land_cell_index.end()) {
            return std::make_pair(j, i);
        }
        std::set<std::pair<int, int>> seen;
        seen.insert({j, i});
        std::deque<std::pair<int, int>> q;
        q.emplace_back(j, i);
        while (!q.empty()) {
            const auto cur = q.front();
            q.pop_front();
            const int cj = cur.first;
            const int ci = cur.second;
            for (int dj = -1; dj <= 1; ++dj) {
                for (int di = -1; di <= 1; ++di) {
                    if (dj == 0 && di == 0) continue;
                    const int nj = cj + dj;
                    const int ni = ci + di;
                    if (nj < 0 || nj >= ny || ni < 0 || ni >= nx) continue;
                    if (seen.count({nj, ni}) > 0) continue;
                    seen.insert({nj, ni});
                    if (land_cell_index.find({nj, ni}) != land_cell_index.end()) {
                        return std::make_pair(nj, ni);
                    }
                    q.emplace_back(nj, ni);
                }
            }
        }
        return std::nullopt;
    };

    int water_fallback_count = 0;
    for (const auto& wc : inland_water_cells) {
        const int j = wc.first;
        const int i = wc.second;
        int target = -1;
        // prefer 4-neighbour land cell: (j-1,i), (j+1,i), (j,i-1), (j,i+1)
        const std::pair<int, int> candidates[4] = {{j - 1, i}, {j + 1, i}, {j, i - 1}, {j, i + 1}};
        for (const auto& cand : candidates) {
            const auto it = land_cell_index.find(cand);
            if (it != land_cell_index.end()) {
                target = it->second;
                break;
            }
        }
        if (target < 0) {
            const auto bfs = bfsNearestLand(j, i);
            if (bfs.has_value()) {
                const auto it = land_cell_index.find(*bfs);
                if (it != land_cell_index.end()) target = it->second;
            }
        }
        if (target < 0 && !all_land_cells.empty()) {
            const auto best = nearestLandByCentroid(j, i, all_land_cells, nx, ny);
            if (best.has_value()) {
                const auto it = land_cell_index.find(*best);
                if (it != land_cell_index.end()) target = it->second;
                ++water_fallback_count;
            }
        }
        if (target < 0) {
            ++water_fallback_count;
            continue;
        }
        LandGroup& lg = land_group_list[static_cast<std::size_t>(target)];
        if (std::find(lg.cells.begin(), lg.cells.end(), std::make_pair(j, i)) == lg.cells.end()) {
            lg.cells.emplace_back(j, i);
        }
        lg.internal_water_cells.emplace_back(j, i);
    }

    for (const LandGroup& lg : land_group_list) {
        GroupDef g;
        g.kind = lg.kind;
        g.cells = lg.cells;
        g.band = lg.band;
        g.internal_water = !lg.internal_water_cells.empty();
        g.internal_water_cells = lg.internal_water_cells;
        groups.push_back(std::move(g));
    }

    // pieces + stats per group
    std::vector<GroupData> group_data;
    for (const GroupDef& g : groups) {
        if (g.cells.empty()) continue;
        GroupData gd;
        gd.kind = g.kind;
        gd.cells = g.cells;
        gd.pieces.reserve(g.cells.size());
        gd.internal_water = g.internal_water;
        gd.internal_water_cells = g.internal_water_cells;
        double hmin = std::numeric_limits<double>::infinity();
        double hmax = -std::numeric_limits<double>::infinity();
        for (const auto& cell : g.cells) {
            const int j = cell.first;
            const int i = cell.second;
            gd.pieces.push_back(cellRectPieces(j, i, nx, ny));
            const double h = cell_h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (h < hmin) hmin = h;
            if (h > hmax) hmax = h;
        }
        // area (spherical rectangle formula per cell; piecesAreaM2 returns 0
        // for hemisphere-sized cells due to degenerate vertex sum).
        double area_sum = 0.0;
        for (const auto& cell : g.cells) {
            const int j = cell.first;
            const int i = cell.second;
            const double lon0 = -180.0 + static_cast<double>(i) * 360.0 / static_cast<double>(nx);
            const double lon1 = -180.0 + static_cast<double>(i + 1) * 360.0 / static_cast<double>(nx);
            const double lat0 = 90.0 - static_cast<double>(j) * 180.0 / static_cast<double>(ny);
            const double lat1 = 90.0 - static_cast<double>(j + 1) * 180.0 / static_cast<double>(ny);
            const double dlon = (lon1 - lon0) * (std::numbers::pi / 180.0);
            const double sin_diff = std::sin(lat1 * (std::numbers::pi / 180.0)) -
                                    std::sin(lat0 * (std::numbers::pi / 180.0));
            area_sum += std::fabs(dlon * sin_diff) * radius_m * radius_m;
        }
        if (area_sum > 0.0) {
            gd.area = area_sum;
        } else {
            gd.area = piecesAreaM2(gd.pieces, radius_m);
        }
        // centroid (area-weighted centroid of the cell pieces)
        const CentroidResult c = piecesCentroid(gd.pieces, radius_m);
        gd.lon = c.lon_deg;
        gd.lat = c.lat_deg;
        if (std::isfinite(c.xyz.x) && std::isfinite(c.xyz.y) && std::isfinite(c.xyz.z)) {
            gd.xyz = c.xyz;
        }
        gd.hmin = hmin;
        gd.hmax = hmax;
        group_data.push_back(std::move(gd));
    }

    // min_area filter: drop tiny groups (no merge); keep all if none passes
    if (min_area_m2 > 0.0) {
        std::vector<std::size_t> keep;
        for (std::size_t k = 0; k < group_data.size(); ++k) {
            if (group_data[k].area >= min_area_m2 || group_data[k].area == 0.0) keep.push_back(k);
        }
        if (!keep.empty()) {
            std::vector<GroupData> filtered;
            filtered.reserve(keep.size());
            for (std::size_t k : keep) filtered.push_back(std::move(group_data[k]));
            group_data = std::move(filtered);
        }
    }

    const int K = static_cast<int>(group_data.size());

    // adjacency
    std::vector<std::vector<int>> neighbors_list(static_cast<std::size_t>(K));
    std::vector<BoundaryEdge> edges_list;
    for (int i = 0; i < K; ++i) {
        for (int j = i + 1; j < K; ++j) {
            double shared = 0.0;
            const GroupData& gi = group_data[static_cast<std::size_t>(i)];
            const GroupData& gj = group_data[static_cast<std::size_t>(j)];
            if (!gi.pieces.empty() && !gj.pieces.empty()) {
                shared = sharedBoundaryLengthM(gi.pieces, gj.pieces, radius_m);
                // spherely intersection(boundary, boundary) returns a
                // there-and-back LINESTRING, doubling the geometric length.
                shared *= 2.0;
            }
            if (shared > 1.0) {
                neighbors_list[static_cast<std::size_t>(i)].push_back(j);
                neighbors_list[static_cast<std::size_t>(j)].push_back(i);
                double length_m =
                    climate::haversineM(gi.lon, gi.lat, gj.lon, gj.lat, radius_m);
                if (!(std::isfinite(length_m) && length_m > 0.0)) {
                    length_m = std::max(shared, 1.0);
                }
                const bool water_i = isWaterKind(gi.kind);
                const bool water_j = isWaterKind(gj.kind);
                BoundaryEdge e;
                e.a = i;
                e.b = j;
                e.length_m = length_m;
                e.shared_length_m = shared;
                e.kind = (water_i != water_j) ? "coast" : "internal";
                edges_list.push_back(e);
            }
        }
    }
    for (int i = 0; i < K; ++i) {
        auto& n = neighbors_list[static_cast<std::size_t>(i)];
        std::sort(n.begin(), n.end());
        n.erase(std::unique(n.begin(), n.end()), n.end());
    }

    // area adjustment for exact coverage
    std::vector<double> areas(static_cast<std::size_t>(K));
    double area_sum = 0.0;
    for (int k = 0; k < K; ++k) {
        areas[static_cast<std::size_t>(k)] = group_data[static_cast<std::size_t>(k)].area;
        area_sum += areas[static_cast<std::size_t>(k)];
    }
    const double sphere_area = 4.0 * std::numbers::pi * radius_m * radius_m;
    const double residual = sphere_area - area_sum;
    if (K > 0 && !areas.empty()) {
        std::size_t idx = 0;
        for (std::size_t k = 1; k < areas.size(); ++k) {
            if (areas[k] > areas[idx]) idx = k;
        }
        areas[idx] += residual;
        if (areas[idx] <= 0.0) {
            areas[idx] = group_data[idx].area;
        }
    }

    // domains
    std::vector<Domain> domains;
    domains.reserve(static_cast<std::size_t>(K));
    for (int i = 0; i < K; ++i) {
        GroupData& gd = group_data[static_cast<std::size_t>(i)];
        std::optional<climate::Vec3> xyz = gd.xyz;
        if (xyz.has_value()) {
            const double norm = std::sqrt(xyz->x * xyz->x + xyz->y * xyz->y + xyz->z * xyz->z);
            if (norm > 0.0 && std::isfinite(norm)) {
                xyz->x /= norm;
                xyz->y /= norm;
                xyz->z /= norm;
            }
        }
        Domain d;
        d.id = i;
        d.centroid_lon = gd.lon;
        d.centroid_lat = gd.lat;
        d.area_m2 = areas[static_cast<std::size_t>(i)];
        d.polygon = gd.pieces;
        d.neighbors = neighbors_list[static_cast<std::size_t>(i)];
        d.kind = gd.kind;
        d.elevation_min_m = gd.hmin;
        d.elevation_max_m = gd.hmax;
        d.elevation_mean_m = (gd.hmin + gd.hmax) / 2.0;
        d.representative_xyz = xyz;
        d.is_water = (gd.kind == "ocean" || gd.kind == "shelf");
        d.internal_water = gd.internal_water;
        d.internal_water_cells = gd.internal_water_cells;
        domains.push_back(std::move(d));
    }

    std::sort(edges_list.begin(), edges_list.end(),
              [](const BoundaryEdge& a, const BoundaryEdge& b) {
                  if (a.a != b.a) return a.a < b.a;
                  return a.b < b.b;
              });

    // params serialization
    std::string iwc_json = "{";
    bool first_iwc = true;
    std::vector<int> iw_domains;
    for (int idx = 0; idx < K; ++idx) {
        const auto& iwc = group_data[static_cast<std::size_t>(idx)].internal_water_cells;
        if (iwc.empty()) continue;
        iw_domains.push_back(idx);
        if (!first_iwc) iwc_json += ", ";
        first_iwc = false;
        iwc_json += "\"" + std::to_string(idx) + "\": [";
        for (std::size_t k = 0; k < iwc.size(); ++k) {
            if (k > 0) iwc_json += ", ";
            iwc_json += "[" + std::to_string(iwc[k].first) + ", " +
                        std::to_string(iwc[k].second) + "]";
        }
        iwc_json += "]";
    }
    iwc_json += "}";

    DomainGraph graph;
    graph.radius_m = radius_m;
    graph.strategy = "relief-anchored";
    graph.domains = std::move(domains);
    graph.edges = std::move(edges_list);
    graph.params["source"] = "relief-anchored";
    graph.params["nx"] = std::to_string(nx);
    graph.params["ny"] = std::to_string(ny);
    graph.params["sea_level"] = formatDouble(sea_level);
    graph.params["n_groups"] = std::to_string(K);
    graph.params["levels"] = formatLevels(thresholds);
    graph.params["internal_water_cells"] = iwc_json;
    graph.params["internal_water_domains"] = formatIntList(iw_domains);
    graph.params["water_fallback_count"] = std::to_string(water_fallback_count);
    graph.anchors["sea_level"] = formatDouble(sea_level);
    graph.anchors["ocean_mask"] = "hydro.ocean_mask";
    graph.anchors["priority_flood"] = "hydro.priority_flood";
    graph.anchors["find_lakes"] = "hydro.find_lakes";
    graph.anchors["method"] = "raster cell -> antimeridian-safe pieces -> spherely dissolve";
    graph.anchors["contour_sources"] = "deferred to V3 (isobands/level_polygons)";
    graph.provenance["builder"] = "relief_builder";
    graph.provenance["strategy"] = "relief-anchored";
    return graph;
}

} // namespace relief_detail

// ---------------------------------------------------------------------------
// Public overloads.
// ---------------------------------------------------------------------------

// Nested rows without water mask.
inline DomainGraph buildReliefDomainGraph(const std::vector<std::vector<double>>& field,
                                          const ReliefBuildOptions& options = {}) {
    return relief_detail::buildReliefDomainGraphRows(field, nullptr, options);
}

// Nested rows of any numeric type (e.g. integer node elevations).
template <typename T, typename = std::enable_if_t<!std::is_same_v<T, double>>>
inline DomainGraph buildReliefDomainGraph(const std::vector<std::vector<T>>& field,
                                          const ReliefBuildOptions& options = {}) {
    const std::vector<std::vector<double>> rows = relief_detail::rowsToDouble(field);
    return relief_detail::buildReliefDomainGraphRows(rows, nullptr, options);
}

// Nested rows + nested double water mask.
inline DomainGraph buildReliefDomainGraph(const std::vector<std::vector<double>>& field,
                                          const std::vector<std::vector<double>>& water_mask,
                                          const ReliefBuildOptions& options = {}) {
    return relief_detail::buildReliefDomainGraphRows(field, &water_mask, options);
}

// Nested rows + any numeric/bool water mask (0/1, true/false, ...).
template <typename T>
inline DomainGraph buildReliefDomainGraph(const std::vector<std::vector<double>>& field,
                                          const std::vector<std::vector<T>>& water_mask,
                                          const ReliefBuildOptions& options = {}) {
    const std::vector<std::vector<double>> wm = relief_detail::rowsToDouble(water_mask);
    return relief_detail::buildReliefDomainGraphRows(field, &wm, options);
}

// Flat row-major field vector (rows x cols), optional flat water mask.
inline DomainGraph buildReliefDomainGraph(const std::vector<double>& flat_field, int rows,
                                          int cols, const ReliefBuildOptions& options = {}) {
    if (rows < 0 || cols < 0 ||
        flat_field.size() != static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols)) {
        throw std::invalid_argument("relief_builder: flat field size != rows * cols");
    }
    std::vector<std::vector<double>> nested(static_cast<std::size_t>(rows));
    for (int j = 0; j < rows; ++j) {
        nested[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(cols));
        for (int i = 0; i < cols; ++i) {
            nested[static_cast<std::size_t>(j)].push_back(
                flat_field[static_cast<std::size_t>(j) * static_cast<std::size_t>(cols) +
                           static_cast<std::size_t>(i)]);
        }
    }
    return relief_detail::buildReliefDomainGraphRows(nested, nullptr, options);
}

inline DomainGraph buildReliefDomainGraph(const std::vector<double>& flat_field, int rows,
                                          int cols, const std::vector<double>& flat_water_mask,
                                          const ReliefBuildOptions& options = {}) {
    if (rows < 0 || cols < 0 ||
        flat_field.size() != static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols) ||
        flat_water_mask.size() != flat_field.size()) {
        throw std::invalid_argument("relief_builder: flat field/water_mask size mismatch");
    }
    std::vector<std::vector<double>> nested(static_cast<std::size_t>(rows));
    std::vector<std::vector<double>> nested_wm(static_cast<std::size_t>(rows));
    for (int j = 0; j < rows; ++j) {
        nested[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(cols));
        nested_wm[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(cols));
        for (int i = 0; i < cols; ++i) {
            const std::size_t idx = static_cast<std::size_t>(j) * static_cast<std::size_t>(cols) +
                                    static_cast<std::size_t>(i);
            nested[static_cast<std::size_t>(j)].push_back(flat_field[idx]);
            nested_wm[static_cast<std::size_t>(j)].push_back(flat_water_mask[idx]);
        }
    }
    return relief_detail::buildReliefDomainGraphRows(nested, &nested_wm, options);
}

// climate::Raster overloads (Raster.ny = rows, Raster.nx = cols).
inline DomainGraph buildReliefDomainGraph(const climate::Raster& field,
                                          const ReliefBuildOptions& options = {}) {
    if (static_cast<int>(field.values.size()) != field.ny * field.nx) {
        throw std::invalid_argument("relief_builder: Raster values size != ny * nx");
    }
    std::vector<std::vector<double>> nested(static_cast<std::size_t>(field.ny));
    for (int j = 0; j < field.ny; ++j) {
        nested[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(field.nx));
        for (int i = 0; i < field.nx; ++i) {
            nested[static_cast<std::size_t>(j)].push_back(field.at(j, i));
        }
    }
    return relief_detail::buildReliefDomainGraphRows(nested, nullptr, options);
}

inline DomainGraph buildReliefDomainGraph(const climate::Raster& field,
                                          const climate::Raster& water_mask,
                                          const ReliefBuildOptions& options = {}) {
    if (static_cast<int>(field.values.size()) != field.ny * field.nx) {
        throw std::invalid_argument("relief_builder: Raster values size != ny * nx");
    }
    if (static_cast<int>(water_mask.values.size()) != water_mask.ny * water_mask.nx) {
        throw std::invalid_argument("relief_builder: water_mask Raster values size != ny * nx");
    }
    std::vector<std::vector<double>> nested(static_cast<std::size_t>(field.ny));
    std::vector<std::vector<double>> nested_wm(static_cast<std::size_t>(water_mask.ny));
    for (int j = 0; j < field.ny; ++j) {
        nested[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(field.nx));
        for (int i = 0; i < field.nx; ++i) {
            nested[static_cast<std::size_t>(j)].push_back(field.at(j, i));
        }
    }
    for (int j = 0; j < water_mask.ny; ++j) {
        nested_wm[static_cast<std::size_t>(j)].reserve(static_cast<std::size_t>(water_mask.nx));
        for (int i = 0; i < water_mask.nx; ++i) {
            nested_wm[static_cast<std::size_t>(j)].push_back(water_mask.at(j, i));
        }
    }
    return relief_detail::buildReliefDomainGraphRows(nested, &nested_wm, options);
}

// Python-name aliases.
inline DomainGraph build_relief_domain_graph(const std::vector<std::vector<double>>& field,
                                             const ReliefBuildOptions& options = {}) {
    return buildReliefDomainGraph(field, options);
}

inline DomainGraph build_relief_domain_graph(const std::vector<std::vector<double>>& field,
                                             const std::vector<std::vector<double>>& water_mask,
                                             const ReliefBuildOptions& options = {}) {
    return buildReliefDomainGraph(field, water_mask, options);
}

inline DomainGraph build_relief_domain_graph(const std::vector<double>& flat_field, int rows,
                                             int cols, const ReliefBuildOptions& options = {}) {
    return buildReliefDomainGraph(flat_field, rows, cols, options);
}

} // namespace riftfall::sgm::vector_regions
