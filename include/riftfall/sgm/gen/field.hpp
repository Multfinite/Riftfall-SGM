#pragma once

// [G] Порт planetgen/field.py (L1, Спека Г §5.1): непрерывное поле высот из границ плит.
// Namespace: riftfall::sgm::gen. C++20, std-only, header-only (inline), float64.
//
// [G] Перенесено буквально из Python (порядок rng, обхода сеток и арифметики):
//   - _unit, _cross, _dot, _normalize, _smoothstep, PlateMotion (axis,
//     omega_rad_per_year, radius_m), _boundary_kind;
//   - make_sphere_noise / make_sphere_fbm -> SphereNoise / SphereFbm (sample/operator());
//     решётка хранится в float32 (как array('f') в Python), порядок rng.uniform() совпадает;
//   - _plate_neighbours, _velocity_field, _blurred_crust, _boundary_grids, _blur_grid,
//     _sample_grid, _sample_nodes, _offset_grids, _displaced, _flatten_poles,
//     _quantile_level, _land_freeboard, _land_mask_from_labels, _flip_one_plate,
//     _run_plugins, land_fraction_of, build_field, solve_planet.
//
// [G] Отличия / упрощения:
//   - extras в Python — dict; здесь struct FieldExtras с теми же понятиями:
//       labels / labelGrid (labelGridCols, labelGridRows) / contGrid — пишет build_field;
//       pluginsApplied / landFreeboardM — пишет solve_planet;
//       landformsExtras (landforms::LandformExtras) — pluginSummaries, landforms,
//       landformProvenance, landformClass/landformId/landformClassifier*.
//   - solve_planet принимает указатель FieldExtras* extras (nullptr допустим); как и в
//     Python, при nullptr используется локальный держатель, а классификатор/extras-поля
//     не отдаются наружу.
//   - Python round() — банковское округление; используется std::nearbyint (FE_TONEAREST).
//   - Python `-1 % n` и т.п. заменено явным неотрицательным модулем.
//   - land_fraction_of / _quantile_level на поле с ny <= 0 (пустое/одна строка)
//     возвращают 0.0 (в Python был бы ZeroDivisionError).
//   - _run_plugins: внешние плагины не загружаются (loadLandforms в landforms.hpp это
//     документирует); parseOverrides может бросить std::invalid_argument (как в Python).
//   - В C++ _blurred_crust возвращает только Grid (метки — через nullable out-параметр
//     labels_out); _boundary_grids возвращает struct BoundaryGrids из 5 полей.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/gen/landforms.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/gen/plates.hpp"
#include "riftfall/sgm/gen/rng.hpp"
#include "riftfall/sgm/gen/torus.hpp"
#include "riftfall/sgm/gen/vector.hpp"

namespace riftfall::sgm::gen {

using FieldGrid = std::vector<std::vector<double>>;

namespace field_detail {
inline double radians(double deg) { return deg * (std::numbers::pi_v<double> / 180.0); }
inline double degrees(double rad) { return rad * (180.0 / std::numbers::pi_v<double>); }
inline int py_round(double v) { return static_cast<int>(std::nearbyint(v)); }
inline int positive_mod(int a, int n) {
    int r = a % n;
    if (r < 0) r += n;
    return r;
}
inline double crust_to_cont(const std::string& crust) {
    if (crust == "continental") return 1.0;
    if (crust == "oceanic") return 0.0;
    if (crust == "mixed") return 0.5;
    throw std::invalid_argument("unknown crust type: " + crust);
}
} // namespace field_detail

// ---- Векторная математика (field.py _unit/_cross/_dot/_normalize) ----
struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline Vec3d _unit(double lat_deg, double lon_deg) {
    const double lat = field_detail::radians(lat_deg);
    const double lon = field_detail::radians(lon_deg);
    return Vec3d{std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
}

inline Vec3d _cross(const Vec3d& a, const Vec3d& b) {
    return Vec3d{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double _dot(const Vec3d& a, const Vec3d& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3d _normalize(const Vec3d& a) {
    const double length = std::sqrt(_dot(a, a));
    if (length < 1e-12) return Vec3d{0.0, 0.0, 0.0};
    return Vec3d{a.x / length, a.y / length, a.z / length};
}

inline double _smoothstep(double edge0, double edge1, double x) {
    if (edge1 <= edge0) return (x >= edge1) ? 1.0 : 0.0;
    const double t = (x - edge0) / (edge1 - edge0);
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    return t * t * (3.0 - 2.0 * t);
}

// camelCase aliases
inline Vec3d unitVec(double lat_deg, double lon_deg) { return _unit(lat_deg, lon_deg); }
inline Vec3d crossVec(const Vec3d& a, const Vec3d& b) { return _cross(a, b); }
inline double dotVec(const Vec3d& a, const Vec3d& b) { return _dot(a, b); }
inline Vec3d normalizeVec(const Vec3d& a) { return _normalize(a); }
inline double smoothstep(double edge0, double edge1, double x) { return _smoothstep(edge0, edge1, x); }

// ---- Движение плиты (PlateMotion) ----
class PlateMotion {
public:
    Vec3d axis;
    double omega_rad_per_year = 0.0;
    double radius_m = 0.0;

    PlateMotion() = default;
    PlateMotion(const Plate& plate, double radius_m_) {
        axis = _unit(plate.pole_lat, plate.pole_lon);
        omega_rad_per_year = field_detail::radians(plate.omega_deg_my) / 1e6;
        radius_m = radius_m_;
    }

    Vec3d velocity(const Vec3d& r) const {
        const Vec3d v = _cross(axis, r);
        const double scale = omega_rad_per_year * radius_m * 1000.0;
        return Vec3d{v.x * scale, v.y * scale, v.z * scale};
    }
};

inline std::pair<std::string, double> _boundary_kind(const PlateMotion& motion_i,
                                                     const PlateMotion& motion_j,
                                                     const Vec3d& r,
                                                     const Vec3d& seed_i,
                                                     const Vec3d& seed_j) {
    const Vec3d approach_axis = _normalize(Vec3d{seed_j.x - seed_i.x, seed_j.y - seed_i.y,
                                                 seed_j.z - seed_i.z});
    const double axis_dot_r = _dot(approach_axis, r);
    const Vec3d normal = _normalize(Vec3d{approach_axis.x - axis_dot_r * r.x,
                                          approach_axis.y - axis_dot_r * r.y,
                                          approach_axis.z - axis_dot_r * r.z});
    const Vec3d vi = motion_i.velocity(r);
    const Vec3d vj = motion_j.velocity(r);
    const Vec3d relative{vi.x - vj.x, vi.y - vj.y, vi.z - vj.z};
    const double approach = _dot(relative, normal);
    if (approach > 5.0) return {"convergent", approach};
    if (approach < -5.0) return {"divergent", approach};
    return {"transform", approach};
}

inline std::pair<std::string, double> boundaryKind(const PlateMotion& motion_i,
                                                   const PlateMotion& motion_j,
                                                   const Vec3d& r,
                                                   const Vec3d& seed_i,
                                                   const Vec3d& seed_j) {
    return _boundary_kind(motion_i, motion_j, r, seed_i, seed_j);
}

// ---- Шум на сфере (make_sphere_noise / make_sphere_fbm) ----
struct SphereNoise {
    int size = 0;
    int mask = 0;
    int power = 0;
    std::vector<float> data; // float32, как array('f') в Python

    double sample(double x, double y, double z) const {
        const double fx = (x * 0.5 + 0.5) * static_cast<double>(size);
        const double fy = (y * 0.5 + 0.5) * static_cast<double>(size);
        const double fz = (z * 0.5 + 0.5) * static_cast<double>(size);
        const int i0 = static_cast<int>(std::floor(fx));
        const int j0 = static_cast<int>(std::floor(fy));
        const int k0 = static_cast<int>(std::floor(fz));
        const double tx = fx - static_cast<double>(i0);
        const double ty = fy - static_cast<double>(j0);
        const double tz = fz - static_cast<double>(k0);
        const double sx = tx * tx * (3.0 - 2.0 * tx);
        const double sy = ty * ty * (3.0 - 2.0 * ty);
        const double sz = tz * tz * (3.0 - 2.0 * tz);

        const long xi0 = static_cast<long>(i0) & mask;
        const long xi1 = static_cast<long>(i0 + 1) & mask;
        const long yi0 = static_cast<long>(j0) & mask;
        const long yi1 = static_cast<long>(j0 + 1) & mask;
        const long zi0 = static_cast<long>(k0) & mask;
        const long zi1 = static_cast<long>(k0 + 1) & mask;

        const long base = yi0 * power;
        const long base1 = yi1 * power;
        const long p2 = static_cast<long>(power) * power;
        const auto at = [&](long idx) -> double {
            return static_cast<double>(data[static_cast<std::size_t>(idx)]);
        };
        const double c000 = at(xi0 + base + zi0 * p2);
        const double c100 = at(xi1 + base + zi0 * p2);
        const double c010 = at(xi0 + base1 + zi0 * p2);
        const double c110 = at(xi1 + base1 + zi0 * p2);
        const double c001 = at(xi0 + base + zi1 * p2);
        const double c101 = at(xi1 + base + zi1 * p2);
        const double c011 = at(xi0 + base1 + zi1 * p2);
        const double c111 = at(xi1 + base1 + zi1 * p2);

        const double top = (c000 * (1.0 - sx) + c100 * sx) * (1.0 - sy) +
                           (c010 * (1.0 - sx) + c110 * sx) * sy;
        const double bottom = (c001 * (1.0 - sx) + c101 * sx) * (1.0 - sy) +
                              (c011 * (1.0 - sx) + c111 * sx) * sy;
        return top * (1.0 - sz) + bottom * sz;
    }

    double operator()(double x, double y, double z) const { return sample(x, y, z); }
};

inline SphereNoise make_sphere_noise(Stream& rng, int cells) {
    SphereNoise noise;
    noise.size = std::max(2, cells);
    noise.mask = noise.size - 1;
    noise.power = noise.size;
    const std::size_t total = static_cast<std::size_t>(noise.size) *
                              static_cast<std::size_t>(noise.size) *
                              static_cast<std::size_t>(noise.size);
    noise.data.resize(total);
    for (std::size_t k = 0; k < total; ++k) {
        noise.data[k] = static_cast<float>(rng.uniform() * 2.0 - 1.0);
    }
    return noise;
}

struct SphereFbm {
    std::vector<std::pair<SphereNoise, double>> layers;
    double total = 0.0;

    double sample(double x, double y, double z) const {
        double value = 0.0;
        for (const auto& layer : layers) {
            value += layer.second * layer.first.sample(x, y, z);
        }
        return value / total;
    }

    double operator()(double x, double y, double z) const { return sample(x, y, z); }
};

inline SphereFbm make_sphere_fbm(Stream& rng, int base_cells, int octaves = 4,
                                 double gain = 0.5, int max_cells = 128) {
    SphereFbm fbm;
    double amplitude = 1.0;
    double total = 0.0;
    int cells = base_cells;
    for (int oct = 0; oct < octaves; ++oct) {
        if (!fbm.layers.empty() && cells > max_cells) break;
        fbm.layers.emplace_back(make_sphere_noise(rng, cells), amplitude);
        total += amplitude;
        amplitude *= gain;
        cells *= 2;
    }
    fbm.total = total;
    return fbm;
}

inline SphereNoise makeSphereNoise(Stream& rng, int cells) { return make_sphere_noise(rng, cells); }
inline SphereFbm makeSphereFbm(Stream& rng, int base_cells, int octaves = 4, double gain = 0.5,
                               int max_cells = 128) {
    return make_sphere_fbm(rng, base_cells, octaves, gain, max_cells);
}

// ---- Размытие и выборка сеток ----
inline void _blur_grid(FieldGrid& grid, int samples_x, int samples_y, int passes) {
    for (int pass = 0; pass < std::max(1, passes); ++pass) {
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& row = grid[static_cast<std::size_t>(j)];
            double previous = row[static_cast<std::size_t>(samples_x - 1)];
            for (int i = 0; i < samples_x; ++i) {
                const double current = row[static_cast<std::size_t>(i)];
                const double next = row[static_cast<std::size_t>((i + 1) % samples_x)];
                row[static_cast<std::size_t>(i)] = 0.25 * previous + 0.5 * current + 0.25 * next;
                previous = current;
            }
        }
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& above = grid[static_cast<std::size_t>(std::max(0, j - 1))];
            std::vector<double>& row = grid[static_cast<std::size_t>(j)];
            std::vector<double>& below =
                grid[static_cast<std::size_t>(std::min(samples_y - 1, j + 1))];
            for (int i = 0; i < samples_x; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                row[si] = 0.25 * above[si] + 0.5 * row[si] + 0.25 * below[si];
            }
        }
    }
}

inline void blurGrid(FieldGrid& grid, int samples_x, int samples_y, int passes) {
    _blur_grid(grid, samples_x, samples_y, passes);
}

inline double _sample_grid(const FieldGrid& grid, int samples_x, int samples_y, double u,
                           double v) {
    const double fx = u * samples_x - 0.5;
    const double fy = v * samples_y - 0.5;
    int i0 = static_cast<int>(std::floor(fx));
    int j0 = static_cast<int>(std::floor(fy));
    const double tx = fx - static_cast<double>(i0);
    const double ty = fy - static_cast<double>(j0);
    i0 = field_detail::positive_mod(i0, samples_x);
    const int i1 = (i0 + 1) % samples_x;
    j0 = std::max(0, std::min(samples_y - 1, j0));
    const int j1 = std::max(0, std::min(samples_y - 1, j0 + 1));
    const double top = grid[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0)] * (1.0 - tx) +
                       grid[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i1)] * tx;
    const double bottom = grid[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i0)] * (1.0 - tx) +
                          grid[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i1)] * tx;
    return top * (1.0 - ty) + bottom * ty;
}

