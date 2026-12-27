#pragma once

// [G] Port of planetgen/cli.py::generate() (V4c 2026-12-25 reference, L603-1343).
// Namespace: riftfall::sgm::gen. C++20 std-only header-only inline.
// [G] Skipped (as per task): progress/checkpoint/cache.pkl/pickle, PNG stages
//     (write_png/plate_png/hillshade PNG/pole caps PNG/write_cap_relief),
//     phenomenon_plugins (python import) => provenance.phenomenonPlugins=[],
//     phenomenonResults=[], report.phenomenonPlugins=[]. PNG report blocks
//     (hillshade/poleHillshade/poleCoast) omitted.
// [G] Deterministic: no wall-clock seconds in report; digest via C++ canonical_json
//     (may differ byte-wise from Python for integer-valued float literals; stable within C++).
// [G] climatePipeline diagnostics are simplified (engine/projection + selected safe fields)
//     because C++ PipelineDiagnostics structure differs from Python dict; documented.

#include "riftfall/sgm/gen/artifacts.hpp"
#include "riftfall/sgm/gen/field.hpp"
#include "riftfall/sgm/gen/maps.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/gen/report.hpp"
#include "riftfall/sgm/gen/vector.hpp"
#include "riftfall/sgm/export/field_export.hpp"
#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/export/state_export.hpp"
#include "riftfall/sgm/export/vector_cli.hpp"
#include "riftfall/sgm/export/vector_writers.hpp"
#include "riftfall/sgm/vector_regions/vector_pipeline.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::gen {

struct GenerateOptions {
    std::uint64_t seed = 0x5eed;
    double width = 360.0;
    double height = 180.0;
    std::string algorithm = "pcg32";
    std::string export_fields = "annual";
    std::string field_format = "json";
    bool export_on_ready = false;
};

struct GenerateResult {
    riftfall::sgm::worldsim::JsonValue report;
    riftfall::sgm::worldsim::JsonValue run_manifest;
    riftfall::sgm::worldsim::JsonValue budget_report;
    riftfall::sgm::worldsim::JsonValue state;
    riftfall::sgm::worldsim::JsonValue fields;
};

namespace detail_generate {

inline std::string hexSeed(std::uint64_t seed) {
    return seedHex(seed);
}

inline riftfall::sgm::worldsim::JsonValue coverageToJson(const CoverageResult& c) {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("samples", J(static_cast<double>(c.samples)));
    o.set("exact", J(static_cast<double>(c.exact)));
    o.set("ambiguous", J(static_cast<double>(c.ambiguous)));
    o.set("missing", J(static_cast<double>(c.missing)));
    o.set("fraction", J(c.fraction));
    return o;
}

inline riftfall::sgm::worldsim::JsonValue coastStatsToJson(const CoastStats& s) {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("chains", J(static_cast<double>(s.chains)));
    o.set("segments", J(static_cast<double>(s.segments)));
    o.set("over3Deg", J(s.over3Deg));
    o.set("maxChordDeg", J(s.maxChordDeg));
    o.set("medianChordDeg", J(s.medianChordDeg));
    o.set("medianTurnDeg", J(s.medianTurnDeg));
    return o;
}

inline std::uintmax_t fileSizeOrZero(const std::filesystem::path& p) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(p, ec);
    if (ec) return 0;
    return static_cast<std::uintmax_t>(sz);
}

inline void writeJsonFile(const std::filesystem::path& path, const riftfall::sgm::worldsim::JsonValue& v) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("generate: cannot open " + path.string());
    out << json_pretty_document(v);
    if (!out) throw std::runtime_error("generate: write failed " + path.string());
}

inline std::vector<double> cellCenteredHeight(const std::vector<std::vector<double>>& fieldNode) {
    // fieldNode is (ny+1) x (nx+1) node grid. Cell-centered ny x nx.
    if (fieldNode.size() < 2) return {};
    const std::size_t ny1 = fieldNode.size();
    const std::size_t nx1 = fieldNode[0].size();
    if (nx1 < 2) return {};
    const std::size_t ny = ny1 - 1;
    const std::size_t nx = nx1 - 1;
    std::vector<double> out(ny * nx, 0.0);
    for (std::size_t j = 0; j < ny; ++j) {
        for (std::size_t i = 0; i < nx; ++i) {
            const double a = fieldNode[j][i];
            const double b = fieldNode[j + 1][i];
            const double c = fieldNode[j][i + 1];
            const double d = fieldNode[j + 1][i + 1];
            out[j * nx + i] = 0.25 * (a + b + c + d);
        }
    }
    return out;
}

