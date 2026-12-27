#pragma once

// Vector coastline from height field (port of planetgen/vector.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Coordinates: field is (ny+1) x (nx+1) node values; map is width x height.

#include "riftfall/sgm/gen/torus.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

using LonLat = std::pair<double, double>;
using Segment = std::pair<Point, Point>;

struct CoastStats {
    int chains = 0;
    int segments = 0;
    double over3Deg = 0.0;
    double maxChordDeg = 0.0;
    double medianChordDeg = 0.0;
    double medianTurnDeg = 0.0;
};

inline std::vector<Segment> contour_segments(const std::vector<std::vector<double>>& field,
                                             int nx, int ny, double level = 0.0) {
    std::vector<Segment> segments;
    for (int j = 0; j < ny; ++j) {
        const std::vector<double>& top = field[static_cast<std::size_t>(j)];
        const std::vector<double>& bottom = field[static_cast<std::size_t>(j + 1)];
        for (int i = 0; i < nx; ++i) {
            const double a = top[static_cast<std::size_t>(i)];
            const double b = top[static_cast<std::size_t>(i + 1)];
            const double c = bottom[static_cast<std::size_t>(i + 1)];
            const double d = bottom[static_cast<std::size_t>(i)];
            int code = (a > level ? 1 : 0) | (b > level ? 2 : 0);
            code |= (c > level ? 4 : 0) | (d > level ? 8 : 0);
            if (code == 0 || code == 15) {
                continue;
            }

            auto on_edge = [&](double p, double q, double x0, double y0, double x1, double y1) -> Point {
                const double span = q - p;
                double t = 0.5;
                if (std::fabs(span) >= 1e-12) {
                    t = (level - p) / span;
                }
                if (t < 0.0) t = 0.0;
                if (t > 1.0) t = 1.0;
                return Point{x0 + (x1 - x0) * t, y0 + (y1 - y0) * t};
            };

            const Point top_pt = on_edge(a, b, static_cast<double>(i), static_cast<double>(j),
                                         static_cast<double>(i + 1), static_cast<double>(j));
            const Point right_pt = on_edge(b, c, static_cast<double>(i + 1), static_cast<double>(j),
                                           static_cast<double>(i + 1), static_cast<double>(j + 1));
            const Point bottom_pt = on_edge(d, c, static_cast<double>(i), static_cast<double>(j + 1),
                                            static_cast<double>(i + 1), static_cast<double>(j + 1));
            const Point left_pt = on_edge(a, d, static_cast<double>(i), static_cast<double>(j),
                                          static_cast<double>(i), static_cast<double>(j + 1));

            if (code == 1 || code == 14) {
                segments.push_back(Segment{left_pt, top_pt});
            } else if (code == 2 || code == 13) {
                segments.push_back(Segment{top_pt, right_pt});
            } else if (code == 3 || code == 12) {
                segments.push_back(Segment{left_pt, right_pt});
            } else if (code == 4 || code == 11) {
                segments.push_back(Segment{right_pt, bottom_pt});
            } else if (code == 6 || code == 9) {
                segments.push_back(Segment{top_pt, bottom_pt});
            } else if (code == 7 || code == 8) {
                segments.push_back(Segment{left_pt, bottom_pt});
            } else if (code == 5 || code == 10) {
                const double centre = (a + b + c + d) * 0.25;
                const bool cond = (centre > level) == (code == 5);
                if (cond) {
                    segments.push_back(Segment{left_pt, top_pt});
                    segments.push_back(Segment{right_pt, bottom_pt});
                } else {
                    segments.push_back(Segment{top_pt, right_pt});
                    segments.push_back(Segment{bottom_pt, left_pt});
                }
            }
        }
    }
    return segments;
}

inline std::vector<Segment> contourSegments(const std::vector<std::vector<double>>& field,
                                            int nx, int ny, double level = 0.0) {
    return contour_segments(field, nx, ny, level);
}

