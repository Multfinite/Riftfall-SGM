#pragma once

// vector_regions/hydro.hpp
// PORT of tools/planet-gen/planetgen/hydro.py: ocean_mask, priority_flood,
// find_lakes (header-only, std-only).
//
// Reference semantics reproduced 1:1:
//   - Grids are [j][i] = [row][column], ny rows x nx columns (like Python
//     list[list[float]] field[j][i]).
//   - 4-neighbourhood with PERIODIC longitude:
//       (i-1) mod nx, j ; (i+1) mod nx, j ; i, j-1 (if j>0) ; i, j+1 (if j<ny-1)
//     exactly in this order (the order matters for the DFS lake expansion).
//   - ocean_mask: largest connected component of cells with field <= sea_level
//     (4-neighbour periodic); scan order row-major, strict `>` keeps the first
//     component on a size tie.
//   - priority_flood: min-heap ordered by (level, i, j) (Python heapq tuple
//     order) seeded from ocean_mask (or explicit seeds) with level=sea_level.
//   - find_lakes: connected groups where fill > field + 1e-6 and fill >
//     sea_level; optional depth_min_m / depth_max_m limits; lakes sorted by
//     area_cells DESC (stable: ties keep discovery order).
//
// Aliases ocean_mask / priority_flood / find_lakes are provided with the
// Python names; camelCase names are the primary C++ spelling.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <queue>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::vector_regions {

// field[j][i]: ny rows, each nx values.
using HydroGrid = std::vector<std::vector<double>>;
// Boolean mask as 0/1 bytes: mask[j][i]: ny rows, each nx entries.
using HydroMask = std::vector<std::vector<std::uint8_t>>;

struct Lake {
    double level = 0.0;
    double spill = 0.0;
    double bottom = 0.0;
    double depth = 0.0;
    // Lake cells as (column i, row j) pairs, matching Python lake["cells"].
    std::vector<std::pair<int, int>> cells;
    int area_cells = 0;
    // (mean column i, mean row j), matching Python lake["center"] = (sx, sy).
    std::pair<double, double> center{0.0, 0.0};
};

namespace hydro_detail {

inline void validateGrid(const HydroGrid& field, int nx, int ny, const char* name) {
    if (nx < 0 || ny < 0) {
        throw std::invalid_argument(std::string(name) + ": negative grid dimensions");
    }
    if (static_cast<int>(field.size()) != ny) {
        throw std::invalid_argument(std::string(name) + ": field row count != ny");
    }
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(field[static_cast<std::size_t>(j)].size()) != nx) {
            throw std::invalid_argument(std::string(name) + ": field row length != nx");
        }
    }
}

inline void validateMask(const HydroMask& mask, int nx, int ny, const char* name) {
    if (static_cast<int>(mask.size()) != ny) {
        throw std::invalid_argument(std::string(name) + ": mask row count != ny");
    }
    for (int j = 0; j < ny; ++j) {
        if (static_cast<int>(mask[static_cast<std::size_t>(j)].size()) != nx) {
            throw std::invalid_argument(std::string(name) + ": mask row length != nx");
        }
    }
}

inline HydroGrid makeFill(int nx, int ny, double value) {
    return HydroGrid(static_cast<std::size_t>(ny),
                     std::vector<double>(static_cast<std::size_t>(nx), value));
}

// The Python _neighbours generator evaluated in order:
//   (i-1)%%nx, j ; (i+1)%%nx, j ; (i, j-1) if j>0 ; (i, j+1) if j<ny-1.
template <typename Fn>
inline void forEachNeighbour(int i, int j, int nx, int ny, Fn&& fn) {
    const int left = (nx > 0) ? ((i - 1 + nx) % nx) : 0;
    const int right = (nx > 0) ? ((i + 1) % nx) : 0;
    fn(left, j);
    fn(right, j);
    if (j > 0) fn(i, j - 1);
    if (j < ny - 1) fn(i, j + 1);
}

struct HeapNode {
    double level = 0.0;
    int i = 0;
    int j = 0;
};

// Python heapq on tuples (level, i, j): pop the lexicographically smallest.
struct HeapGreater {
    bool operator()(const HeapNode& a, const HeapNode& b) const noexcept {
        if (a.level != b.level) return a.level > b.level;
        if (a.i != b.i) return a.i > b.i;
        return a.j > b.j;
    }
};

} // namespace hydro_detail

