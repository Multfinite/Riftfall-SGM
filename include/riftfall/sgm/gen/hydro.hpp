#pragma once

// Hydrology: ocean mask, priority-flood depression filling, lakes, D8 flow
// directions with accumulation, and river tracing (port of planetgen/hydro.py).
// [G] std-only C++ port; semantics kept literal to the Python reference.
// Grid layout: field/fill/area are ny x nx row-major, indexed [j][i]; cells are
// (ci, cj) = (column i, row j), matching the Python tuples.
// [G] Additive (not in hydro.py): Lake/River structs mirror the Python dict /
// list shapes with toJson(), and river_width_m / river_depth_m / build_rivers
// mirror cli.py build_water_svg metric formulas (for future vector::river_lines
// and geojson::water_collection). JSON numbers use %.16g like geojson.hpp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <optional>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

// River constants from hydro.py.
inline constexpr double kWidthCoeff = 2.0;
inline constexpr double kDepthCoeff = 0.05;
inline constexpr double kMinRiverAreaKm2 = 60000.0;
inline constexpr int kMaxRiverNodes = 4000;

inline constexpr double WIDTH_COEFF = kWidthCoeff;             // alias
inline constexpr double DEPTH_COEFF = kDepthCoeff;             // alias
inline constexpr double MIN_RIVER_AREA_KM2 = kMinRiverAreaKm2; // alias
inline constexpr int MAX_RIVER_NODES = kMaxRiverNodes;         // alias

using Grid = std::vector<std::vector<double>>;
using IntGrid = std::vector<std::vector<int>>;
using Mask = std::vector<std::vector<bool>>;
using Cell = std::pair<int, int>; // (i, j)
using RiverChain = std::vector<Cell>;

// ---- JSON helpers (std-only, Python-ish number formatting) ----