inline std::vector<std::vector<Point>> chain(const std::vector<Segment>& segments,
                                             double tolerance = 1e-6) {
    auto key = [&](const Point& point) -> std::pair<long long, long long> {
        return std::pair<long long, long long>{
            static_cast<long long>(std::llround(point.first / tolerance)),
            static_cast<long long>(std::llround(point.second / tolerance))
        };
    };

    std::map<std::pair<long long, long long>, std::vector<std::size_t>> buckets;
    for (std::size_t index = 0; index < segments.size(); ++index) {
        buckets[key(segments[index].first)].push_back(index);
        buckets[key(segments[index].second)].push_back(index);
    }

    std::vector<bool> used(segments.size(), false);
    std::vector<std::vector<Point>> chains;

    for (std::size_t index = 0; index < segments.size(); ++index) {
        if (used[index]) {
            continue;
        }
        used[index] = true;
        const Point start = segments[index].first;
        const Point end = segments[index].second;
        std::vector<Point> chain_points;
        chain_points.push_back(start);
        chain_points.push_back(end);

        for (int direction = 1; direction >= 0; --direction) {
            while (true) {
                const Point tip = (direction == 1) ? chain_points.back() : chain_points.front();
                const auto it = buckets.find(key(tip));
                if (it == buckets.end()) {
                    break;
                }
                std::size_t nxt = static_cast<std::size_t>(-1);
                for (std::size_t candidate : it->second) {
                    if (!used[candidate]) {
                        nxt = candidate;
                        break;
                    }
                }
                if (nxt == static_cast<std::size_t>(-1)) {
                    break;
                }
                used[nxt] = true;
                const Point a = segments[nxt].first;
                const Point b = segments[nxt].second;
                const Point other = (key(a) == key(tip)) ? b : a;
                if (direction == 1) {
                    chain_points.push_back(other);
                } else {
                    chain_points.insert(chain_points.begin(), other);
                }
            }
        }
        chains.push_back(chain_points);
    }
    return chains;
}

inline double _point_line_distance(const Point& point, const Point& start, const Point& end) {
    const double dx = end.first - start.first;
    const double dy = end.second - start.second;
    const double length = std::hypot(dx, dy);
    if (length < 1e-12) {
        return std::hypot(point.first - start.first, point.second - start.second);
    }
    return std::fabs(dy * (point.first - start.first) - dx * (point.second - start.second)) / length;
}

inline double pointLineDistance(const Point& point, const Point& start, const Point& end) {
    return _point_line_distance(point, start, end);
}

inline std::vector<Point> simplify(const std::vector<Point>& points, double tolerance) {
    if (points.size() < 3) {
        return points;
    }
    std::size_t worst_index = 0;
    double worst = 0.0;
    for (std::size_t index = 1; index + 1 < points.size(); ++index) {
        const double distance = _point_line_distance(points[index], points.front(), points.back());
        if (distance > worst) {
            worst = distance;
            worst_index = index;
        }
    }
    if (worst <= tolerance) {
        return std::vector<Point>{points.front(), points.back()};
    }
    std::vector<Point> left_in(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(worst_index) + 1);
    std::vector<Point> right_in(points.begin() + static_cast<std::ptrdiff_t>(worst_index), points.end());
    const std::vector<Point> left = simplify(left_in, tolerance);
    const std::vector<Point> right = simplify(right_in, tolerance);
    std::vector<Point> out = left;
    if (!out.empty()) {
        out.pop_back();
    }
    out.insert(out.end(), right.begin(), right.end());
    return out;
}

inline std::vector<std::vector<LonLat>> river_lines(const std::vector<std::vector<Point>>& chains,
                                                    int nx, int ny,
                                                    double width, double height,
                                                    double tolerance_deg = 0.03) {
    const double step_x = width / static_cast<double>(nx);
    const double step_y = height / static_cast<double>(ny);
    std::vector<std::vector<LonLat>> result;
    for (const std::vector<Point>& chain_points : chains) {
        if (chain_points.size() < 2) {
            continue;
        }
        std::vector<Point> points;
        points.reserve(chain_points.size());
        for (const Point& p : chain_points) {
            points.push_back(Point{p.first * step_x, p.second * step_y});
        }
        const std::vector<Point> kept = simplify(points, tolerance_deg / step_x);
        std::vector<LonLat> line;
        line.reserve(kept.size());
        for (const Point& p : kept) {
            const double lon = std::round((p.first - 180.0) * 10000.0) / 10000.0;
            const double lat = std::round((90.0 - p.second) * 10000.0) / 10000.0;
            line.push_back(LonLat{lon, lat});
        }
        result.push_back(line);
    }
    return result;
}

