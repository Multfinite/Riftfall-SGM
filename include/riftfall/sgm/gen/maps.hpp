#include <array>
#include <cstdio>
#include <cctype>
#pragma once

// [G] Port of planetgen/cli.py map functions (V4c 2026-12-25 reference).
// Namespace: riftfall::sgm::gen. C++20 std-only header-only.
// Not ported (raster PNG / pole caps): write_pole_caps, coast_lines_from_geojson, write_pole_coasts.

#include "riftfall/sgm/gen/torus.hpp"
#include "riftfall/sgm/gen/vector.hpp"
#include "riftfall/sgm/gen/plates.hpp"
#include "riftfall/sgm/gen/svgout.hpp"
#include "riftfall/sgm/gen/geojson.hpp"
#include "riftfall/sgm/gen/bands.hpp"
#include "riftfall/sgm/gen/isobands.hpp"
#include "riftfall/sgm/gen/hydro.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <tuple>
#include <vector>

namespace riftfall::sgm::gen {

using worldsim::JsonValue;
using worldsim::JsonArray;
using worldsim::JsonObject;

inline double py_round(double v, int ndigits) {
    const double scale = std::pow(10.0, static_cast<double>(ndigits));
    return std::nearbyint(v * scale) / scale;
}

inline std::string seed_hex(std::uint64_t seed) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(seed));
    return std::string(buf);
}

inline std::string seedHex(std::uint64_t seed) { return seed_hex(seed); }

inline std::string _trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n\f\v");
    if (a == std::string::npos) return "";
    std::size_t b = s.find_last_not_of(" \t\r\n\f\v");
    return s.substr(a, b - a + 1);
}

inline std::string _lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline bool _all_hex(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

inline std::uint64_t parse_seed(const std::string& text) {
    const std::string cleaned = _lower(_trim(text));
    if (cleaned.empty()) throw std::invalid_argument("parse_seed: empty");
    if (cleaned.rfind("0x", 0) == 0) {
        const std::string h = cleaned.substr(2);
        if (h.empty() || !_all_hex(h)) throw std::invalid_argument("parse_seed: bad hex");
        std::size_t idx = 0;
        std::uint64_t val = std::stoull(h, &idx, 16);
        if (idx != h.size()) throw std::invalid_argument("parse_seed: bad hex");
        return val;
    }
    {
        std::size_t idx = 0;
        try {
            std::uint64_t val = std::stoull(cleaned, &idx, 10);
            if (idx == cleaned.size()) return val;
        } catch (...) {
        }
    }
    {
        std::size_t idx = 0;
        try {
            std::uint64_t val = std::stoull(cleaned, &idx, 16);
            if (idx == cleaned.size()) return val;
        } catch (...) {
        }
    }
    throw std::invalid_argument("parse_seed: bad seed");
}

inline std::uint64_t parseSeed(const std::string& text) { return parse_seed(text); }

struct CoverageResult {
    int samples = 0;
    int exact = 0;
    int ambiguous = 0;
    int missing = 0;
    double fraction = 0.0;
};

inline CoverageResult coverage(const std::vector<Plate>& plates, double width, double height, int samples = 90) {
    CoverageResult r;
    r.samples = samples * samples;
    int exact = 0, ambiguous = 0, missing = 0;
    for (int iy = 0; iy < samples; ++iy) {
        const double y = (static_cast<double>(iy) + 0.5) * height / static_cast<double>(samples);
        for (int ix = 0; ix < samples; ++ix) {
            const double x = (static_cast<double>(ix) + 0.5) * width / static_cast<double>(samples);
            int hits = 0;
            for (const Plate& plate : plates) {
                for (const auto& cell : plate.cells) {
                    if (point_in_polygon(x, y, cell)) ++hits;
                }
            }
            if (hits == 1) ++exact;
            else if (hits > 1) ++ambiguous;
            else ++missing;
        }
    }
    r.exact = exact;
    r.ambiguous = ambiguous;
    r.missing = missing;
    r.fraction = (r.samples > 0) ? (static_cast<double>(exact) / static_cast<double>(r.samples)) : 0.0;
    return r;
}

inline std::string build_tectonics_svg(std::uint64_t seed, const std::vector<Plate>& plates,
                                       double width, double height, const std::string& algorithm = "") {
    std::string title = "Riftfall — tectonics, " + seed_hex(seed);
    if (!algorithm.empty()) title += ", " + algorithm;
    std::vector<std::string> chunks;
    chunks.push_back(header(width, height, title, static_cast<long long>(seed), algorithm));
    for (const Plate& plate : plates) {
        chunks.push_back(plate_group(plate));
    }
    chunks.push_back(footer());
    std::string out;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        if (i) out += "\n";
        out += chunks[i];
    }
    return out;
}