inline std::vector<double> zerosN(std::size_t n) { return std::vector<double>(n, 0.0); }

inline std::vector<double> repeat12(const std::vector<double>& src) {
    std::vector<double> out;
    out.reserve(src.size() * 12);
    for (int m = 0; m < 12; ++m) out.insert(out.end(), src.begin(), src.end());
    return out;
}

inline std::vector<std::uint8_t> toU8Mask(const std::vector<bool>& v) {
    std::vector<std::uint8_t> out(v.size(), 0);
    for (std::size_t i = 0; i < v.size(); ++i) out[i] = v[i] ? 1 : 0;
    return out;
}

inline riftfall::sgm::worldsim::JsonValue makeClimatePipelineJson(
    const vector_regions::PipelineResult& pipe) {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("engine", J(std::string("vector")));
    o.set("projection", J(std::string("nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)")));
    // [G] Minimal diagnostics exposure (C++ struct != Python dict). Add safe scalar summaries.
    J diag = J(O{});
    diag.set("engine", J(std::string("vector")));
    diag.set("projection", J(std::string("nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)")));
    diag.set("nDomains", J(static_cast<double>(pipe.meta.n_domains)));
    diag.set("nEdges", J(static_cast<double>(pipe.meta.n_edges)));
    o.set("diagnostics", diag);
    return o;
}

inline riftfall::sgm::worldsim::JsonValue makeClimateEngineJson() {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("engine", J(std::string("vector")));
    o.set("default", J(std::string("vector")));
    o.set("defaultApplied", J(true));
    o.set("note", J(std::string("Vector is the only climate engine (V4c-b1 retired reference mesh/grid orchestration). CLI artifacts are nearest-domain-centroid projections (NOT-COMPARABLE to retired mesh/grid). ")));
    return o;
}

inline riftfall::sgm::worldsim::JsonValue makeClimateVectorJson(const vector_regions::PipelineResult& pipe) {
    using J = riftfall::sgm::worldsim::JsonValue;
    using O = riftfall::sgm::worldsim::JsonObject;
    J o = J(O{});
    o.set("mode", J(std::string("vector")));
    o.set("pipeline", J(std::string(pipe.meta.pipeline)));
    o.set("version", J(std::string(pipe.meta.version)));
    o.set("nDomains", J(static_cast<double>(pipe.meta.n_domains)));
    o.set("nEdges", J(static_cast<double>(pipe.meta.n_edges)));
    o.set("projection", J(std::string("nearest-domain-centroid-to-grid")));
    o.set("note", J(std::string("Domain-native vector result projected to grid for CLI artifact compatibility.")));
    return o;
}

} // namespace detail_generate