inline std::vector<std::vector<LonLat>> riverLines(const std::vector<std::vector<Point>>& chains,
                                                   int nx, int ny,
                                                   double width, double height,
                                                   double tolerance_deg = 0.03) {
    return river_lines(chains, nx, ny, width, height, tolerance_deg);
}
inline std::vector<Segment> _cell_segments(double a, double b, double c, double d,
                                           int i, int j, double level) {
    int code = (a > level ? 1 : 0) | (b > level ? 2 : 0);
    code |= (c > level ? 4 : 0) | (d > level ? 8 : 0);
    if (code == 0 || code == 15) {
        return {};
    }

    auto on_edge = [&](double p, double q, double x0, double y0, double x1, double y1) -> Point {
        const double span = q - p;
        double t = 0.5;
        if (std::fabs(span) >= 1e-12) {
            t = (level - p) / span;
        }
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        return Point{x0 + (x1 - x0) * t, y0 + (y1 - y0) * t};
    };

    const Point top_pt = on_edge(a, b, static_cast<double>(i), static_cast<double>(j),
                                 static_cast<double>(i + 1), static_cast<double>(j));
    const Point right_pt = on_edge(b, c, static_cast<double>(i + 1), static_cast<double>(j),
                                   static_cast<double>(i + 1), static_cast<double>(j + 1));
    const Point bottom_pt = on_edge(d, c, static_cast<double>(i), static_cast<double>(j + 1),
                                    static_cast<double>(i + 1), static_cast<double>(j + 1));
    const Point left_pt = on_edge(a, d, static_cast<double>(i), static_cast<double>(j),
                                  static_cast<double>(i), static_cast<double>(j + 1));

    if (code == 1 || code == 14) return {Segment{left_pt, top_pt}};
    if (code == 2 || code == 13) return {Segment{top_pt, right_pt}};
    if (code == 3 || code == 12) return {Segment{left_pt, right_pt}};
    if (code == 4 || code == 11) return {Segment{right_pt, bottom_pt}};
    if (code == 6 || code == 9)  return {Segment{top_pt, bottom_pt}};
    if (code == 7 || code == 8)  return {Segment{left_pt, bottom_pt}};
    if (code == 5 || code == 10) {
        const double centre = (a + b + c + d) * 0.25;
        if ((centre > level) == (code == 5)) {
            return {Segment{left_pt, top_pt}, Segment{right_pt, bottom_pt}};
        }
        return {Segment{top_pt, right_pt}, Segment{bottom_pt, left_pt}};
    }
    return {};
}

inline std::vector<Segment> cellSegments(double a, double b, double c, double d,
                                         int i, int j, double level) {
    return _cell_segments(a, b, c, d, i, j, level);
}

inline std::map<double, std::vector<Segment>> segments_for_levels(
    const std::vector<std::vector<double>>& field,
    int nx, int ny, const std::vector<double>& levels) {
    std::vector<double> ordered = levels;
    std::sort(ordered.begin(), ordered.end());
    std::map<double, std::vector<Segment>> out;
    for (double level : ordered) {
        out[level] = std::vector<Segment>{};
    }
    if (ordered.empty()) {
        return out;
    }
    for (int j = 0; j < ny; ++j) {
        const std::vector<double>& top = field[static_cast<std::size_t>(j)];
        const std::vector<double>& bottom = field[static_cast<std::size_t>(j + 1)];
        for (int i = 0; i < nx; ++i) {
            const double a = top[static_cast<std::size_t>(i)];
            const double b = top[static_cast<std::size_t>(i + 1)];
            const double c = bottom[static_cast<std::size_t>(i + 1)];
            const double d = bottom[static_cast<std::size_t>(i)];
            double low = a;
            if (b < low) low = b;
            if (c < low) low = c;
            if (d < low) low = d;
            double high = a;
            if (b > high) high = b;
            if (c > high) high = c;
            if (d > high) high = d;
            // start = bisect_right(ordered, low)
            std::size_t start = static_cast<std::size_t>(
                std::upper_bound(ordered.begin(), ordered.end(), low) - ordered.begin());
            // end = bisect_left(ordered, high)
            std::size_t end = static_cast<std::size_t>(
                std::lower_bound(ordered.begin(), ordered.end(), high) - ordered.begin());
            for (std::size_t index = start; index < end; ++index) {
                const double level = ordered[index];
                const std::vector<Segment> pieces = _cell_segments(a, b, c, d, i, j, level);
                if (!pieces.empty()) {
                    std::vector<Segment>& dst = out[level];
                    dst.insert(dst.end(), pieces.begin(), pieces.end());
                }
            }
        }
    }
    return out;
}