inline double sampleGrid(const FieldGrid& grid, int samples_x, int samples_y, double u, double v) {
    return _sample_grid(grid, samples_x, samples_y, u, v);
}

inline double _sample_nodes(const FieldGrid& grid, int samples_x, int samples_y, double u,
                            double v) {
    const double fx = u * samples_x;
    const double fy = v * samples_y;
    int i0 = static_cast<int>(std::floor(fx));
    int j0 = static_cast<int>(std::floor(fy));
    const double tx = fx - static_cast<double>(i0);
    const double ty = fy - static_cast<double>(j0);
    i0 = field_detail::positive_mod(i0, samples_x);
    const int i1 = (i0 + 1) % samples_x;
    j0 = std::max(0, std::min(samples_y, j0));
    const int j1 = std::max(0, std::min(samples_y, j0 + 1));
    const double top = grid[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0)] * (1.0 - tx) +
                       grid[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i1)] * tx;
    const double bottom = grid[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i0)] * (1.0 - tx) +
                          grid[static_cast<std::size_t>(j1)][static_cast<std::size_t>(i1)] * tx;
    return top * (1.0 - ty) + bottom * ty;
}

inline double sampleNodes(const FieldGrid& grid, int samples_x, int samples_y, double u, double v) {
    return _sample_nodes(grid, samples_x, samples_y, u, v);
}

inline Vec3d _displaced(double px, double py, double pz, const FieldGrid* offset_east,
                        const FieldGrid* offset_north, double u, double v, int samples_x,
                        int samples_y) {
    if (offset_east == nullptr) return Vec3d{px, py, pz};
    const Vec3d base{px, py, pz};
    const Vec3d tangent_e = _normalize(_cross(Vec3d{0.0, 0.0, 1.0}, base));
    const Vec3d tangent_n = _cross(base, tangent_e);
    const double step_e = _sample_nodes(*offset_east, samples_x, samples_y, u, v);
    const double step_n =
        offset_north != nullptr ? _sample_nodes(*offset_north, samples_x, samples_y, u, v) : 0.0;
    return _normalize(Vec3d{base.x + tangent_e.x * step_e + tangent_n.x * step_n,
                            base.y + tangent_e.y * step_e + tangent_n.y * step_n,
                            base.z + tangent_e.z * step_e + tangent_n.z * step_n});
}

inline Vec3d displacedPoint(double px, double py, double pz, const FieldGrid* offset_east,
                            const FieldGrid* offset_north, double u, double v, int samples_x,
                            int samples_y) {
    return _displaced(px, py, pz, offset_east, offset_north, u, v, samples_x, samples_y);
}

