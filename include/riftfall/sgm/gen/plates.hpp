#pragma once

// [G] Port of planetgen/plates.py (V4c 2026-12-25 reference).
// Namespace: riftfall::sgm::gen. C++20 std-only header-only.

#include "riftfall/sgm/gen/rng.hpp"
#include "riftfall/sgm/gen/vector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

inline constexpr std::array<const char*, 3> CRUST_TYPES = {"continental", "oceanic", "mixed"};
inline constexpr std::pair<double, double> OMEGA_RANGE = {0.05, 0.60};
inline constexpr double AREA_NORMALISATION = std::numbers::pi_v<double> / 2.0;

struct Plate {
    int plate_id = 0;
    std::pair<double, double> seed_point{0.0, 0.0};
    std::string crust;
    double pole_lat = 0.0;
    double pole_lon = 0.0;
    double omega_deg_my = 0.0;
    std::vector<std::vector<std::pair<double, double>>> cells;
    std::vector<std::vector<std::pair<double, double>>> outline;
    double weight = 0.0;
    int target_points = 0;
    double radius_deg = 0.0;
    double area_value = 0.0;
    double mean_height_m = 0.0;
    double age = 0.0;

    double area() const { return area_value; }
};

inline std::tuple<double, double, double> _unit_of(double x, double y, double width, double height) {
    (void)width;
    const double lat = (90.0 - 180.0 * y / height) * (std::numbers::pi_v<double> / 180.0);
    const double lon = (x - 180.0) * (std::numbers::pi_v<double> / 180.0);
    return std::make_tuple(
        std::cos(lat) * std::cos(lon),
        std::cos(lat) * std::sin(lon),
        std::sin(lat));
}

inline std::tuple<double, double, double> unitOf(double x, double y, double width, double height) {
    return _unit_of(x, y, width, height);
}

inline std::pair<double, double> _map_of(const std::tuple<double, double, double>& unit, double width, double height) {
    (void)width;
    const double x = std::get<0>(unit);
    const double y = std::get<1>(unit);
    const double z = std::get<2>(unit);
    const double lat = std::asin(std::clamp(z, -1.0, 1.0)) * (180.0 / std::numbers::pi_v<double>);
    const double lon = std::atan2(y, x) * (180.0 / std::numbers::pi_v<double>);
    double mx = std::fmod(lon + 180.0, 360.0);
    if (mx < 0.0) mx += 360.0;
    const double my = (90.0 - lat) * height / 180.0;
    return {mx, my};
}

inline std::pair<double, double> mapOf(const std::tuple<double, double, double>& unit, double width, double height) {
    return _map_of(unit, width, height);
}

inline double _angle(const std::tuple<double, double, double>& a, const std::tuple<double, double, double>& b) {
    double dot = std::get<0>(a) * std::get<0>(b) + std::get<1>(a) * std::get<1>(b) + std::get<2>(a) * std::get<2>(b);
    dot = std::clamp(dot, -1.0, 1.0);
    return std::acos(dot);
}

inline double angle(const std::tuple<double, double, double>& a, const std::tuple<double, double, double>& b) {
    return _angle(a, b);
}

