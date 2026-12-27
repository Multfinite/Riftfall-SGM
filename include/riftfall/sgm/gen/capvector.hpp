#pragma once

// Cap (polar) vector generation: port of planetgen/capvector.py.
// [G] std-only C++ port; semantics kept literal to Python reference.
// Includes hillshade, svgout, isobands, geojson, vector.

#include "riftfall/sgm/gen/hillshade.hpp"
#include "riftfall/sgm/gen/svgout.hpp"
#include "riftfall/sgm/gen/isobands.hpp"
#include "riftfall/sgm/gen/geojson.hpp"
#include "riftfall/sgm/gen/vector.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

inline constexpr double CAP_LIMIT_DEG = 84.5;
inline constexpr double CAP_DEPTH_DEG = 5.5;
inline constexpr double SOUTH_COAST_LIMIT_DEG = 82.0;

struct CapBand {
    double low = 0.0;
    double high = 0.0;
    std::vector<std::vector<std::vector<LonLat>>> polygons;
};

struct CapShadeResult {
    std::vector<CapBand> bands;
    std::vector<std::string> colors;
};

struct CapSupersampleResult {
    std::vector<std::vector<double>> grid;
    int hnx = 0;
    int hny = 0;
};

// ---------- helpers ----------

inline int cap_rows(int ny, double limit_deg = CAP_LIMIT_DEG) {
    int rows = _py_round_int((90.0 - limit_deg) / 180.0 * static_cast<double>(ny));
    if (rows < 1) rows = 1;
    if (rows > ny) rows = ny;
    if (ny < 1) rows = 1;
    return rows;
}

inline int capRows(int ny, double limit_deg = CAP_LIMIT_DEG) { return cap_rows(ny, limit_deg); }

inline std::vector<std::vector<double>> _subgrid(const std::vector<std::vector<double>>& field,
                                                int nx, int ny, bool north, int rows) {
    (void)nx;
    std::vector<std::vector<double>> sub;
    if (north) {
        for (int j = 0; j <= rows; ++j) {
            sub.push_back(field[static_cast<std::size_t>(j)]);
        }
    } else {
        for (int j = ny - rows; j <= ny; ++j) {
            sub.push_back(field[static_cast<std::size_t>(j)]);
        }
    }
    return sub;
}

inline CapSupersampleResult _supersample_2x(const std::vector<std::vector<double>>& sub,
                                           int snx, int sny) {
    const int rows = static_cast<int>(sub.size());
    const int cols = (rows > 0) ? static_cast<int>(sub[0].size()) : 0;
    const int hnx = snx * 2;
    const int hny = sny * 2;
    std::vector<std::vector<double>> high;
    high.reserve(static_cast<std::size_t>(hny) + 1);
    for (int j = 0; j <= hny; ++j) {
        const double fj = static_cast<double>(j) / 2.0;
        int j0 = static_cast<int>(fj);
        if (j0 > rows - 2) j0 = rows - 2;
        if (j0 < 0) j0 = 0;
        const double tj = fj - static_cast<double>(j0);
        std::vector<double> row;
        row.reserve(static_cast<std::size_t>(hnx) + 1);
        for (int i = 0; i <= hnx; ++i) {
            const double fi = static_cast<double>(i) / 2.0;
            int i0 = static_cast<int>(fi);
            if (i0 > cols - 2) i0 = cols - 2;
            if (i0 < 0) i0 = 0;
            const double ti = fi - static_cast<double>(i0);
            const double top = sub[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0)] * (1.0 - ti)
                             + sub[static_cast<std::size_t>(j0)][static_cast<std::size_t>(i0 + 1)] * ti;
            const double bottom = sub[static_cast<std::size_t>(j0 + 1)][static_cast<std::size_t>(i0)] * (1.0 - ti)
                                + sub[static_cast<std::size_t>(j0 + 1)][static_cast<std::size_t>(i0 + 1)] * ti;
            row.push_back(top * (1.0 - tj) + bottom * tj);
        }
        high.push_back(std::move(row));
    }
    CapSupersampleResult r;
    r.grid = std::move(high);
    r.hnx = hnx;
    r.hny = hny;
    return r;
}

inline double _py_round4(double x) {
    return static_cast<double>(_py_round_int(x * 10000.0)) / 10000.0;
}