inline std::pair<FieldGrid, FieldGrid> _offset_grids(const SphereFbm& warp_east,
                                                     const SphereFbm& warp_north,
                                                     const SphereFbm& wiggle_east,
                                                     const SphereFbm& wiggle_north,
                                                     double warp_rad, double wiggle_rad,
                                                     int samples_x = 360, int samples_y = 180,
                                                     double polar_taper_deg = 25.0) {
    FieldGrid east(static_cast<std::size_t>(samples_y + 1),
                   std::vector<double>(static_cast<std::size_t>(samples_x + 1), 0.0));
    FieldGrid north(static_cast<std::size_t>(samples_y + 1),
                    std::vector<double>(static_cast<std::size_t>(samples_x + 1), 0.0));
    const double taper_start = std::max(1e-6, polar_taper_deg);
    for (int j = 0; j <= samples_y; ++j) {
        const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(samples_y);
        const double taper = _smoothstep(0.0, taper_start, 90.0 - std::fabs(lat));
        for (int i = 0; i <= samples_x; ++i) {
            const double lon =
                360.0 * static_cast<double>(i) / static_cast<double>(samples_x) - 180.0;
            const Vec3d p = _unit(lat, lon);
            east[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                taper * (warp_east.sample(p.x, p.y, p.z) * warp_rad +
                         wiggle_east.sample(p.x, p.y, p.z) * wiggle_rad);
            north[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                taper * (warp_north.sample(p.x, p.y, p.z) * warp_rad +
                         wiggle_north.sample(p.x, p.y, p.z) * wiggle_rad);
        }
    }
    return {std::move(east), std::move(north)};
}

inline std::pair<FieldGrid, FieldGrid> offsetGrids(const SphereFbm& warp_east,
                                                   const SphereFbm& warp_north,
                                                   const SphereFbm& wiggle_east,
                                                   const SphereFbm& wiggle_north, double warp_rad,
                                                   double wiggle_rad, int samples_x = 360,
                                                   int samples_y = 180,
                                                   double polar_taper_deg = 25.0) {
    return _offset_grids(warp_east, warp_north, wiggle_east, wiggle_north, warp_rad, wiggle_rad,
                         samples_x, samples_y, polar_taper_deg);
}

// ---- Соседи плит (_plate_neighbours) ----
inline std::vector<std::vector<int>> _plate_neighbours(
    const std::vector<Vec3d>& seeds, int plate_count, int samples = 240,
    const std::vector<double>& half_w_in = {}, const FieldGrid* offset_east = nullptr,
    const FieldGrid* offset_north = nullptr) {
    std::vector<std::set<int>> neighbours(static_cast<std::size_t>(plate_count));
    const std::vector<double> half_w_default(static_cast<std::size_t>(plate_count), 0.0);
    const std::vector<double>& half_w = half_w_in.empty() ? half_w_default : half_w_in;
    const int rows = samples / 2;
    const int seed_count = static_cast<int>(seeds.size());
    for (int j = 0; j < rows; ++j) {
        const double v = (static_cast<double>(j) + 0.5) / static_cast<double>(rows);
        const double lat = field_detail::radians(90.0 - 180.0 * v);
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        for (int i = 0; i < samples; ++i) {
            const double u = (static_cast<double>(i) + 0.5) / static_cast<double>(samples);
            const double lon = field_detail::radians(360.0 * u - 180.0);
            const double px = cos_lat * std::cos(lon);
            const double py = cos_lat * std::sin(lon);
            const Vec3d rp =
                _displaced(px, py, sin_lat, offset_east, offset_north, u,
                           (static_cast<double>(j) + 0.5) / static_cast<double>(rows), samples,
                           rows);
            int best = 0;
            double best_s = 2.0;
            for (int index = 0; index < seed_count; ++index) {
                const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                const double value = 1.0 - (rp.x * s.x + rp.y * s.y + rp.z * s.z) -
                                     half_w[static_cast<std::size_t>(index)];
                if (value < best_s) {
                    best = index;
                    best_s = value;
                }
            }
            const int off[2][2] = {{1, 0}, {0, 1}};
            for (const auto& o : off) {
                const int ni = (i + o[0]) % samples;
                const int nj = j + o[1];
                if (nj >= rows) continue;
                const double v2 = (static_cast<double>(nj) + 0.5) / static_cast<double>(rows);
                const double lat2 = field_detail::radians(90.0 - 180.0 * v2);
                const double lon2 = field_detail::radians(
                    360.0 * (static_cast<double>(ni) + 0.5) / static_cast<double>(samples) - 180.0);
                const double qx0 = std::cos(lat2) * std::cos(lon2);
                const double qy0 = std::cos(lat2) * std::sin(lon2);
                const double qz0 = std::sin(lat2);
                const Vec3d qp = _displaced(qx0, qy0, qz0, offset_east, offset_north,
                                            (static_cast<double>(ni) + 0.5) /
                                                static_cast<double>(samples),
                                            v2, samples, rows);
                int other = 0;
                double other_s = 2.0;
                for (int index = 0; index < seed_count; ++index) {
                    const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                    const double value = 1.0 - (qp.x * s.x + qp.y * s.y + qp.z * s.z) -
                                         half_w[static_cast<std::size_t>(index)];
                    if (value < other_s) {
                        other = index;
                        other_s = value;
                    }
                }
                if (other != best && other < plate_count && best < plate_count) {
                    neighbours[static_cast<std::size_t>(best)].insert(other);
                    neighbours[static_cast<std::size_t>(other)].insert(best);
                }
            }
        }
    }

    FieldGrid pair(static_cast<std::size_t>(seed_count),
                   std::vector<double>(static_cast<std::size_t>(seed_count), 0.0));
    for (int a = 0; a < seed_count; ++a) {
        for (int b = 0; b < seed_count; ++b) {
            pair[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = std::acos(std::max(
                -1.0, std::min(1.0, _dot(seeds[static_cast<std::size_t>(a)],
                                         seeds[static_cast<std::size_t>(b)]))));
        }
    }
    for (int index = 0; index < plate_count; ++index) {
        std::vector<int> nearest(static_cast<std::size_t>(plate_count));
        for (int k = 0; k < plate_count; ++k) nearest[static_cast<std::size_t>(k)] = k;
        const std::size_t row = static_cast<std::size_t>(index);
        std::stable_sort(nearest.begin(), nearest.end(), [&](int a, int b) {
            return pair[row][static_cast<std::size_t>(a)] <
                   pair[row][static_cast<std::size_t>(b)];
        });
        const int take = std::min(10, plate_count);
        for (int t = 0; t < take; ++t) {
            const int k = nearest[static_cast<std::size_t>(t)];
            if (k != index) neighbours[row].insert(k);
        }
    }
    std::vector<std::vector<int>> out(static_cast<std::size_t>(plate_count));
    for (int index = 0; index < plate_count; ++index) {
        out[static_cast<std::size_t>(index)].assign(
            neighbours[static_cast<std::size_t>(index)].begin(),
            neighbours[static_cast<std::size_t>(index)].end());
    }
    return out;
}

inline std::vector<std::vector<int>> plateNeighbours(const std::vector<Vec3d>& seeds,
                                                     int plate_count, int samples = 240,
                                                     const std::vector<double>& half_w = {},
                                                     const FieldGrid* offset_east = nullptr,
                                                     const FieldGrid* offset_north = nullptr) {
    return _plate_neighbours(seeds, plate_count, samples, half_w, offset_east, offset_north);
}

// ---- Поле скоростей и сходимость (_velocity_field) ----
inline FieldGrid _velocity_field(const std::vector<Vec3d>& seeds,
                                 const std::vector<PlateMotion>& motions,
                                 const std::vector<double>& cont_values, int samples_x,
                                 int samples_y, double blend_deg, int blur_passes,
                                 double convergence_scale = 3.0) {
    (void)cont_values;
    FieldGrid vx(static_cast<std::size_t>(samples_y),
                 std::vector<double>(static_cast<std::size_t>(samples_x), 0.0));
    FieldGrid vy = vx;
    const int seed_count = static_cast<int>(seeds.size());

    for (int j = 0; j < samples_y; ++j) {
        const double lat = field_detail::radians(
            90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(samples_y));
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        for (int i = 0; i < samples_x; ++i) {
            const double lon = field_detail::radians(
                360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(samples_x) - 180.0);
            const Vec3d r{cos_lat * std::cos(lon), sin_lat, cos_lat * std::sin(lon)};
            const Vec3d east = _normalize(_cross(Vec3d{0.0, 0.0, 1.0}, r));
            const Vec3d north = _cross(r, east);

            double weight_sum = 0.0;
            double acc_x = 0.0;
            double acc_y = 0.0;
            for (int index = 0; index < seed_count; ++index) {
                const double angle = field_detail::degrees(std::acos(std::max(
                    -1.0, std::min(1.0, _dot(r, seeds[static_cast<std::size_t>(index)])))));
                const double ratio = angle / blend_deg;
                const double weight = 1.0 / (1.0 + ratio * ratio);
                const Vec3d velocity =
                    motions[static_cast<std::size_t>(index)].velocity(r);
                acc_x += weight * _dot(velocity, east);
                acc_y += weight * _dot(velocity, north);
                weight_sum += weight;
            }
            const std::size_t sj = static_cast<std::size_t>(j);
            const std::size_t si = static_cast<std::size_t>(i);
            vx[sj][si] = acc_x / weight_sum;
            vy[sj][si] = acc_y / weight_sum;
        }
    }

    FieldGrid closing(static_cast<std::size_t>(samples_y),
                      std::vector<double>(static_cast<std::size_t>(samples_x), 0.0));
    for (int j = 0; j < samples_y; ++j) {
        const int up = std::max(0, j - 1);
        const int down = std::min(samples_y - 1, j + 1);
        const int span_y = down - up;
        for (int i = 0; i < samples_x; ++i) {
            const int left = (i - 1 + samples_x) % samples_x;
            const int right = (i + 1) % samples_x;
            const double dvx = (vx[static_cast<std::size_t>(j)][static_cast<std::size_t>(right)] -
                                vx[static_cast<std::size_t>(j)][static_cast<std::size_t>(left)]) /
                               2.0;
            const double dvy =
                span_y != 0
                    ? (vy[static_cast<std::size_t>(down)][static_cast<std::size_t>(i)] -
                       vy[static_cast<std::size_t>(up)][static_cast<std::size_t>(i)]) /
                          static_cast<double>(span_y)
                    : 0.0;
            closing[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                -(dvx + dvy) * blend_deg * convergence_scale;
        }
    }

    for (int pass = 0; pass < std::max(1, blur_passes); ++pass) {
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& row = closing[static_cast<std::size_t>(j)];
            double previous = row[static_cast<std::size_t>(samples_x - 1)];
            for (int i = 0; i < samples_x; ++i) {
                const double current = row[static_cast<std::size_t>(i)];
                const double next = row[static_cast<std::size_t>((i + 1) % samples_x)];
                row[static_cast<std::size_t>(i)] = 0.25 * previous + 0.5 * current + 0.25 * next;
                previous = current;
            }
        }
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& above = closing[static_cast<std::size_t>(std::max(0, j - 1))];
            std::vector<double>& row = closing[static_cast<std::size_t>(j)];
            std::vector<double>& below =
                closing[static_cast<std::size_t>(std::min(samples_y - 1, j + 1))];
            for (int i = 0; i < samples_x; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                row[si] = 0.25 * above[si] + 0.5 * row[si] + 0.25 * below[si];
            }
        }
    }
    return closing;
}

inline FieldGrid velocityField(const std::vector<Vec3d>& seeds,
                               const std::vector<PlateMotion>& motions,
                               const std::vector<double>& cont_values, int samples_x,
                               int samples_y, double blend_deg, int blur_passes,
                               double convergence_scale = 3.0) {
    return _velocity_field(seeds, motions, cont_values, samples_x, samples_y, blend_deg,
                           blur_passes, convergence_scale);
}

// ---- Размытая карта коры (_blurred_crust) ----
inline FieldGrid _blurred_crust(const std::vector<Vec3d>& seeds,
                                const std::vector<double>& cont_values, int samples_x,
                                int samples_y, int blur_passes,
                                const std::vector<double>& half_w_in = {},
                                const FieldGrid* offset_east = nullptr,
                                const FieldGrid* offset_north = nullptr,
                                std::vector<std::vector<int>>* labels_out = nullptr) {
    FieldGrid grid(static_cast<std::size_t>(samples_y),
                   std::vector<double>(static_cast<std::size_t>(samples_x), 0.0));
    const bool want_labels = labels_out != nullptr;
    std::vector<std::vector<int>> labels;
    if (want_labels) {
        labels.assign(static_cast<std::size_t>(samples_y),
                      std::vector<int>(static_cast<std::size_t>(samples_x), 0));
    }
    const std::vector<double> half_w_default(seeds.size(), 0.0);
    const std::vector<double>& half_w = half_w_in.empty() ? half_w_default : half_w_in;
    const int seed_count = static_cast<int>(seeds.size());
    for (int j = 0; j < samples_y; ++j) {
        const double lat = field_detail::radians(
            90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(samples_y));
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        std::vector<double>& row = grid[static_cast<std::size_t>(j)];
        for (int i = 0; i < samples_x; ++i) {
            const double lon = field_detail::radians(
                360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(samples_x) - 180.0);
            const double px = cos_lat * std::cos(lon);
            const double py = cos_lat * std::sin(lon);
            const Vec3d rp =
                _displaced(px, py, sin_lat, offset_east, offset_north,
                           (static_cast<double>(i) + 0.5) / static_cast<double>(samples_x),
                           (static_cast<double>(j) + 0.5) / static_cast<double>(samples_y),
                           samples_x, samples_y);
            int best = 0;
            double best_s = 2.0;
            for (int index = 0; index < seed_count; ++index) {
                const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                const double value = 1.0 - (rp.x * s.x + rp.y * s.y + rp.z * s.z) -
                                     half_w[static_cast<std::size_t>(index)];
                if (value < best_s) {
                    best = index;
                    best_s = value;
                }
            }
            row[static_cast<std::size_t>(i)] = cont_values[static_cast<std::size_t>(best)];
            if (want_labels) {
                labels[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = best;
            }
        }
    }

    for (int pass = 0; pass < std::max(1, blur_passes); ++pass) {
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& row = grid[static_cast<std::size_t>(j)];
            double previous = row[static_cast<std::size_t>(samples_x - 1)];
            for (int i = 0; i < samples_x; ++i) {
                const double current = row[static_cast<std::size_t>(i)];
                const double next = row[static_cast<std::size_t>((i + 1) % samples_x)];
                row[static_cast<std::size_t>(i)] = 0.25 * previous + 0.5 * current + 0.25 * next;
                previous = current;
            }
        }
        for (int j = 0; j < samples_y; ++j) {
            std::vector<double>& above = grid[static_cast<std::size_t>(std::max(0, j - 1))];
            std::vector<double>& row = grid[static_cast<std::size_t>(j)];
            std::vector<double>& below =
                grid[static_cast<std::size_t>(std::min(samples_y - 1, j + 1))];
            for (int i = 0; i < samples_x; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                row[si] = 0.25 * above[si] + 0.5 * row[si] + 0.25 * below[si];
            }
        }
    }
    if (want_labels) *labels_out = std::move(labels);
    return grid;
}

inline FieldGrid blurredCrust(const std::vector<Vec3d>& seeds,
                              const std::vector<double>& cont_values, int samples_x,
                              int samples_y, int blur_passes,
                              const std::vector<double>& half_w = {},
                              const FieldGrid* offset_east = nullptr,
                              const FieldGrid* offset_north = nullptr,
                              std::vector<std::vector<int>>* labels_out = nullptr) {
    return _blurred_crust(seeds, cont_values, samples_x, samples_y, blur_passes, half_w,
                          offset_east, offset_north, labels_out);
}

// ---- Поля границ плит (_boundary_grids) ----
struct BoundaryGrids {
    FieldGrid converge;
    FieldGrid trench;
    FieldGrid ridge;
    FieldGrid rift;
    FieldGrid transform;
};

inline BoundaryGrids _boundary_grids(const std::vector<Vec3d>& seeds,
                                     const std::vector<PlateMotion>& motions,
                                     const std::vector<double>& cont_values,
                                     const FieldGrid& crust_grid, const FieldGrid& closing_grid,
                                     const std::vector<std::vector<int>>& neighbours,
                                     const FieldGrid& pair_rad, const PlanetParams& params,
                                     int samples_x, int samples_y, int blur_passes,
                                     const std::vector<double>& half_w_in = {},
                                     const FieldGrid* offset_east = nullptr,
                                     const FieldGrid* offset_north = nullptr) {
    (void)motions;
    (void)cont_values;
    BoundaryGrids out;
    const std::size_t sy = static_cast<std::size_t>(samples_y);
    const std::size_t sx = static_cast<std::size_t>(samples_x);
    out.converge.assign(sy, std::vector<double>(sx, 0.0));
    out.trench.assign(sy, std::vector<double>(sx, 0.0));
    out.ridge.assign(sy, std::vector<double>(sx, 0.0));
    out.rift.assign(sy, std::vector<double>(sx, 0.0));
    out.transform.assign(sy, std::vector<double>(sx, 0.0));
    FieldGrid* grids[5] = {&out.converge, &out.trench, &out.ridge, &out.rift, &out.transform};

    const std::vector<double> half_w_default(seeds.size(), 0.0);
    const std::vector<double>& half_w = half_w_in.empty() ? half_w_default : half_w_in;
    const int seed_count = static_cast<int>(seeds.size());
    const double to_degrees = 57.29577951308232;
    const double blend_speed = std::max(0.5, params.boundary_blend_mm_yr);
    const double belt = std::max(0.2, params.belt_width_deg);

    for (int j = 0; j < samples_y; ++j) {
        const double lat = field_detail::radians(
            90.0 - 180.0 * (static_cast<double>(j) + 0.5) / static_cast<double>(samples_y));
        const double cos_lat = std::cos(lat);
        const double sin_lat = std::sin(lat);
        const std::vector<double>& cont_row = crust_grid[static_cast<std::size_t>(j)];
        const std::vector<double>& closing_row = closing_grid[static_cast<std::size_t>(j)];
        for (int i = 0; i < samples_x; ++i) {
            const double lon = field_detail::radians(
                360.0 * (static_cast<double>(i) + 0.5) / static_cast<double>(samples_x) - 180.0);
            const double px = cos_lat * std::cos(lon);
            const double py = cos_lat * std::sin(lon);
            const Vec3d rp =
                _displaced(px, py, sin_lat, offset_east, offset_north,
                           (static_cast<double>(i) + 0.5) / static_cast<double>(samples_x),
                           (static_cast<double>(j) + 0.5) / static_cast<double>(samples_y),
                           samples_x, samples_y);

            int best = 0;
            double best_spread = 2.0;
            for (int index = 0; index < seed_count; ++index) {
                const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                const double value = 1.0 - (rp.x * s.x + rp.y * s.y + rp.z * s.z) -
                                     half_w[static_cast<std::size_t>(index)];
                if (value < best_spread) {
                    best = index;
                    best_spread = value;
                }
            }

            double edge_deg = 1e9;
            int neighbour = -1;
            const std::vector<double>& pair =
                pair_rad[static_cast<std::size_t>(best)];
            for (int index : neighbours[static_cast<std::size_t>(best)]) {
                const double angle_between = pair[static_cast<std::size_t>(index)];
                if (angle_between < 1e-9) continue;
                const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                const double spread = 1.0 - (rp.x * s.x + rp.y * s.y + rp.z * s.z) -
                                      half_w[static_cast<std::size_t>(index)];
                const double distance = (spread - best_spread) / angle_between * to_degrees;
                if (distance < edge_deg) {
                    edge_deg = distance;
                    neighbour = index;
                }
            }
            if (neighbour < 0) edge_deg = 1e6;

            const double e_ratio = edge_deg / belt;
            const double falloff = std::exp(-(e_ratio * e_ratio));
            if (falloff < 1e-6) continue;

            const double cont = cont_row[static_cast<std::size_t>(i)];
            const double closing = closing_row[static_cast<std::size_t>(i)];
            const double w_conv = _smoothstep(0.0, blend_speed, closing);
            const double w_div = _smoothstep(0.0, blend_speed, -closing);
            const double w_trans = std::max(0.0, 1.0 - w_conv - w_div);

            const std::size_t si = static_cast<std::size_t>(i);
            grids[0]->operator[](static_cast<std::size_t>(j))[si] =
                w_conv * std::max(closing, 0.0) * falloff;
            grids[1]->operator[](static_cast<std::size_t>(j))[si] =
                w_conv * (1.0 - cont) * falloff;
            grids[2]->operator[](static_cast<std::size_t>(j))[si] =
                w_div * (1.0 - cont) * falloff;
            grids[3]->operator[](static_cast<std::size_t>(j))[si] = w_div * cont * falloff;
            grids[4]->operator[](static_cast<std::size_t>(j))[si] = w_trans * falloff;
        }
    }

    for (FieldGrid* g : grids) _blur_grid(*g, samples_x, samples_y, blur_passes);
    return out;
}

inline BoundaryGrids boundaryGrids(const std::vector<Vec3d>& seeds,
                                   const std::vector<PlateMotion>& motions,
                                   const std::vector<double>& cont_values,
                                   const FieldGrid& crust_grid, const FieldGrid& closing_grid,
                                   const std::vector<std::vector<int>>& neighbours,
                                   const FieldGrid& pair_rad, const PlanetParams& params,
                                   int samples_x, int samples_y, int blur_passes,
                                   const std::vector<double>& half_w = {},
                                   const FieldGrid* offset_east = nullptr,
                                   const FieldGrid* offset_north = nullptr) {
    return _boundary_grids(seeds, motions, cont_values, crust_grid, closing_grid, neighbours,
                           pair_rad, params, samples_x, samples_y, blur_passes, half_w,
                           offset_east, offset_north);
}

// ---- Сплющивание полюсов (_flatten_poles) ----
inline void _flatten_poles(FieldGrid& field, int ny, int blend_rows = 8) {
    if (blend_rows <= 0 || ny < 4) return;
    const int reference_offsets[3] = {2, 3, 4};
    const int poles[2] = {0, ny};
    const int steps[2] = {1, -1};
    for (int pi = 0; pi < 2; ++pi) {
        const int pole_row = poles[pi];
        const int step = steps[pi];
        double total = 0.0;
        std::size_t count = 0;
        for (int offset : reference_offsets) {
            const std::vector<double>& row =
                field[static_cast<std::size_t>(pole_row + step * offset)];
            for (double value : row) total += value;
            count += row.size();
        }
        const double pole_mean = total / static_cast<double>(count);
        for (int offset = 0; offset < blend_rows; ++offset) {
            const double weight = 1.0 - static_cast<double>(offset) / static_cast<double>(blend_rows);
            std::vector<double>& row = field[static_cast<std::size_t>(pole_row + step * offset)];
            for (double& value : row) value = value * (1.0 - weight) + pole_mean * weight;
        }
    }
}

inline void flattenPoles(FieldGrid& field, int ny, int blend_rows = 8) {
    _flatten_poles(field, ny, blend_rows);
}

// ---- Доля суши (land_fraction_of) ----
inline double land_fraction_of(const FieldGrid& field) {
    const int ny = static_cast<int>(field.size()) - 1;
    if (ny <= 0) return 0.0;
    double weight_sum = 0.0;
    double land_sum = 0.0;
    for (int j = 0; j < static_cast<int>(field.size()); ++j) {
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
        const double weight = std::max(std::cos(field_detail::radians(lat)), 1e-6);
        weight_sum += weight * static_cast<double>(row.size());
        int land_count = 0;
        for (double value : row) {
            if (value > 0.0) ++land_count;
        }
        land_sum += weight * static_cast<double>(land_count);
    }
    return weight_sum != 0.0 ? land_sum / weight_sum : 0.0;
}

inline double landFractionOf(const FieldGrid& field) { return land_fraction_of(field); }

// ---- Квантиль уровня (_quantile_level) ----
inline double _quantile_level(const FieldGrid& field, double target) {
    const int ny = static_cast<int>(field.size()) - 1;
    if (ny <= 0) return 0.0;
    std::vector<std::pair<double, double>> pairs;
    for (int j = 0; j < static_cast<int>(field.size()); ++j) {
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
        const double weight = std::max(std::cos(field_detail::radians(lat)), 1e-6);
        for (double value : row) pairs.emplace_back(value, weight);
    }
    if (pairs.empty()) return 0.0;
    std::stable_sort(pairs.begin(), pairs.end(),
                     [](const std::pair<double, double>& a, const std::pair<double, double>& b) {
                         return a.first < b.first;
                     });
    double total_weight = 0.0;
    for (const auto& item : pairs) total_weight += item.second;
    const double goal = (1.0 - target) * total_weight;
    double accumulated = 0.0;
    for (const auto& item : pairs) {
        accumulated += item.second;
        if (accumulated >= goal) return item.first;
    }
    return pairs.back().first;
}

inline double quantileLevel(const FieldGrid& field, double target) {
    return _quantile_level(field, target);
}

// ---- Надводный борт континентов (_land_freeboard) ----
inline double _land_freeboard(const FieldGrid& field, const FieldGrid& cont_grid, double target) {
    const int ny = static_cast<int>(field.size()) - 1;
    if (ny <= 0) return 0.0;
    std::vector<double> land_values;
    std::vector<double> land_weights;
    double fixed_above = 0.0;
    double total = 0.0;
    for (int j = 0; j < static_cast<int>(field.size()); ++j) {
        const std::vector<double>& row = field[static_cast<std::size_t>(j)];
        const double lat = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
        const double weight = std::max(std::cos(field_detail::radians(lat)), 1e-6);
        const std::vector<double>& mask_row = cont_grid[static_cast<std::size_t>(j)];
        for (std::size_t i = 0; i < row.size(); ++i) {
            const double value = row[i];
            total += weight;
            if (mask_row[i] > 0.5) {
                land_values.push_back(value);
                land_weights.push_back(weight);
            } else if (value > 0.0) {
                fixed_above += weight;
            }
        }
    }
    if (land_values.empty() || total <= 0.0) return 0.0;

    std::vector<std::size_t> order(land_values.size());
    for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return land_values[a] < land_values[b];
    });
    std::vector<double> sorted_values(order.size());
    std::vector<double> cumulative(order.size());
    double running = 0.0;
    for (std::size_t k = 0; k < order.size(); ++k) {
        sorted_values[k] = land_values[order[k]];
        running += land_weights[order[k]];
        cumulative[k] = running;
    }

    double goal = target * total;
    if (fixed_above >= goal) return 0.0;

    const double land_total = cumulative.back();
    if (fixed_above + land_total < goal) goal = fixed_above + land_total * 0.999;

    double low = -30000.0;
    double high = 30000.0;
    for (int iter = 0; iter < 60; ++iter) {
        const double middle = 0.5 * (low + high);
        const std::size_t cut = static_cast<std::size_t>(
            std::upper_bound(sorted_values.begin(), sorted_values.end(), -middle) -
            sorted_values.begin());
        const double share = fixed_above + (land_total - (cut ? cumulative[cut - 1] : 0.0));
        if (share < goal) {
            low = middle;
        } else {
            high = middle;
        }
    }
    return 0.5 * (low + high);
}