inline std::map<double, std::vector<Segment>> segmentsForLevels(
    const std::vector<std::vector<double>>& field,
    int nx, int ny, const std::vector<double>& levels) {
    return segments_for_levels(field, nx, ny, levels);
}

inline double _ring_area(const std::vector<Point>& ring) {
    double total = 0.0;
    if (ring.size() < 2) return 0.0;
    for (std::size_t index = 0; index + 1 < ring.size(); ++index) {
        const double x0 = ring[index].first;
        const double y0 = ring[index].second;
        const double x1 = ring[index + 1].first;
        const double y1 = ring[index + 1].second;
        total += x0 * y1 - x1 * y0;
    }
    return total / 2.0;
}

inline double ringArea(const std::vector<Point>& ring) { return _ring_area(ring); }

inline double _ring_sign(const std::vector<std::vector<Point>>& rings) {
    double total = 0.0;
    for (const std::vector<Point>& ring : rings) {
        total += _ring_area(ring);
    }
    return (total > 0.0) ? 1.0 : -1.0;
}

inline double ringSign(const std::vector<std::vector<Point>>& rings) { return _ring_sign(rings); }

inline std::vector<Point> _closed(const std::vector<Point>& points) {
    if (points.empty()) return {};
    std::vector<Point> ring;
    ring.push_back(points[0]);
    for (std::size_t i = 1; i < points.size(); ++i) {
        if (!(points[i].first == ring.back().first && points[i].second == ring.back().second)) {
            ring.push_back(points[i]);
        }
    }
    if (!(ring.back().first == ring.front().first && ring.back().second == ring.front().second)) {
        ring.push_back(ring.front());
    }
    return ring;
}

inline std::vector<Point> closedRing(const std::vector<Point>& points) { return _closed(points); }

inline std::vector<Point> _close_on_frame(const std::vector<Point>& points, int /*nx*/, int ny, double sign) {
    if (points.empty()) return {};
    const Point start = points.front();
    const Point end = points.back();
    std::vector<std::vector<Point>> candidates;
    for (double edge : {0.0, static_cast<double>(ny)}) {
        std::vector<Point> p = points;
        p.push_back(Point{end.first, edge});
        p.push_back(Point{start.first, edge});
        candidates.push_back(_closed(p));
    }
    for (const std::vector<Point>& ring : candidates) {
        if (ring.size() >= 4 && (_ring_area(ring) * sign > 0.0)) {
            return ring;
        }
    }
    return candidates[0];
}

inline std::vector<Point> closeOnFrame(const std::vector<Point>& points, int nx, int ny, double sign) {
    return _close_on_frame(points, nx, ny, sign);
}

inline Point _interior_point(const std::vector<Point>& ring) {
    if (ring.empty()) return Point{0.0, 0.0};
    double top = ring[0].second;
    double maxy = ring[0].second;
    for (const Point& p : ring) {
        if (p.second < top) top = p.second;
        if (p.second > maxy) maxy = p.second;
    }
    const double y = top + std::max((maxy - top) * 1e-6, 1e-9);
    std::vector<double> crossings;
    for (std::size_t index = 0; index + 1 < ring.size(); ++index) {
        const double x0 = ring[index].first;
        const double y0 = ring[index].second;
        const double x1 = ring[index + 1].first;
        const double y1 = ring[index + 1].second;
        if ((y0 > y) != (y1 > y)) {
            crossings.push_back(x0 + (y - y0) * (x1 - x0) / (y1 - y0));
        }
    }
    if (crossings.size() >= 2) {
        std::sort(crossings.begin(), crossings.end());
        return Point{(crossings[0] + crossings[1]) * 0.5, y};
    }
    return ring[0];
}

inline Point interiorPoint(const std::vector<Point>& ring) { return _interior_point(ring); }

inline std::vector<double> _ring_box(const std::vector<Point>& ring) {
    if (ring.empty()) return {0.0, 0.0, 0.0, 0.0};
    double minx = ring[0].first;
    double maxx = ring[0].first;
    double miny = ring[0].second;
    double maxy = ring[0].second;
    for (const Point& p : ring) {
        if (p.first < minx) minx = p.first;
        if (p.first > maxx) maxx = p.first;
        if (p.second < miny) miny = p.second;
        if (p.second > maxy) maxy = p.second;
    }
    return {minx, miny, maxx, maxy};
}