inline std::vector<LonLat> _base_ring(bool north, double limit_deg = CAP_LIMIT_DEG) {
    std::vector<LonLat> ring;
    if (north) {
        ring = {LonLat{-180.0, limit_deg}, LonLat{180.0, limit_deg},
                LonLat{180.0, 90.0}, LonLat{-180.0, 90.0},
                LonLat{-180.0, limit_deg}};
    } else {
        ring = {LonLat{-180.0, -90.0}, LonLat{180.0, -90.0},
                LonLat{180.0, -limit_deg}, LonLat{-180.0, -limit_deg},
                LonLat{-180.0, -90.0}};
    }
    return densify_ring(ring);
}

inline std::vector<LonLat> _clamp_ring(const std::vector<LonLat>& ring, bool north,
                                       double limit_deg = CAP_LIMIT_DEG) {
    double lo, hi;
    if (north) { lo = limit_deg; hi = 90.0; }
    else { lo = -90.0; hi = -limit_deg; }
    std::vector<LonLat> out;
    out.reserve(ring.size());
    for (const auto& pt : ring) {
        out.push_back(LonLat{pt.first, std::min(hi, std::max(lo, pt.second))});
    }
    return out;
}

inline std::vector<CapBand> _clamp_bands(const std::vector<CapBand>& bands, bool north,
                                         double limit_deg = CAP_LIMIT_DEG) {
    std::vector<CapBand> out;
    out.reserve(bands.size());
    for (const auto& b : bands) {
        CapBand nb;
        nb.low = b.low;
        nb.high = b.high;
        nb.polygons.reserve(b.polygons.size());
        for (const auto& poly : b.polygons) {
            std::vector<std::vector<LonLat>> p2;
            p2.reserve(poly.size());
            for (const auto& ring : poly) {
                p2.push_back(_clamp_ring(ring, north, limit_deg));
            }
            nb.polygons.push_back(std::move(p2));
        }
        out.push_back(std::move(nb));
    }
    return out;
}

inline std::vector<std::vector<std::vector<LonLat>>> _polygons_on_subgrid(
    const std::vector<std::vector<double>>& sub, int snx, int sny, double level,
    const std::vector<Segment>& segments, double lat_top, double tolerance_deg) {
    const double step_x = 360.0 / static_cast<double>(snx);
    const double step_y = CAP_DEPTH_DEG / static_cast<double>(sny);
    return level_polygons(sub, snx + 2, sny + 2, level,
                          step_x * static_cast<double>(snx + 2),
                          step_y * static_cast<double>(sny + 2),
                          tolerance_deg, &segments,
                          1.0, lat_top, 1.0);
}

// ---------- cap_relief_bands ----------

inline std::vector<CapBand> cap_relief_bands(const std::vector<std::vector<double>>& field,
                                            int nx, int ny,
                                            const std::vector<double>& levels,
                                            bool north,
                                            double tolerance_deg = 0.08) {
    const int rows = cap_rows(ny);
    auto sub = _subgrid(field, nx, ny, north, rows);
    auto ss = _supersample_2x(sub, nx, rows);
    auto padded = _isoband_with_moat(ss.grid, ss.hnx, ss.hny);
    auto segments = segments_for_levels(padded, ss.hnx + 2, ss.hny + 2, levels);
    const double lat_top = north ? 90.0 : -CAP_LIMIT_DEG;
    std::vector<CapBand> bands;
    if (levels.size() >= 2) bands.reserve(levels.size() - 1);
    for (std::size_t index = 0; index + 1 < levels.size(); ++index) {
        const double low = levels[index];
        const double high = levels[index + 1];
        std::vector<Segment> segs;
        auto it = segments.find(low);
        if (it != segments.end()) segs = it->second;
        auto polygons = _polygons_on_subgrid(padded, ss.hnx, ss.hny, low, segs, lat_top, tolerance_deg);
        if (polygons.empty() && index == 0) {
            std::vector<std::vector<LonLat>> poly;
            poly.push_back(_base_ring(north));
            std::vector<std::vector<std::vector<LonLat>>> polys;
            polys.push_back(std::move(poly));
            polygons = std::move(polys);
        }
        CapBand b;
        b.low = low;
        b.high = high;
        b.polygons = std::move(polygons);
        bands.push_back(std::move(b));
    }
    return _clamp_bands(bands, north);
}

inline std::vector<CapBand> capReliefBands(const std::vector<std::vector<double>>& field,
                                          int nx, int ny,
                                          const std::vector<double>& levels,
                                          bool north,
                                          double tolerance_deg = 0.08) {
    return cap_relief_bands(field, nx, ny, levels, north, tolerance_deg);
}

// ---------- cap_shade_bands ----------

