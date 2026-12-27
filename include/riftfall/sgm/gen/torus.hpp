#pragma once

// Torus geometry: convex polygons, clipping, Voronoi diagram (port of planetgen/torus.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Coordinates are map pixels (x,y) on a width x height torus.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

using Point = std::pair<double, double>;
using Polygon = std::vector<Point>;

struct Rect {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
};

inline constexpr double kEps = 1e-9;
inline constexpr double EPS = kEps; // alias

inline Polygon clip_halfplane(const Polygon& poly, double nx, double ny, double d) {
    if (poly.empty()) {
        return {};
    }
    Polygon out;
    out.reserve(poly.size() + 2);
    const std::size_t count = poly.size();
    for (std::size_t i = 0; i < count; ++i) {
        const double ax = poly[i].first;
        const double ay = poly[i].second;
        const double bx = poly[(i + 1) % count].first;
        const double by = poly[(i + 1) % count].second;
        const double da = nx * ax + ny * ay - d;
        const double db = nx * bx + ny * by - d;
        const bool a_in = da <= kEps;
        const bool b_in = db <= kEps;
        if (a_in) {
            out.push_back(Point{ax, ay});
        }
        if (a_in != b_in) {
            const double t = da / (da - db);
            out.push_back(Point{ax + (bx - ax) * t, ay + (by - ay) * t});
        }
    }
    return out;
}

inline Polygon clipHalfplane(const Polygon& poly, double nx, double ny, double d) {
    return clip_halfplane(poly, nx, ny, d);
}

inline Polygon clip_rect(const Polygon& poly, double x0, double y0, double x1, double y1) {
    Polygon result = clip_halfplane(poly, 1.0, 0.0, x1);
    result = clip_halfplane(result, -1.0, 0.0, -x0);
    result = clip_halfplane(result, 0.0, 1.0, y1);
    result = clip_halfplane(result, 0.0, -1.0, -y0);
    return result;
}

inline Polygon clipRect(const Polygon& poly, double x0, double y0, double x1, double y1) {
    return clip_rect(poly, x0, y0, x1, y1);
}

inline double area(const Polygon& poly) {
    double total = 0.0;
    const std::size_t count = poly.size();
    for (std::size_t i = 0; i < count; ++i) {
        const double ax = poly[i].first;
        const double ay = poly[i].second;
        const double bx = poly[(i + 1) % count].first;
        const double by = poly[(i + 1) % count].second;
        total += ax * by - bx * ay;
    }
    return total / 2.0;
}

inline Polygon signed_volume_ok(const Polygon& poly) {
    if (area(poly) < 0.0) {
        Polygon out = poly;
        std::reverse(out.begin(), out.end());
        return out;
    }
    return poly;
}

inline Polygon signedVolumeOk(const Polygon& poly) { return signed_volume_ok(poly); }

inline Polygon simplify_collinear(const Polygon& poly, double tol = 1e-7) {
    if (poly.size() < 3) {
        return poly;
    }
    Polygon out;
    out.reserve(poly.size());
    const std::size_t count = poly.size();
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t im1 = (i + count - 1) % count;
        const std::size_t ip1 = (i + 1) % count;
        const double ax = poly[im1].first;
        const double ay = poly[im1].second;
        const double bx = poly[i].first;
        const double by = poly[i].second;
        const double cx = poly[ip1].first;
        const double cy = poly[ip1].second;
        const double cross = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (std::fabs(cross) > tol) {
            out.push_back(Point{bx, by});
        }
    }
    if (out.size() >= 3) {
        return out;
    }
    return poly;
}

inline Polygon simplifyCollinear(const Polygon& poly, double tol = 1e-7) {
    return simplify_collinear(poly, tol);
}

inline bool point_in_polygon(double px, double py, const Polygon& poly) {
    bool inside = false;
    const std::size_t count = poly.size();
    if (count == 0) {
        return false;
    }
    std::size_t j = count - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const double xi = poly[i].first;
        const double yi = poly[i].second;
        const double xj = poly[j].first;
        const double yj = poly[j].second;
        if ((yi > py) != (yj > py)) {
            const double x_cross = (xj - xi) * (py - yi) / (yj - yi) + xi;
            if (px < x_cross) {
                inside = !inside;
            }
        }
        j = i;
    }
    return inside;
}

inline bool pointInPolygon(double px, double py, const Polygon& poly) {
    return point_in_polygon(px, py, poly);
}