inline double landFreeboard(const FieldGrid& field, const FieldGrid& cont_grid, double target) {
    return _land_freeboard(field, cont_grid, target);
}

// ---- Маска суши по карте меток (_land_mask_from_labels) ----
inline std::optional<FieldGrid> _land_mask_from_labels(const std::vector<std::vector<int>>* labels,
                                                       const std::vector<Plate>& plates, int nx,
                                                       int ny) {
    if (labels == nullptr || labels->empty()) return std::nullopt;
    const int rows = static_cast<int>(labels->size());
    const int cols = static_cast<int>((*labels)[0].size());
    if (cols == 0 || nx <= 0) return std::nullopt;
    std::set<int> continental;
    for (int index = 0; index < static_cast<int>(plates.size()); ++index) {
        if (plates[static_cast<std::size_t>(index)].crust == "continental") continental.insert(index);
    }
    if (continental.empty()) return std::nullopt;
    FieldGrid mask;
    mask.reserve(static_cast<std::size_t>(ny + 1));
    for (int j = 0; j <= ny; ++j) {
        const int label_row_index = std::min(
            rows - 1, static_cast<int>(static_cast<double>(j) * rows / static_cast<double>(ny + 1)));
        const std::vector<int>& row_labels = (*labels)[static_cast<std::size_t>(label_row_index)];
        std::vector<double> row;
        row.reserve(static_cast<std::size_t>(nx + 1));
        for (int i = 0; i <= nx; ++i) {
            const long long raw =
                static_cast<long long>(std::nearbyint(static_cast<double>(i) * cols / nx));
            const int col = static_cast<int>(field_detail::positive_mod(
                static_cast<int>(raw % cols), cols));
            const int label = row_labels[static_cast<std::size_t>(col)];
            row.push_back(continental.count(label) != 0 ? 1.0 : 0.0);
        }
        mask.push_back(std::move(row));
    }
    return mask;
}