inline std::string buildTectonicsSvg(std::uint64_t seed, const std::vector<Plate>& plates,
                                     double width, double height, const std::string& algorithm = "") {
    return build_tectonics_svg(seed, plates, width, height, algorithm);
}

struct GeoJsonMapsResult {
    std::size_t plates = 0;
    std::size_t platePoles = 0;
    std::size_t relief = 0;
    std::size_t coast = 0;
    std::size_t water = 0;
    bool hasRelief = false;
};

inline GeoJsonMapsResult write_geojson_maps(const std::filesystem::path& maps_dir,
                                            const std::vector<Plate>& plates,
                                            const std::vector<Isoband>* bands,
                                            const std::vector<std::vector<std::pair<double, double>>>& coast,
                                            const std::vector<Lake>& lakes,
                                            const std::vector<RiverChain>& rivers,
                                            const PlanetParams& params,
                                            double width, double height) {
    std::filesystem::create_directories(maps_dir);
    const int nx = params.grid[0];
    const int ny = params.grid[1];
    const double total_area = width * height;

    std::vector<PlateView> views;
    views.reserve(plates.size());
    for (const Plate& p : plates) {
        PlateView v;
        v.plate_id = p.plate_id;
        v.crust = p.crust;
        v.pole_lat = p.pole_lat;
        v.pole_lon = p.pole_lon;
        v.omega_deg_my = p.omega_deg_my;
        v.radius_deg = p.radius_deg;
        v.mean_height_m = p.mean_height_m;
        v.area_value = p.area();
        v.outline = p.outline;
        v.cells = p.cells;
        views.push_back(std::move(v));
    }

    GeoJsonMapsResult result;
    result.plates = write_collection((maps_dir / "plates.geojson").string(),
                                             plates_collection(views, total_area));
    result.platePoles = write_collection((maps_dir / "plate-poles.geojson").string(),
                                                 plate_poles_collection(views));

    if (bands != nullptr && !bands->empty()) {
        std::vector<std::string> colors;
        colors.reserve(bands->size());
        for (const Isoband& b : *bands) colors.push_back(band_color(b.low));
        result.relief = write_collection((maps_dir / "relief.geojson").string(),
                                                 relief_collection(*bands, colors));
        result.hasRelief = true;
    }

    result.coast = write_collection((maps_dir / "coast.geojson").string(),
                                             coast_collection(coast));

    std::vector<std::vector<std::vector<std::pair<double, double>>>> land_polygons;
    if (bands != nullptr) {
        for (const Isoband& b : *bands) {
            if (std::fabs(b.low) < 1e-9) {
                for (const auto& poly : b.polygons) land_polygons.push_back(poly);
            }
        }
    }

    std::vector<std::vector<Point>> river_chains;
    river_chains.reserve(rivers.size());
    for (const RiverChain& chain : rivers) {
        std::vector<Point> pts;
        pts.reserve(chain.size());
        for (const Cell& c : chain) {
            pts.emplace_back(static_cast<double>(c.first), static_cast<double>(c.second));
        }
        river_chains.push_back(std::move(pts));
    }
    const auto rivers_geo = river_lines(river_chains, nx, ny, width, height, params.river_simplify_deg);

    std::vector<LakeView> lake_views;
    lake_views.reserve(lakes.size());
    for (const Lake& lk : lakes) {
        LakeView lv;
        lv.cx = lk.center.first;
        lv.cy = lk.center.second;
        lv.area_cells = lk.area_cells;
        lv.level = lk.level;
        lake_views.push_back(lv);
    }

    result.water = write_collection((maps_dir / "water.geojson").string(),
                                            water_collection(land_polygons, lake_views, rivers_geo, nx, ny, width, height));
    return result;
}