inline std::vector<double> ringBox(const std::vector<Point>& ring) { return _ring_box(ring); }

inline double _ring_area_deg(const std::vector<LonLat>& ring) {
    double total = 0.0;
    if (ring.size() < 2) return 0.0;
    for (std::size_t index = 0; index + 1 < ring.size(); ++index) {
        const double x0 = ring[index].first;
        const double y0 = ring[index].second;
        const double x1 = ring[index + 1].first;
        const double y1 = ring[index + 1].second;
        total += x0 * y1 - x1 * y0;
    }
    return total / 2.0;
}

inline double ringAreaDeg(const std::vector<LonLat>& ring) { return _ring_area_deg(ring); }

inline bool _point_in_ring(const Point& point, const std::vector<Point>& ring) {
    const double x = point.first;
    const double y = point.second;
    bool inside = false;
    if (ring.size() < 2) return false;
    for (std::size_t index = 0; index + 1 < ring.size(); ++index) {
        const double x0 = ring[index].first;
        const double y0 = ring[index].second;
        const double x1 = ring[index + 1].first;
        const double y1 = ring[index + 1].second;
        if ((y0 > y) != (y1 > y)) {
            const double t = (y1 != y0) ? ((y - y0) / (y1 - y0)) : 0.0;
            if (x < x0 + t * (x1 - x0)) {
                inside = !inside;
            }
        }
    }
    return inside;
}

inline bool pointInRing(const Point& point, const std::vector<Point>& ring) {
    return _point_in_ring(point, ring);
}

inline std::vector<LonLat> densify_ring(const std::vector<LonLat>& ring, double max_step_deg = 10.0) {
    if (max_step_deg <= 0.0 || ring.size() < 2) {
        return ring;
    }
    std::vector<LonLat> dense;
    dense.push_back(ring[0]);
    for (std::size_t index = 0; index + 1 < ring.size(); ++index) {
        const double x0 = ring[index].first;
        const double y0 = ring[index].second;
        const double x1 = ring[index + 1].first;
        const double y1 = ring[index + 1].second;
        const double length = std::hypot(x1 - x0, y1 - y0);
        int parts = 1;
        if (length > 0.0) {
            parts = static_cast<int>(std::ceil(length / max_step_deg));
            if (parts < 1) parts = 1;
        }
        for (int part = 1; part < parts; ++part) {
            const double t = static_cast<double>(part) / static_cast<double>(parts);
            const double nx = std::round((x0 + (x1 - x0) * t) * 10000.0) / 10000.0;
            const double ny = std::round((y0 + (y1 - y0) * t) * 10000.0) / 10000.0;
            dense.push_back(LonLat{nx, ny});
        }
        dense.push_back(ring[index + 1]);
    }
    return dense;
}

inline std::vector<LonLat> densifyRing(const std::vector<LonLat>& ring, double max_step_deg = 10.0) {
    return densify_ring(ring, max_step_deg);
}

inline std::vector<std::vector<double>> clamp_latitudes(const std::vector<std::vector<double>>& field,
                                                        int nx, int ny, double clamp_deg = 90.0) {
    (void)nx;
    if (clamp_deg >= 90.0 || ny <= 0) {
        return field;
    }
    int limit = static_cast<int>(std::llround((90.0 - clamp_deg) / 180.0 * static_cast<double>(ny)));
    if (limit < 0) limit = 0;
    if (limit > ny) limit = ny;
    std::vector<std::vector<double>> clamped = field;
    std::vector<double> north = clamped[static_cast<std::size_t>(limit)];
    for (int j = 0; j < limit; ++j) {
        clamped[static_cast<std::size_t>(j)] = north;
    }
    std::vector<double> south = clamped[static_cast<std::size_t>(ny - limit)];
    for (int j = ny - limit + 1; j <= ny; ++j) {
        clamped[static_cast<std::size_t>(j)] = south;
    }
    return clamped;
}

inline std::vector<std::vector<double>> clampLatitudes(const std::vector<std::vector<double>>& field,
                                                       int nx, int ny, double clamp_deg = 90.0) {
    return clamp_latitudes(field, nx, ny, clamp_deg);
}