inline std::vector<std::vector<int>> _label_grid(const std::vector<std::tuple<double, double, double>>& seeds,
                                                  const std::vector<double>& weights,
                                                  int cols, int rows,
                                                  const std::vector<double>* radius_deg = nullptr) {
    std::vector<double> rdeg;
    if (radius_deg != nullptr) {
        rdeg = *radius_deg;
    } else {
        rdeg.assign(seeds.size(), 12.0);
    }

    const int bucket_cols = std::max(8, cols / 20);
    const int bucket_rows = std::max(4, rows / 20);
    const double bucket_size = 180.0 / static_cast<double>(bucket_rows);
    std::vector<std::vector<int>> candidates(static_cast<std::size_t>(bucket_cols * bucket_rows));
    std::vector<bool> has_candidates(static_cast<std::size_t>(bucket_cols * bucket_rows), false);
    for (int bj = 0; bj < bucket_rows; ++bj) {
        for (int bi = 0; bi < bucket_cols; ++bi) {
            const auto centre = _unit_of((static_cast<double>(bi) + 0.5) * 360.0 / static_cast<double>(bucket_cols),
                                         (static_cast<double>(bj) + 0.5) * 180.0 / static_cast<double>(bucket_rows),
                                         360.0, 180.0);
            std::vector<int> nearby;
            for (std::size_t index = 0; index < seeds.size(); ++index) {
                const double reach = (std::numbers::pi_v<double> / 180.0) * (std::max(rdeg[index], bucket_size) * 1.6);
                if (_angle(centre, seeds[index]) <= reach) {
                    nearby.push_back(static_cast<int>(index));
                }
            }
            const std::size_t slot = static_cast<std::size_t>(bj * bucket_cols + bi);
            if (!nearby.empty()) {
                candidates[slot] = nearby;
                has_candidates[slot] = true;
            }
        }
    }

    std::vector<std::vector<int>> labels(static_cast<std::size_t>(rows), std::vector<int>(static_cast<std::size_t>(cols), 0));
    for (int j = 0; j < rows; ++j) {
        const double lat = (90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(rows)) * (std::numbers::pi_v<double> / 180.0);
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        int bj = static_cast<int>((static_cast<double>(j) + 0.5) * static_cast<double>(bucket_rows) / static_cast<double>(rows));
        if (bj < 0) bj = 0;
        if (bj >= bucket_rows) bj = bucket_rows - 1;
        auto& row = labels[static_cast<std::size_t>(j)];
        for (int i = 0; i < cols; ++i) {
            const double lon = (360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(cols) - 180.0) * (std::numbers::pi_v<double> / 180.0);
            const double px = cos_lat * std::cos(lon);
            const double py = cos_lat * std::sin(lon);
            int bi = static_cast<int>((static_cast<double>(i) + 0.5) * static_cast<double>(bucket_cols) / static_cast<double>(cols));
            if (bi < 0) bi = 0;
            if (bi >= bucket_cols) bi = bucket_cols - 1;
            const std::size_t slot = static_cast<std::size_t>(bj * bucket_cols + bi);
            int best = 0;
            double best_value = 1e9;
            if (has_candidates[slot]) {
                const auto& nearby = candidates[slot];
                for (int index : nearby) {
                    const auto& s = seeds[static_cast<std::size_t>(index)];
                    const double value = 1.0 - (px * std::get<0>(s) + py * std::get<1>(s) + sin_lat * std::get<2>(s)) - weights[static_cast<std::size_t>(index)];
                    if (value < best_value) {
                        best = index;
                        best_value = value;
                    }
                }
            } else {
                for (std::size_t index = 0; index < seeds.size(); ++index) {
                    const auto& s = seeds[index];
                    const double value = 1.0 - (px * std::get<0>(s) + py * std::get<1>(s) + sin_lat * std::get<2>(s)) - weights[index];
                    if (value < best_value) {
                        best = static_cast<int>(index);
                        best_value = value;
                    }
                }
            }
            row[static_cast<std::size_t>(i)] = best;
        }
    }
    return labels;
}

inline std::vector<std::vector<int>> labelGrid(const std::vector<std::tuple<double, double, double>>& seeds,
                                               const std::vector<double>& weights,
                                               int cols, int rows,
                                               const std::vector<double>* radius_deg = nullptr) {
    return _label_grid(seeds, weights, cols, rows, radius_deg);
}

inline std::vector<double> _areas(const std::vector<std::vector<int>>& labels, int plate_count, double width, double height) {
    const int rows = static_cast<int>(labels.size());
    const int cols = rows > 0 ? static_cast<int>(labels[0].size()) : 0;
    const double cell = (width / static_cast<double>(cols)) * (height / static_cast<double>(rows)) * AREA_NORMALISATION;
    std::vector<double> areas(static_cast<std::size_t>(plate_count), 0.0);
    for (int j = 0; j < rows; ++j) {
        const double weight = cell * std::cos((90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(rows)) * (std::numbers::pi_v<double> / 180.0));
        for (int i = 0; i < cols; ++i) {
            const int label = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (label >= 0 && label < plate_count) {
                areas[static_cast<std::size_t>(label)] += weight;
            }
        }
    }
    return areas;
}

inline std::vector<double> areasFromLabels(const std::vector<std::vector<int>>& labels, int plate_count, double width, double height) {
    return _areas(labels, plate_count, width, height);
}