// Mask of the true ocean: the largest connected component of cells with
// field <= sea_level (4-neighbourhood, periodic longitude).
inline HydroMask oceanMask(const HydroGrid& field, int nx, int ny, double sea_level = 0.0) {
    hydro_detail::validateGrid(field, nx, ny, "ocean_mask");
    // Below mask as bytes (bool-like).
    HydroMask below_mask(static_cast<std::size_t>(ny),
                         std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            below_mask[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                (field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= sea_level) ? 1
                                                                                            : 0;
        }
    }
    HydroMask seen(static_cast<std::size_t>(ny),
                   std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    std::vector<std::pair<int, int>> best_cells;
    std::vector<std::pair<int, int>> stack;
    std::vector<std::pair<int, int>> cells;

    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (!below_mask[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ||
                seen[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                continue;
            }
            stack.clear();
            cells.clear();
            stack.emplace_back(i, j);
            seen[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 1;
            while (!stack.empty()) {
                const std::pair<int, int> cur = stack.back();
                stack.pop_back();
                const int ci = cur.first;
                const int cj = cur.second;
                cells.emplace_back(ci, cj);
                hydro_detail::forEachNeighbour(ci, cj, nx, ny, [&](int ni, int nj) {
                    if (below_mask[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] &&
                        !seen[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]) {
                        seen[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] = 1;
                        stack.emplace_back(ni, nj);
                    }
                });
            }
            if (cells.size() > best_cells.size()) {
                best_cells = cells;
            }
        }
    }

    HydroMask mask(static_cast<std::size_t>(ny),
                   std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    for (const auto& cell : best_cells) {
        mask[static_cast<std::size_t>(cell.second)][static_cast<std::size_t>(cell.first)] = 1;
    }
    return mask;
}

// Flood level of every cell: the level to which water rises from the seeds
// (default: oceanMask) through ascending level expansion.
inline HydroGrid priorityFlood(const HydroGrid& field, int nx, int ny, double sea_level = 0.0,
                               const HydroMask* seeds = nullptr) {
    hydro_detail::validateGrid(field, nx, ny, "priority_flood");
    if (seeds != nullptr) {
        hydro_detail::validateMask(*seeds, nx, ny, "priority_flood seeds");
    }
    const double inf = std::numeric_limits<double>::infinity();
    HydroGrid fill = hydro_detail::makeFill(nx, ny, inf);
    HydroMask own_seeds;
    const HydroMask* seed_ptr = seeds;
    if (seed_ptr == nullptr) {
        own_seeds = oceanMask(field, nx, ny, sea_level);
        seed_ptr = &own_seeds;
    }

    std::priority_queue<hydro_detail::HeapNode, std::vector<hydro_detail::HeapNode>,
                        hydro_detail::HeapGreater>
        heap;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if ((*seed_ptr)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = sea_level;
                heap.push(hydro_detail::HeapNode{sea_level, i, j});
            }
        }
    }

    while (!heap.empty()) {
        const hydro_detail::HeapNode node = heap.top();
        heap.pop();
        const double level = node.level;
        const int i = node.i;
        const int j = node.j;
        if (level > fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
            continue;
        }
        hydro_detail::forEachNeighbour(i, j, nx, ny, [&](int ni, int nj) {
            const double candidate =
                std::max(level, field[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]);
            if (candidate < fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]) {
                fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] = candidate;
                heap.push(hydro_detail::HeapNode{candidate, ni, nj});
            }
        });
    }
    return fill;
}

