#pragma once

// Isoband polygons from a height field (port of planetgen/isobands.py).
// [G] std-only C++ port; semantics kept literal to Python reference.
// Uses vector::level_polygons / segments_for_levels for contouring.
// Moat (-1e9) is added around grid so boundary-closing is deterministic.

#include "riftfall/sgm/gen/vector.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <set>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

inline constexpr double kIsobandMoat = -1.0e9;

struct Isoband {
    double low = 0.0;
    double high = 0.0;
    std::vector<std::vector<std::vector<LonLat>>> polygons;
};

inline std::vector<std::vector<double>> _isoband_with_moat(const std::vector<std::vector<double>>& source,
                                                           int nx, int ny) {
    std::vector<double> row(static_cast<std::size_t>(nx) + 3, kIsobandMoat);
    std::vector<std::vector<double>> out;
    out.reserve(static_cast<std::size_t>(ny) + 2);
    out.push_back(row);
    for (int j = 0; j <= ny; ++j) {
        std::vector<double> r;
        r.reserve(static_cast<std::size_t>(nx) + 3);
        r.push_back(kIsobandMoat);
        const std::vector<double>& src = source[static_cast<std::size_t>(j)];
        for (int i = 0; i <= nx; ++i) {
            r.push_back(src[static_cast<std::size_t>(i)]);
        }
        r.push_back(kIsobandMoat);
        out.push_back(std::move(r));
    }
    out.push_back(row);
    return out;
}

inline std::vector<std::vector<std::vector<LonLat>>> _isoband_polygons(
    const std::vector<std::vector<double>>& grid,
    int nx, int ny, double level,
    const std::vector<Segment>& segments,
    double width, double lat_top, double tolerance_deg) {
    const double step_x = width / static_cast<double>(nx);
    const double step_y = (lat_top * 2.0) / static_cast<double>(ny);
    return level_polygons(grid, nx + 2, ny + 2, level,
                          step_x * static_cast<double>(nx + 2),
                          step_y * static_cast<double>(ny + 2),
                          tolerance_deg, &segments,
                          1.0, lat_top,
                          1.0, 10.0);
}

struct _ClipLatResult {
    std::vector<std::vector<double>> field;
    int ny = 0;
    double lat_top = 90.0;
};

inline _ClipLatResult _isoband_clip_to_latitude(const std::vector<std::vector<double>>& field,
                                                int nx, int ny, double limit_deg) {
    (void)nx;
    if (limit_deg >= 90.0) {
        _ClipLatResult r;
        r.field = field;
        r.ny = ny;
        r.lat_top = 90.0;
        return r;
    }
    int drop = static_cast<int>(std::llround((90.0 - limit_deg) / 180.0 * static_cast<double>(ny)));
    if (drop < 0) drop = 0;
    const int half = ny / 2;
    if (drop > half) drop = half;
    std::vector<std::vector<double>> clipped;
    clipped.reserve(static_cast<std::size_t>(ny - drop - drop + 1));
    for (int j = drop; j <= ny - drop; ++j) {
        clipped.push_back(field[static_cast<std::size_t>(j)]);
    }
    _ClipLatResult r;
    r.field = std::move(clipped);
    r.ny = static_cast<int>(r.field.size()) - 1;
    r.lat_top = 90.0 - static_cast<double>(drop) * 180.0 / static_cast<double>(ny);
    return r;
}

struct _SubsampleResult {
    std::vector<std::vector<double>> field;
    int nx = 0;
    int ny = 0;
};

inline _SubsampleResult _isoband_subsample(const std::vector<std::vector<double>>& field,
                                           int nx, int ny, int step) {
    if (step <= 1) {
        _SubsampleResult r;
        r.field = field;
        r.nx = nx;
        r.ny = ny;
        return r;
    }
    std::vector<int> rows;
    std::vector<int> cols;
    for (int j = 0; j <= ny; j += step) rows.push_back(j);
    for (int i = 0; i <= nx; i += step) cols.push_back(i);
    if (rows.empty() || rows.back() != ny) rows.push_back(ny);
    if (cols.empty() || cols.back() != nx) cols.push_back(nx);
    std::vector<std::vector<double>> sub;
    sub.reserve(rows.size());
    for (int j : rows) {
        std::vector<double> row;
        row.reserve(cols.size());
        const std::vector<double>& src = field[static_cast<std::size_t>(j)];
        for (int i : cols) {
            row.push_back(src[static_cast<std::size_t>(i)]);
        }
        sub.push_back(std::move(row));
    }
    _SubsampleResult r;
    r.field = std::move(sub);
    r.nx = static_cast<int>(cols.size()) - 1;
    r.ny = static_cast<int>(rows.size()) - 1;
    return r;
}