inline std::string hydro_json_number(double d) {
    if (!std::isfinite(d)) return "null";
    if (d == 0.0) {
        return std::signbit(d) ? "-0.0" : "0.0";
    }
    const double intpart = std::floor(std::fabs(d));
    if (std::fabs(d) == intpart && std::fabs(d) < 1e15) {
        std::string s;
        if (d < 0.0) s += "-";
        s += std::to_string(static_cast<unsigned long long>(intpart));
        s += ".0";
        return s;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.16g", d);
    std::string s(buf);
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

inline std::string hydro_cells_json(const std::vector<Cell>& cells) {
    std::string s = "[";
    for (std::size_t k = 0; k < cells.size(); ++k) {
        if (k != 0) s += ",";
        s += "[" + std::to_string(cells[k].first) + "," + std::to_string(cells[k].second) + "]";
    }
    s += "]";
    return s;
}

// ---- Python dict shapes as structs ----

struct Lake {
    double level = 0.0;
    double spill = 0.0;
    double bottom = 0.0;
    double depth = 0.0;
    std::vector<Cell> cells;
    int area_cells = 0;
    std::pair<double, double> center{0.0, 0.0}; // (sx, sy) mean of lake cells

    int area() const { return area_cells; }

    std::string toJson() const {
        std::string s = "{\"level\":" + hydro_json_number(level) +
                        ",\"spill\":" + hydro_json_number(spill) +
                        ",\"bottom\":" + hydro_json_number(bottom) +
                        ",\"depth\":" + hydro_json_number(depth) +
                        ",\"cells\":" + hydro_cells_json(cells) +
                        ",\"area_cells\":" + std::to_string(area_cells) +
                        ",\"center\":[" + hydro_json_number(center.first) + "," +
                        hydro_json_number(center.second) + "]}";
        return s;
    }
};

struct River {
    std::vector<Cell> nodes; // chain of (ci, cj) cells
    double total_area_km2 = 0.0;
    double width_m = 0.0;
    double depth_m = 0.0;

    std::string toJson() const {
        std::string s = "{\"nodes\":" + hydro_cells_json(nodes) +
                        ",\"total_area_km2\":" + hydro_json_number(total_area_km2) +
                        ",\"width_m\":" + hydro_json_number(width_m) +
                        ",\"depth_m\":" + hydro_json_number(depth_m) + "}";
        return s;
    }
};

// ---- hydro.py port ----

// _neighbours: wrap east-west (torus), clamp north/south. Order kept literal:
// (i-1)%nx, (i+1)%nx, then j-1 (if j>0), then j+1 (if j<ny-1).
inline std::vector<Cell> neighbours(int i, int j, int nx, int ny) {
    std::vector<Cell> out;
    out.reserve(4);
    const int left = ((i - 1) % nx + nx) % nx;
    const int right = ((i + 1) % nx + nx) % nx;
    out.emplace_back(left, j);
    out.emplace_back(right, j);
    if (j > 0) out.emplace_back(i, j - 1);
    if (j < ny - 1) out.emplace_back(i, j + 1);
    return out;
}

inline std::vector<Cell> _neighbours(int i, int j, int nx, int ny) {
    return neighbours(i, j, nx, ny);
}

// ocean_mask: largest connected component of cells with field <= sea_level
// (4-neighbour, torus in longitude). First component wins ties (scan j, i).
inline Mask ocean_mask(const Grid& field, int nx, int ny, double sea_level = 0.0) {
    Mask below(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            below[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= sea_level;
        }
    }
    Mask seen(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    std::vector<Cell> best_cells;

    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (!below[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ||
                seen[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                continue;
            }
            std::vector<Cell> stack;
            stack.emplace_back(i, j);
            seen[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = true;
            std::vector<Cell> cells;
            while (!stack.empty()) {
                const Cell c = stack.back();
                stack.pop_back();
                const int ci = c.first;
                const int cj = c.second;
                cells.emplace_back(ci, cj);
                for (const Cell& n : neighbours(ci, cj, nx, ny)) {
                    const int ni = n.first;
                    const int nj = n.second;
                    if (below[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] &&
                        !seen[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]) {
                        seen[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] = true;
                        stack.emplace_back(ni, nj);
                    }
                }
            }
            if (cells.size() > best_cells.size()) {
                best_cells = cells;
            }
        }
    }

    Mask mask(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    for (const Cell& c : best_cells) {
        mask[static_cast<std::size_t>(c.second)][static_cast<std::size_t>(c.first)] = true;
    }
    return mask;
}

// priority_flood: fill depressions so every cell drains to a seed (or ocean).
// Heap order mirrors Python heapq tuple order (level, i, j).
inline Grid priority_flood(const Grid& field, int nx, int ny, double sea_level = 0.0,
                           const Mask* seeds = nullptr) {
    const double inf = std::numeric_limits<double>::infinity();
    Grid fill(static_cast<std::size_t>(ny),
              std::vector<double>(static_cast<std::size_t>(nx), inf));
    using Item = std::tuple<double, int, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> heap;

    Mask computed;
    const Mask* use = seeds;
    if (use == nullptr) {
        computed = ocean_mask(field, nx, ny, sea_level);
        use = &computed;
    }

    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if ((*use)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = sea_level;
                heap.emplace(sea_level, i, j);
            }
        }
    }

    while (!heap.empty()) {
        const Item item = heap.top();
        heap.pop();
        const double level = std::get<0>(item);
        const int i = std::get<1>(item);
        const int j = std::get<2>(item);
        if (level > fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
            continue;
        }
        for (const Cell& n : neighbours(i, j, nx, ny)) {
            const int ni = n.first;
            const int nj = n.second;
            const double candidate =
                std::max(level, field[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]);
            if (candidate < fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]) {
                fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] = candidate;
                heap.emplace(candidate, ni, nj);
            }
        }
    }
    return fill;
}

// find_lakes: connected components where fill > field + 1e-6 and fill > sea_level.
inline std::vector<Lake> find_lakes(const Grid& field, const Grid& fill, int nx, int ny,
                                    double sea_level = 0.0,
                                    std::optional<double> depth_min_m = std::nullopt,
                                    std::optional<double> depth_max_m = std::nullopt) {
    Mask visited(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    std::vector<Lake> lakes;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t uj = static_cast<std::size_t>(j);
            const std::size_t ui = static_cast<std::size_t>(i);
            if (visited[uj][ui]) continue;
            if (!(fill[uj][ui] > field[uj][ui] + 1e-6 && fill[uj][ui] > sea_level)) continue;

            std::vector<Cell> stack;
            stack.emplace_back(i, j);
            visited[uj][ui] = true;
            std::vector<Cell> cells;
            double level = fill[uj][ui];
            while (!stack.empty()) {
                const Cell c = stack.back();
                stack.pop_back();
                const int ci = c.first;
                const int cj = c.second;
                const std::size_t cju = static_cast<std::size_t>(cj);
                const std::size_t ciu = static_cast<std::size_t>(ci);
                cells.emplace_back(ci, cj);
                if (fill[cju][ciu] > level) level = fill[cju][ciu];
                for (const Cell& n : neighbours(ci, cj, nx, ny)) {
                    const int ni = n.first;
                    const int nj = n.second;
                    const std::size_t nju = static_cast<std::size_t>(nj);
                    const std::size_t niu = static_cast<std::size_t>(ni);
                    if (visited[nju][niu]) continue;
                    if (fill[nju][niu] > field[nju][niu] + 1e-6 && fill[nju][niu] > sea_level) {
                        if (std::fabs(fill[nju][niu] - level) < 1e-9 || fill[nju][niu] <= level) {
                            visited[nju][niu] = true;
                            stack.emplace_back(ni, nj);
                        }
                    }
                }
            }

            if (cells.empty()) continue;
            double bottom = std::numeric_limits<double>::infinity();
            for (const Cell& c : cells) {
                bottom = std::min(bottom,
                                  field[static_cast<std::size_t>(c.second)]
                                       [static_cast<std::size_t>(c.first)]);
            }
            const double spill = level;

            if (depth_max_m.has_value()) {
                level = std::min(spill, bottom + *depth_max_m);
            }
            if (depth_min_m.has_value() && level - bottom < *depth_min_m) {
                continue;
            }

            std::vector<Cell> lakes_cells;
            for (const Cell& c : cells) {
                const int ci = c.first;
                const int cj = c.second;
                if (field[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)] < level &&
                    fill[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)] >= level - 1e-9) {
                    lakes_cells.push_back(c);
                }
            }
            if (lakes_cells.empty()) {
                for (const Cell& c : cells) {
                    if (field[static_cast<std::size_t>(c.second)]
                             [static_cast<std::size_t>(c.first)] < level) {
                        lakes_cells.push_back(c);
                    }
                }
            }
            if (lakes_cells.empty()) continue;

            double sx = 0.0;
            double sy = 0.0;
            for (const Cell& c : lakes_cells) {
                sx += static_cast<double>(c.first);
                sy += static_cast<double>(c.second);
            }
            sx /= static_cast<double>(lakes_cells.size());
            sy /= static_cast<double>(lakes_cells.size());

            Lake lake;
            lake.level = level;
            lake.spill = spill;
            lake.bottom = bottom;
            lake.depth = level - bottom;
            lake.cells = lakes_cells;
            lake.area_cells = static_cast<int>(lakes_cells.size());
            lake.center = {sx, sy};
            lakes.push_back(std::move(lake));
        }
    }
    std::stable_sort(lakes.begin(), lakes.end(), [](const Lake& a, const Lake& b) {
        return a.area_cells > b.area_cells;
    });
    return lakes;
}