// Lakes: connected groups where water stands above the bottom
// (fill > field + 1e-6 and fill > sea_level). Optional depth limits:
// depth_max_m caps the level at bottom + depth_max_m; depth_min_m drops lakes
// shallower than depth_min_m. Sorted by area_cells descending (stable).
inline std::vector<Lake> findLakes(const HydroGrid& field, const HydroGrid& fill, int nx, int ny,
                                   double sea_level = 0.0,
                                   std::optional<double> depth_min_m = std::nullopt,
                                   std::optional<double> depth_max_m = std::nullopt) {
    hydro_detail::validateGrid(field, nx, ny, "find_lakes field");
    hydro_detail::validateGrid(fill, nx, ny, "find_lakes fill");
    HydroMask visited(static_cast<std::size_t>(ny),
                      std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    std::vector<Lake> lakes;
    std::vector<std::pair<int, int>> stack;
    std::vector<std::pair<int, int>> cells;
    std::vector<std::pair<int, int>> lakes_cells;

    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (visited[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) {
                continue;
            }
            {
                const double f = fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                const double h = field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                if (!(f > h + 1e-6 && f > sea_level)) {
                    continue;
                }
            }
            stack.clear();
            cells.clear();
            stack.emplace_back(i, j);
            visited[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 1;
            double level = fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];

            while (!stack.empty()) {
                const std::pair<int, int> cur = stack.back();
                stack.pop_back();
                const int ci = cur.first;
                const int cj = cur.second;
                cells.emplace_back(ci, cj);
                if (fill[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)] > level) {
                    level = fill[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)];
                }
                hydro_detail::forEachNeighbour(ci, cj, nx, ny, [&](int ni, int nj) {
                    if (visited[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)]) {
                        return;
                    }
                    const double fn = fill[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)];
                    const double hn =
                        field[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)];
                    if (fn > hn + 1e-6 && fn > sea_level) {
                        if (std::fabs(fn - level) < 1e-9 || fn <= level) {
                            visited[static_cast<std::size_t>(nj)][static_cast<std::size_t>(ni)] = 1;
                            stack.emplace_back(ni, nj);
                        }
                    }
                });
            }

            if (cells.empty()) continue;
            double bottom = std::numeric_limits<double>::infinity();
            for (const auto& c : cells) {
                const double h =
                    field[static_cast<std::size_t>(c.second)][static_cast<std::size_t>(c.first)];
                if (h < bottom) bottom = h;
            }
            const double spill = level;
            double level_final = level;
            if (depth_max_m.has_value()) {
                level_final = std::min(spill, bottom + *depth_max_m);
            }
            if (depth_min_m.has_value() && level_final - bottom < *depth_min_m) {
                continue;
            }

            lakes_cells.clear();
            for (const auto& c : cells) {
                const int ci = c.first;
                const int cj = c.second;
                const double h = field[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)];
                const double f = fill[static_cast<std::size_t>(cj)][static_cast<std::size_t>(ci)];
                if (h < level_final && f >= level_final - 1e-9) {
                    lakes_cells.emplace_back(ci, cj);
                }
            }
            if (lakes_cells.empty()) {
                for (const auto& c : cells) {
                    const double h =
                        field[static_cast<std::size_t>(c.second)][static_cast<std::size_t>(c.first)];
                    if (h < level_final) lakes_cells.emplace_back(c.first, c.second);
                }
            }
            if (lakes_cells.empty()) continue;

            double sx = 0.0;
            double sy = 0.0;
            for (const auto& c : lakes_cells) {
                sx += static_cast<double>(c.first);
                sy += static_cast<double>(c.second);
            }
            const double count = static_cast<double>(lakes_cells.size());
            Lake lake;
            lake.level = level_final;
            lake.spill = spill;
            lake.bottom = bottom;
            lake.depth = level_final - bottom;
            lake.cells = lakes_cells;
            lake.area_cells = static_cast<int>(lakes_cells.size());
            lake.center = std::make_pair(sx / count, sy / count);
            lakes.push_back(std::move(lake));
        }
    }

    std::stable_sort(lakes.begin(), lakes.end(), [](const Lake& a, const Lake& b) {
        return a.area_cells > b.area_cells;
    });
    return lakes;
}

// ---------------------------------------------------------------------------
// Python-name aliases.
// ---------------------------------------------------------------------------
inline HydroMask ocean_mask(const HydroGrid& field, int nx, int ny, double sea_level = 0.0) {
    return oceanMask(field, nx, ny, sea_level);
}

inline HydroGrid priority_flood(const HydroGrid& field, int nx, int ny, double sea_level = 0.0,
                                const HydroMask* seeds = nullptr) {
    return priorityFlood(field, nx, ny, sea_level, seeds);
}

inline std::vector<Lake> find_lakes(const HydroGrid& field, const HydroGrid& fill, int nx, int ny,
                                    double sea_level = 0.0,
                                    std::optional<double> depth_min_m = std::nullopt,
                                    std::optional<double> depth_max_m = std::nullopt) {
    return findLakes(field, fill, nx, ny, sea_level, depth_min_m, depth_max_m);
}

} // namespace riftfall::sgm::vector_regions