inline std::optional<FieldGrid> landMaskFromLabels(const std::vector<std::vector<int>>* labels,
                                                   const std::vector<Plate>& plates, int nx,
                                                   int ny) {
    return _land_mask_from_labels(labels, plates, nx, ny);
}

// ---- Флип одной плиты (_flip_one_plate) ----
inline Plate* _flip_one_plate(std::vector<Plate>& plates, bool to_continental,
                              std::optional<std::pair<double, double>> land_elevation = std::nullopt,
                              std::optional<std::pair<double, double>> ocean_depth = std::nullopt) {
    if (to_continental) {
        Plate* chosen = nullptr;
        for (Plate& plate : plates) {
            if (plate.crust != "oceanic") continue;
            if (chosen == nullptr || plate.area() > chosen->area()) chosen = &plate;
        }
        if (chosen == nullptr) return nullptr;
        chosen->crust = "continental";
        if (land_elevation.has_value()) {
            chosen->mean_height_m = 0.5 * (land_elevation->first + land_elevation->second);
        }
        return chosen;
    }
    std::vector<Plate*> candidates;
    for (Plate& plate : plates) {
        if (plate.crust == "continental") candidates.push_back(&plate);
    }
    if (candidates.size() < 2) return nullptr;
    Plate* chosen = candidates[0];
    for (std::size_t k = 1; k < candidates.size(); ++k) {
        if (candidates[k]->area() < chosen->area()) chosen = candidates[k];
    }
    chosen->crust = "oceanic";
    if (ocean_depth.has_value()) {
        chosen->mean_height_m = -0.5 * (ocean_depth->first + ocean_depth->second);
    }
    return chosen;
}