inline CoastStats coast_statistics(const std::vector<std::vector<LonLat>>& chains) {
    std::vector<double> lengths;
    std::vector<double> turns;
    for (const std::vector<LonLat>& line : chains) {
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            const double lon0 = line[i].first;
            const double lat0 = line[i].second;
            const double lon1 = line[i + 1].first;
            const double lat1 = line[i + 1].second;
            double dlon = std::fabs(lon1 - lon0);
            if (dlon > 360.0 - dlon) dlon = 360.0 - dlon;
            const double mid_lat = (lat0 + lat1) / 2.0;
            const double dx = dlon * std::cos(mid_lat * std::acos(-1.0) / 180.0);
            const double dy = lat1 - lat0;
            lengths.push_back(std::hypot(dx, dy));
        }
        for (std::size_t i = 1; i + 1 < line.size(); ++i) {
            const LonLat a = line[i - 1];
            const LonLat bpt = line[i];
            const LonLat cpt = line[i + 1];
            auto heading = [&](const LonLat& p, const LonLat& q) -> double {
                double dlon = q.first - p.first;
                if (dlon > 180.0) dlon -= 360.0;
                if (dlon < -180.0) dlon += 360.0;
                const double plat = p.second * std::acos(-1.0) / 180.0;
                return std::atan2(q.second - p.second, dlon * std::cos(plat));
            };
            const double turn = heading(bpt, cpt) - heading(a, bpt);
            const double pi = std::acos(-1.0);
            double norm = std::fmod(turn + pi, 2.0 * pi);
            if (norm < 0.0) norm += 2.0 * pi;
            norm -= pi;
            turns.push_back(std::fabs(norm * 180.0 / pi));
        }
    }

    CoastStats st;
    st.chains = static_cast<int>(chains.size());
    st.segments = static_cast<int>(lengths.size());
    if (lengths.empty()) {
        st.over3Deg = 0.0;
        st.maxChordDeg = 0.0;
        st.medianChordDeg = 0.0;
        st.medianTurnDeg = 0.0;
        return st;
    }
    double total = 0.0;
    double maxv = 0.0;
    double over = 0.0;
    for (double v : lengths) {
        total += v;
        if (v > maxv) maxv = v;
        if (v > 3.0) over += v;
    }
    std::vector<double> sl = lengths;
    std::sort(sl.begin(), sl.end());
    st.over3Deg = std::round((100.0 * over / total) * 100.0) / 100.0;
    st.maxChordDeg = std::round(maxv * 100.0) / 100.0;
    st.medianChordDeg = std::round(sl[sl.size() / 2] * 100.0) / 100.0;
    if (!turns.empty()) {
        std::vector<double> sturn = turns;
        std::sort(sturn.begin(), sturn.end());
        st.medianTurnDeg = std::round(sturn[sturn.size() / 2] * 10.0) / 10.0;
    } else {
        st.medianTurnDeg = 0.0;
    }
    return st;
}

inline CoastStats coastStatistics(const std::vector<std::vector<LonLat>>& chains) {
    return coast_statistics(chains);
}

inline std::vector<std::vector<LonLat>> coastlines(const std::vector<std::vector<double>>& field,
                                                   int nx, int ny,
                                                   double width, double height,
                                                   double level = 0.0,
                                                   double tolerance_deg = 0.06,
                                                   int min_points = 3) {
    const std::vector<Segment> segments = contour_segments(field, nx, ny, level);
    const std::vector<std::vector<Point>> chains = chain(segments);
    std::vector<std::vector<LonLat>> result;
    const double step_x = width / static_cast<double>(nx);
    const double step_y = height / static_cast<double>(ny);
    for (const std::vector<Point>& points : chains) {
        if (static_cast<int>(points.size()) < min_points) {
            continue;
        }
        const std::vector<Point> kept = simplify(points, tolerance_deg / step_x);
        if (kept.size() < 2) {
            continue;
        }
        std::vector<LonLat> line;
        line.reserve(kept.size());
        for (const Point& p : kept) {
            const double lon = std::round((p.first * step_x - 180.0) * 10000.0) / 10000.0;
            const double lat = std::round((90.0 - p.second * step_y) * 10000.0) / 10000.0;
            line.push_back(LonLat{lon, lat});
        }
        result.push_back(line);
    }
    std::sort(result.begin(), result.end(), [](const std::vector<LonLat>& a, const std::vector<LonLat>& b) {
        return a.size() > b.size();
    });
    return result;
}