inline CapShadeResult cap_shade_bands(const std::vector<std::vector<double>>& shade,
                                      int nx, int ny, int levels_count, bool north,
                                      double tolerance_deg = 0.08) {
    const int rows = cap_rows(ny);
    auto sub = _subgrid(shade, nx, ny, north, rows);
    auto ss = _supersample_2x(sub, nx, rows);
    auto padded = _isoband_with_moat(ss.grid, ss.hnx, ss.hny);
    auto thresholds = shade_levels(levels_count);
    auto segments = segments_for_levels(padded, ss.hnx + 2, ss.hny + 2, thresholds);
    const double lat_top = north ? 90.0 : -CAP_LIMIT_DEG;
    std::vector<CapBand> bands;
    if (thresholds.size() >= 2) bands.reserve(thresholds.size() - 1);
    for (std::size_t index = 0; index + 1 < thresholds.size(); ++index) {
        const double low = thresholds[index];
        const double high = thresholds[index + 1];
        std::vector<Segment> segs;
        auto it = segments.find(low);
        if (it != segments.end()) segs = it->second;
        auto polygons = _polygons_on_subgrid(padded, ss.hnx, ss.hny, low, segs, lat_top, tolerance_deg);
        if (polygons.empty() && index == 0) {
            std::vector<std::vector<LonLat>> poly;
            poly.push_back(_base_ring(north));
            std::vector<std::vector<std::vector<LonLat>>> polys;
            polys.push_back(std::move(poly));
            polygons = std::move(polys);
        }
        CapBand b;
        b.low = low;
        b.high = high;
        b.polygons = std::move(polygons);
        bands.push_back(std::move(b));
    }
    bands = _clamp_bands(bands, north);
    std::vector<std::string> colors;
    colors.reserve(bands.size());
    for (const auto& b : bands) {
        colors.push_back(shade_color((b.low + b.high) * 0.5));
    }
    CapShadeResult r;
    r.bands = std::move(bands);
    r.colors = std::move(colors);
    return r;
}

inline CapShadeResult capShadeBands(const std::vector<std::vector<double>>& shade,
                                    int nx, int ny, int levels_count, bool north,
                                    double tolerance_deg = 0.08) {
    return cap_shade_bands(shade, nx, ny, levels_count, north, tolerance_deg);
}

// ---------- cap_coast_chains ----------

inline std::vector<std::vector<std::pair<double, double>>> cap_coast_chains(
    const std::vector<std::vector<double>>& field, int nx, int ny, bool north,
    double tolerance_deg = 0.06) {
    const double limit = north ? CAP_LIMIT_DEG : SOUTH_COAST_LIMIT_DEG;
    const int rows = cap_rows(ny, limit);
    std::vector<std::vector<double>> sub;
    double lat_top = 0.0;
    if (north) {
        sub = _subgrid(field, nx, ny, true, rows);
        lat_top = 90.0;
    } else {
        sub = _subgrid(field, nx, ny, false, rows);
        lat_top = -limit;
    }
    auto ss = _supersample_2x(sub, nx, rows);
    const int snx = ss.hnx;
    const int sny = ss.hny;
    auto segments = contour_segments(ss.grid, snx, sny, 0.0);
    auto chains = chain(segments);
    const double step_x = (snx > 0) ? (360.0 / static_cast<double>(snx)) : 0.0;
    const double step_y = (sny != 0) ? ((90.0 - limit) / static_cast<double>(sny)) : 0.0;
    std::vector<std::vector<std::pair<double, double>>> runs;
    for (const auto& points : chains) {
        if (points.size() < 3) continue;
        auto kept = simplify(points, (step_x > 0.0) ? (tolerance_deg / step_x) : 0.0);
        std::vector<std::pair<double, double>> run;
        for (const auto& pt : kept) {
            const double x = pt.first;
            const double y = pt.second;
            const double lon = _py_round4(x * step_x - 180.0);
            const double eff = _py_round4(std::fabs(lat_top - y * step_y));
            const double lat = _py_round4(lat_top - y * step_y);
            if (!(limit <= eff && eff < 89.0)) {
                if (run.size() >= 2) runs.push_back(run);
                run.clear();
                continue;
            }
            run.emplace_back(lon, lat);
        }
        if (run.size() >= 2) runs.push_back(run);
    }
    std::stable_sort(runs.begin(), runs.end(),
                     [](const std::vector<std::pair<double, double>>& a,
                        const std::vector<std::pair<double, double>>& b) {
                         return a.size() > b.size();
                     });
    return runs;
}

inline std::vector<std::vector<std::pair<double, double>>> capCoastChains(
    const std::vector<std::vector<double>>& field, int nx, int ny, bool north,
    double tolerance_deg = 0.06) {
    return cap_coast_chains(field, nx, ny, north, tolerance_deg);
}