inline std::vector<double> _rescue_small_plates(std::vector<std::vector<int>>& labels,
                                                const std::vector<std::tuple<double, double, double>>& seeds,
                                                const std::vector<double>& radius_deg,
                                                std::vector<double> areas,
                                                int plate_count, double width, double height) {
    const int rows = static_cast<int>(labels.size());
    const int cols = rows > 0 ? static_cast<int>(labels[0].size()) : 0;
    const double cell = (width / static_cast<double>(cols)) * (height / static_cast<double>(rows)) * AREA_NORMALISATION;
    std::vector<double> row_weights(static_cast<std::size_t>(rows), 0.0);
    for (int j = 0; j < rows; ++j) {
        row_weights[static_cast<std::size_t>(j)] = cell * std::cos((90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(rows)) * (std::numbers::pi_v<double> / 180.0));
    }
    std::vector<double> expected(static_cast<std::size_t>(plate_count), 0.0);
    for (int i = 0; i < plate_count; ++i) {
        expected[static_cast<std::size_t>(i)] = std::numbers::pi_v<double> * radius_deg[static_cast<std::size_t>(i)] * radius_deg[static_cast<std::size_t>(i)] / AREA_NORMALISATION / 2.0;
    }
    std::vector<int> counts(static_cast<std::size_t>(plate_count), 0);
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < cols; ++i) {
            const int label = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (label >= 0 && label < plate_count) {
                counts[static_cast<std::size_t>(label)] += 1;
            }
        }
    }

    for (int index = 0; index < plate_count; ++index) {
        const double want = std::max(3.0 * cell, 0.25 * expected[static_cast<std::size_t>(index)]);
        if (areas[static_cast<std::size_t>(index)] >= want) {
            continue;
        }
        const double reach = (std::numbers::pi_v<double> / 180.0) * std::max(radius_deg[static_cast<std::size_t>(index)], 1.0);
        const auto& seed = seeds[static_cast<std::size_t>(index)];
        const double seed_lat = std::asin(std::clamp(std::get<2>(seed), -1.0, 1.0)) * (180.0 / std::numbers::pi_v<double>);
        const double seed_lon = std::atan2(std::get<1>(seed), std::get<0>(seed)) * (180.0 / std::numbers::pi_v<double>);
        int row_from = static_cast<int>((90.0 - seed_lat - (reach * 180.0 / std::numbers::pi_v<double>)) / 180.0 * static_cast<double>(rows));
        int row_to = static_cast<int>((90.0 - seed_lat + (reach * 180.0 / std::numbers::pi_v<double>)) / 180.0 * static_cast<double>(rows)) + 1;
        if (row_from < 0) row_from = 0;
        if (row_to > rows) row_to = rows;
        const double cos_lat_seed = std::cos(seed_lat * (std::numbers::pi_v<double> / 180.0));
        const double span_lon = std::min(180.0, (reach * 180.0 / std::numbers::pi_v<double>) / std::max(cos_lat_seed, 0.05) + 1.0);
        struct Cand { double angle; int j; int i; int owner; };
        std::vector<Cand> cand;
        for (int j = row_from; j < row_to; ++j) {
            const double lat = (90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(rows)) * (std::numbers::pi_v<double> / 180.0);
            const double cos_lat = std::cos(lat);
            const double sin_lat = std::sin(lat);
            for (int i = 0; i < cols; ++i) {
                const int owner = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                if (owner == index) continue;
                if (counts[static_cast<std::size_t>(owner)] < 2.0 * expected[static_cast<std::size_t>(owner)] / (cell * 2.0)) {
                    continue;
                }
                const double lon = (360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(cols) - 180.0) * (std::numbers::pi_v<double> / 180.0);
                const double lon_deg = lon * (180.0 / std::numbers::pi_v<double>);
                double delta = std::fmod(std::fabs((std::fmod((lon_deg - seed_lon + 180.0), 360.0) + 360.0)) , 360.0) - 180.0;
                if (delta < 0) delta = -delta;
                // Python: delta = abs(((lon_deg - seed_lon + 180.0) % 360.0) - 180.0)
                double d0 = std::fmod(lon_deg - seed_lon + 180.0, 360.0);
                if (d0 < 0) d0 += 360.0;
                delta = std::fabs(d0 - 180.0);
                if (delta > span_lon) continue;
                const std::tuple<double, double, double> point = std::make_tuple(cos_lat * std::cos(lon), cos_lat * std::sin(lon), sin_lat);
                const double ang = _angle(point, seed);
                if (ang > reach) continue;
                cand.push_back(Cand{ang, j, i, owner});
            }
        }
        std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.angle < b.angle; });
        for (const auto& c : cand) {
            if (areas[static_cast<std::size_t>(index)] >= want) break;
            labels[static_cast<std::size_t>(c.j)][static_cast<std::size_t>(c.i)] = index;
            counts[static_cast<std::size_t>(c.owner)] -= 1;
            counts[static_cast<std::size_t>(index)] += 1;
            areas[static_cast<std::size_t>(c.owner)] -= row_weights[static_cast<std::size_t>(c.j)];
            areas[static_cast<std::size_t>(index)] += row_weights[static_cast<std::size_t>(c.j)];
        }
    }
    return areas;
}

inline std::vector<std::vector<std::vector<std::pair<double, double>>>> _cells_from_labels(
    const std::vector<std::vector<int>>& labels, int plate_count, double width, double height) {
    const int rows = static_cast<int>(labels.size());
    const int cols = rows > 0 ? static_cast<int>(labels[0].size()) : 0;
    const double step_x = width / static_cast<double>(cols);
    const double step_y = height / static_cast<double>(rows);
    std::vector<std::vector<std::vector<std::pair<double, double>>>> cells(static_cast<std::size_t>(plate_count));
    for (int i = 0; i < cols; ++i) {
        int j = 0;
        while (j < rows) {
            const int label = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            int end = j + 1;
            while (end < rows && labels[static_cast<std::size_t>(end)][static_cast<std::size_t>(i)] == label) {
                end += 1;
            }
            if (label >= 0 && label < plate_count) {
                cells[static_cast<std::size_t>(label)].push_back(std::vector<std::pair<double, double>>{
                    {static_cast<double>(i) * step_x, static_cast<double>(j) * step_y},
                    {static_cast<double>(i + 1) * step_x, static_cast<double>(j) * step_y},
                    {static_cast<double>(i + 1) * step_x, static_cast<double>(end) * step_y},
                    {static_cast<double>(i) * step_x, static_cast<double>(end) * step_y},
                });
            }
            j = end;
        }
    }
    return cells;
}