inline GeoJsonMapsResult writeGeojsonMaps(const std::filesystem::path& maps_dir,
                                         const std::vector<Plate>& plates,
                                         const std::vector<Isoband>* bands,
                                         const std::vector<std::vector<std::pair<double, double>>>& coast,
                                         const std::vector<Lake>& lakes,
                                         const std::vector<RiverChain>& rivers,
                                         const PlanetParams& params,
                                         double width, double height) {
    return write_geojson_maps(maps_dir, plates, bands, coast, lakes, rivers, params, width, height);
}

inline std::pair<std::string, JsonValue> build_relief_svg(std::uint64_t seed,
                                                          const std::vector<Plate>& plates,
                                                          const std::vector<std::vector<double>>& field,
                                                          double width, double height,
                                                          const std::string& algorithm,
                                                          const PlanetParams& params,
                                                          const std::vector<Isoband>* bands = nullptr) {
    (void)plates;
    const int nx = params.grid[0];
    const int ny = params.grid[1];
    double low = field[0][0];
    double high = field[0][0];
    for (const auto& row : field) {
        for (double v : row) {
            low = std::min(low, v);
            high = std::max(high, v);
        }
    }
    const auto levels = band_levels(params.band_range_low_m, params.band_range_high_m, params.band_step_m);

    const std::string title = "Riftfall — relief, " + seed_hex(seed) + ", " + algorithm;
    std::vector<std::string> chunks;
    chunks.push_back(header(width, height, title, static_cast<long long>(seed), algorithm));

    std::size_t bands_count = 0;
    std::size_t rect_count = 0;
    std::size_t polygons_total = 0;

    if (params.band_geometry == "rectangles") {
        const auto res = bands_from_cells(field, nx, ny, levels);
        bands_count = res.bands.size();
        rect_count = res.rect_count;
        for (const Band& b : res.bands) {
            std::vector<std::tuple<double,double,double,double>> rects;
            rects.reserve(b.rects.size());
            for (const BandRect& r : b.rects) rects.emplace_back(r.x0, r.y0, r.x1, r.y1);
            const std::string g = band_group(b.low, b.high, rects, width / static_cast<double>(nx), height / static_cast<double>(ny));
            if (!g.empty()) chunks.push_back(g);
        }
    } else {
        std::vector<Isoband> bs;
        if (bands != nullptr && !bands->empty()) {
            bs = *bands;
        } else {
            bs = build_bands(field, nx, ny, levels, width, height,
                                       params.band_tolerance_deg, params.band_grid_step);
        }
        bands_count = bs.size();
        for (const Isoband& b : bs) {
            polygons_total += b.polygons.size();
            const std::string g = band_polygons_group(b.low, b.high, b.polygons);
            if (!g.empty()) chunks.push_back(g);
        }
    }
    chunks.push_back(footer());

    std::string svg;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        if (i) svg += "\n";
        svg += chunks[i];
    }

    JsonObject info;
    info.push_back({"fieldMinM", JsonValue(py_round(low, 1))});
    info.push_back({"fieldMaxM", JsonValue(py_round(high, 1))});
    info.push_back({"bands", JsonValue(static_cast<int>(bands_count))});
    info.push_back({"rectangles", JsonValue(static_cast<int>(rect_count))});
    info.push_back({"polygons", JsonValue(static_cast<int>(polygons_total))});
    JsonArray grid;
    grid.push_back(JsonValue(nx));
    grid.push_back(JsonValue(ny));
    info.push_back({"grid", JsonValue(std::move(grid))});
    info.push_back({"bandStepM", JsonValue(params.band_step_m)});
    info.push_back({"bandGeometry", JsonValue(params.band_geometry)});
    info.push_back({"bandToleranceDeg", JsonValue(params.band_tolerance_deg)});
    info.push_back({"bandGridStep", JsonValue(params.band_grid_step)});

    return {svg, JsonValue(std::move(info))};
}