inline Plate* flipOnePlate(std::vector<Plate>& plates, bool to_continental,
                           std::optional<std::pair<double, double>> land_elevation = std::nullopt,
                           std::optional<std::pair<double, double>> ocean_depth = std::nullopt) {
    return _flip_one_plate(plates, to_continental, land_elevation, ocean_depth);
}

// ---- Extras ----
struct FieldExtras {
    // build_field
    bool hasLabels = false;
    std::vector<std::vector<int>> labels;
    int labelGridCols = 0;
    int labelGridRows = 0;
    FieldGrid contGrid;
    // solve_planet
    std::vector<std::string> pluginsApplied;
    double landFreeboardM = 0.0;
    // landforms (pluginSummaries / landforms / landformProvenance / classifier)
    landforms::LandformExtras landformsExtras;
};

// ---- Плагины рельефа (_run_plugins) ----
inline std::vector<std::string> _run_plugins(FieldGrid& field, int nx, int ny, double width,
                                             double height, const PlanetParams& params,
                                             FieldExtras* extras) {
    if (!params.landforms_enabled) return {};
    const std::map<std::string, landforms::Params> overrides =
        landforms::parseOverrides(params.plugin_overrides);
    std::vector<landforms::Landform> lfs;
    try {
        lfs = landforms::loadLandforms(params.plugin_dir, overrides, true);
    } catch (...) {
        return {};
    }
    if (lfs.empty()) return {};
    landforms::LandformContext context;
    context.field = &field;
    context.nx = nx;
    context.ny = ny;
    context.width = width;
    context.height = height;
    const std::vector<landforms::ProvenanceRecord> provenance =
        landforms::applyLandforms(lfs, context);
    std::vector<std::string> applied;
    for (const auto& record : provenance) {
        if (record.status == "applied") applied.push_back(record.name);
    }
    if (extras != nullptr) {
        landforms::fillLandformExtras(lfs, provenance, extras->landformsExtras);
    }
    return applied;
}

inline std::vector<std::string> runPlugins(FieldGrid& field, int nx, int ny, double width,
                                           double height, const PlanetParams& params,
                                           FieldExtras* extras) {
    return _run_plugins(field, nx, ny, width, height, params, extras);
}