inline std::vector<std::vector<std::vector<std::pair<double, double>>>> cellsFromLabels(
    const std::vector<std::vector<int>>& labels, int plate_count, double width, double height) {
    return _cells_from_labels(labels, plate_count, width, height);
}

inline std::vector<std::pair<double, double>> _smooth(std::vector<std::pair<double, double>> points, int passes = 2) {
    for (int p = 0; p < std::max(0, passes); ++p) {
        if (points.size() < 3) {
            return points;
        }
        std::vector<std::pair<double, double>> smoothed;
        smoothed.push_back(points.front());
        for (std::size_t index = 1; index + 1 < points.size(); ++index) {
            const auto& a = points[index - 1];
            const auto& b = points[index];
            const auto& c = points[index + 1];
            smoothed.push_back({(a.first + 2.0 * b.first + c.first) / 4.0,
                                (a.second + 2.0 * b.second + c.second) / 4.0});
        }
        smoothed.push_back(points.back());
        points = smoothed;
    }
    return points;
}

inline std::vector<std::pair<double, double>> smoothPoints(std::vector<std::pair<double, double>> points, int passes = 2) {
    return _smooth(std::move(points), passes);
}

inline std::vector<std::pair<double, double>> _fit_points(const std::vector<std::pair<double, double>>& points,
                                                          int points_min, int points_max,
                                                          double start_tolerance = 0.05) {
    double tolerance = std::max(start_tolerance, 1e-4);
    auto simplified = simplify(points, tolerance);
    for (int k = 0; k < 10; ++k) {
        if (static_cast<int>(simplified.size()) > points_max) {
            tolerance *= 1.7;
        } else if (static_cast<int>(simplified.size()) < points_min) {
            tolerance /= 1.7;
        } else {
            break;
        }
        simplified = simplify(points, tolerance);
    }
    return simplified;
}

inline std::vector<std::pair<double, double>> fitPoints(const std::vector<std::pair<double, double>>& points,
                                                        int points_min, int points_max,
                                                        double start_tolerance = 0.05) {
    return _fit_points(points, points_min, points_max, start_tolerance);
}

inline std::vector<std::vector<std::vector<std::pair<double, double>>>> trace_outlines(
    const std::vector<std::vector<int>>& labels, int plate_count, double width, double height,
    int points_min, int points_max, double start_tolerance = 0.05, bool do_simplify = true) {
    const int rows = static_cast<int>(labels.size());
    const int cols = rows > 0 ? static_cast<int>(labels[0].size()) : 0;
    std::vector<std::vector<Segment>> segments(static_cast<std::size_t>(plate_count));

    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < cols; ++i) {
            const int a = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            const int b = labels[static_cast<std::size_t>(j)][static_cast<std::size_t>((i + 1) % cols)];
            const int c = labels[static_cast<std::size_t>((j + 1) % rows)][static_cast<std::size_t>((i + 1) % cols)];
            const int d = labels[static_cast<std::size_t>((j + 1) % rows)][static_cast<std::size_t>(i)];
            if (a == b && b == c && c == d) {
                continue;
            }
            const Point mids[4] = {
                Point{static_cast<double>(i) + 0.5, static_cast<double>(j)},
                Point{static_cast<double>(i) + 1.0, static_cast<double>(j) + 0.5},
                Point{static_cast<double>(i) + 0.5, static_cast<double>(j) + 1.0},
                Point{static_cast<double>(i), static_cast<double>(j) + 0.5},
            };
            const std::pair<int, int> edges[4] = {{a, b}, {b, c}, {d, c}, {a, d}};
            std::vector<int> active;
            for (int k = 0; k < 4; ++k) {
                if (edges[k].first != edges[k].second) {
                    active.push_back(k);
                }
            }
            if (active.size() == 2) {
                const int k1 = active[0];
                const int k2 = active[1];
                const Segment pair_seg{mids[k1], mids[k2]};
                std::set<int> labels_set;
                labels_set.insert(edges[k1].first);
                labels_set.insert(edges[k1].second);
                labels_set.insert(edges[k2].first);
                labels_set.insert(edges[k2].second);
                for (int label : labels_set) {
                    if (label >= 0 && label < plate_count) {
                        segments[static_cast<std::size_t>(label)].push_back(pair_seg);
                    }
                }
            } else if (!active.empty()) {
                const Point centre{static_cast<double>(i) + 0.5, static_cast<double>(j) + 0.5};
                for (int k : active) {
                    std::set<int> labels_set;
                    labels_set.insert(edges[k].first);
                    labels_set.insert(edges[k].second);
                    for (int label : labels_set) {
                        if (label >= 0 && label < plate_count) {
                            segments[static_cast<std::size_t>(label)].push_back(Segment{mids[k], centre});
                        }
                    }
                }
            }
        }
    }

    const double step_x = width / static_cast<double>(cols);
    const double step_y = height / static_cast<double>(rows);
    std::vector<std::vector<std::vector<std::pair<double, double>>>> outlines(static_cast<std::size_t>(plate_count));
    for (int pidx = 0; pidx < plate_count; ++pidx) {
        const auto& plate_segments = segments[static_cast<std::size_t>(pidx)];
        std::vector<std::vector<Point>> chains = plate_segments.empty() ? std::vector<std::vector<Point>>{} : chain(plate_segments);
        std::vector<std::vector<std::pair<double, double>>> pieces;
        for (const auto& pts : chains) {
            if (pts.size() < 3) {
                continue;
            }
            std::vector<std::pair<double, double>> coords;
            coords.reserve(pts.size());
            for (const auto& pt : pts) {
                coords.push_back({pt.first * step_x, pt.second * step_y});
            }
            if (coords.front() != coords.back()) {
                coords.push_back(coords.front());
            }
            if (do_simplify) {
                coords = _smooth(coords, 2);
                coords = _fit_points(coords, points_min, points_max, start_tolerance);
            }
            pieces.push_back(coords);
        }
        outlines[static_cast<std::size_t>(pidx)] = pieces;
    }
    return outlines;
}

