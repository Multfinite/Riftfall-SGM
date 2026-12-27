#pragma once

// [G] Порт planetgen/plates.py (+ inline vector_voronoi helpers).
// Namespace: riftfall::sgm::gen. C++20.

#include "riftfall/sgm/gen/rng.hpp"
#include "riftfall/sgm/gen/torus.hpp"
#include "riftfall/sgm/gen/vector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

constexpr std::array<const char*, 3> CRUST_TYPES = {"continental", "oceanic", "mixed"};
constexpr std::pair<double, double> OMEGA_RANGE = {0.05, 0.60};
constexpr double AREA_NORMALISATION = std::numbers::pi_v<double> / 2.0;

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
    double lat = (90.0 - 180.0 * y / height) * std::numbers::pi_v<double> / 180.0;
    double lon = (x - 180.0) * std::numbers::pi_v<double> / 180.0;
    return std::make_tuple(
        std::cos(lat) * std::cos(lon),
        std::cos(lat) * std::sin(lon),
        std::sin(lat));
}

inline std::pair<double, double> _map_of(const std::tuple<double, double, double>& unit, double width, double height) {
    (void)width;
    double x = std::get<0>(unit);
    double y = std::get<1>(unit);
    double z = std::get<2>(unit);
    double lat = std::asin(std::max(-1.0, std::min(1.0, z))) * 180.0 / std::numbers::pi_v<double>;
    double lon = std::atan2(y, x) * 180.0 / std::numbers::pi_v<double>;
    double mx = std::fmod(lon + 180.0, 360.0);
    if (mx < 0) mx += 360.0;
    double my = (90.0 - lat) * height / 180.0;
    return {mx, my};
}

inline double _angle(const std::tuple<double, double, double>& a, const std::tuple<double, double, double>& b) {
    double dot = std::get<0>(a)*std::get<0>(b) + std::get<1>(a)*std::get<1>(b) + std::get<2>(a)*std::get<2>(b);
    dot = std::max(-1.0, std::min(1.0, dot));
    return std::acos(dot);
}

inline std::vector<std::pair<double,double>> _map_cell_ring(const std::vector<Point>& poly) {
    std::vector<Point> ring = poly;
    if (!ring.empty() && ring.front() != ring.back()) ring.push_back(ring.front());
    std::vector<std::pair<double,double>> map_poly;
    for (const Point& pt : ring) {
        map_poly.push_back({pt.first, 90.0 - pt.second}); // placeholder, fix below
    }
    // Actually map: lon+180? poly is lon/lat? Need correct:
    // _map_cell_ring in Python: map_poly = [(lon+180, 90-lat) for lon,lat in ring]
    map_poly.clear();
    for (const Point& pt : ring) {
        map_poly.push_back({pt.first + 180.0, 90.0 - pt.second});
    }
    double signed_area = 0.0;
    for (size_t k = 0; k + 1 < map_poly.size(); ++k) {
        signed_area += map_poly[k].first * map_poly[k+1].second - map_poly[k+1].first * map_poly[k].second;
    }
    if (signed_area > 0) {
        std::reverse(map_poly.begin(), map_poly.end());
    }
    return map_poly;
}

// ---- vector_voronoi helpers ----
constexpr double _VV_EPS = 1e-12;
constexpr double _A4_AREA_STEP_DEG = 1.0;
constexpr double _A4_ZERO_AREA = 1e-12;
constexpr double _A4_CENTROID_EPS = 1e-9;

struct V3 { double x, y, z; };