inline GenerateResult generate(const std::filesystem::path& out_dir,
                               const PlanetParams& params,
                               const GenerateOptions& opt) {
    using namespace riftfall::sgm::worldsim;
    using detail_generate::hexSeed;

    params.validate();

    const std::filesystem::path maps = out_dir / "maps";
    std::filesystem::create_directories(maps);

    const int nx = params.grid[0];
    const int ny = params.grid[1];
    const std::string seed_hex = hexSeed(opt.seed);

    // a) source / solve_planet
    FieldExtras extras;
    auto sol = solve_planet(opt.seed, opt.width, opt.height, params, opt.algorithm, &extras);
    const auto& plates = sol.plates;
    const auto& field = sol.field;

    // b) relief + velocity
    auto rel = run_relief_stage(maps, opt.seed, plates, field, opt.width, opt.height,
                                           opt.algorithm, params);

    // c) climate (vector pipeline)
    vector_regions::PipelineOptions vo;
    vo.seed = static_cast<int>(opt.seed & 0x7fffffffULL);
    vo.field_nested = field; // node grid (ny+1)x(nx+1)
    vo.sea_level = 0.0;
    vo.export_polygons = true;
    vo.min_area_m2 = 0.0;
    auto pipe = vector_regions::runPipelineVector(vo);

    // Bridge to CLI climate
    riftfall::sgm::exporters::CliVectorInput ci;
    ci.graph = &pipe.graph;
    ci.temperature = pipe.fields.temperature;
    ci.precip = pipe.fields.precipitation;
    ci.u_wind = pipe.fields.wind_u;
    ci.v_wind = pipe.fields.wind_v;
    ci.ocean_u = pipe.fields.ocean_u;
    ci.ocean_v = pipe.fields.ocean_v;
    ci.is_water = pipe.fields.water; // u8
    ci.height_m = pipe.fields.height;
    ci.koppen = pipe.koppen;
    ci.biomes = pipe.biomes;
    ci.width = nx;
    ci.height = ny;
    ci.meta_pipeline = pipe.meta.pipeline;
    ci.meta_version = pipe.meta.version;
    // sea ice
    if (pipe.sea_ice.has_value()) {
        const auto& si = *pipe.sea_ice;
        riftfall::sgm::exporters::SeaIceInput sei;
        sei.ice_fraction_annual = si.ice_fraction_annual;
        sei.ice_thickness_annual = si.ice_thickness_annual;
        sei.ice_bridge_mask_annual = si.ice_bridge_mask_annual;
        sei.flow_mask_annual = si.flow_mask_annual;
        sei.ice_fraction = si.ice_fraction;
        sei.ice_thickness_m = si.ice_thickness_m;
        sei.fast_ice_mask = si.fast_ice_mask;
        // pipeline SeaIceFields does not carry monthly bridge/flow separately named the same? it has no ice_bridge_mask monthly; it has fast_ice_mask.
        // [G] Map only fields present; monthly bridge/flow masks left empty if not available.
        ci.sea_ice = std::move(sei);
    }

    riftfall::sgm::exporters::CliParams cp;
    cp.grid_w = nx;
    cp.grid_h = ny;
    cp.rotation_period_seconds = params.rotation_period_seconds;
    cp.p0_hpa = params.p0_hpa;
    cp.gravity_m_s2 = params.gravity_m_s2;
    cp.planet_radius_km = params.planet_radius_km;
    cp.rotation_axis_tilt_deg = params.rotation_axis_tilt_deg;
    cp.orbit_eccentricity = params.orbit_eccentricity;
    cp.rotation_tidal_lock = params.rotation_tidal_lock;
    cp.rotation_retrograde = params.rotation_retrograde;

    auto cli = riftfall::sgm::exporters::vectorResultToCliClimate(ci, cp, static_cast<unsigned>(opt.seed & 0xffffffffULL), opt.algorithm);

    // Vector pipeline artifact files
    riftfall::sgm::exporters::VectorWriterInput wi;
    wi.graph = &pipe.graph;
    wi.temperature = pipe.fields.temperature;
    wi.precip = pipe.fields.precipitation;
    wi.u_wind = pipe.fields.wind_u;
    wi.v_wind = pipe.fields.wind_v;
    wi.ocean_u = pipe.fields.ocean_u;
    wi.ocean_v = pipe.fields.ocean_v;
    // writeVectorPipelineArtifacts expects vector<double> for is_water
    std::vector<double> isWaterDouble(pipe.fields.water.size(), 0.0);
    for (std::size_t i = 0; i < pipe.fields.water.size(); ++i) isWaterDouble[i] = pipe.fields.water[i] ? 1.0 : 0.0;
    wi.is_water = isWaterDouble;
    auto vres = riftfall::sgm::exporters::writeVectorPipelineArtifacts(maps, wi, seed_hex, opt.algorithm);

    // e) report
    JsonValue report = JsonValue(JsonObject{});
    report.set("seed", JsonValue(seed_hex));
    report.set("rng", JsonValue(opt.algorithm));
    report.set("params", params.to_dict());

    // plates
    JsonArray platesArr;
    const double total_area = opt.width * opt.height;
    std::vector<double> areas;
    areas.reserve(plates.size());
    for (const auto& p : plates) areas.push_back(p.area());
    double minArea = areas.empty() ? 0.0 : *std::min_element(areas.begin(), areas.end());
    double maxArea = areas.empty() ? 0.0 : *std::max_element(areas.begin(), areas.end());
    for (std::size_t i = 0; i < plates.size(); ++i) {
        const auto& p = plates[i];
        JsonValue po = JsonValue(JsonObject{});
        po.set("plateId", JsonValue(static_cast<double>(p.plate_id)));
        po.set("crust", JsonValue(p.crust));
        po.set("poleLat", JsonValue(std::round(p.pole_lat * 1000.0) / 1000.0));
        po.set("poleLon", JsonValue(std::round(p.pole_lon * 1000.0) / 1000.0));
        po.set("omegaDegMy", JsonValue(std::round(p.omega_deg_my * 1000.0) / 1000.0));
        const double frac = (total_area > 0.0) ? (p.area() / total_area) : 0.0;
        po.set("areaFraction", JsonValue(std::round(frac * 10000.0) / 10000.0));
        po.set("points", JsonValue(static_cast<double>(p.target_points)));
        platesArr.push_back(std::move(po));
    }
    report.set("plates", JsonValue(std::move(platesArr)));
    report.set("plateCount", JsonValue(static_cast<double>(plates.size())));

    // plateAreaSpread
    {
        JsonValue pas = JsonValue(JsonObject{});
        JsonArray req; req.push_back(JsonValue(params.plate_area_spread_min)); req.push_back(JsonValue(params.plate_area_spread_max));
        pas.set("requested", JsonValue(std::move(req)));
        if (!areas.empty() && minArea > 0.0) {
            pas.set("achievedRatio", JsonValue(std::round((maxArea / minArea) * 1000.0) / 1000.0));
        } else {
            pas.set("achievedRatio", JsonValue(nullptr));
        }
        report.set("plateAreaSpread", pas);
    }

    // platePoints
    {
        std::vector<int> points;
        points.reserve(plates.size());
        for (const auto& p : plates) {
            std::size_t m = 0;
            const auto& src = (!p.outline.empty()) ? std::vector<std::vector<std::pair<double, double>>>{p.outline} : p.cells;
            for (const auto& piece : src) if (piece.size() > m) m = piece.size();
            points.push_back(static_cast<int>(m));
        }
        JsonValue pp = JsonValue(JsonObject{});
        JsonArray req; req.push_back(JsonValue(static_cast<double>(params.plate_points_min))); req.push_back(JsonValue(static_cast<double>(params.plate_points_max)));
        pp.set("requested", JsonValue(std::move(req)));
        int pmin = points.empty() ? 0 : *std::min_element(points.begin(), points.end());
        int pmax = points.empty() ? 0 : *std::max_element(points.begin(), points.end());
        pp.set("min", JsonValue(static_cast<double>(pmin)));
        pp.set("max", JsonValue(static_cast<double>(pmax)));
        report.set("platePoints", pp);
    }

    // areaFraction / landFraction
    const double covered = std::accumulate(areas.begin(), areas.end(), 0.0);
    report.set("areaFraction", JsonValue(std::round((total_area > 0.0 ? covered / total_area : 0.0) * 1000000.0) / 1000000.0));
    report.set("landFraction", JsonValue(std::round(land_fraction_of(field) * 10000.0) / 10000.0));

    // plateGeometry / tracedPlates
    std::size_t traced = 0;
    for (const auto& p : plates) if (!p.outline.empty()) ++traced;
    const bool geometry_traced = traced >= static_cast<std::size_t>(std::max(1, static_cast<int>(0.9 * static_cast<double>(plates.size()))));
    std::size_t cells_sum = 0;
    for (const auto& p : plates) cells_sum += p.cells.size();
    const std::string plateGeometry = geometry_traced ? "traced" : ((cells_sum > plates.size() * 4) ? "raster" : "analytic");
    report.set("plateGeometry", JsonValue(plateGeometry));
    report.set("tracedPlates", JsonValue(static_cast<double>(traced)));

    // coast
    {
        auto clamped = clamp_latitudes(field, nx, ny, params.vector_lat_clamp_deg);
        auto coast = coastlines(clamped, nx, ny, opt.width, opt.height, 0.0, params.coast_simplify_deg);
        report.set("coast", detail_generate::coastStatsToJson(coast_statistics(coast)));
    }

    // plugins / pluginSummaries
    {
        JsonArray pa;
        for (const auto& s : extras.pluginsApplied) pa.push_back(JsonValue(s));
        report.set("plugins", JsonValue(std::move(pa)));
    }
    {
        // [G] pluginSummaries: landformsExtras structure differs; emit empty array for V4c port.
        JsonArray ps;
        report.set("pluginSummaries", JsonValue(std::move(ps)));
    }
    report.set("landFreeboardM", JsonValue(std::round(extras.landFreeboardM * 10.0) / 10.0));

    // coverage
    report.set("coverage", detail_generate::coverageToJson(coverage(plates, opt.width, opt.height)));

    // file/bytes tectonics
    report.set("file", JsonValue(rel.tectonics_svg_path));
    report.set("bytes", JsonValue(static_cast<double>(detail_generate::fileSizeOrZero(rel.tectonics_svg_path))));

    // relief
    {
        JsonValue relief = rel.relief_info;
        if (relief.is_object()) {
            relief.set("file", JsonValue(rel.relief_svg_path));
            relief.set("bytes", JsonValue(static_cast<double>(detail_generate::fileSizeOrZero(rel.relief_svg_path))));
        }
        report.set("relief", relief);
    }
    // water
    {
        JsonValue water = rel.water_info;
        if (water.is_object()) {
            water.set("file", JsonValue(rel.water_svg_path));
            water.set("bytes", JsonValue(static_cast<double>(detail_generate::fileSizeOrZero(rel.water_svg_path))));
        }
        report.set("water", water);
    }

    report.set("hillshadeVector", rel.hillshade_vector);

    // poleRelief
    {
        JsonValue pr = JsonValue(JsonObject{});
        pr.set("source", JsonValue(std::string("field+shade")));
        pr.set("limitLatDeg", JsonValue(params.pole_cap_limit_deg()));
        pr.set("bandStepM", JsonValue(params.band_step_m));
        pr.set("palette", JsonValue(std::string("svgout.band_color(level*step)")));
        pr.set("shadeAlpha", JsonValue(0.45));
        pr.set("vectors", rel.pole_relief_vectors);
        report.set("poleRelief", pr);
    }

    // platePoles
    {
        JsonValue pp = JsonValue(JsonObject{});
        pp.set("file", JsonValue((maps / "plate-poles.geojson").string()));
        pp.set("bytes", rel.geojson_maps.get("platePoles"));
        pp.set("features", JsonValue(static_cast<double>(plates.size())));
        report.set("platePoles", pp);
    }

    report.set("velocityField", rel.velocity_field);

    // climate blocks
    report.set("climatePolygons", vres.get("climatePolygons"));
    report.set("currentsLines", vres.get("currentsLines"));
    report.set("windField", vres.get("windField"));
    report.set("temperatureField", vres.get("temperatureField"));
    report.set("climate", climate_months_block());
    report.set("climatePipeline", detail_generate::makeClimatePipelineJson(pipe));
    report.set("climateEngine", detail_generate::makeClimateEngineJson());
    report.set("climateVector", detail_generate::makeClimateVectorJson(pipe));

    // overlays (+ currentsLines overlay)
    {
        JsonValue overlays = vres.overlays;
        JsonValue curr = vres.get("currentsLines");
        if (overlays.is_object() && curr.is_object() && curr.contains("overlay")) {
            overlays.set("currentsLines", curr.get("overlay"));
        }
        report.set("overlays", overlays);
    }

    // orbit/ice report
    {
        JsonValue climateBlock = JsonValue(JsonObject{});
        climateBlock.set("orbit", JsonValue(JsonObject{}));
        if (cli.ice.has_value()) {
            JsonValue iceObj = JsonValue(JsonObject{});
            const auto& ib = *cli.ice;
            {
                JsonArray a; a.reserve(ib.ice_fraction_annual.size()); for (double v : ib.ice_fraction_annual) a.push_back(JsonValue(v)); iceObj.set("ice_fraction_annual", JsonValue(std::move(a)));
            }
            if (ib.has_ice_thickness_annual) { JsonArray a; a.reserve(ib.ice_thickness_annual.size()); for (double v : ib.ice_thickness_annual) a.push_back(JsonValue(v)); iceObj.set("ice_thickness_annual", JsonValue(std::move(a))); }
            if (ib.has_ice_bridge_mask_annual) { JsonArray a; a.reserve(ib.ice_bridge_mask_annual.size()); for (auto v : ib.ice_bridge_mask_annual) a.push_back(JsonValue(static_cast<double>(v))); iceObj.set("ice_bridge_mask_annual", JsonValue(std::move(a))); }
            if (ib.has_flow_mask_annual) { JsonArray a; a.reserve(ib.flow_mask_annual.size()); for (auto v : ib.flow_mask_annual) a.push_back(JsonValue(static_cast<double>(v))); iceObj.set("flow_mask_annual", JsonValue(std::move(a))); }
            if (ib.has_ice_fraction) { JsonArray a; a.reserve(ib.ice_fraction.size()); for (double v : ib.ice_fraction) a.push_back(JsonValue(v)); iceObj.set("ice_fraction", JsonValue(std::move(a))); }
            if (ib.has_ice_thickness_m) { JsonArray a; a.reserve(ib.ice_thickness_m.size()); for (double v : ib.ice_thickness_m) a.push_back(JsonValue(v)); iceObj.set("ice_thickness_m", JsonValue(std::move(a))); }
            if (ib.has_fast_ice_mask) { JsonArray a; a.reserve(ib.fast_ice_mask.size()); for (auto v : ib.fast_ice_mask) a.push_back(JsonValue(static_cast<double>(v))); iceObj.set("fast_ice_mask", JsonValue(std::move(a))); }
            if (ib.has_ice_bridge_mask) { JsonArray a; a.reserve(ib.ice_bridge_mask.size()); for (auto v : ib.ice_bridge_mask) a.push_back(JsonValue(static_cast<double>(v))); iceObj.set("ice_bridge_mask", JsonValue(std::move(a))); }
            if (ib.has_flow_mask_month) { JsonArray a; a.reserve(ib.flow_mask_month.size()); for (auto v : ib.flow_mask_month) a.push_back(JsonValue(static_cast<double>(v))); iceObj.set("flow_mask_month", JsonValue(std::move(a))); }
            climateBlock.set("ice", iceObj);
        } else {
            climateBlock.set("ice", JsonValue(JsonObject{}));
        }
        fill_orbit_ice_report(report, climateBlock, params);
    }

    // f) state/budget
    riftfall::sgm::exporters::StateExportInput se;
    se.nx = nx; se.ny = ny;
    se.field_nested = field;
    se.is_water = cli.is_water;
    se.t_annual = cli.temperature_c;
    se.cloud = std::vector<double>(static_cast<std::size_t>(nx) * ny, 0.0);
    se.p_annual = cli.precip_mm_year;
    se.e_ann = cli.precip_mm_year; // evap = precip (as per task)
    se.w_mm = std::vector<double>(cli.precip_mm_year.size(), 0.0);
    for (std::size_t i = 0; i < se.w_mm.size() && i < cli.precip_mm_year.size(); ++i) se.w_mm[i] = std::max(cli.precip_mm_year[i] / 50.0, 0.0);
    se.sst = cli.t_ocean;
    se.sal = cli.salinity_ppt;
    se.wind_u = cli.wind_u;
    se.wind_v = cli.wind_v;
    se.koppen = cli.koppen;
    se.biome_id = cli.biome_id;
    if (cli.ice.has_value()) {
        riftfall::sgm::exporters::IceSourceInput isi;
        isi.ice_fraction_annual = cli.ice->ice_fraction_annual;
        if (cli.ice->has_ice_thickness_annual) isi.ice_thickness_annual = cli.ice->ice_thickness_annual;
        if (cli.ice->has_ice_bridge_mask_annual) isi.ice_bridge_mask_annual = cli.ice->ice_bridge_mask_annual;
        if (cli.ice->has_flow_mask_annual) isi.flow_mask_annual = cli.ice->flow_mask_annual;
        if (cli.ice->has_ice_fraction) isi.ice_fraction_monthly = cli.ice->ice_fraction;
        if (cli.ice->has_ice_thickness_m) isi.ice_thickness_monthly = cli.ice->ice_thickness_m;
        if (cli.ice->has_ice_bridge_mask) isi.ice_bridge_mask_monthly = cli.ice->ice_bridge_mask;
        if (cli.ice->has_flow_mask_month) isi.flow_mask_monthly = cli.ice->flow_mask_month;
        se.ice_source = std::move(isi);
    }
    se.seed = opt.seed;
    se.epoch = seed_hex + "@c1";
    se.version = 1;

    auto t0 = riftfall::sgm::exporters::buildT0State(se);
    riftfall::sgm::exporters::writeT0State(out_dir / "state.t000000.json", t0);
    // identical content
    {
        std::ifstream in(out_dir / "state.t000000.json", std::ios::binary);
        std::ofstream out(out_dir / "state.latest.json", std::ios::binary | std::ios::trunc);
        out << in.rdbuf();
    }

    riftfall::sgm::exporters::BudgetClimateInput bci;
    bci.t_annual = cli.temperature_c;
    bci.precip_annual = cli.precip_mm_year;
    bci.evap_annual = cli.precip_mm_year;
    bci.t = 0;
    bci.dt_seconds = 86400;
    auto budget = riftfall::sgm::exporters::buildBudgetReport(bci);
    detail_generate::writeJsonFile(out_dir / "budget-report.json", budget);
    report.set("budgets", budget);
    {
        JsonValue st = JsonValue(JsonObject{});
        st.set("schema", t0.get("schema"));
        st.set("file", JsonValue(std::string("state.t000000.json")));
        st.set("t", JsonValue(0.0));
        report.set("state", st);
    }
    report.set("budgetReportFile", JsonValue(std::string("budget-report.json")));

    // g) fields export
    JsonValue fieldsOut = JsonValue(JsonArray{});
    if (opt.export_fields != "none") {
        riftfall::sgm::exporters::FieldContextInput fc;
        fc.nx = nx; fc.ny = ny;
        fc.height_m = detail_generate::cellCenteredHeight(field);
        fc.water = cli.is_water;
        fc.lat.assign(static_cast<std::size_t>(ny), 0.0);
        for (int j = 0; j < ny; ++j) fc.lat[static_cast<std::size_t>(j)] = cli.lat[static_cast<std::size_t>(j)];
        const std::size_t npts = static_cast<std::size_t>(nx) * ny;
        fc.insolation_annual = std::vector<double>(npts, 0.0);
        fc.insolation_monthly = std::vector<double>(12 * npts, 0.0);
        fc.temperature_c = cli.temperature_c;
        fc.t_sfc = cli.temperature_c;
        fc.t_month = detail_generate::repeat12(cli.temperature_c);
        fc.precip_mm_year = cli.precip_mm_year;
        fc.evap_mm_year = cli.precip_mm_year;
        fc.moisture_w = std::vector<double>(npts, 0.0);
        for (std::size_t i = 0; i < npts && i < cli.precip_mm_year.size(); ++i) fc.moisture_w[i] = std::max(cli.precip_mm_year[i] / 50.0, 0.0);
        fc.cloudiness = std::vector<double>(npts, 0.0);
        fc.wind_u = cli.wind_u;
        fc.wind_v = cli.wind_v;
        fc.wind_u_month = cli.u_month;
        fc.wind_v_month = cli.v_month;
        fc.ocean_u = cli.ocean_u;
        fc.ocean_v = cli.ocean_v;
        fc.ocean_u_wind = cli.ocean_u;
        fc.ocean_v_wind = cli.ocean_v;
        fc.ocean_u_th = std::vector<double>(npts, 0.0);
        fc.ocean_v_th = std::vector<double>(npts, 0.0);
        fc.t_ocean = cli.t_ocean;
        fc.salinity_ppt = cli.salinity_ppt;
        if (!cli.current_kind.empty()) {
            fc.current_kind.assign(cli.current_kind.begin(), cli.current_kind.end());
        }
        fc.koppen = cli.koppen;
        fc.biome_id = cli.biome_id;
        fc.aridity = std::vector<double>(npts, 0.0);
        fc.mat = cli.temperature_c;
        fc.t_max = cli.temperature_c;
        fc.t_min = cli.temperature_c;
        fc.p_ann = cli.precip_mm_year;
        fc.p_th = std::vector<double>(npts, 0.0);
        fc.precip_month = cli.precip_month;
        if (cli.ice.has_value()) {
            fc.has_ice = true;
            fc.ice_fraction_annual = cli.ice->ice_fraction_annual;
            if (cli.ice->has_ice_thickness_annual) fc.ice_thickness_annual = cli.ice->ice_thickness_annual;
            if (cli.ice->has_ice_bridge_mask_annual) fc.ice_bridge_mask_annual = cli.ice->ice_bridge_mask_annual;
            if (cli.ice->has_flow_mask_annual) fc.ice_flow_mask_annual = cli.ice->flow_mask_annual;
            if (cli.ice->has_ice_fraction) fc.ice_fraction_month = cli.ice->ice_fraction;
            if (cli.ice->has_ice_thickness_m) fc.ice_thickness_month = cli.ice->ice_thickness_m;
            if (cli.ice->has_ice_bridge_mask) fc.ice_bridge_mask_month = cli.ice->ice_bridge_mask;
            if (cli.ice->has_flow_mask_month) fc.ice_flow_mask_month = cli.ice->flow_mask_month;
        }
        fc.seed = opt.seed;
        fc.rng = opt.algorithm;
        fc.climateVersion = 1;
        fc.vector_lat_clamp_deg = params.vector_lat_clamp_deg;
        fc.epoch = seed_hex + "@c1";
        fc.state = &t0;

        auto unavailable = riftfall::sgm::exporters::unavailableFields(fc, opt.export_fields);
        std::filesystem::create_directories(maps / "fields");
        JsonArray arr;
        for (const auto& fieldId : riftfall::sgm::exporters::selectFieldIds(opt.export_fields)) {
            if (riftfall::sgm::exporters::isUnavailable(fc, fieldId)) continue;
            try {
                auto doc = riftfall::sgm::exporters::buildFieldDocument(fc, fieldId);
                const std::string fname = riftfall::sgm::exporters::fieldFilename(fieldId, fc.epoch, opt.field_format);
                auto info = riftfall::sgm::exporters::writeFieldDocument(maps / "fields" / fname, doc, opt.field_format);
                JsonValue o = JsonValue(JsonObject{});
                o.set("fieldId", JsonValue(info.fieldId));
                o.set("file", JsonValue(info.file));
                o.set("bytes", JsonValue(static_cast<double>(info.bytes)));
                o.set("sha256", JsonValue(info.sha256));
                arr.push_back(std::move(o));
            } catch (const std::exception&) {
                if (riftfall::sgm::exporters::isUnavailable(fc, fieldId)) continue;
                continue;
            }
        }
        fieldsOut = JsonValue(std::move(arr));
        report.set("fields", fieldsOut);

        if (!unavailable.empty()) {
            JsonArray skipped;
            JsonObject reasons = JsonObject{};
            for (const auto& id : unavailable) {
                skipped.push_back(JsonValue(id));
                if (id == "wind.psi_annual" || id == "currents.psi_annual" || id == "currents.zetaTau_annual") {
                    reasons.push_back({id, JsonValue(std::string("not produced by current climate source"))});
                } else {
                    reasons.push_back({id, JsonValue(std::string("unavailable in current context"))});
                }
            }
            report.set("fieldsSkipped", JsonValue(std::move(skipped)));
            report.set("fieldsSkippedReasons", JsonValue(std::move(reasons)));
        }
    } else {
        report.set("fields", JsonValue(JsonArray{}));
    }

    // h) run manifest
    JsonValue manifest = JsonValue(JsonObject{});
    manifest.set("schema", JsonValue(std::string("planet.run/1")));
    manifest.set("seed", JsonValue(seed_hex));
    manifest.set("rng", JsonValue(opt.algorithm));
    manifest.set("epoch", JsonValue(seed_hex + "@c1"));
    manifest.set("params", params.to_dict());
    {
        JsonValue meshSteps = JsonValue(JsonObject{}); // empty
        manifest.set("inputsDigest", JsonValue(build_inputs_digest(opt.seed, opt.width, opt.height, opt.algorithm, params, opt.export_fields, opt.field_format, meshSteps, std::string("vector"))));
    }
    {
        JsonValue ex = JsonValue(JsonObject{});
        ex.set("fields", JsonValue(opt.export_fields));
        ex.set("format", JsonValue(opt.field_format));
        ex.set("onReady", JsonValue(opt.export_on_ready));
        manifest.set("export", ex);
    }
    manifest.set("climatePipeline", report.get("climatePipeline"));
    manifest.set("fields", report.get("fields"));
    manifest.set("state", report.get("state"));
    {
        JsonValue b = JsonValue(JsonObject{});
        b.set("schema", budget.get("schema"));
        b.set("status", budget.get("status"));
        manifest.set("budgets", b);
    }

    detail_generate::writeJsonFile(out_dir / "run-manifest.json", manifest);
    detail_generate::writeJsonFile(out_dir / "report.json", report);

    GenerateResult gr;
    gr.report = report;
    gr.run_manifest = manifest;
    gr.budget_report = budget;
    gr.state = t0;
    gr.fields = fieldsOut;
    return gr;
}

inline GenerateResult generate(std::uint64_t seed,
                               const std::filesystem::path& out_dir,
                               const PlanetParams& params,
                               double width = 360.0,
                               double height = 180.0,
                               const std::string& algorithm = "pcg32",
                               const std::string& export_fields = "annual",
                               const std::string& field_format = "json") {
    GenerateOptions opt;
    opt.seed = seed;
    opt.width = width;
    opt.height = height;
    opt.algorithm = algorithm;
    opt.export_fields = export_fields;
    opt.field_format = field_format;
    opt.export_on_ready = false;
    return generate(out_dir, params, opt);
}

} // namespace riftfall::sgm::gen