inline std::vector<std::vector<std::vector<std::pair<double, double>>>> traceOutlines(
    const std::vector<std::vector<int>>& labels, int plate_count, double width, double height,
    int points_min, int points_max, double start_tolerance = 0.05, bool do_simplify = true) {
    return trace_outlines(labels, plate_count, width, height, points_min, points_max, start_tolerance, do_simplify);
}

inline std::vector<std::string> _assign_crust_by_area(Stream& rng, const std::vector<double>& shares, double land_fraction, double bonus = 0.03) {
    const int count = static_cast<int>(shares.size());
    if (count == 0) return {};
    if (count == 1) return {"mixed"};

    const double desired = std::min(0.95, std::max(0.02, land_fraction + bonus));
    std::vector<int> range_idx(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) range_idx[static_cast<std::size_t>(i)] = i;
    std::vector<int> order = rng.shuffled(range_idx);
    std::vector<int> ordered = order;
    std::sort(ordered.begin(), ordered.end(), [&](int a, int b) { return shares[static_cast<std::size_t>(a)] > shares[static_cast<std::size_t>(b)]; });

    std::vector<std::string> result(static_cast<std::size_t>(count), "oceanic");
    double accumulated = 0.0;
    for (int index : ordered) {
        if (accumulated >= desired) break;
        result[static_cast<std::size_t>(index)] = "continental";
        accumulated += shares[static_cast<std::size_t>(index)];
    }

    for (int iter = 0; iter < count * 2; ++iter) {
        double current = 0.0;
        for (int i = 0; i < count; ++i) {
            if (result[static_cast<std::size_t>(i)] == "continental") current += shares[static_cast<std::size_t>(i)];
        }
        double best_gain = std::fabs(current - desired);
        int best_index = -1;
        bool best_add = false;
        for (int index = 0; index < count; ++index) {
            if (result[static_cast<std::size_t>(index)] == "oceanic") {
                const double gain = std::fabs(current + shares[static_cast<std::size_t>(index)] - desired);
                if (gain < best_gain - 1e-9) {
                    best_gain = gain;
                    best_index = index;
                    best_add = true;
                }
            } else {
                int cont_count = 0;
                for (int i = 0; i < count; ++i) if (result[static_cast<std::size_t>(i)] == "continental") ++cont_count;
                if (cont_count > 1) {
                    const double gain = std::fabs(current - shares[static_cast<std::size_t>(index)] - desired);
                    if (gain < best_gain - 1e-9) {
                        best_gain = gain;
                        best_index = index;
                        best_add = false;
                    }
                }
            }
        }
        if (best_index < 0) break;
        result[static_cast<std::size_t>(best_index)] = best_add ? "continental" : "oceanic";
    }

    bool has_cont = false;
    bool has_ocean = false;
    for (const auto& c : result) {
        if (c == "continental") has_cont = true;
        if (c == "oceanic") has_ocean = true;
    }
    if (!has_cont) result[static_cast<std::size_t>(ordered[0])] = "continental";
    if (!has_ocean) result[static_cast<std::size_t>(ordered.back())] = "oceanic";
    return result;
}

inline std::vector<std::string> assignCrustByArea(Stream& rng, const std::vector<double>& shares, double land_fraction, double bonus = 0.03) {
    return _assign_crust_by_area(rng, shares, land_fraction, bonus);
}