inline std::pair<std::string, JsonValue> buildReliefSvg(std::uint64_t seed,
                                                       const std::vector<Plate>& plates,
                                                       const std::vector<std::vector<double>>& field,
                                                       double width, double height,
                                                       const std::string& algorithm,
                                                       const PlanetParams& params,
                                                       const std::vector<Isoband>* bands = nullptr) {
    return build_relief_svg(seed, plates, field, width, height, algorithm, params, bands);
}

struct WaterSvgResult {
    std::string svg;
    JsonValue info;
    std::vector<Lake> lakes;
    std::vector<RiverChain> rivers;
};

inline WaterSvgResult build_water_svg(std::uint64_t seed,
                                     const std::vector<Plate>& plates,
                                     const std::vector<std::vector<double>>& field,
                                     double width, double height,
                                     const std::string& algorithm,
                                     const PlanetParams& params) {
    (void)plates;
    const int nx = params.grid[0];
    const int ny = params.grid[1];
    const auto fill = priority_flood(field, nx, ny);

    int oi = 0, oj = 0;
    double ovalue = field[0][0];
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] < ovalue) {
                ovalue = field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
                oi = i;
                oj = j;
            }
        }
    }
    const double ocean_x = (static_cast<double>(oi) + 0.5) * width / static_cast<double>(nx);
    const double ocean_y = (static_cast<double>(oj) + 0.5) * height / static_cast<double>(ny);
    const double ocean_above = -ovalue;

    auto lakes = find_lakes(field, fill, nx, ny, 0.0, params.lake_depth_min_m, params.lake_depth_max_m);
    const int total_cells = nx * ny;
    const int min_lake_cells = std::max(2, total_cells / std::max(1, params.lake_min_area_divisor));
    std::vector<Lake> big_lakes;
    for (const Lake& lk : lakes) {
        if (lk.area_cells >= min_lake_cells) {
            if (static_cast<int>(big_lakes.size()) < params.max_lakes) big_lakes.push_back(lk);
        }
    }

    std::vector<double> cos_lat(static_cast<std::size_t>(ny));
    for (int j = 0; j < ny; ++j) {
        const double c = std::cos((90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny)) * (std::numbers::pi_v<double> / 180.0));
        cos_lat[static_cast<std::size_t>(j)] = std::max(c, 1e-6);
    }
    const double planet_area_km2 = 4.0 * std::numbers::pi_v<double> * (params.planet_radius_km * params.planet_radius_km);
    const double cell_area = planet_area_km2 / static_cast<double>(total_cells);

    const auto flow = flow_directions(field, fill, nx, ny, cos_lat);
    const auto& receiver = flow.first;
    const auto& area = flow.second;
    const auto rivers = trace_rivers(receiver, area, field, fill, nx, ny, cos_lat, cell_area,
                                    params.min_river_area_km2, params.river_width_coeff,
                                    params.river_depth_coeff, params.max_river_nodes);

    std::vector<std::string> chunks;
    chunks.push_back(header(width, height,
        "Riftfall — water, " + seed_hex(seed) + ", " + algorithm, static_cast<long long>(seed), algorithm));
    chunks.push_back(water_body("ocean", ocean_x, ocean_y, ocean_above));

    for (const Lake& lake : big_lakes) {
        const double cx = lake.center.first;
        const double cy = lake.center.second;
        const int ix = static_cast<int>(std::round(cx));
        const int iy = static_cast<int>(std::round(cy));
        double depth = lake.level;
        if (iy >= 0 && iy < ny && ix >= 0 && ix < nx) {
            depth = lake.level - field[static_cast<std::size_t>(iy)][static_cast<std::size_t>(ix)];
        }
        chunks.push_back(water_body("lake",
            (cx + 0.5) * width / static_cast<double>(nx),
            (cy + 0.5) * height / static_cast<double>(ny),
            std::max(depth, 0.1)));
    }

    const int max_rivers = params.max_rivers;
    for (std::size_t k = 0; k < rivers.size() && static_cast<int>(k) < max_rivers; ++k) {
        const RiverChain& chain = rivers[k];
        const double total_area = area[static_cast<std::size_t>(chain.back().second)][static_cast<std::size_t>(chain.back().first)] * cell_area;
        const double width_m = std::max(params.river_min_width_m, params.river_width_coeff * std::sqrt(std::max(total_area, 1.0)));
        const double depth_m = std::max(params.river_min_depth_m, params.river_depth_coeff * std::pow(width_m, params.river_depth_exponent));
        std::vector<std::pair<double, double>> nodes;
        nodes.reserve(chain.size());
        for (const Cell& c : chain) nodes.emplace_back(static_cast<double>(c.first), static_cast<double>(c.second));
        const std::string rp = river_path(nodes, width_m, depth_m, width / static_cast<double>(nx), height / static_cast<double>(ny));
        if (!rp.empty()) chunks.push_back(rp);
    }

    chunks.push_back(footer());
    std::string svg;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        if (i) svg += "\n";
        svg += chunks[i];
    }

    JsonObject ocean;
    ocean.push_back({"seedX", JsonValue(py_round(ocean_x, 3))});
    ocean.push_back({"seedY", JsonValue(py_round(ocean_y, 3))});
    ocean.push_back({"heightAboveGroundM", JsonValue(py_round(ocean_above, 1))});
    JsonObject info;
    info.push_back({"ocean", JsonValue(std::move(ocean))});
    info.push_back({"lakes", JsonValue(static_cast<int>(big_lakes.size()))});
    info.push_back({"lakesTotal", JsonValue(static_cast<int>(lakes.size()))});
    info.push_back({"rivers", JsonValue(static_cast<int>(rivers.size()))});
    info.push_back({"largestLakeCells", JsonValue(lakes.empty() ? 0 : lakes[0].area_cells)});

    WaterSvgResult res;
    res.svg = std::move(svg);
    res.info = JsonValue(std::move(info));
    res.lakes = std::move(big_lakes);
    res.rivers = std::move(rivers);
    return res;
}