inline std::vector<Isoband> build_bands(const std::vector<std::vector<double>>& field,
                                        int nx, int ny,
                                        const std::vector<double>& levels,
                                        double width = 360.0, double height = 180.0,
                                        double tolerance_deg = 0.06, int step = 2,
                                        const std::vector<double>& fine_levels = std::vector<double>{0.0},
                                        double lat_limit_deg = 90.0) {
    (void)height;
    const _ClipLatResult clipped = _isoband_clip_to_latitude(field, nx, ny, lat_limit_deg);
    const std::vector<std::vector<double>>& cfield = clipped.field;
    const int cny = clipped.ny;
    const double lat_top = clipped.lat_top;

    const _SubsampleResult sub = _isoband_subsample(cfield, nx, cny, step);
    const std::vector<std::vector<double>> coarse = _isoband_with_moat(sub.field, sub.nx, sub.ny);
    const std::map<double, std::vector<Segment>> segments = segments_for_levels(coarse, sub.nx + 2, sub.ny + 2, levels);

    std::set<double> fine;
    for (double v : fine_levels) fine.insert(v);

    std::vector<std::vector<double>> fine_grid;
    std::map<double, std::vector<Segment>> fine_segments;
    bool has_fine_grid = false;
    if (!fine.empty()) {
        fine_grid = _isoband_with_moat(cfield, nx, cny);
        std::vector<double> fine_level_list;
        fine_level_list.reserve(levels.size());
        for (double lvl : levels) {
            if (fine.find(lvl) != fine.end()) fine_level_list.push_back(lvl);
        }
        fine_segments = segments_for_levels(fine_grid, nx + 2, cny + 2, fine_level_list);
        has_fine_grid = true;
    }

    std::vector<Isoband> bands;
    if (levels.size() < 2) return bands;
    bands.reserve(levels.size() - 1);
    for (std::size_t index = 0; index + 1 < levels.size(); ++index) {
        const double low = levels[index];
        const double high = levels[index + 1];
        std::vector<std::vector<std::vector<LonLat>>> polygons;
        if (has_fine_grid && (fine.find(low) != fine.end())) {
            auto it = fine_segments.find(low);
            const std::vector<Segment> segs = (it == fine_segments.end()) ? std::vector<Segment>{} : it->second;
            polygons = _isoband_polygons(fine_grid, nx, cny, low, segs, width, lat_top, tolerance_deg);
        } else {
            auto it = segments.find(low);
            const std::vector<Segment> segs = (it == segments.end()) ? std::vector<Segment>{} : it->second;
            polygons = _isoband_polygons(coarse, sub.nx, sub.ny, low, segs, width, lat_top, tolerance_deg);
        }
        if (polygons.empty() && index == 0) {
            std::vector<LonLat> base = {
                LonLat{-180.0, -lat_top}, LonLat{180.0, -lat_top},
                LonLat{180.0, lat_top}, LonLat{-180.0, lat_top},
                LonLat{-180.0, -lat_top}
            };
            std::vector<std::vector<LonLat>> poly;
            poly.push_back(densify_ring(base, 10.0));
            polygons.push_back(std::move(poly));
        }
        Isoband b;
        b.low = low;
        b.high = high;
        b.polygons = std::move(polygons);
        bands.push_back(std::move(b));
    }
    return bands;
}

inline std::vector<Isoband> buildBands(const std::vector<std::vector<double>>& field,
                                       int nx, int ny,
                                       const std::vector<double>& levels,
                                       double width = 360.0, double height = 180.0,
                                       double tolerance_deg = 0.06, int step = 2,
                                       const std::vector<double>& fine_levels = std::vector<double>{0.0},
                                       double lat_limit_deg = 90.0) {
    return build_bands(field, nx, ny, levels, width, height, tolerance_deg, step, fine_levels, lat_limit_deg);
}

} // namespace riftfall::sgm::gen