inline std::vector<Plate> build_plates_impl(
    std::uint64_t seed, double width, double height,
    int count_low, int count_high,
    const std::string& algorithm = "pcg32",
    std::pair<double, double> omega_range = OMEGA_RANGE,
    const std::vector<double>* omega_explicit = nullptr,
    double land_fraction = 0.30,
    std::pair<int, int> points_range = {7, 37},
    std::pair<double, double> radius_range = {6.0, 24.0},
    double radius_weight = 1.0,
    std::pair<int, int> grid = {720, 360},
    bool north_pole = false,
    bool south_pole = false,
    int cap_min_plates = 2,
    double crust_bonus = 0.03,
    std::pair<std::string, std::string> cap_crust = {"land", "land"},
    double cap_radius_deg = 6.0,
    std::pair<double, double> land_elevation = {200.0, 900.0},
    std::pair<double, double> ocean_depth = {3800.0, 5600.0}) {

    auto rng = create(seed, "plates", algorithm);
    const int plate_count = std::max(1, static_cast<int>(rng->randint(count_low, count_high)));

    std::vector<int> cap_signs;
    if (north_pole && plate_count >= cap_min_plates) {
        cap_signs.push_back(+1);
    }
    if (south_pole && plate_count > static_cast<int>(cap_signs.size()) + 1) {
        cap_signs.push_back(-1);
    }
    std::set<int> cap_index;
    for (std::size_t i = 0; i < cap_signs.size(); ++i) cap_index.insert(static_cast<int>(i));

    std::vector<double> radius_deg(static_cast<std::size_t>(plate_count), 0.0);
    for (std::size_t index = 0; index < cap_signs.size(); ++index) {
        radius_deg[index] = cap_radius_deg;
    }
    for (int index = static_cast<int>(cap_signs.size()); index < plate_count; ++index) {
        radius_deg[static_cast<std::size_t>(index)] = rng->uniform_range(radius_range.first, radius_range.second);
    }

    std::vector<std::tuple<double, double, double>> units(static_cast<std::size_t>(plate_count), std::make_tuple(0.0, 0.0, 0.0));
    std::vector<bool> has_unit(static_cast<std::size_t>(plate_count), false);
    for (std::size_t index = 0; index < cap_signs.size(); ++index) {
        const int sign = cap_signs[index];
        units[index] = std::make_tuple(0.0, 0.0, sign > 0 ? 1.0 : -1.0);
        has_unit[index] = true;
    }

    std::vector<int> order;
    for (int i = static_cast<int>(cap_signs.size()); i < plate_count; ++i) order.push_back(i);
    order = rng->shuffled(order);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return radius_deg[static_cast<std::size_t>(a)] > radius_deg[static_cast<std::size_t>(b)]; });
    double floor_gap = (std::numbers::pi_v<double> / 180.0 * radius_range.first) * 0.5;
    int guard = 0;
    for (int index : order) {
        const double radius_i = (std::numbers::pi_v<double> / 180.0) * std::max(radius_deg[static_cast<std::size_t>(index)], 0.5);
        while (true) {
            guard += 1;
            if (guard > plate_count * 600) {
                floor_gap *= 0.7;
                guard = plate_count * 200;
                if (floor_gap < 1e-3) {
                    throw std::runtime_error("Failed to place plates on sphere");
                }
            }
            const double lat = std::asin(rng->uniform_range(-1.0, 1.0)) * (180.0 / std::numbers::pi_v<double>);
            const double lon = rng->uniform_range(-180.0, 180.0);
            double xm = std::fmod(lon + 180.0, 360.0);
            if (xm < 0.0) xm += 360.0;
            const auto candidate = _unit_of(xm, (90.0 - lat) * height / 180.0, width, height);
            bool ok = true;
            for (int other = 0; other < plate_count; ++other) {
                if (!has_unit[static_cast<std::size_t>(other)]) continue;
                const double need = std::max(floor_gap, 0.55 * (radius_i + (std::numbers::pi_v<double> / 180.0) * radius_deg[static_cast<std::size_t>(other)]));
                if (_angle(candidate, units[static_cast<std::size_t>(other)]) < need) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                units[static_cast<std::size_t>(index)] = candidate;
                has_unit[static_cast<std::size_t>(index)] = true;
                break;
            }
        }
    }
    std::vector<std::tuple<double, double, double>> seeds_units(static_cast<std::size_t>(plate_count), std::make_tuple(0.0, 0.0, 1.0));
    for (int i = 0; i < plate_count; ++i) {
        if (has_unit[static_cast<std::size_t>(i)]) seeds_units[static_cast<std::size_t>(i)] = units[static_cast<std::size_t>(i)];
    }

    std::vector<double> weights(static_cast<std::size_t>(plate_count), 0.0);
    for (int index = static_cast<int>(cap_signs.size()); index < plate_count; ++index) {
        weights[static_cast<std::size_t>(index)] = radius_weight * 0.5 * std::pow((std::numbers::pi_v<double> / 180.0) * radius_deg[static_cast<std::size_t>(index)], 2.0);
    }
    for (std::size_t idx = 0; idx < cap_signs.size(); ++idx) {
        const int sign = cap_signs[idx];
        const std::tuple<double, double, double> pole = std::make_tuple(0.0, 0.0, sign > 0 ? 1.0 : -1.0);
        const double reach = (std::numbers::pi_v<double> / 180.0) * cap_radius_deg;
        double need = 0.0;
        for (int other = 0; other < plate_count; ++other) {
            if (other == static_cast<int>(idx)) continue;
            const double theta = _angle(pole, seeds_units[static_cast<std::size_t>(other)]);
            if (theta <= reach) continue;
            need = std::max(need, weights[static_cast<std::size_t>(other)] + std::cos(theta - reach) - std::cos(reach));
        }
        weights[idx] = std::max(0.0, need);
    }

    const int cols = grid.first;
    const int rows = grid.second;
    std::vector<double> radius_deg_copy = radius_deg;
    auto labels = _label_grid(seeds_units, weights, cols, rows, &radius_deg_copy);
    auto areas_vec = _areas(labels, plate_count, width, height);
    for (int iter = 0; iter < 8; ++iter) {
        std::vector<int> empty;
        for (int index = 0; index < plate_count; ++index) {
            if (areas_vec[static_cast<std::size_t>(index)] <= 0.0) empty.push_back(index);
        }
        if (empty.empty()) break;
        for (int index : empty) {
            weights[static_cast<std::size_t>(index)] = weights[static_cast<std::size_t>(index)] * 0.5 - 0.05 * std::pow((std::numbers::pi_v<double> / 180.0) * radius_deg[static_cast<std::size_t>(index)], 2.0);
        }
        labels = _label_grid(seeds_units, weights, cols, rows, &radius_deg_copy);
        areas_vec = _areas(labels, plate_count, width, height);
    }
    areas_vec = _rescue_small_plates(labels, seeds_units, radius_deg, areas_vec, plate_count, width, height);
    double total_area = 0.0;
    for (double a : areas_vec) total_area += a;
    if (total_area == 0.0) total_area = 1.0;

    auto cells = _cells_from_labels(labels, plate_count, width, height);
    auto outlines = trace_outlines(labels, plate_count, width, height, points_range.first, points_range.second);

    auto crust_of = [](const std::string& choice) -> std::string {
        std::string low = choice;
        for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (low == "water" || low == "ocean" || low == "oceanic") return "oceanic";
        return "continental";
    };

    std::vector<std::string> cap_crust_values;
    for (std::size_t position = 0; position < cap_signs.size(); ++position) {
        cap_crust_values.push_back(crust_of(position == 0 ? cap_crust.first : cap_crust.second));
    }
    std::vector<int> free_index;
    for (int index = 0; index < plate_count; ++index) {
        if (cap_index.find(index) == cap_index.end()) free_index.push_back(index);
    }
    std::vector<double> free_areas;
    free_areas.reserve(free_index.size());
    for (int index : free_index) free_areas.push_back(areas_vec[static_cast<std::size_t>(index)] / total_area);
    std::vector<std::string> free_crusts = _assign_crust_by_area(*rng, free_areas, land_fraction, crust_bonus);
    std::vector<std::string> crusts(static_cast<std::size_t>(plate_count), "oceanic");
    for (std::size_t position = 0; position < free_index.size(); ++position) {
        crusts[static_cast<std::size_t>(free_index[position])] = free_crusts[position];
    }
    for (std::size_t position = 0; position < cap_signs.size(); ++position) {
        const std::size_t index = position; // literal to Python: enumerate(range(len(cap_signs)))
        crusts[index] = cap_crust_values[position];
    }

    std::vector<double> mean_heights(static_cast<std::size_t>(plate_count), 0.0);
    std::vector<double> ages(static_cast<std::size_t>(plate_count), 0.0);
    for (int index = 0; index < plate_count; ++index) {
        if (crusts[static_cast<std::size_t>(index)] == "continental") {
            mean_heights[static_cast<std::size_t>(index)] = rng->uniform_range(land_elevation.first, land_elevation.second);
        } else {
            mean_heights[static_cast<std::size_t>(index)] = -rng->uniform_range(ocean_depth.first, ocean_depth.second);
        }
        ages[static_cast<std::size_t>(index)] = rng->uniform();
    }

    std::vector<double> magnitudes;
    if (omega_explicit != nullptr && !omega_explicit->empty()) {
        magnitudes.clear();
        for (double v : *omega_explicit) magnitudes.push_back(std::fabs(v));
        if (static_cast<int>(magnitudes.size()) < plate_count) {
            const double last = magnitudes.empty() ? 0.1 : magnitudes.back();
            while (static_cast<int>(magnitudes.size()) < plate_count) magnitudes.push_back(last);
        }
    } else {
        magnitudes.clear();
        for (int i = 0; i < plate_count; ++i) magnitudes.push_back(rng->uniform_range(omega_range.first, omega_range.second));
    }
    std::vector<std::tuple<double, double, double>> poles(static_cast<std::size_t>(plate_count));
    for (int index = 0; index < plate_count; ++index) {
        const double lat = rng->uniform_range(-80.0, 80.0);
        const double lon = rng->uniform_range(-180.0, 180.0);
        const double om = magnitudes[static_cast<std::size_t>(index)] * ((rng->randint(0, 1) != 0) ? 1.0 : -1.0);
        poles[static_cast<std::size_t>(index)] = std::make_tuple(lat, lon, om);
    }

    std::vector<int> points(static_cast<std::size_t>(plate_count), 0);
    for (int index = 0; index < plate_count; ++index) {
        points[static_cast<std::size_t>(index)] = static_cast<int>(rng->randint(points_range.first, points_range.second));
    }

    std::vector<Plate> result;
    result.reserve(static_cast<std::size_t>(plate_count));
    for (int index = 0; index < plate_count; ++index) {
        Plate pl;
        pl.plate_id = index + 1;
        pl.seed_point = _map_of(seeds_units[static_cast<std::size_t>(index)], width, height);
        pl.crust = crusts[static_cast<std::size_t>(index)];
        pl.pole_lat = std::get<0>(poles[static_cast<std::size_t>(index)]);
        pl.pole_lon = std::get<1>(poles[static_cast<std::size_t>(index)]);
        pl.omega_deg_my = std::get<2>(poles[static_cast<std::size_t>(index)]);
        pl.cells = cells[static_cast<std::size_t>(index)];
        pl.outline = outlines[static_cast<std::size_t>(index)];
        pl.weight = weights[static_cast<std::size_t>(index)];
        pl.target_points = points[static_cast<std::size_t>(index)];
        pl.radius_deg = radius_deg[static_cast<std::size_t>(index)];
        pl.area_value = areas_vec[static_cast<std::size_t>(index)];
        pl.mean_height_m = mean_heights[static_cast<std::size_t>(index)];
        pl.age = ages[static_cast<std::size_t>(index)];
        result.push_back(pl);
    }
    return result;
}