inline WaterSvgResult buildWaterSvg(std::uint64_t seed,
                                   const std::vector<Plate>& plates,
                                   const std::vector<std::vector<double>>& field,
                                   double width, double height,
                                   const std::string& algorithm,
                                   const PlanetParams& params) {
    return build_water_svg(seed, plates, field, width, height, algorithm, params);
}

inline JsonValue polar_profile(const std::vector<std::vector<double>>& field, int nx, int ny,
                              double limit_deg, int rings = 10, int sectors = 48) {
    const double depth = 90.0 - limit_deg;
    auto sample = [&](double lat, double lon) -> double {
        int col = static_cast<int>(std::round((lon + 180.0) / 360.0 * static_cast<double>(nx)));
        col = ((col % nx) + nx) % nx;
        int row = static_cast<int>(std::round((90.0 - lat) / 180.0 * static_cast<double>(ny)));
        row = std::max(0, std::min(ny, row));
        return field[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
    };

    JsonObject profiles;
    for (const std::pair<const char*, double>& ns : {std::make_pair("north", 1.0), std::make_pair("south", -1.0)}) {
        JsonArray rings_out;
        for (int ring = 0; ring < rings; ++ring) {
            const double radius = depth * (1.0 - static_cast<double>(ring) / static_cast<double>(std::max(1, rings - 1)));
            const double lat = ns.second * (90.0 - radius);
            JsonArray heights;
            for (int sector = 0; sector < sectors; ++sector) {
                const double lon = -180.0 + (static_cast<double>(sector) + 0.5) * 360.0 / static_cast<double>(sectors);
                heights.push_back(JsonValue(py_round(sample(lat, lon), 1)));
            }
            JsonObject ro;
            ro.push_back({"lat", JsonValue(py_round(lat, 3))});
            ro.push_back({"heightsM", JsonValue(std::move(heights))});
            rings_out.push_back(JsonValue(std::move(ro)));
        }
        profiles.push_back({ns.first, JsonValue(std::move(rings_out))});
    }
    return JsonValue(std::move(profiles));
}

inline JsonValue polarProfile(const std::vector<std::vector<double>>& field, int nx, int ny,
                             double limit_deg, int rings = 10, int sectors = 48) {
    return polar_profile(field, nx, ny, limit_deg, rings, sectors);
}

} // namespace riftfall::sgm::gen