inline std::vector<Polygon> _drop_covered(const std::vector<Polygon>& pieces) {
    if (pieces.size() < 2) {
        return pieces;
    }
    std::vector<Polygon> ordered = pieces;
    std::sort(ordered.begin(), ordered.end(), [](const Polygon& a, const Polygon& b) {
        return std::fabs(area(a)) > std::fabs(area(b));
    });
    std::vector<Polygon> kept;
    kept.reserve(ordered.size());
    for (const Polygon& candidate : ordered) {
        double min_x = candidate[0].first;
        double max_x = candidate[0].first;
        double min_y = candidate[0].second;
        double max_y = candidate[0].second;
        for (const Point& p : candidate) {
            if (p.first < min_x) min_x = p.first;
            if (p.first > max_x) max_x = p.first;
            if (p.second < min_y) min_y = p.second;
            if (p.second > max_y) max_y = p.second;
        }
        bool covered = false;
        for (const Polygon& other : kept) {
            double omin_x = other[0].first;
            double omax_x = other[0].first;
            double omin_y = other[0].second;
            double omax_y = other[0].second;
            for (const Point& p : other) {
                if (p.first < omin_x) omin_x = p.first;
                if (p.first > omax_x) omax_x = p.first;
                if (p.second < omin_y) omin_y = p.second;
                if (p.second > omax_y) omax_y = p.second;
            }
            if ((omin_x - 1e-6 <= min_x) && (omin_y - 1e-6 <= min_y) &&
                (omax_x + 1e-6 >= max_x) && (omax_y + 1e-6 >= max_y)) {
                bool all_in = true;
                for (const Point& p : candidate) {
                    if (!point_in_polygon(p.first, p.second, other)) {
                        all_in = false;
                        break;
                    }
                }
                if (all_in) {
                    covered = true;
                    break;
                }
            }
        }
        if (!covered) {
            kept.push_back(candidate);
        }
    }
    return kept;
}

inline std::vector<Polygon> dropCovered(const std::vector<Polygon>& pieces) {
    return _drop_covered(pieces);
}

inline std::vector<std::vector<Polygon>> voronoi_cells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    const std::vector<double>* weights_ptr = nullptr) {
    std::vector<double> weights_local;
    if (weights_ptr == nullptr) {
        weights_local.assign(seeds.size(), 0.0);
    } else {
        weights_local = *weights_ptr;
    }
    const std::vector<double>& weights = weights_local;

    std::vector<std::vector<Polygon>> cells;
    cells.reserve(seeds.size());

    for (std::size_t index = 0; index < seeds.size(); ++index) {
        const double ax = seeds[index].first;
        const double ay = seeds[index].second;
        const double weight = (index < weights.size()) ? weights[index] : 0.0;
        Polygon poly;
        poly.push_back(Point{ax - width, ay - height});
        poly.push_back(Point{ax + width, ay - height});
        poly.push_back(Point{ax + width, ay + height});
        poly.push_back(Point{ax - width, ay + height});

        for (std::size_t other = 0; other < seeds.size(); ++other) {
            if (other == index) {
                continue;
            }
            const double bx = seeds[other].first;
            const double by = seeds[other].second;
            const double other_weight = (other < weights.size()) ? weights[other] : 0.0;
            bool broke = false;
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    const double cx = bx + static_cast<double>(dx) * width;
                    const double cy = by + static_cast<double>(dy) * height;
                    const double nx = cx - ax;
                    const double ny = cy - ay;
                    const double norm = nx * nx + ny * ny;
                    if (norm < kEps) {
                        continue;
                    }
                    const double d = (cx * cx + cy * cy - ax * ax - ay * ay + weight - other_weight) / 2.0;
                    poly = clip_halfplane(poly, nx, ny, d);
                    if (poly.size() < 3) {
                        broke = true;
                        break;
                    }
                }
                if (broke) {
                    break;
                }
            }
            if (poly.size() < 3) {
                break;
            }
        }

        std::vector<Polygon> pieces;
        if (poly.size() >= 3) {
            double min_x = poly[0].first;
            double max_x = poly[0].first;
            double min_y = poly[0].second;
            double max_y = poly[0].second;
            for (const Point& p : poly) {
                if (p.first < min_x) min_x = p.first;
                if (p.first > max_x) max_x = p.first;
                if (p.second < min_y) min_y = p.second;
                if (p.second > max_y) max_y = p.second;
            }
            const int sx_from = static_cast<int>(std::floor(min_x / width));
            const int sx_to = static_cast<int>(std::floor(max_x / width));
            const int sy_from = static_cast<int>(std::floor(min_y / height));
            const int sy_to = static_cast<int>(std::floor(max_y / height));
            for (int sx = sx_from; sx <= sx_to; ++sx) {
                for (int sy = sy_from; sy <= sy_to; ++sy) {
                    Polygon piece = clip_rect(poly,
                                              static_cast<double>(sx) * width,
                                              static_cast<double>(sy) * height,
                                              static_cast<double>(sx + 1) * width,
                                              static_cast<double>(sy + 1) * height);
                    piece = simplify_collinear(piece);
                    if (piece.size() >= 3 && std::fabs(area(piece)) > 1e-6) {
                        Polygon shifted;
                        shifted.reserve(piece.size());
                        for (const Point& p : piece) {
                            shifted.push_back(Point{p.first - static_cast<double>(sx) * width,
                                                    p.second - static_cast<double>(sy) * height});
                        }
                        pieces.push_back(signed_volume_ok(shifted));
                    }
                }
            }
        }
        cells.push_back(_drop_covered(pieces));
    }
    return cells;
}