inline std::vector<Plate> build_plates(
    std::uint64_t seed, double width, double height, int count,
    const std::string& algorithm = "pcg32",
    std::pair<double, double> omega_range = OMEGA_RANGE,
    const std::vector<double>& omega_explicit = {},
    double land_fraction = 0.30,
    std::pair<int, int> points_range = {7, 37},
    std::pair<double, double> radius_range = {6.0, 24.0},
    double radius_weight = 1.0,
    std::pair<int, int> grid = {720, 360},
    bool north_pole = false,
    bool south_pole = false,
    int cap_min_plates = 2,
    double crust_bonus = 0.03,
    std::pair<std::string, std::string> cap_crust = {"land", "land"},
    double cap_radius_deg = 6.0,
    std::pair<double, double> land_elevation = {200.0, 900.0},
    std::pair<double, double> ocean_depth = {3800.0, 5600.0}) {
    const std::vector<double>* oe_ptr = omega_explicit.empty() ? nullptr : &omega_explicit;
    return build_plates_impl(seed, width, height, count, count, algorithm, omega_range, oe_ptr,
                             land_fraction, points_range, radius_range, radius_weight, grid,
                             north_pole, south_pole, cap_min_plates, crust_bonus, cap_crust,
                             cap_radius_deg, land_elevation, ocean_depth);
}