// flow_directions: steepest descent receiver (D8 style, 4 neighbours, strict
// 1e-9 drop) and upstream area accumulated in (-fill, j, i) order.
inline std::pair<IntGrid, Grid> flow_directions(const Grid& field, const Grid& fill, int nx, int ny,
                                                const std::vector<double>& cos_lat) {
    (void)field;
    IntGrid receiver(static_cast<std::size_t>(ny),
                     std::vector<int>(static_cast<std::size_t>(nx), -1));
    struct OrderItem {
        double level = 0.0;
        int i = 0;
        int j = 0;
    };
    std::vector<OrderItem> order;
    order.reserve(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t uj = static_cast<std::size_t>(j);
            const std::size_t ui = static_cast<std::size_t>(i);
            const double here = fill[uj][ui];
            bool has_best = false;
            double best_level = here;
            int best = -1;
            for (const Cell& n : neighbours(i, j, nx, ny)) {
                const int ni = n.first;
                const int nj = n.second;
                const double candidate = fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)];
                if (candidate < best_level - 1e-9) {
                    best_level = candidate;
                    best = nj * nx + ni;
                    has_best = true;
                }
            }
            receiver[uj][ui] = has_best ? best : -1;
            order.push_back(OrderItem{here, i, j});
        }
    }

    // Python key: (-here, j, i) ascending.
    std::sort(order.begin(), order.end(), [](const OrderItem& a, const OrderItem& b) {
        if (a.level != b.level) return a.level > b.level;
        if (a.j != b.j) return a.j < b.j;
        return a.i < b.i;
    });

    Grid area(static_cast<std::size_t>(ny),
              std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            area[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                std::max(cos_lat[static_cast<std::size_t>(j)], 1e-6);
        }
    }
    for (const OrderItem& item : order) {
        const int target = receiver[static_cast<std::size_t>(item.j)][static_cast<std::size_t>(item.i)];
        if (target >= 0) {
            const int tj = target / nx;
            const int ti = target % nx;
            area[static_cast<std::size_t>(tj)][static_cast<std::size_t>(ti)] +=
                area[static_cast<std::size_t>(item.j)][static_cast<std::size_t>(item.i)];
        }
    }
    return {receiver, area};
}