inline std::vector<std::vector<LonLat>> coastLines(const std::vector<std::vector<double>>& field,
                                                   int nx, int ny,
                                                   double width, double height,
                                                   double level = 0.0,
                                                   double tolerance_deg = 0.06,
                                                   int min_points = 3) {
    return coastlines(field, nx, ny, width, height, level, tolerance_deg, min_points);
}

// level_polygons: returns list of polygons; each polygon is list of rings; each ring list of (lon,lat).
inline std::vector<std::vector<std::vector<LonLat>>> level_polygons(
    const std::vector<std::vector<double>>& field,
    int nx, int ny, double level,
    double width = 360.0, double height = 180.0,
    double tolerance_deg = 0.06,
    const std::vector<Segment>* segments_in = nullptr,
    double y_offset = 1.0, double lat_top = 90.0,
    double x_offset = 0.0, double max_segment_deg = 10.0) {

    std::vector<Segment> segments;
    if (segments_in == nullptr) {
        const double low = -1.0e9;
        std::vector<std::vector<double>> padded;
        padded.reserve(static_cast<std::size_t>(ny) + 3);
        padded.push_back(std::vector<double>(static_cast<std::size_t>(nx) + 1, low));
        for (int j = 0; j <= ny; ++j) {
            std::vector<double> row = field[static_cast<std::size_t>(j)];
            padded.push_back(row);
        }
        padded.push_back(std::vector<double>(static_cast<std::size_t>(nx) + 1, low));
        segments = contour_segments(padded, nx, ny + 2, level);
    } else {
        segments = *segments_in;
    }
    if (segments.empty()) {
        return {};
    }
    std::vector<std::vector<Point>> closed_rings;
    std::vector<std::vector<Point>> open_rings;
    const std::vector<std::vector<Point>> chains = chain(segments);
    for (const std::vector<Point>& chain_points : chains) {
        if (chain_points.size() < 4) {
            continue;
        }
        std::vector<Point> points;
        points.reserve(chain_points.size());
        for (const Point& p : chain_points) {
            points.push_back(Point{p.first - x_offset, p.second - y_offset});
        }
        if ((std::fabs(points.front().first - points.back().first) <= 1e-6) &&
            (std::fabs(points.front().second - points.back().second) <= 1e-6)) {
            points.back() = points.front();
            closed_rings.push_back(points);
        } else {
            open_rings.push_back(points);
        }
    }
    const double sign = _ring_sign(closed_rings);
    std::vector<std::vector<Point>> rings = closed_rings;
    for (const std::vector<Point>& pts : open_rings) {
        rings.push_back(_close_on_frame(pts, nx, ny, sign));
    }

    if (rings.empty()) {
        return {};
    }

    const double step_x = width / static_cast<double>(nx);
    const double step_y = height / static_cast<double>(ny);
    const double tolerance = (tolerance_deg > 0.0) ? (tolerance_deg / step_x) : 0.0;
    std::vector<std::vector<Point>> simplified;
    simplified.reserve(rings.size());
    for (const std::vector<Point>& ring : rings) {
        std::vector<Point> kept = (tolerance > 0.0) ? simplify(ring, tolerance) : ring;
        if (kept.size() < 4) {
            kept = ring;
        }
        if (kept.size() < 4) {
            continue;
        }
        simplified.push_back(kept);
    }

    const std::size_t n = simplified.size();
    std::vector<std::vector<double>> boxes;
    boxes.reserve(n);
    std::vector<double> areas;
    areas.reserve(n);
    std::vector<Point> inner;
    inner.reserve(n);
    for (const std::vector<Point>& ring : simplified) {
        boxes.push_back(_ring_box(ring));
        areas.push_back(std::fabs(_ring_area(ring)));
        inner.push_back(_interior_point(ring));
    }
    std::vector<std::size_t> order_by_size(n);
    for (std::size_t i = 0; i < n; ++i) order_by_size[i] = i;
    std::sort(order_by_size.begin(), order_by_size.end(), [&](std::size_t a, std::size_t b) {
        return areas[a] > areas[b];
    });

    std::vector<int> depths(n, 0);
    for (std::size_t oi = 0; oi < n; ++oi) {
        const std::size_t index = order_by_size[oi];
        const std::vector<double>& box = boxes[index];
        const Point point = inner[index];
        int depth = 0;
        for (std::size_t oj = 0; oj < n; ++oj) {
            const std::size_t other_index = order_by_size[oj];
            if (areas[other_index] <= areas[index]) {
                break;
            }
            const std::vector<double>& other_box = boxes[other_index];
            if ((other_box[0] > box[0] || other_box[1] > box[1] ||
                 other_box[2] < box[2] || other_box[3] < box[3])) {
                continue;
            }
            if (_point_in_ring(point, simplified[other_index])) {
                depth += 1;
            }
        }
        depths[index] = depth;
    }

    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return std::fabs(_ring_area(simplified[a])) > std::fabs(_ring_area(simplified[b]));
    });

    std::vector<std::vector<std::vector<Point>>> polygons;
    std::map<std::size_t, std::size_t> owner;
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t index = order[k];
        const std::vector<Point>& ring = simplified[index];
        if (depths[index] % 2 == 0) {
            std::vector<std::vector<Point>> poly;
            poly.push_back(ring);
            owner[index] = polygons.size();
            polygons.push_back(poly);
            continue;
        }
        bool has_parent = false;
        std::size_t parent = 0;
        const std::vector<double>& box = boxes[index];
        for (std::size_t oj = 0; oj < n; ++oj) {
            const std::size_t candidate = order_by_size[oj];
            if (depths[candidate] % 2 != 0 || candidate == index) {
                continue;
            }
            const std::vector<double>& other_box = boxes[candidate];
            if ((other_box[0] > box[0] || other_box[1] > box[1] ||
                 other_box[2] < box[2] || other_box[3] < box[3])) {
                continue;
            }
            if (_point_in_ring(inner[index], simplified[candidate])) {
                if (!has_parent || std::fabs(_ring_area(simplified[candidate])) < std::fabs(_ring_area(simplified[parent]))) {
                    parent = candidate;
                    has_parent = true;
                }
            }
        }
        if (has_parent && owner.find(parent) != owner.end()) {
            polygons[owner[parent]].push_back(ring);
        } else {
            std::vector<std::vector<Point>> poly;
            poly.push_back(ring);
            polygons.push_back(poly);
        }
    }

    std::vector<std::vector<std::vector<LonLat>>> result;
    for (const std::vector<std::vector<Point>>& polygon : polygons) {
        std::vector<std::vector<LonLat>> converted;
        converted.reserve(polygon.size());
        for (const std::vector<Point>& ring : polygon) {
            std::vector<LonLat> conv;
            conv.reserve(ring.size());
            for (const Point& p : ring) {
                const double lon = std::round((p.first * step_x - 180.0) * 10000.0) / 10000.0;
                double latv = lat_top - p.second * step_y;
                if (latv < -90.0) latv = -90.0;
                if (latv > 90.0) latv = 90.0;
                latv = std::round(latv * 10000.0) / 10000.0;
                conv.push_back(LonLat{lon, latv});
            }
            converted.push_back(conv);
        }
        if (!converted.empty()) {
            std::vector<std::vector<LonLat>> dens;
            dens.reserve(converted.size());
            for (const std::vector<LonLat>& ring : converted) {
                dens.push_back(densify_ring(ring, max_segment_deg));
            }
            result.push_back(dens);
        }
    }
    std::sort(result.begin(), result.end(), [](const std::vector<std::vector<LonLat>>& a,
                                               const std::vector<std::vector<LonLat>>& b) {
        double aa = a.empty() ? 0.0 : std::fabs(_ring_area_deg(a[0]));
        double bb = b.empty() ? 0.0 : std::fabs(_ring_area_deg(b[0]));
        return aa > bb;
    });
    return result;
}

inline std::vector<std::vector<std::vector<LonLat>>> levelPolygons(
    const std::vector<std::vector<double>>& field,
    int nx, int ny, double level,
    double width = 360.0, double height = 180.0,
    double tolerance_deg = 0.06,
    const std::vector<Segment>* segments_in = nullptr,
    double y_offset = 1.0, double lat_top = 90.0,
    double x_offset = 0.0, double max_segment_deg = 10.0) {
    return level_polygons(field, nx, ny, level, width, height, tolerance_deg,
                          segments_in, y_offset, lat_top, x_offset, max_segment_deg);
}

} // namespace riftfall::sgm::gen