inline std::vector<Plate> build_plates(
    std::uint64_t seed, double width, double height, std::pair<int, int> count_range,
    const std::string& algorithm = "pcg32",
    std::pair<double, double> omega_range = OMEGA_RANGE,
    const std::vector<double>& omega_explicit = {},
    double land_fraction = 0.30,
    std::pair<int, int> points_range = {7, 37},
    std::pair<double, double> radius_range = {6.0, 24.0},
    double radius_weight = 1.0,
    std::pair<int, int> grid = {720, 360},
    bool north_pole = false,
    bool south_pole = false,
    int cap_min_plates = 2,
    double crust_bonus = 0.03,
    std::pair<std::string, std::string> cap_crust = {"land", "land"},
    double cap_radius_deg = 6.0,
    std::pair<double, double> land_elevation = {200.0, 900.0},
    std::pair<double, double> ocean_depth = {3800.0, 5600.0}) {
    const std::vector<double>* oe_ptr = omega_explicit.empty() ? nullptr : &omega_explicit;
    return build_plates_impl(seed, width, height, count_range.first, count_range.second, algorithm, omega_range, oe_ptr,
                             land_fraction, points_range, radius_range, radius_weight, grid,
                             north_pole, south_pole, cap_min_plates, crust_bonus, cap_crust,
                             cap_radius_deg, land_elevation, ocean_depth);
}

template <typename... Args>
inline std::vector<Plate> buildPlates(Args&&... args) {
    return build_plates(std::forward<Args>(args)...);
}

} // namespace riftfall::sgm::gen