// ---- Сборка поля (build_field) ----
inline FieldGrid build_field(const std::vector<Plate>& plates, int nx, int ny, double width,
                             double height, std::uint64_t seed, const std::string& algorithm,
                             const PlanetParams* params = nullptr, double radius_m = 9556500.0,
                             FieldExtras* extras = nullptr) {
    PlanetParams local_params;
    const PlanetParams* p = params;
    if (p == nullptr) {
        local_params.plates_min = static_cast<int>(plates.size());
        local_params.plates_max = static_cast<int>(plates.size());
        local_params.noise_m = 550.0;
        p = &local_params;
    }
    const PlanetParams& pr = *p;

    std::unique_ptr<Stream> rng = create(seed, "relief", algorithm);
    const int octaves = pr.noise_octaves;
    const double gain = pr.noise_gain;
    const int max_cells = pr.max_noise_cells;
    const SphereFbm noise_broad =
        make_sphere_fbm(*rng, pr.noise_broad_cells, octaves, gain, max_cells);
    const SphereFbm noise_hills =
        make_sphere_fbm(*rng, pr.noise_hills_cells, octaves, gain, max_cells);
    const SphereFbm warp_east = make_sphere_fbm(*rng, pr.warp_cells, octaves, gain, max_cells);
    const SphereFbm warp_north = make_sphere_fbm(*rng, pr.warp_cells, octaves, gain, max_cells);
    const double warp_rad = field_detail::radians(std::max(0.0, pr.warp_amplitude_deg));
    const SphereFbm noise_boundary =
        make_sphere_fbm(*rng, pr.boundary_noise_cells, octaves, gain, max_cells);
    const double wiggle_rad = field_detail::radians(std::max(0.0, pr.boundary_wiggle_deg));
    const SphereFbm wiggle_east = make_sphere_fbm(*rng, pr.wiggle_cells, octaves, gain, max_cells);
    const SphereFbm wiggle_north = make_sphere_fbm(*rng, pr.wiggle_cells, octaves, gain, max_cells);
    std::pair<FieldGrid, FieldGrid> offsets =
        _offset_grids(warp_east, warp_north, wiggle_east, wiggle_north, warp_rad, wiggle_rad, 360,
                      180, pr.polar_taper_deg);
    const FieldGrid& offset_east = offsets.first;
    const FieldGrid& offset_north = offsets.second;
    const SphereFbm noise_coast =
        make_sphere_fbm(*rng, pr.coast_noise_cells, octaves, gain, max_cells);
    const auto cells_for = [](double scale_deg) {
        return std::max(3, field_detail::py_round(180.0 / std::max(scale_deg, 0.5)));
    };
    const SphereFbm noise_plateau =
        make_sphere_fbm(*rng, cells_for(pr.land_plateau_scale_deg), octaves, gain, max_cells);
    const SphereFbm noise_basin =
        make_sphere_fbm(*rng, cells_for(pr.land_basin_scale_deg), octaves, gain, max_cells);
    const SphereFbm noise_fault =
        make_sphere_fbm(*rng, cells_for(pr.land_fault_scale_deg), octaves, gain, max_cells);
    const SphereFbm noise_mound =
        make_sphere_fbm(*rng, cells_for(pr.land_mound_scale_deg), octaves, gain, max_cells);
    const SphereFbm noise_ocean =
        make_sphere_fbm(*rng, pr.noise_hills_cells, octaves, gain, max_cells);
    const SphereFbm noise_detail =
        make_sphere_fbm(*rng, pr.noise_detail_cells, octaves, gain, max_cells);

    const int plate_count = static_cast<int>(plates.size());
    std::vector<PlateMotion> motions;
    motions.reserve(plates.size());
    std::vector<Vec3d> seeds;
    seeds.reserve(plates.size());
    std::vector<double> cont_values;
    cont_values.reserve(plates.size());
    std::vector<double> half_w;
    half_w.reserve(plates.size());
    for (const Plate& plate : plates) {
        motions.emplace_back(plate, radius_m);
        seeds.push_back(_unit(90.0 - plate.seed_point.second, plate.seed_point.first - 180.0));
        cont_values.push_back(field_detail::crust_to_cont(plate.crust));
        half_w.push_back(plate.weight);
    }
    FieldGrid pair_rad(static_cast<std::size_t>(plate_count),
                       std::vector<double>(static_cast<std::size_t>(plate_count), 0.0));
    for (int a = 0; a < plate_count; ++a) {
        for (int b = 0; b < plate_count; ++b) {
            pair_rad[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] =
                std::acos(std::max(-1.0, std::min(1.0, _dot(seeds[static_cast<std::size_t>(a)],
                                                             seeds[static_cast<std::size_t>(b)]))));
        }
    }

    const int fine_x = pr.fine_grid[0];
    const int fine_y = pr.fine_grid[1];
    const double crust_blend = std::max(0.5, pr.crust_blend_deg);
    const double to_degrees = 57.29577951308232;
    const double ridge_rise = pr.ridge_axis_m - pr.base_oceanic_m;

    const std::vector<std::vector<int>> neighbours =
        _plate_neighbours(seeds, plate_count, 240, half_w, &offset_east, &offset_north);
    std::vector<std::vector<int>> plate_labels;
    const FieldGrid crust_grid = _blurred_crust(
        seeds, cont_values, fine_x, fine_y, std::max(2, field_detail::py_round(crust_blend * 2.0)),
        half_w, &offset_east, &offset_north, &plate_labels);
    std::vector<double> plate_bases;
    plate_bases.reserve(plates.size());
    std::vector<double> plate_ages;
    plate_ages.reserve(plates.size());
    for (const Plate& plate : plates) {
        plate_bases.push_back(plate.mean_height_m);
        plate_ages.push_back(plate.age);
    }
    const double cell_deg = 180.0 / static_cast<double>(fine_y);
    const int base_passes = std::max(
        1, field_detail::py_round(std::max(pr.shelf_width_deg, 0.5) / cell_deg));
    const FieldGrid base_grid = _blurred_crust(seeds, plate_bases, fine_x, fine_y, base_passes,
                                               half_w, &offset_east, &offset_north, nullptr);
    const FieldGrid closing_grid = _velocity_field(
        seeds, motions, cont_values, fine_x, fine_y, crust_blend,
        std::max(2, field_detail::py_round(crust_blend)), pr.convergence_scale);
    const BoundaryGrids boundary = _boundary_grids(
        seeds, motions, cont_values, crust_grid, closing_grid, neighbours, pair_rad, pr, fine_x,
        fine_y, std::max(2, field_detail::py_round(crust_blend * 2.0)), half_w, &offset_east,
        &offset_north);

    FieldGrid field;
    field.reserve(static_cast<std::size_t>(ny + 1));
    FieldGrid coast_grid;
    FieldGrid cont_grid;
    if (pr.coast_roughness_m > 0.0) {
        coast_grid.reserve(static_cast<std::size_t>(ny + 1));
    }
    cont_grid.reserve(static_cast<std::size_t>(ny + 1));
    const bool has_coast = pr.coast_roughness_m > 0.0;

    for (int j = 0; j <= ny; ++j) {
        std::vector<double> row;
        std::vector<double> coast_row;
        std::vector<double> cont_row;
        row.reserve(static_cast<std::size_t>(nx + 1));
        cont_row.reserve(static_cast<std::size_t>(nx + 1));
        if (has_coast) coast_row.reserve(static_cast<std::size_t>(nx + 1));
        const double y = height * static_cast<double>(j) / static_cast<double>(ny);
        const double lat0 = 90.0 - y;
        for (int i = 0; i <= nx; ++i) {
            const double x = width * static_cast<double>(i) / static_cast<double>(nx);
            const double lon0 = x - 180.0;
            const Vec3d base_r = _unit(lat0, lon0);
            const double u = x / width;
            const double v = y / height;

            const Vec3d r = _displaced(base_r.x, base_r.y, base_r.z, &offset_east, &offset_north,
                                       u, v, fine_x, fine_y);
            int best = 0;
            double best_spread = 2.0;
            for (int index = 0; index < plate_count; ++index) {
                const Vec3d& s = seeds[static_cast<std::size_t>(index)];
                const double value = 1.0 - (r.x * s.x + r.y * s.y + r.z * s.z) -
                                     half_w[static_cast<std::size_t>(index)];
                if (value < best_spread) {
                    best = index;
                    best_spread = value;
                }
            }

            double edge_deg = 1e9;
            int neighbor = -1;
            const std::vector<double>& pair = pair_rad[static_cast<std::size_t>(best)];
            for (int index : neighbours[static_cast<std::size_t>(best)]) {
                const double angle_between = pair[static_cast<std::size_t>(index)];
                if (angle_between < 1e-9) continue;
                const Vec3d& s2 = seeds[static_cast<std::size_t>(index)];
                const double spread = 1.0 - (r.x * s2.x + r.y * s2.y + r.z * s2.z) -
                                      half_w[static_cast<std::size_t>(index)];
                const double dist_deg = (spread - best_spread) / angle_between * to_degrees;
                if (dist_deg < edge_deg) {
                    edge_deg = dist_deg;
                    neighbor = index;
                }
            }

            const double cont = _sample_grid(crust_grid, fine_x, fine_y, u, v);
            if (neighbor < 0) {
                neighbor = (best + 1) % plate_count;
                edge_deg = 1e6;
            }
            (void)neighbor;

            edge_deg = std::max(
                0.0, edge_deg + pr.boundary_noise_deg * noise_boundary.sample(r.x, r.y, r.z));

            double base_m = _sample_grid(base_grid, fine_x, fine_y, u, v);
            const double shelf_strength = 4.0 * cont * (1.0 - cont);
            if (shelf_strength > 1e-4) {
                const double edge_ratio = edge_deg / std::max(pr.shelf_width_deg, 0.05);
                const double shelf = std::exp(-(edge_ratio * edge_ratio));
                base_m += (pr.shelf_level_m - base_m) * shelf * shelf_strength;
            }

            double height_m = base_m;
            double uplift = pr.uplift_per_mm_yr * _sample_grid(boundary.converge, fine_x, fine_y, u, v);
            if (pr.max_uplift_m.has_value()) uplift = std::min(uplift, *pr.max_uplift_m);
            height_m += uplift;
            height_m -= pr.trench_depth_m * _sample_grid(boundary.trench, fine_x, fine_y, u, v);
            height_m += ridge_rise * _sample_grid(boundary.ridge, fine_x, fine_y, u, v);
            height_m -= pr.rift_valley_m * _sample_grid(boundary.rift, fine_x, fine_y, u, v);
            height_m +=
                pr.transform_ridge_m * _sample_grid(boundary.transform, fine_x, fine_y, u, v);

            const double broad = noise_broad.sample(r.x, r.y, r.z);
            const double hills = noise_hills.sample(r.x, r.y, r.z);
            const double detail = noise_detail.sample(r.x, r.y, r.z);

            height_m += pr.noise_m * (0.60 * broad + 0.40 * hills);
            height_m += pr.coast_detail_m * detail;

            const double land_w = cont;
            if (land_w > 1e-3) {
                const double plateau_value = noise_plateau.sample(r.x, r.y, r.z);
                const double basin_value = noise_basin.sample(r.x, r.y, r.z);
                const double fault_value = noise_fault.sample(r.x, r.y, r.z);
                const double mound_value = noise_mound.sample(r.x, r.y, r.z);
                height_m += pr.land_plateau_m * land_w *
                            std::pow(std::max(0.0, plateau_value), 2.0);
                height_m -= pr.land_basin_depth_m * land_w *
                            std::pow(std::max(0.0, -basin_value), 2.0);
                const double ridge_line = 1.0 - std::fabs(fault_value);
                height_m += pr.land_fault_m * land_w *
                            std::pow(std::max(0.0, ridge_line), pr.land_fault_sharpness);
                height_m += pr.land_mound_m * land_w *
                            std::pow(std::max(0.0, mound_value), 2.0);
                height_m += pr.land_roughness_m * land_w * detail;
                const double flatten =
                    pr.land_plain_flatness * land_w * std::max(0.0, -plateau_value);
                if (flatten > 0.0) {
                    const double excursion = height_m - base_m;
                    height_m -= excursion * std::min(1.0, flatten);
                }
            }

            double coast_noise_value = 0.0;
            if (has_coast) coast_noise_value = noise_coast.sample(r.x, r.y, r.z);

            height_m += pr.land_relief_m * cont * broad;

            const double oceanic = 1.0 - cont;
            if (oceanic > 1e-4) {
                double deepness = (pr.base_continental_m - height_m) /
                                  (pr.base_continental_m - pr.base_oceanic_m);
                deepness = std::max(0.0, std::min(1.0, deepness));
                height_m += pr.abyssal_hills_m * oceanic * deepness * hills;
                height_m += pr.ocean_roughness_m * oceanic * noise_ocean.sample(r.x, r.y, r.z);
                const double radius_rad = field_detail::radians(
                    std::max(plates[static_cast<std::size_t>(best)].radius_deg, 1.0));
                const double spread = std::max(0.0, best_spread);
                const double limit = 1.0 - std::cos(radius_rad);
                if (limit > 1e-9) {
                    const double age_fraction = std::min(1.0, std::sqrt(spread / limit));
                    height_m -= (pr.ocean_thermal_depth_m * plate_ages[static_cast<std::size_t>(best)] *
                                 age_fraction * oceanic);
                }
            }

            row.push_back(height_m);
            cont_row.push_back(cont);
            if (has_coast) coast_row.push_back(coast_noise_value);
        }
        field.push_back(std::move(row));
        cont_grid.push_back(std::move(cont_row));
        if (has_coast) coast_grid.push_back(std::move(coast_row));
    }

    _flatten_poles(field, ny, pr.polar_blend_rows);

    if (has_coast) {
        const double level = _quantile_level(field, pr.land_fraction);
        const double window_m = std::max(1.0, pr.coast_noise_window_m);
        for (int j = 0; j < static_cast<int>(field.size()); ++j) {
            std::vector<double>& row = field[static_cast<std::size_t>(j)];
            const std::vector<double>& noise_row = coast_grid[static_cast<std::size_t>(j)];
            for (std::size_t i = 0; i < row.size(); ++i) {
                const double ratio = (row[i] - level) / window_m;
                const double window = std::exp(-(ratio * ratio));
                if (window > 1e-4) row[i] += pr.coast_roughness_m * window * noise_row[i];
            }
        }
    }

    if (extras != nullptr) {
        if (!plate_labels.empty()) {
            extras->labels = plate_labels;
            extras->labelGridCols = static_cast<int>(plate_labels[0].size());
            extras->labelGridRows = static_cast<int>(plate_labels.size());
            extras->hasLabels = true;
        }
        extras->contGrid = cont_grid;
    }

    return field;
}