// trace_rivers: chains from headwaters (no upstream river cells) downstream;
// stops at max_nodes, at a non-river receiver (appended), or at a used cell.
// Chains shorter than 3 nodes are dropped; result sorted by length desc.
inline std::vector<RiverChain> trace_rivers(const IntGrid& receiver, const Grid& area, const Grid& field,
                                            const Grid& fill, int nx, int ny,
                                            const std::vector<double>& cos_lat, double cell_area_km2,
                                            double min_area_km2 = kMinRiverAreaKm2,
                                            double width_coeff = kWidthCoeff,
                                            double depth_coeff = kDepthCoeff,
                                            int max_nodes = kMaxRiverNodes) {
    (void)field;
    (void)fill;
    (void)cos_lat;
    (void)width_coeff;
    (void)depth_coeff;

    Mask has_river(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            has_river[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                area[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] * cell_area_km2 >=
                min_area_km2;
        }
    }

    IntGrid upstream_count(static_cast<std::size_t>(ny),
                           std::vector<int>(static_cast<std::size_t>(nx), 0));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t uj = static_cast<std::size_t>(j);
            const std::size_t ui = static_cast<std::size_t>(i);
            const int target = receiver[uj][ui];
            if (target >= 0 && has_river[uj][ui]) {
                const int tj = target / nx;
                const int ti = target % nx;
                if (has_river[static_cast<std::size_t>(tj)][static_cast<std::size_t>(ti)]) {
                    upstream_count[static_cast<std::size_t>(tj)][static_cast<std::size_t>(ti)] += 1;
                }
            }
        }
    }

    Mask used(static_cast<std::size_t>(ny), std::vector<bool>(static_cast<std::size_t>(nx), false));
    std::vector<RiverChain> rivers;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (!has_river[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ||
                upstream_count[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] > 0 ||
                used[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                continue;
            }
            RiverChain nodes;
            int ci = i;
            int cj = j;
            while (true) {
                if (used[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)]) break;
                used[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)] = true;
                nodes.emplace_back(ci, cj);
                if (static_cast<int>(nodes.size()) >= max_nodes) break;
                const int target = receiver[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)];
                if (target < 0) break;
                const int tj = target / nx;
                const int ti = target % nx;
                if (!has_river[static_cast<std::size_t>(tj)][static_cast<std::size_t>(ti)]) {
                    nodes.emplace_back(ti, tj);
                    break;
                }
                ci = ti;
                cj = tj;
            }
            if (static_cast<int>(nodes.size()) >= 3) {
                rivers.push_back(std::move(nodes));
            }
        }
    }

    std::stable_sort(rivers.begin(), rivers.end(),
                     [](const RiverChain& a, const RiverChain& b) {
                         return a.size() > b.size();
                     });
    return rivers;
}