inline std::vector<std::vector<Polygon>> voronoi_cells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    const std::vector<double>& weights) {
    return voronoi_cells(seeds, width, height, &weights);
}

inline std::vector<std::vector<Polygon>> voronoiCells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    const std::vector<double>* weights_ptr = nullptr) {
    return voronoi_cells(seeds, width, height, weights_ptr);
}

inline std::vector<std::vector<Polygon>> voronoiCells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    const std::vector<double>& weights) {
    return voronoi_cells(seeds, width, height, &weights);
}

inline std::vector<std::vector<Rect>> raster_cells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    int nx,
    int ny,
    const std::vector<double>* weights_ptr = nullptr) {
    std::vector<double> weights_local;
    if (weights_ptr == nullptr) {
        weights_local.assign(seeds.size(), 0.0);
    } else {
        weights_local = *weights_ptr;
    }
    const std::vector<double>& weights = weights_local;
    const double degree = std::acos(-1.0) / 180.0; // pi/180
    std::vector<double> half_weight;
    half_weight.resize(weights.size(), 0.0);
    for (std::size_t i = 0; i < weights.size(); ++i) {
        half_weight[i] = 0.5 * weights[i] * degree * degree;
    }
    std::vector<std::vector<Rect>> per_seed(seeds.size());
    const double step_x = width / static_cast<double>(nx);
    const double step_y = height / static_cast<double>(ny);

    struct Vec3 {
        double x;
        double y;
        double z;
    };
    std::vector<Vec3> seed_vectors;
    seed_vectors.reserve(seeds.size());
    for (const Point& s : seeds) {
        const double sx = s.first;
        const double sy = s.second;
        const double slat = (90.0 - sy) * degree;
        const double slon = (sx - 180.0) * degree;
        const double cos_slat = std::cos(slat);
        seed_vectors.push_back(Vec3{
            cos_slat * std::cos(slon),
            std::sin(slat),
            cos_slat * std::sin(slon)
        });
    }

    for (int j = 0; j < ny; ++j) {
        const double y = (static_cast<double>(j) + 0.5) * step_y;
        const double lat = (90.0 - y) * degree;
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        int row_start = -1;
        int row_owner = -1;
        for (int i = 0; i < nx; ++i) {
            const double x = (static_cast<double>(i) + 0.5) * step_x;
            const double lon = (x - 180.0) * degree;
            const double px = cos_lat * std::cos(lon);
            const double pz = cos_lat * std::sin(lon);
            int best = 0;
            double best_d = -1e9;
            for (std::size_t index = 0; index < seed_vectors.size(); ++index) {
                const Vec3& v = seed_vectors[index];
                const double hw = (index < half_weight.size()) ? half_weight[index] : 0.0;
                const double score = v.x * px + v.y * sin_lat + v.z * pz + hw;
                if (score > best_d) {
                    best = static_cast<int>(index);
                    best_d = score;
                }
            }
            if (best != row_owner) {
                if (row_owner != -1) {
                    per_seed[static_cast<std::size_t>(row_owner)].push_back(Rect{
                        static_cast<double>(row_start) * step_x,
                        static_cast<double>(j) * step_y,
                        static_cast<double>(i) * step_x,
                        static_cast<double>(j + 1) * step_y
                    });
                }
                row_owner = best;
                row_start = i;
            }
        }
        if (row_owner != -1) {
            per_seed[static_cast<std::size_t>(row_owner)].push_back(Rect{
                static_cast<double>(row_start) * step_x,
                static_cast<double>(j) * step_y,
                static_cast<double>(nx) * step_x,
                static_cast<double>(j + 1) * step_y
            });
        }
    }
    return per_seed;
}

inline std::vector<std::vector<Rect>> raster_cells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    int nx,
    int ny,
    const std::vector<double>& weights) {
    return raster_cells(seeds, width, height, nx, ny, &weights);
}

inline std::vector<std::vector<Rect>> rasterCells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    int nx,
    int ny,
    const std::vector<double>* weights_ptr = nullptr) {
    return raster_cells(seeds, width, height, nx, ny, weights_ptr);
}

inline std::vector<std::vector<Rect>> rasterCells(
    const std::vector<Point>& seeds,
    double width,
    double height,
    int nx,
    int ny,
    const std::vector<double>& weights) {
    return raster_cells(seeds, width, height, nx, ny, &weights);
}

inline double pieces_area(const std::vector<Polygon>& pieces) {
    double total = 0.0;
    for (const Polygon& piece : pieces) {
        total += std::fabs(area(piece));
    }
    return total;
}

inline double piecesArea(const std::vector<Polygon>& pieces) { return pieces_area(pieces); }

} // namespace riftfall::sgm::gen