// ---------- merge_polar_into_global ----------

inline JsonValue merge_polar_into_global(const std::filesystem::path& maps_dir) {
    const std::filesystem::path maps = maps_dir;
    JsonObject info;
    const std::vector<std::pair<std::string, std::string>> pairs = {
        {"relief", "relief.geojson"},
        {"hillshade", "relief-hillshade.geojson"},
        {"coast", "coast.geojson"}};
    for (const auto& pr : pairs) {
        const std::string kind = pr.first;
        const std::string name = pr.second;
        const std::filesystem::path target = maps / name;
        std::ifstream in(target, std::ios::binary);
        if (!in) continue;
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        JsonValue collection;
        try { collection = worldsim::parse(text); }
        catch (...) { continue; }
        if (!collection.is_object()) continue;

        auto is_polar = [](const JsonValue& f) -> bool {
            if (!f.is_object()) return false;
            const JsonValue* props = f.find("properties");
            if (!props || !props->is_object()) return false;
            const JsonValue* p = props->find("polar");
            if (!p) return false;
            if (p->is_bool()) return p->as_bool();
            if (p->is_number()) return p->as_number() != 0.0;
            if (p->is_string()) return !p->as_string().empty();
            return false;
        };

        JsonArray features;
        const JsonValue* fptr = collection.find("features");
        if (fptr && fptr->is_array()) {
            for (const auto& f : fptr->as_array()) {
                if (!is_polar(f)) features.push_back(f);
            }
        }
        int added = 0;
        for (const char* pole : {"north", "south"}) {
            const std::filesystem::path polar_path =
                maps / (std::string("pole-") + pole + "-" + kind + ".geojson");
            std::ifstream pin(polar_path, std::ios::binary);
            if (!pin) continue;
            std::string ptext((std::istreambuf_iterator<char>(pin)), std::istreambuf_iterator<char>());
            pin.close();
            JsonValue polar;
            try { polar = worldsim::parse(ptext); }
            catch (...) { continue; }
            if (!polar.is_object()) continue;
            const JsonValue* pf = polar.find("features");
            if (!pf || !pf->is_array()) continue;
            for (const auto& feature : pf->as_array()) {
                if (!feature.is_object()) continue;
                JsonValue feat = feature;
                JsonValue* props = feat.find("properties");
                if (!props || !props->is_object()) {
                    feat.as_object().push_back({"properties", JsonValue(JsonObject{})});
                    props = feat.find("properties");
                }
                bool found = false;
                for (auto& kv : props->as_object()) {
                    if (kv.first == "polar") { kv.second = JsonValue(true); found = true; break; }
                }
                if (!found) props->as_object().push_back({"polar", JsonValue(true)});
                features.push_back(std::move(feat));
                ++added;
            }
        }
        const int total = static_cast<int>(features.size());
        // update collection features
        bool foundFeatures = false;
        for (auto& kv : collection.as_object()) {
            if (kv.first == "features") { kv.second = JsonValue(std::move(features)); foundFeatures = true; break; }
        }
        if (!foundFeatures) collection.as_object().push_back({"features", JsonValue(std::move(features))});
        // Note: features moved; total already captured.

        try { write_collection(target.string(), collection); }
        catch (...) { continue; }

        JsonObject entry;
        entry.push_back({"file", JsonValue(target.string())});
        entry.push_back({"polarFeatures", JsonValue(static_cast<double>(added))});
        entry.push_back({"totalFeatures", JsonValue(static_cast<double>(total))});
        info.push_back({kind, JsonValue(std::move(entry))});
    }
    return JsonValue(std::move(info));
}

inline JsonValue mergePolarIntoGlobal(const std::filesystem::path& maps_dir) {
    return merge_polar_into_global(maps_dir);
}

// ---------- write_cap_vectors ----------