// ---- camelCase aliases ----

inline Mask oceanMask(const Grid& field, int nx, int ny, double sea_level = 0.0) {
    return ocean_mask(field, nx, ny, sea_level);
}

inline Grid priorityFlood(const Grid& field, int nx, int ny, double sea_level = 0.0,
                          const Mask* seeds = nullptr) {
    return priority_flood(field, nx, ny, sea_level, seeds);
}

inline std::vector<Lake> findLakes(const Grid& field, const Grid& fill, int nx, int ny,
                                   double sea_level = 0.0,
                                   std::optional<double> depth_min_m = std::nullopt,
                                   std::optional<double> depth_max_m = std::nullopt) {
    return find_lakes(field, fill, nx, ny, sea_level, depth_min_m, depth_max_m);
}

inline std::pair<IntGrid, Grid> flowDirections(const Grid& field, const Grid& fill, int nx, int ny,
                                               const std::vector<double>& cos_lat) {
    return flow_directions(field, fill, nx, ny, cos_lat);
}

inline std::vector<RiverChain> traceRivers(const IntGrid& receiver, const Grid& area, const Grid& field,
                                           const Grid& fill, int nx, int ny,
                                           const std::vector<double>& cos_lat, double cell_area_km2,
                                           double min_area_km2 = kMinRiverAreaKm2,
                                           double width_coeff = kWidthCoeff,
                                           double depth_coeff = kDepthCoeff,
                                           int max_nodes = kMaxRiverNodes) {
    return trace_rivers(receiver, area, field, fill, nx, ny, cos_lat, cell_area_km2, min_area_km2,
                        width_coeff, depth_coeff, max_nodes);
}

// ---- [G] additive: cli.py build_water_svg river metrics ----

inline double river_width_m(double total_area_km2, double min_width_m = 0.0,
                            double width_coeff = kWidthCoeff) {
    return std::max(min_width_m, width_coeff * std::sqrt(std::max(total_area_km2, 1.0)));
}

inline double river_depth_m(double width_m, double min_depth_m = 0.0,
                            double depth_coeff = kDepthCoeff, double depth_exponent = 1.0) {
    return std::max(min_depth_m, depth_coeff * std::pow(width_m, depth_exponent));
}

// Defaults mirror PlanetParams (river_min_width_m=8, river_min_depth_m=0.4,
// river_depth_exponent=0.6, max_rivers=200).
struct RiverOptions {
    double cell_area_km2 = 0.0;
    double min_width_m = 8.0;
    double width_coeff = kWidthCoeff;
    double min_depth_m = 0.4;
    double depth_coeff = kDepthCoeff;
    double depth_exponent = 0.6;
    int max_rivers = 200;
};

inline std::vector<River> build_rivers(const std::vector<RiverChain>& chains, const Grid& area,
                                       const RiverOptions& opts = RiverOptions{}) {
    std::vector<River> out;
    const int total = static_cast<int>(chains.size());
    const int limit = opts.max_rivers < 0 ? total : std::min(total, opts.max_rivers);
    for (int k = 0; k < limit; ++k) {
        const RiverChain& chain = chains[static_cast<std::size_t>(k)];
        River r;
        r.nodes = chain;
        if (!chain.empty()) {
            const Cell last = chain.back();
            r.total_area_km2 =
                area[static_cast<std::size_t>(last.second)][static_cast<std::size_t>(last.first)] *
                opts.cell_area_km2;
            r.width_m = river_width_m(r.total_area_km2, opts.min_width_m, opts.width_coeff);
            r.depth_m = river_depth_m(r.width_m, opts.min_depth_m, opts.depth_coeff,
                                      opts.depth_exponent);
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace riftfall::sgm::gen