inline FieldGrid buildField(const std::vector<Plate>& plates, int nx, int ny, double width,
                            double height, std::uint64_t seed, const std::string& algorithm,
                            const PlanetParams* params = nullptr, double radius_m = 9556500.0,
                            FieldExtras* extras = nullptr) {
    return build_field(plates, nx, ny, width, height, seed, algorithm, params, radius_m, extras);
}

// ---- Планета целиком (solve_planet) ----
struct PlanetSolution {
    std::vector<Plate> plates;
    FieldGrid field;
};

inline PlanetSolution solve_planet(std::uint64_t seed, double width, double height,
                                   const PlanetParams& params,
                                   const std::string& algorithm = "pcg32",
                                   FieldExtras* extras = nullptr) {
    const double target = params.land_fraction;
    std::vector<Plate> plates = build_plates(
        seed, width, height, std::pair<int, int>{params.plates_min, params.plates_max},
        algorithm, std::pair<double, double>{params.omega_min, params.omega_max}, params.omegas(),
        target, std::pair<int, int>{params.plate_points_min, params.plate_points_max},
        std::pair<double, double>{params.plate_radius_min_deg, params.plate_radius_max_deg},
        params.plate_radius_weight,
        std::pair<int, int>{params.plate_radius_grid[0], params.plate_radius_grid[1]},
        params.plate_north_pole, params.plate_south_pole, params.cap_min_plates,
        params.crust_target_bonus,
        std::pair<std::string, std::string>{params.north_cap_crust, params.south_cap_crust},
        params.polar_cap_radius_deg,
        std::pair<double, double>{params.land_elevation_min_m, params.land_elevation_max_m},
        std::pair<double, double>{params.ocean_depth_min_m, params.ocean_depth_max_m});

    FieldExtras holder;
    FieldExtras& info = (extras != nullptr) ? *extras : holder;
    const int nx = params.grid[0];
    const int ny = params.grid[1];
    FieldGrid field = build_field(plates, nx, ny, width, height, seed, algorithm, &params,
                                  9556500.0, &info);
    const std::vector<std::vector<int>>* labels_ptr = info.hasLabels ? &info.labels : nullptr;
    const std::optional<FieldGrid> cont_grid = _land_mask_from_labels(labels_ptr, plates, nx, ny);
    double freeboard = 0.0;
    if (cont_grid.has_value()) {
        freeboard = _land_freeboard(field, *cont_grid, target);
        if (freeboard != 0.0) {
            for (std::size_t j = 0; j < field.size(); ++j) {
                for (std::size_t i = 0; i < field[j].size(); ++i) {
                    if ((*cont_grid)[j][i] > 0.5) field[j][i] += freeboard;
                }
            }
        }
    }

    const std::vector<std::string> applied =
        _run_plugins(field, nx, ny, width, height, params, &info);

    if (extras != nullptr) {
        landforms::applyClassifierToExtras(field, &extras->landformsExtras, width, height,
                                           6371000.0, landforms::LandformThresholds{}, true);
        extras->pluginsApplied = applied;
        if (info.hasLabels) {
            extras->labels = info.labels;
            extras->labelGridCols = info.labelGridCols;
            extras->labelGridRows = info.labelGridRows;
            extras->hasLabels = true;
        }
        extras->landFreeboardM = freeboard;
    }

    PlanetSolution solution;
    solution.plates = std::move(plates);
    solution.field = std::move(field);
    return solution;
}

inline PlanetSolution solvePlanet(std::uint64_t seed, double width, double height,
                                  const PlanetParams& params,
                                  const std::string& algorithm = "pcg32",
                                  FieldExtras* extras = nullptr) {
    return solve_planet(seed, width, height, params, algorithm, extras);
}
} // namespace riftfall::sgm::gen