inline V3 v3cross(const V3&a, const V3&b){ return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
inline double v3dot(const V3&a, const V3&b){ return a.x*b.x+a.y*b.y+a.z*b.z; }
inline double v3norm2(const V3&a){ return v3dot(a,a); }

inline V3 lonlat_to_unit(double lon_deg, double lat_deg) {
    double lo = lon_deg * std::numbers::pi_v<double>/180.0;
    double la = lat_deg * std::numbers::pi_v<double>/180.0;
    return {std::cos(la)*std::cos(lo), std::cos(la)*std::sin(lo), std::sin(la)};
}

inline double wrap_dlon(double dlon) {
    while (dlon > 180.0) dlon -= 360.0;
    while (dlon < -180.0) dlon += 360.0;
    return dlon;
}

inline double closer_signed(const Point& p, const Point& q, const Point& x) {
    double px=p.first, py=p.second;
    double qx=q.first, qy=q.second;
    double xx=x.first, xy=x.second;
    return ((xx-qx)*(xx-qx)+(xy-qy)*(xy-qy)) - ((xx-px)*(xx-px)+(xy-py)*(xy-py));
}

inline std::vector<Point> _dedupe_ring(const std::vector<Point>& poly) {
    std::vector<Point> out;
    for (const Point& pt : poly) {
        if (out.empty() || std::fabs(pt.first-out.back().first) > 1e-9 || std::fabs(pt.second-out.back().second) > 1e-9) {
            out.push_back(pt);
        }
    }
    if (out.size() > 1 && std::fabs(out.front().first-out.back().first) <= 1e-9 && std::fabs(out.front().second-out.back().second) <= 1e-9) {
        out.pop_back();
    }
    return out;
}

struct ClipResult {
    std::vector<Point> poly;
    bool has_edge = false;
    Point edge0{}, edge1{};
};

inline ClipResult clip_cell_against(const std::vector<Point>& poly, const Point& p, const Point& q, double weight_diff) {
    ClipResult res;
    if (poly.empty()) { res.poly = {}; return res; }
    std::vector<Point> out;
    std::vector<Point> crossings;
    Point s_prev = poly.back();
    double f_prev = closer_signed(p,q,s_prev) - weight_diff;
    bool in_prev = f_prev >= -_VV_EPS;
    for (const Point& cur : poly) {
        double f_cur = closer_signed(p,q,cur) - weight_diff;
        bool in_cur = f_cur >= -_VV_EPS;
        if (in_cur != in_prev) {
            double denom = f_prev - f_cur;
            double t = 0.0;
            if (std::fabs(denom) >= _VV_EPS) t = f_prev / denom;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
            Point hit = { s_prev.first + t*(cur.first - s_prev.first),
                          s_prev.second + t*(cur.second - s_prev.second) };
            out.push_back(hit);
            crossings.push_back(hit);
        }
        if (in_cur) out.push_back(cur);
        s_prev = cur; f_prev = f_cur; in_prev = in_cur;
    }
    res.poly = _dedupe_ring(out);
    if (crossings.size() >= 2) {
        res.has_edge = true;
        res.edge0 = crossings.front();
        res.edge1 = crossings.back();
    }
    return res;
}

inline std::vector<double> power_weights_from_sphere(const std::vector<double>& weights) {
    std::vector<double> out; out.reserve(weights.size());
    for (double w : weights) out.push_back(2.0 * w * (180.0/std::numbers::pi_v<double>) * (180.0/std::numbers::pi_v<double>));
    return out;
}

inline std::map<int, std::vector<Point>> vector_voronoi_cells(
    const std::vector<Point>& sites,
    const std::vector<double>& weights) {
    int n = (int)sites.size();
    double x0=-180, y0=-90, x1=180, y1=90;
    std::vector<Point> base = {{x0,y0},{x1,y0},{x1,y1},{x0,y1}};
    std::vector<double> w = weights;
    if ((int)w.size() < n) w.assign(n, 0.0);
    std::map<int, std::vector<Point>> cells;
    for (int i=0;i<n;++i) {
        std::vector<Point> poly = base;
        for (int j=0;j<n;++j) {
            if (i==j || poly.size()<3) continue;
            Point p = sites[i];
            Point q = sites[j];
            auto cr = clip_cell_against(poly, p, q, w[j]-w[i]);
            poly = cr.poly;
            if (poly.size()<3) break;
        }
        if (poly.size() >= 3) cells[i] = poly; else cells[i] = {};
    }
    return cells;
}

inline double spherical_ring_area_fraction(const std::vector<Point>& lonlat_ring) {
    std::vector<std::pair<double,double>> ring;
    for (const auto& pt : lonlat_ring) ring.push_back({(double)pt.first,(double)pt.second});
    if (ring.size() < 3) return 0.0;
    std::vector<std::pair<double,double>> pts = ring;
    if (!(std::fabs(pts.front().first-pts.back().first)<=1e-9 && std::fabs(pts.front().second-pts.back().second)<=1e-9)) {
        pts.push_back(pts.front());
    }
    std::vector<V3> out;
    for (size_t k=0;k+1<pts.size();++k) {
        double lon1=pts[k].first, lat1=pts[k].second;
        double lon2=pts[k+1].first, lat2=pts[k+1].second;
        double wlon = wrap_dlon(lon2-lon1);
        double dlat = lat2-lat1;
        double maxd = std::max(std::fabs(wlon), std::fabs(dlat));
        int nsteps = (int)std::ceil(maxd / _A4_AREA_STEP_DEG);
        if (nsteps < 1) nsteps = 1;
        for (int s=0;s<nsteps;++s) {
            double t = (double)s / (double)nsteps;
            out.push_back(lonlat_to_unit(lon1 + t*wlon, lat1 + t*dlat));
        }
    }
    out.push_back(lonlat_to_unit(pts.back().first, pts.back().second));
    std::vector<V3> dedup;
    for (const V3& r : out) {
        if (dedup.empty()) { dedup.push_back(r); continue; }
        V3 diff = {dedup.back().x-r.x, dedup.back().y-r.y, dedup.back().z-r.z};
        if (v3norm2(diff) > 1e-18) dedup.push_back(r);
    }
    if (dedup.size() > 1) {
        V3 diff = {dedup.front().x-dedup.back().x, dedup.front().y-dedup.back().y, dedup.front().z-dedup.back().z};
        if (v3norm2(diff) <= 1e-18) dedup.pop_back();
    }
    if (dedup.size() < 3) return 0.0;
    int m = (int)dedup.size();
    double ax=0, ay=0, az=0;
    for (int k=0;k<m;++k) {
        V3 c = v3cross(dedup[k], dedup[(k+1)%m]);
        ax += c.x; ay += c.y; az += c.z;
    }
    ax*=0.5; ay*=0.5; az*=0.5;
    double mag = std::sqrt(ax*ax+ay*ay+az*az);
    if (mag < _A4_ZERO_AREA) return 0.0;
    double sx=0,sy=0,sz=0;
    for (const V3& p : dedup) { sx+=p.x; sy+=p.y; sz+=p.z; }
    double sm = std::sqrt(sx*sx+sy*sy+sz*sz);
    double ox,oy,oz;
    if (sm > _A4_CENTROID_EPS) { ox=sx/sm; oy=sy/sm; oz=sz/sm; }
    else { ox=ax/mag; oy=ay/mag; oz=az/mag; }
    double omega = 0.0;
    for (int k=0;k<m;++k) {
        const V3& a = dedup[k];
        const V3& b = dedup[(k+1)%m];
        V3 c = v3cross(a,b);
        double det = ox*c.x + oy*c.y + oz*c.z;
        double oa = ox*a.x + oy*a.y + oz*a.z;
        double ob = ox*b.x + oy*b.y + oz*b.z;
        double ab = a.x*b.x + a.y*b.y + a.z*b.z;
        double denom = 1.0 + oa + ab + ob;
        omega += 2.0 * std::atan2(det, denom);
    }
    double frac = std::fabs(omega) / (4.0 * std::numbers::pi_v<double>);
    if (frac < 0.0) return 0.0;
    if (frac > 1.0) return 1.0;
    return frac;
}

inline std::map<int,double> coverage_cell_areas(const std::map<int,std::vector<Point>>& cells) {
    std::map<int,double> areas;
    for (const auto& kv : cells) {
        int pid = kv.first;
        const auto& ring = kv.second;
        areas[pid] = ring.empty() ? 0.0 : spherical_ring_area_fraction(ring);
    }
    return areas;
}

inline std::vector<std::vector<std::vector<Point>>> build_vector_coverage(
    const std::vector<std::tuple<double,double,double>>& seeds_units,
    const std::vector<double>& weights,
    double width, double height,
    int plate_count) {
    (void)width; (void)height;
    int n = plate_count;
    if (n == 0) n = (int)seeds_units.size();
    std::vector<Point> sites;
    for (int i=0;i<n;++i) {
        double x,y,z;
        std::tie(x,y,z) = seeds_units[i];
        double lon = std::atan2(y,x)*180.0/std::numbers::pi_v<double>;
        double lat = std::asin(std::max(-1.0,std::min(1.0,z)))*180.0/std::numbers::pi_v<double>;
        sites.push_back({lon,lat});
    }
    std::vector<double> pw;
    if (!weights.empty()) {
        std::vector<double> w(weights.begin(), weights.begin()+std::min(weights.size(), (size_t)n));
        pw = power_weights_from_sphere(w);
    } else {
        pw.assign(n, 0.0);
    }
    auto cells = vector_voronoi_cells(sites, pw);
    std::vector<std::vector<std::vector<Point>>> outlines;
    for (int i=0;i<n;++i) {
        auto it = cells.find(i);
        std::vector<Point> poly;
        if (it != cells.end()) poly = it->second;
        if (poly.empty() || poly.size() < 3) { outlines.push_back({}); continue; }
        std::vector<Point> ring = poly;
        if (ring.front() != ring.back()) ring.push_back(ring.front());
        std::vector<Point> map_ring;
        for (const Point& pt : ring) {
            map_ring.push_back({pt.first + 180.0, 90.0 - pt.second});
        }
        if (map_ring.size() >= 3) outlines.push_back({map_ring});
        else outlines.push_back({});
    }
    return outlines;
}

// ---- _assign_crust_by_area ----
inline std::vector<std::string> _assign_crust_by_area(Stream& rng, const std::vector<double>& shares, double land_fraction, double bonus = 0.03) {
    int count = (int)shares.size();
    if (count == 0) return {};
    if (count == 1) return {"mixed"};
    double desired = std::min(0.95, std::max(0.02, land_fraction + bonus));
    // rng.shuffled(range(count))
    std::vector<int> idx(count);
    for (int i=0;i<count;++i) idx[i]=i;
    auto shuffled = rng.shuffled(idx);
    std::vector<int> order = shuffled;
    std::sort(order.begin(), order.end(), [&](int a, int b){ return shares[a] > shares[b]; });
    std::vector<std::string> result(count, "oceanic");
    double accumulated = 0.0;
    for (int index : order) {
        if (accumulated >= desired) break;
        result[index] = "continental";
        accumulated += shares[index];
    }
    for (int iter=0; iter < count*2; ++iter) {
        double current = 0.0;
        for (int i=0;i<count;++i) if (result[i]=="continental") current += shares[i];
        int best_index = -1;
        bool best_add = false;
        double best_gain = std::fabs(current - desired);
        for (int index=0; index<count; ++index) {
            if (result[index]=="oceanic") {
                double gain = std::fabs(current + shares[index] - desired);
                if (gain < best_gain - 1e-9) { best_gain=gain; best_index=index; best_add=true; }
            } else {
                int cont_count = 0;
                for (int i=0;i<count;++i) if (result[i]=="continental") ++cont_count;
                if (cont_count > 1) {
                    double gain = std::fabs(current - shares[index] - desired);
                    if (gain < best_gain - 1e-9) { best_gain=gain; best_index=index; best_add=false; }
                }
            }
        }
        if (best_index < 0) break;
        result[best_index] = best_add ? "continental" : "oceanic";
    }
    bool has_cont = false, has_ocean = false;
    for (const auto& c : result) { if (c=="continental") has_cont=true; if (c=="oceanic") has_ocean=true; }
    if (!has_cont) result[order[0]] = "continental";
    if (!has_ocean) result[order.back()] = "oceanic";
    return result;
}

// ---- build_plates ----
// Overload helper
inline std::vector<Plate> build_plates_impl(
    std::uint64_t seed, double width, double height,
    int low, int high,
    const std::string& algorithm,
    std::pair<double,double> omega_range,
    const std::vector<double>& omega_explicit,
    double land_fraction,
    std::pair<int,int> points_range,
    std::pair<double,double> radius_range,
    double radius_weight,
    std::pair<int,int> /*grid*/,
    const std::string& polar_plates,
    int cap_min_plates,
    double crust_bonus,
    std::pair<std::string,std::string> cap_crust,
    double cap_radius_deg,
    std::pair<double,double> land_elevation,
    std::pair<double,double> ocean_depth) {

    auto rng = create(seed, "plates", algorithm);
    int plate_count = std::max(1, (int)rng->randint(low, high));

    // polar cap signs
    std::vector<int> cap_signs;
    if (polar_plates != "must" && polar_plates != "never" && polar_plates != "random") {
        throw std::invalid_argument("polar_plates must be one of must/never/random");
    }
    if (polar_plates == "must") {
        if (plate_count < cap_min_plates + 1) throw std::runtime_error("polar_plates=must needs at least 3 plates");
        cap_signs = {+1, -1};
    } else if (polar_plates == "random") {
        if (plate_count >= cap_min_plates && rng->uniform_range(0.0,1.0) < 0.5) cap_signs.push_back(+1);
        if (plate_count > (int)cap_signs.size() + 1 && rng->uniform_range(0.0,1.0) < 0.5) cap_signs.push_back(-1);
    }
    std::set<int> cap_index;
    for (size_t i=0;i<cap_signs.size();++i) cap_index.insert((int)i);

    std::vector<double> radius_deg(plate_count, 0.0);
    for (size_t i=0;i<cap_signs.size();++i) radius_deg[i] = cap_radius_deg;
    for (int i=(int)cap_signs.size(); i<plate_count; ++i) radius_deg[i] = rng->uniform_range(radius_range.first, radius_range.second);

    std::vector<std::tuple<double,double,double>> units(plate_count);
    // use optional via vector of bool has
    std::vector<bool> has_unit(plate_count, false);
    for (size_t i=0;i<cap_signs.size();++i) {
        int sign = cap_signs[i];
        units[i] = std::make_tuple(0.0, 0.0, sign > 0 ? 1.0 : -1.0);
        has_unit[i] = true;
    }

    std::vector<int> order;
    for (int i=(int)cap_signs.size(); i<plate_count; ++i) order.push_back(i);
    order = rng->shuffled(order);
    std::sort(order.begin(), order.end(), [&](int a, int b){ return radius_deg[a] > radius_deg[b]; });

    double floor_gap = (radius_range.first>0? std::numbers::pi_v<double>/180.0*radius_range.first : std::numbers::pi_v<double>/180.0*0.5) * 0.5;
    // use floor_gap = radians(radius_range_min)*0.5
    floor_gap = std::max(1e-9, (std::numbers::pi_v<double>/180.0) * (radius_range.first>0?radius_range.first:0.5)) * 0.5;
    // Actually radius_range.first could be 0? use max
    {
        double rr = radius_range.first;
        if (rr < 0.5) rr = 0.5;
        floor_gap = (std::numbers::pi_v<double>/180.0 * rr) * 0.5;
    }
    int guard = 0;
    for (int index : order) {
        double radius_i = std::numbers::pi_v<double>/180.0 * std::max(radius_deg[index], 0.5);
        while (true) {
            ++guard;
            if (guard > plate_count * 600) {
                floor_gap *= 0.7;
                guard = plate_count * 200;
                if (floor_gap < 1e-3) throw std::runtime_error("не удалось разложить зёрна плит на сфере");
            }
            double lat = (180.0/std::numbers::pi_v<double>) * std::asin(rng->uniform_range(-1.0, 1.0));
            double lon = rng->uniform_range(-180.0, 180.0);
            auto candidate = _unit_of((lon + 180.0) - std::floor((lon+180.0)/360.0)*360.0, (90.0 - lat) * height / 180.0, width, height);
            // simpler: x = (lon+180)%360
            double xm = std::fmod(lon + 180.0, 360.0);
            if (xm < 0) xm += 360.0;
            candidate = _unit_of(xm, (90.0 - lat) * height / 180.0, width, height);
            bool ok = true;
            for (int other=0; other<plate_count; ++other) {
                if (!has_unit[other]) continue;
                double need = std::max(floor_gap, 0.55 * (radius_i + std::numbers::pi_v<double>/180.0 * radius_deg[other]));
                if (_angle(candidate, units[other]) < need) { ok = false; break; }
            }
            if (ok) { units[index] = candidate; has_unit[index] = true; break; }
        }
    }
    std::vector<std::tuple<double,double,double>> seeds_units(plate_count);
    for (int i=0;i<plate_count;++i) {
        if (has_unit[i]) seeds_units[i] = units[i];
        else seeds_units[i] = std::make_tuple(0.0,0.0,1.0);
    }

    // weights
    std::vector<double> weights(plate_count, 0.0);
    for (int i=(int)cap_signs.size(); i<plate_count; ++i) {
        weights[i] = radius_weight * 0.5 * std::pow(std::numbers::pi_v<double>/180.0 * radius_deg[i], 2);
    }
    for (size_t i=0;i<cap_signs.size();++i) {
        int sign = cap_signs[i];
        V3 pole{0,0, sign>0?1.0:-1.0};
        double reach = std::numbers::pi_v<double>/180.0 * cap_radius_deg;
        double need = 0.0;
        for (int other=0; other<plate_count; ++other) {
            if (other == (int)i) continue;
            // theta = _angle(pole, seeds_units[other])
            auto su = seeds_units[other];
            double theta = _angle(std::make_tuple(pole.x,pole.y,pole.z), su);
            if (theta <= reach) continue;
            need = std::max(need, weights[other] + std::cos(theta - reach) - std::cos(reach));
        }
        weights[i] = std::max(0.0, need);
    }

    // vector voronoi
    std::vector<Point> sites_ll;
    for (auto& su : seeds_units) {
        double x,y,z; std::tie(x,y,z)=su;
        double lon = std::atan2(y,x)*180.0/std::numbers::pi_v<double>;
        double lat = std::asin(std::max(-1.0,std::min(1.0,z)))*180.0/std::numbers::pi_v<double>;
        sites_ll.push_back({lon,lat});
    }
    auto pw = power_weights_from_sphere(weights);
    auto cells_vv = vector_voronoi_cells(sites_ll, pw);

    // rescue loop 8 iterations
    for (int iter=0; iter<8; ++iter) {
        std::vector<int> empty;
        for (int i=0;i<plate_count;++i) {
            auto it = cells_vv.find(i);
            if (it==cells_vv.end() || it->second.empty()) empty.push_back(i);
        }
        std::vector<int> small;
        for (int i=0;i<plate_count;++i) {
            if (std::find(empty.begin(),empty.end(),i)!=empty.end()) continue;
            auto it = cells_vv.find(i);
            std::vector<Point> ring;
            if (it != cells_vv.end()) ring = it->second;
            double frac = ring.empty() ? 0.0 : spherical_ring_area_fraction(ring);
            double want = 0.25 * (1.0 - std::cos(std::numbers::pi_v<double>/180.0 * radius_deg[i])) / 2.0;
            if (frac < want) small.push_back(i);
        }
        if (empty.empty() && small.empty()) break;
        for (int i : empty) {
            auto si = seeds_units[i];
            double need = 0.0;
            bool first = true;
            for (int j=0;j<plate_count;++j) {
                if (j==i) continue;
                auto sj = seeds_units[j];
                double dot = std::get<0>(si)*std::get<0>(sj)+std::get<1>(si)*std::get<1>(sj)+std::get<2>(si)*std::get<2>(sj);
                double val = weights[j] - 1.0 + dot;
                if (first || val > need) { need = val; first = false; }
            }
            if (first) need = 0.0;
            weights[i] = std::max(weights[i], need) + 1e-3;
        }
        for (int i : small) {
            weights[i] = weights[i] * 1.5 + 0.01 * std::pow(std::numbers::pi_v<double>/180.0 * radius_deg[i], 2);
        }
        pw = power_weights_from_sphere(weights);
        cells_vv = vector_voronoi_cells(sites_ll, pw);
    }

    auto areas_frac = coverage_cell_areas(cells_vv);
    std::vector<double> areas(plate_count, 0.0);
    for (int i=0;i<plate_count;++i) {
        double frac = 0.0;
        auto it = areas_frac.find(i);
        if (it != areas_frac.end()) frac = it->second;
        areas[i] = frac * width * height;
    }
    double total_area = 0.0;
    for (double a : areas) total_area += a;
    if (total_area == 0.0) total_area = 1.0;

    // cells map
    std::vector<std::vector<std::vector<Point>>> cells(plate_count);
    for (int i=0;i<plate_count;++i) {
        auto it = cells_vv.find(i);
        if (it == cells_vv.end() || it->second.empty()) { cells[i] = {}; continue; }
        cells[i].push_back(_map_cell_ring(it->second));
    }

    auto outlines = build_vector_coverage(seeds_units, weights, width, height, plate_count);

    // crust
    auto _crust_of = [](const std::string& choice) {
        std::string low = choice;
        for (char& c : low) c = (char)std::tolower((unsigned char)c);
        if (low == "water" || low == "ocean" || low == "oceanic") return std::string("oceanic");
        return std::string("continental");
    };
    std::vector<std::string> cap_crust_values;
    for (size_t pos=0; pos<cap_signs.size(); ++pos) {
        cap_crust_values.push_back(_crust_of(pos==0 ? cap_crust.first : cap_crust.second));
    }
    std::vector<int> free_index;
    for (int i=0;i<plate_count;++i) {
        if (cap_index.count(i)) continue;
        free_index.push_back(i);
    }
    std::vector<double> free_areas;
    for (int idx : free_index) free_areas.push_back(areas[idx] / total_area);
    auto free_crusts = _assign_crust_by_area(*rng, free_areas, land_fraction, crust_bonus);
    std::vector<std::string> crusts(plate_count, "oceanic");
    for (size_t pos=0; pos<free_index.size(); ++pos) crusts[free_index[pos]] = free_crusts[pos];
    for (size_t pos=0; pos<cap_signs.size(); ++pos) {
        // cap plates are indices 0..cap_signs.size()-1
        crusts[pos] = cap_crust_values[pos];
    }

    // heights and ages
    std::vector<double> mean_heights(plate_count,0.0);
    std::vector<double> ages(plate_count,0.0);
    for (int i=0;i<plate_count;++i) {
        if (crusts[i] == "continental") mean_heights[i] = rng->uniform_range(land_elevation.first, land_elevation.second);
        else mean_heights[i] = -rng->uniform_range(ocean_depth.first, ocean_depth.second);
        ages[i] = rng->uniform();
    }

    // omegas
    std::vector<double> magnitudes;
    if (!omega_explicit.empty()) {
        for (double v : omega_explicit) magnitudes.push_back(std::fabs(v));
        if ((int)magnitudes.size() < plate_count) {
            double last = magnitudes.empty() ? 0.1 : magnitudes.back();
            while ((int)magnitudes.size() < plate_count) magnitudes.push_back(last);
        }
    } else {
        for (int i=0;i<plate_count;++i) magnitudes.push_back(rng->uniform_range(omega_range.first, omega_range.second));
    }
    std::vector<std::tuple<double,double,double>> poles(plate_count);
    for (int i=0;i<plate_count;++i) {
        double lat = rng->uniform_range(-80.0, 80.0);
        double lon = rng->uniform_range(-180.0, 180.0);
        double om = magnitudes[i] * (rng->randint(0,1) ? 1 : -1);
        poles[i] = std::make_tuple(lat, lon, om);
    }

    std::vector<int> points(plate_count);
    for (int i=0;i<plate_count;++i) points[i] = (int)rng->randint(points_range.first, points_range.second);

    std::vector<Plate> result;
    result.reserve(plate_count);
    for (int i=0;i<plate_count;++i) {
        Plate pl;
        pl.plate_id = i+1;
        pl.seed_point = _map_of(seeds_units[i], width, height);
        pl.crust = crusts[i];
        pl.pole_lat = std::get<0>(poles[i]);
        pl.pole_lon = std::get<1>(poles[i]);
        pl.omega_deg_my = std::get<2>(poles[i]);
        pl.cells = cells[i];
        pl.outline = outlines[i];
        pl.weight = weights[i];
        pl.target_points = points[i];
        pl.radius_deg = radius_deg[i];
        pl.area_value = areas[i];
        pl.mean_height_m = mean_heights[i];
        pl.age = ages[i];
        result.push_back(pl);
    }
    return result;
}

// public overloads
inline std::vector<Plate> build_plates(
    std::uint64_t seed, double width, double height, int count,
    const std::string& algorithm = "pcg32",
    std::pair<double,double> omega_range = OMEGA_RANGE,
    const std::vector<double>& omega_explicit = {},
    double land_fraction = 0.30,
    std::pair<int,int> points_range = {24,160},
    std::pair<double,double> radius_range = {6.0,24.0},
    double radius_weight = 1.0,
    std::pair<int,int> grid = {720,360},
    const std::string& polar_plates = "random",
    int cap_min_plates = 2,
    double crust_bonus = 0.03,
    std::pair<std::string,std::string> cap_crust = {"land","land"},
    double cap_radius_deg = 6.0,
    std::pair<double,double> land_elevation = {200.0,900.0},
    std::pair<double,double> ocean_depth = {3800.0,5600.0}) {
    return build_plates_impl(seed,width,height,count,count,algorithm,omega_range,omega_explicit,land_fraction,points_range,radius_range,radius_weight,grid,polar_plates,cap_min_plates,crust_bonus,cap_crust,cap_radius_deg,land_elevation,ocean_depth);
}

inline std::vector<Plate> build_plates(
    std::uint64_t seed, double width, double height, const std::pair<int,int>& count_range,
    const std::string& algorithm = "pcg32",
    std::pair<double,double> omega_range = OMEGA_RANGE,
    const std::vector<double>& omega_explicit = {},
    double land_fraction = 0.30,
    std::pair<int,int> points_range = {24,160},
    std::pair<double,double> radius_range = {6.0,24.0},
    double radius_weight = 1.0,
    std::pair<int,int> grid = {720,360},
    const std::string& polar_plates = "random",
    int cap_min_plates = 2,
    double crust_bonus = 0.03,
    std::pair<std::string,std::string> cap_crust = {"land","land"},
    double cap_radius_deg = 6.0,
    std::pair<double,double> land_elevation = {200.0,900.0},
    std::pair<double,double> ocean_depth = {3800.0,5600.0}) {
    return build_plates_impl(seed,width,height,count_range.first,count_range.second,algorithm,omega_range,omega_explicit,land_fraction,points_range,radius_range,radius_weight,grid,polar_plates,cap_min_plates,crust_bonus,cap_crust,cap_radius_deg,land_elevation,ocean_depth);
}

// camelCase alias
template <typename... Args>
inline std::vector<Plate> buildPlates(Args&&... args) {
    return build_plates(std::forward<Args>(args)...);
}

// camelCase aliases
inline std::tuple<double,double,double> unitOf(double x, double y, double width, double height) { return _unit_of(x,y,width,height); }
inline std::pair<double,double> mapOf(const std::tuple<double,double,double>& u, double width, double height) { return _map_of(u,width,height); }
inline double angle(const std::tuple<double,double,double>& a, const std::tuple<double,double,double>& b) { return _angle(a,b); }
inline std::vector<std::string> assignCrustByArea(Stream& rng, const std::vector<double>& shares, double land_fraction, double bonus=0.03) { return _assign_crust_by_area(rng, shares, land_fraction, bonus); }

} // namespace