inline JsonValue write_cap_vectors(const std::filesystem::path& maps_dir,
                                  const std::vector<std::vector<double>>& field,
                                  const std::vector<std::vector<double>>& shade,
                                  int nx, int ny,
                                  const std::vector<double>& coast_levels,
                                  double band_tolerance_deg = 0.08,
                                  double coast_tolerance_deg = 0.06,
                                  int hillshade_levels_count = 12) {
    const std::filesystem::path maps = maps_dir;
    char tbuf[64];
    std::snprintf(tbuf, sizeof(tbuf), "%.2f", band_tolerance_deg);
    const std::string rules = std::string("isobands+shade_levels, band_color(levelM), tolerance=") +
                              tbuf + ", subgrid 2x supersample";

    JsonValue relief = JsonValue(JsonObject{});
    JsonValue hillshade = JsonValue(JsonObject{});
    JsonValue coast = JsonValue(JsonObject{});

    for (const auto& nc : {std::pair<std::string, bool>{"north", true},
                           std::pair<std::string, bool>{"south", false}}) {
        const std::string name = nc.first;
        const bool north = nc.second;

        // relief
        {
            auto bands = cap_relief_bands(field, nx, ny, coast_levels, north, band_tolerance_deg);
            std::vector<std::string> colors;
            colors.reserve(bands.size());
            for (const auto& b : bands) colors.push_back(band_color(b.low));
            const std::filesystem::path target = maps / ("pole-" + name + "-relief.geojson");
            const std::size_t size = write_collection(target.string(), relief_collection(bands, colors));
            std::size_t features = 0;
            for (const auto& b : bands) for (const auto& _p : b.polygons) (void)_p, ++features;
            // features = sum over bands of polygons count
            features = 0;
            for (const auto& b : bands) features += b.polygons.size();
            JsonObject entry;
            entry.push_back({"file", JsonValue(target.string())});
            entry.push_back({"bytes", JsonValue(static_cast<double>(size))});
            entry.push_back({"features", JsonValue(static_cast<double>(features))});
            entry.push_back({"bands", JsonValue(static_cast<double>(bands.size()))});
            if (coast_levels.size() > 1) {
                entry.push_back({"stepM", JsonValue(coast_levels[1] - coast_levels[0])});
            } else {
                entry.push_back({"stepM", JsonValue()});
            }
            relief.as_object().push_back({name, JsonValue(std::move(entry))});
        }

        // hillshade
        {
            auto res = cap_shade_bands(shade, nx, ny, hillshade_levels_count, north, band_tolerance_deg);
            const std::filesystem::path target = maps / ("pole-" + name + "-hillshade.geojson");
            const std::size_t size = write_collection(target.string(),
                                                     hillshade_collection(res.bands, res.colors));
            std::size_t features = 0;
            for (const auto& b : res.bands) features += b.polygons.size();
            JsonObject entry;
            entry.push_back({"file", JsonValue(target.string())});
            entry.push_back({"bytes", JsonValue(static_cast<double>(size))});
            entry.push_back({"features", JsonValue(static_cast<double>(features))});
            entry.push_back({"levels", JsonValue(static_cast<double>(hillshade_levels_count))});
            hillshade.as_object().push_back({name, JsonValue(std::move(entry))});
        }

        // coast
        {
            auto chains = cap_coast_chains(field, nx, ny, north, coast_tolerance_deg);
            const std::filesystem::path target = maps / ("pole-" + name + "-coast.geojson");
            const std::size_t size = write_collection(target.string(), coast_collection(chains));
            const double wlimit = north ? CAP_LIMIT_DEG : SOUTH_COAST_LIMIT_DEG;
            JsonArray window;
            window.push_back(JsonValue(wlimit));
            window.push_back(JsonValue(90.0));
            JsonObject entry;
            entry.push_back({"file", JsonValue(target.string())});
            entry.push_back({"bytes", JsonValue(static_cast<double>(size))});
            entry.push_back({"features", JsonValue(static_cast<double>(chains.size()))});
            entry.push_back({"window", JsonValue(std::move(window))});
            coast.as_object().push_back({name, JsonValue(std::move(entry))});
        }
    }

    const JsonValue merged = merge_polar_into_global(maps);

    JsonObject v;
    v.push_back({"rules", JsonValue(rules)});
    v.push_back({"source", JsonValue("field+shade")});
    v.push_back({"relief", std::move(relief)});
    v.push_back({"hillshade", std::move(hillshade)});
    v.push_back({"coast", std::move(coast)});
    v.push_back({"mergedSources", merged});
    return JsonValue(std::move(v));
}

inline JsonValue writeCapVectors(const std::filesystem::path& maps_dir,
                                const std::vector<std::vector<double>>& field,
                                const std::vector<std::vector<double>>& shade,
                                int nx, int ny,
                                const std::vector<double>& coast_levels,
                                double band_tolerance_deg = 0.08,
                                double coast_tolerance_deg = 0.06,
                                int hillshade_levels_count = 12) {
    return write_cap_vectors(maps_dir, field, shade, nx, ny, coast_levels,
                             band_tolerance_deg, coast_tolerance_deg, hillshade_levels_count);
}

} // namespace riftfall::sgm::gen
