#pragma once

// vector_regions/vector_pipeline.hpp
// PORT of planetgen/vector_regions/vector_pipeline.py (VEC-V4b-3a, additive).
// Header-only, std-only, no spherely. Namespace riftfall::sgm::vector_regions.
//
// Orchestrates the existing vector domain stages into one deterministic pipeline.
// Additive bridge for V4b-3b ownership switching. Does NOT replace or modify
// mesh/legacy pipelines and MUST NOT be wired as CLI default.
//
// [G] Numeric results may differ from Python where C++ geometry/aggregation
//     helpers (spherely-free) differ slightly; determinism is bitwise within
//     the C++ implementation and structure/provenance/diagnostics keys match.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/ebalance.hpp"
#include "riftfall/sgm/climate/ice.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_aggregation.hpp"
#include "riftfall/sgm/vector_regions/domain_climate.hpp"
#include "riftfall/sgm/vector_regions/domain_energy.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/domain_moisture.hpp"
#include "riftfall/sgm/vector_regions/domain_ocean.hpp"
#include "riftfall/sgm/vector_regions/domain_transport.hpp"
#include "riftfall/sgm/vector_regions/domain_wind.hpp"
#include "riftfall/sgm/vector_regions/relief_builder.hpp"
#include "riftfall/sgm/vector_regions/vector_export.hpp"

namespace riftfall::sgm::vector_regions {

inline constexpr const char* kPipelineName = "vector-climate-pipeline";
inline constexpr const char* kPipelineVersion = "v4b-3a";
inline constexpr const char* kPipelineStrategy = "relief-anchored";
inline constexpr const char* kNotComparable =
    "NOT-COMPARABLE to legacy/mesh climate outputs: different domain graph, "
    "different operators, and this orchestrator uses documented vector-stage "
    "defaults/proxies where mesh pipeline inputs are unavailable.";

inline const std::map<std::string, std::string>& stageMap() {
    static const std::map<std::string, std::string> k = {
        {"field_inputs", "planetgen.vector_regions.vector_pipeline:run_pipeline_vector"},
        {"relief_graph", "planetgen.vector_regions.relief_builder:build_relief_domain_graph"},
        {"transport_enrich", "planetgen.vector_regions.transport:enrich_boundary_edges"},
        {"aggregation", "planetgen.vector_regions.domain_aggregation:sample_inputs_to_domains"},
        {"energy", "planetgen.vector_regions.domain_energy:energy_balance_domains/run_energy_transport"},
        {"wind", "planetgen.vector_regions.domain_wind:thermal_wind_domains"},
        {"ocean", "planetgen.vector_regions.domain_ocean:ocean_circulation_domains"},
        {"moisture", "planetgen.vector_regions.domain_moisture:moisture_budget_domains"},
        {"water_transport", "planetgen.vector_regions.domain_transport:run_water_transport"},
        {"classify", "planetgen.vector_regions.domain_climate:classify_domains"},
        {"export", "planetgen.vector_regions.vector_export:export_climate_polygons"},
    };
    return k;
}

struct PipelineOptions {
    int seed = 0;
    int width = 0;   // 0 = infer from field
    int height = 0;  // 0 = infer from field
    std::vector<std::vector<double>> field_nested; // ny x nx (or node grid)
    std::vector<double> field_flat;                 // row-major ny*nx when nested empty
    std::vector<std::vector<std::uint8_t>> water_mask_nested;
    std::vector<std::uint8_t> water_mask_flat;
    bool has_water_mask = false;
    double sea_level = 0.0;
    std::optional<int> steps;
    std::optional<int> steps_energy;
    std::optional<int> steps_moisture;
    std::optional<int> steps_ocean;
    std::optional<int> steps_water;
    std::optional<double> dt_seconds;
    bool export_polygons = true;
    double min_area_m2 = 0.0;
    std::vector<double> temperature_domain;   // per-domain optional
    std::vector<double> precipitation_domain; // per-domain optional
    std::vector<double> u_wind_domain;        // per-domain optional
    std::vector<double> v_wind_domain;        // per-domain optional
    const DomainGraph* graph = nullptr;       // prebuilt (not owned)
};

struct SeaIceDiagnostics {
    bool enabled = false;
    bool has_result = false;
    std::string fallback;
    std::string note;
    int n_domains = 0;
    double ice_fraction_annual_min = 0.0;
    double ice_fraction_annual_max = 0.0;
    double ice_fraction_annual_mean = 0.0;
    int ice_fraction_annual_size = 0;
    std::string error;
};

struct PipelineDiagnostics {
    std::map<std::string, double> energy_transport;
    std::string energy_error;
    std::string energy_fallback;
    std::map<std::string, double> water;
    std::string water_error;
    std::string water_fallback;
    std::map<std::string, double> moisture;
    std::string moisture_error;
    std::string moisture_fallback;
    std::map<std::string, double> ocean;
    std::string ocean_error;
    std::string ocean_fallback;
    std::map<std::string, double> wind;
    std::string wind_solver;
    std::string wind_temperature_source;
    std::string wind_error;
    std::string wind_fallback;
    SeaIceDiagnostics sea_ice;
    bool export_enabled = false;
    bool export_ok = false;
    std::optional<std::size_t> export_feature_count;
    std::string export_error;
    std::optional<double> cfl_energy;
    std::optional<double> cfl_moisture;
    std::optional<double> cfl_water_transport;
    std::optional<int> cfl_n_sub_moisture;
    std::optional<int> cfl_n_sub_water;
    std::optional<int> cfl_n_sub_energy;
    double mass_residual_top = 0.0;
    int missing_land = 0;
    int land_domain_count = 0;
    double domain_area_sum_m2 = 0.0;
    double sphere_area_m2 = 0.0;
    double area_rel_error = 0.0;
    bool area_passes_1e_3 = false;
    std::vector<std::string> notes;
};

struct PipelineFields {
    std::vector<double> height;
    std::vector<std::uint8_t> water;     // 0/1
    std::vector<bool> is_water;
    std::vector<double> temperature;
    std::vector<double> wind_u;
    std::vector<double> wind_v;
    std::vector<double> ocean_u;
    std::vector<double> ocean_v;
    std::vector<double> moisture;
    std::vector<double> precipitation;
    std::vector<double> sea_ice_fraction;
};

struct PipelineProvenance {
    std::string pipeline = kPipelineName;
    std::string version = kPipelineVersion;
    int seed = 0;
    std::string strategy = kPipelineStrategy;
    std::string builder_strategy = kPipelineStrategy;
    std::map<std::string, std::string> inputs_meta;
    std::map<std::string, std::string> defaults;
    std::map<std::string, std::string> stage_map;
    std::map<std::string, std::string> graph_meta;
    std::map<std::string, double> coverage;
    bool temperature_proxy_used = false;
    bool wind_proxy_used = false;
    bool precip_proxy_used = false;
};

struct PipelineMeta {
    std::string pipeline = kPipelineName;
    std::string version = kPipelineVersion;
    int seed = 0;
    std::string not_comparable = kNotComparable;
    std::map<std::string, std::string> stage_map;
    int n_domains = 0;
    int n_edges = 0;
    int shape_ny = 0;
    int shape_nx = 0;
};

struct PipelineConfig {
    int seed = 0;
    int width = 0;
    int height = 0;
    double sea_level = 0.0;
    double dt_seconds = 0.0;
    int steps_energy = 0;
    int steps_moisture = 0;
    int steps_ocean = 0;
    int steps_water = 0;
};

struct StagePresence {
    bool aggregation = false;
    bool energy = false;
    bool energy_transport = false;
    bool wind = false;
    bool ocean = false;
    bool sea_ice = false;
    bool moisture = false;
    bool water_transport = false;
    bool classify = false;
};

struct PipelineResult {
    PipelineFields fields;
    std::map<int, int> koppen;
    std::map<int, int> biomes;
    std::optional<ClimateVectorExport> polygons;
    PipelineProvenance provenance;
    PipelineDiagnostics diagnostics;
    PipelineMeta meta;
    DomainGraph graph;
    std::optional<climate::ice::SeaIceFields> sea_ice;
    StagePresence stages;
    PipelineConfig config;
};

namespace detail_pipeline {

inline void requireFiniteArray(const std::vector<double>& v, const char* name) {
    for (double x : v) {
        if (!std::isfinite(x)) throw std::invalid_argument(std::string(name) + " contains NaN/inf");
    }
}

inline std::vector<std::vector<double>> toNested(const std::vector<double>& flat, int ny, int nx) {
    if (ny < 0 || nx < 0 || flat.size() != static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx)) {
        throw std::invalid_argument("flat field size != ny*nx");
    }
    std::vector<std::vector<double>> out(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = flat[static_cast<std::size_t>(j * nx + i)];
    return out;
}

inline std::vector<std::vector<std::uint8_t>> toNestedMask(const std::vector<std::uint8_t>& flat, int ny, int nx) {
    if (ny < 0 || nx < 0 || flat.size() != static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx)) {
        throw std::invalid_argument("flat water mask size != ny*nx");
    }
    std::vector<std::vector<std::uint8_t>> out(static_cast<std::size_t>(ny), std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            out[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = flat[static_cast<std::size_t>(j * nx + i)];
    return out;
}

struct ResolvedField {
    std::vector<std::vector<double>> height;
    std::vector<std::vector<std::uint8_t>> water;
    int ny = 0;
    int nx = 0;
    std::map<std::string, std::string> meta;
};

inline ResolvedField resolveField(const PipelineOptions& opt) {
    ResolvedField rf;
    rf.meta["sea_level"] = std::to_string(static_cast<double>(opt.sea_level));
    std::vector<std::vector<double>> arr = opt.field_nested;
    if (arr.empty()) {
        if (opt.field_flat.empty()) throw std::invalid_argument("height field is required (field/height_grid/inputs.height_m)");
        if (opt.height <= 0 || opt.width <= 0) throw std::invalid_argument("flat field requires width/height");
        arr = toNested(opt.field_flat, opt.height, opt.width);
    }
    if (arr.empty() || arr[0].empty()) throw std::invalid_argument("field/height must be 2D, got empty shape");
    const int ny = static_cast<int>(arr.size());
    const int nx = static_cast<int>(arr[0].size());
    for (const auto& row : arr) if (static_cast<int>(row.size()) != nx) throw std::invalid_argument("field/height: ragged rows");
    if (ny < 2 || nx < 2) throw std::invalid_argument("field/height must have shape (ny>=2, nx>=2), got (" + std::to_string(ny) + "," + std::to_string(nx) + ")");
    if (opt.width != 0 && opt.height != 0) {
        if (opt.width == nx && opt.height == ny) { rf.meta["width_height"] = "matches_shape"; }
        else if (opt.width == ny && opt.height == nx) { rf.meta["width_height_swapped"] = "true"; rf.meta["width_height"] = "swapped_array_authoritative"; }
        else { throw std::invalid_argument("width/height (" + std::to_string(opt.width) + "," + std::to_string(opt.height) + ") do not match field shape (ny=" + std::to_string(ny) + ",nx=" + std::to_string(nx) + ")"); }
    } else if (opt.width != 0 || opt.height != 0) { rf.meta["width_height_partial"] = "true"; }
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) if (!std::isfinite(arr[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)])) throw std::invalid_argument("height contains NaN/inf");

    std::vector<std::vector<std::uint8_t>> water;
    if (opt.has_water_mask) {
        if (!opt.water_mask_nested.empty()) water = opt.water_mask_nested;
        else if (!opt.water_mask_flat.empty()) water = toNestedMask(opt.water_mask_flat, ny, nx);
        else water.assign(static_cast<std::size_t>(ny), std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
        if (static_cast<int>(water.size()) != ny) throw std::invalid_argument("water shape must match height shape");
        for (auto& row : water) { if (static_cast<int>(row.size()) != nx) throw std::invalid_argument("water shape must match height shape"); for (auto& v : row) v = v ? 1 : 0; }
        rf.meta["water_source"] = "provided";
    } else {
        water.assign(static_cast<std::size_t>(ny), std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
        for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) water[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = (arr[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= opt.sea_level) ? 1 : 0;
        rf.meta["water_source"] = "derived_from_height_le_sea_level";
    }
    rf.height = std::move(arr); rf.water = std::move(water); rf.ny = ny; rf.nx = nx;
    rf.meta["shape_ny"] = std::to_string(ny); rf.meta["shape_nx"] = std::to_string(nx);
    return rf;
}

inline double finiteOr(double v, double fb) { return std::isfinite(v) ? v : fb; }


inline double vpHaversineM(double lon1_deg, double lat1_deg, double lon2_deg, double lat2_deg, double radius_m) {
    const double kDegToRad = 3.14159265358979323846 / 180.0;
    const double p1 = lat1_deg * kDegToRad;
    const double p2 = lat2_deg * kDegToRad;
    const double dphi = (lat2_deg - lat1_deg) * kDegToRad;
    const double dl = (lon2_deg - lon1_deg) * kDegToRad;
    const double a = std::sin(dphi * 0.5) * std::sin(dphi * 0.5) + std::cos(p1) * std::cos(p2) * std::sin(dl * 0.5) * std::sin(dl * 0.5);
    return 2.0 * radius_m * std::asin(std::min(1.0, std::sqrt(a)));
}

inline double vpNormalAzimuthDeg(double lon1, double lat1, double lon2, double lat2) {
    const double kDegToRad = 3.14159265358979323846 / 180.0;
    const double kRadToDeg = 180.0 / 3.14159265358979323846;
    const double phi1 = lat1 * kDegToRad;
    const double phi2 = lat2 * kDegToRad;
    const double dlam = (lon2 - lon1) * kDegToRad;
    const double x = std::sin(dlam) * std::cos(phi2);
    const double y = std::cos(phi1) * std::sin(phi2) - std::sin(phi1) * std::cos(phi2) * std::cos(dlam);
    double az = std::atan2(x, y) * kRadToDeg;
    az = std::fmod(az + 360.0, 360.0);
    return az;
}

inline DomainGraph enrichBoundaryEdgesLocal(const DomainGraph& graph, bool recompute_shared = false) {
    DomainGraph g = graph;
    std::vector<BoundaryEdge> new_edges;
    new_edges.reserve(g.edges.size());
    for (const BoundaryEdge& ed : g.edges) {
        if (ed.a < 0 || ed.b < 0 || static_cast<std::size_t>(ed.a) >= g.domains.size() || static_cast<std::size_t>(ed.b) >= g.domains.size()) {
            throw std::invalid_argument("enrich_boundary_edges: edge index out of range");
        }
        const Domain& a = g.domains[static_cast<std::size_t>(ed.a)];
        const Domain& b = g.domains[static_cast<std::size_t>(ed.b)];
        std::optional<double> normal = ed.normal_azimuth_deg_a_to_b;
        if (!normal.has_value()) normal = vpNormalAzimuthDeg(a.centroid_lon, a.centroid_lat, b.centroid_lon, b.centroid_lat);
        double shared = ed.shared_length_m;
        if (recompute_shared || !(std::isfinite(shared) && shared > 0.0)) {
            // keep existing if compute not available; fall back to haversine length as minimal
            shared = (std::isfinite(ed.shared_length_m) && ed.shared_length_m > 0.0) ? ed.shared_length_m : 0.0;
        }
        double length = ed.length_m;
        if (!(std::isfinite(length) && length > 0.0)) {
            length = vpHaversineM(a.centroid_lon, a.centroid_lat, b.centroid_lon, b.centroid_lat, g.radius_m);
            if (!(std::isfinite(length) && length > 0.0)) length = shared > 1.0 ? shared : 1.0;
        }
        BoundaryEdge out = ed;
        out.length_m = length;
        out.shared_length_m = shared;
        out.normal_azimuth_deg_a_to_b = normal;
        new_edges.push_back(std::move(out));
    }
    g.edges = std::move(new_edges);
    return g;
}
} // namespace detail_pipeline

inline PipelineResult runPipelineVector(const PipelineOptions& options) {
    using detail_pipeline::finiteOr;

    const int seed = options.seed;
    const double dt = options.dt_seconds.has_value() ? *options.dt_seconds : (6.0 * 3600.0);
    if (!(dt > 0.0) || !std::isfinite(dt)) {
        throw std::invalid_argument("dt_seconds must be finite > 0, got " + std::to_string(options.dt_seconds.has_value() ? *options.dt_seconds : dt));
    }
    const int n_steps_energy = options.steps_energy.has_value() ? *options.steps_energy : (options.steps.has_value() ? *options.steps : 1);
    const int n_steps_moisture = options.steps_moisture.has_value() ? *options.steps_moisture : (options.steps.has_value() ? *options.steps : 1);
    const int n_steps_ocean = options.steps_ocean.has_value() ? *options.steps_ocean : (options.steps.has_value() ? *options.steps : 1);
    const int n_steps_water = options.steps_water.has_value() ? *options.steps_water : (options.steps.has_value() ? *options.steps : 1);
    if (n_steps_energy < 0) throw std::invalid_argument("steps_energy must be >= 0, got " + std::to_string(n_steps_energy));
    if (n_steps_moisture < 0) throw std::invalid_argument("steps_moisture must be >= 0, got " + std::to_string(n_steps_moisture));
    if (n_steps_ocean < 0) throw std::invalid_argument("steps_ocean must be >= 0, got " + std::to_string(n_steps_ocean));
    if (n_steps_water < 0) throw std::invalid_argument("steps_water must be >= 0, got " + std::to_string(n_steps_water));

    const detail_pipeline::ResolvedField rf = detail_pipeline::resolveField(options);
    const int ny = rf.ny;
    const int nx = rf.nx;

    PipelineResult out;
    out.config.seed = seed;
    out.config.width = nx;
    out.config.height = ny;
    out.config.sea_level = options.sea_level;
    out.config.dt_seconds = dt;
    out.config.steps_energy = n_steps_energy;
    out.config.steps_moisture = n_steps_moisture;
    out.config.steps_ocean = n_steps_ocean;
    out.config.steps_water = n_steps_water;

    out.provenance.seed = seed;
    out.provenance.inputs_meta = rf.meta;
    out.provenance.defaults["dt_seconds"] = std::to_string(dt);
    out.provenance.defaults["steps_energy"] = std::to_string(n_steps_energy);
    out.provenance.defaults["steps_moisture"] = std::to_string(n_steps_moisture);
    out.provenance.defaults["steps_ocean"] = std::to_string(n_steps_ocean);
    out.provenance.defaults["steps_water"] = std::to_string(n_steps_water);
    out.provenance.defaults["sea_level"] = std::to_string(options.sea_level);
    out.provenance.defaults["export"] = options.export_polygons ? "true" : "false";
    out.provenance.defaults["min_area_m2"] = std::to_string(options.min_area_m2);
    out.provenance.defaults["temperature_source"] = options.temperature_domain.empty() ? "proxy/domain_climate_or_aggregation" : "provided";
    out.provenance.defaults["precipitation_source"] = options.precipitation_domain.empty() ? "proxy/aggregation_or_zeros" : "provided";
    out.provenance.defaults["wind_source"] = (!options.u_wind_domain.empty() && !options.v_wind_domain.empty()) ? "provided_uv" : "derived_by_domain_wind_from_temperature";

    // Stage 1: relief graph
    DomainGraph graph;
    if (options.graph != nullptr) {
        graph = *options.graph;
    } else {
        ReliefBuildOptions rb;
        rb.nx = nx;
        rb.ny = ny;
        rb.sea_level = options.sea_level;
        rb.radius_m = EARTH_RADIUS_M;
        rb.min_area_m2 = options.min_area_m2;
        // build from nested field; convert water mask to double rows for overload
        std::vector<std::vector<double>> wm(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
        for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) wm[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = rf.water[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ? 1.0 : 0.0;
        graph = buildReliefDomainGraph(rf.height, wm, rb);
    }
    const int n = static_cast<int>(graph.domains.size());
    const int ne = static_cast<int>(graph.edges.size());
    if (n <= 0) throw std::invalid_argument("relief graph has no domains");

    out.provenance.graph_meta["strategy"] = graph.strategy;
    out.provenance.graph_meta["n_domains"] = std::to_string(n);
    out.provenance.graph_meta["n_edges"] = std::to_string(ne);
    out.provenance.graph_meta["radius_m"] = std::to_string(graph.radius_m);

    // Stage 2: enrich boundary edges
    graph = detail_pipeline::enrichBoundaryEdgesLocal(graph, false);

    // Stage 3: aggregation
    AggregationInputs aggIn;
    aggIn.height_m = climate::Raster::fromRows(rf.height);
    // water mask raster as 0/1
    std::vector<std::vector<double>> wmD(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) wmD[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = rf.water[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ? 1.0 : 0.0;
    aggIn.water_mask = climate::Raster::fromRows(wmD);
    if (!options.temperature_domain.empty()) {
        // per-domain temperature provided: skip raster aggregation for it
    }
    if (!options.precipitation_domain.empty()) {
        // per-domain precipitation provided
    }
    SampleOptions sopt; sopt.method = "area_weighted";
    DomainSampleMap agg = sampleInputsToDomains(graph, aggIn, sopt);
    out.stages.aggregation = true;

    std::vector<int> domainIds;
    domainIds.reserve(static_cast<std::size_t>(n));
    std::map<int, std::size_t> idToIdx;
    for (int i = 0; i < n; ++i) { domainIds.push_back(graph.domains[static_cast<std::size_t>(i)].id); idToIdx[graph.domains[static_cast<std::size_t>(i)].id] = static_cast<std::size_t>(i); }

    std::vector<double> heightDom(static_cast<std::size_t>(n), 0.0);
    std::vector<double> waterFrac(static_cast<std::size_t>(n), 0.0);
    std::vector<std::uint8_t> isWaterU8(static_cast<std::size_t>(n), 0);
    std::vector<bool> isWater(static_cast<std::size_t>(n), false);
    std::vector<double> tempDom(static_cast<std::size_t>(n), std::numeric_limits<double>::quiet_NaN());
    std::vector<double> precipDom(static_cast<std::size_t>(n), 0.0);

    for (const auto& kv : agg) {
        auto it = idToIdx.find(kv.first);
        if (it == idToIdx.end()) continue;
        const std::size_t i = it->second;
        const DomainSample& s = kv.second;
        if (s.height_mean.has_value()) heightDom[i] = *s.height_mean;
        if (s.water_fraction.has_value()) waterFrac[i] = *s.water_fraction;
        if (s.is_water.has_value()) { isWater[i] = *s.is_water; isWaterU8[i] = *s.is_water ? 1 : 0; }
        if (s.temperature_mean.has_value()) tempDom[i] = *s.temperature_mean;
        if (s.precipitation_mean.has_value()) precipDom[i] = *s.precipitation_mean;
    }
    // apply provided per-domain overrides
    if (options.temperature_domain.size() == static_cast<std::size_t>(n)) tempDom = options.temperature_domain;
    if (options.precipitation_domain.size() == static_cast<std::size_t>(n)) precipDom = options.precipitation_domain;

    std::vector<double> lons(static_cast<std::size_t>(n), 0.0), lats(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) { lons[static_cast<std::size_t>(i)] = graph.domains[static_cast<std::size_t>(i)].centroid_lon; lats[static_cast<std::size_t>(i)] = graph.domains[static_cast<std::size_t>(i)].centroid_lat; }

    bool tempProxyUsed = false;
    for (int i = 0; i < n; ++i) { if (!std::isfinite(tempDom[static_cast<std::size_t>(i)])) { tempProxyUsed = true; break; } }
    if (tempProxyUsed) {
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(tempDom[static_cast<std::size_t>(i)])) {
                const double lat = lats[static_cast<std::size_t>(i)];
                tempDom[static_cast<std::size_t>(i)] = 15.0 - 25.0 * (std::abs(lat) / 90.0) - 0.0065 * std::max(heightDom[static_cast<std::size_t>(i)], 0.0);
            }
        }
    }
    out.provenance.temperature_proxy_used = tempProxyUsed;

    // Stage 4: energy
    std::vector<double> T0 = tempDom;
    try {
        std::vector<double> annualFlux(static_cast<std::size_t>(n), 0.0);
        std::vector<double> alpha(static_cast<std::size_t>(n), 0.24);
        for (int i = 0; i < n; ++i) {
            const double latr = lats[static_cast<std::size_t>(i)] * 3.14159265358979323846 / 180.0;
            const double c = std::cos(latr);
            annualFlux[static_cast<std::size_t>(i)] = 240.0 * (0.5 + 0.5 * c * c) * (isWater[static_cast<std::size_t>(i)] ? 0.95 : 1.0);
            alpha[static_cast<std::size_t>(i)] = isWater[static_cast<std::size_t>(i)] ? 0.08 : 0.24;
        }
        EnergyBalanceDomainsOptions ebal;
        ebal.steps = std::max(1, n_steps_energy);
        ebal.dt_s = dt;
        T0 = energyBalanceDomains(graph, climate::ScalarOrField(annualFlux), climate::ScalarOrField(alpha), climate::ScalarOrMask(isWaterU8), ebal);
        out.stages.energy = true;
        if (static_cast<int>(T0.size()) != n) T0 = tempDom;

        TransportEnergyOptions te;
        te.steps = std::max(1, n_steps_energy);
        te.step.dt_seconds = dt;
        te.step.is_water = climate::ScalarOrMask(isWaterU8);
        TransportEnergyResult tr = transportEnergy(graph, T0, nullptr, te);
        out.stages.energy_transport = true;
        out.diagnostics.energy_transport["mass_residual"] = tr.mass_residual;
        out.diagnostics.energy_transport["energy_residual"] = tr.energy_residual;
        out.diagnostics.energy_transport["n_sub"] = static_cast<double>(tr.n_sub);
        out.diagnostics.energy_transport["dt_seconds"] = tr.dt_seconds;
        // cfl_max not stored directly on TransportEnergyResult; best-effort from history
        if (!tr.history.empty()) {
            const auto& last = tr.history.back();
            out.diagnostics.energy_transport["cfl_max"] = last.cfl_max;
            out.diagnostics.energy_transport["cfl_macro"] = last.cfl_macro;
            out.diagnostics.energy_transport["max_rate"] = last.max_rate;
            out.diagnostics.energy_transport["n_sub"] = static_cast<double>(last.n_sub);
            out.diagnostics.cfl_energy = last.cfl_max;
            out.diagnostics.cfl_n_sub_energy = last.n_sub;
        }
        if (static_cast<int>(tr.T.size()) == n) tempDom = tr.T;
    } catch (const std::exception& e) {
        out.diagnostics.energy_error = std::string(e.what());
        out.diagnostics.energy_fallback = "kept_proxy_temperature";
    }
    // Ensure energy cfl defaults present for diagnostics contract
    if (!out.diagnostics.energy_transport.count("mass_residual")) out.diagnostics.energy_transport["mass_residual"] = 0.0;
    if (!out.diagnostics.energy_transport.count("n_sub")) out.diagnostics.energy_transport["n_sub"] = 1.0;
    if (!out.diagnostics.cfl_energy.has_value()) {
        out.diagnostics.cfl_energy = 0.0;
        if (!out.diagnostics.energy_transport.count("cfl_max")) out.diagnostics.energy_transport["cfl_max"] = 0.0;
    }
    if (!out.diagnostics.cfl_n_sub_energy.has_value()) out.diagnostics.cfl_n_sub_energy = static_cast<int>(out.diagnostics.energy_transport.count("n_sub") ? out.diagnostics.energy_transport["n_sub"] : 1.0);

    // Stage 5: wind
    std::vector<double> uWind(static_cast<std::size_t>(n), 0.0);
    std::vector<double> vWind(static_cast<std::size_t>(n), 0.0);
    WindDomainsResult windRes;
    bool windOk = false;
    try {
        WindDomainsOptions wopt;
        wopt.t_sfc = tempDom;
        wopt.is_water = isWater;
        wopt.lat_deg = lats;
        wopt.lon_deg = lons;
        wopt.height_m = heightDom;
        windRes = thermalWindDomains(graph, wopt);
        out.stages.wind = true;
        windOk = true;
        out.diagnostics.wind["divergenceFinalMax"] = windRes.divergenceFinalMax;
        out.diagnostics.wind_solver = windRes.solver_method;
        out.diagnostics.wind_temperature_source = windRes.temperatureSource;
        if (options.u_wind_domain.empty() && windRes.u.size() == static_cast<std::size_t>(n)) uWind = windRes.u; else if (options.u_wind_domain.size() == static_cast<std::size_t>(n)) uWind = options.u_wind_domain;
        if (options.v_wind_domain.empty() && windRes.v.size() == static_cast<std::size_t>(n)) vWind = windRes.v; else if (options.v_wind_domain.size() == static_cast<std::size_t>(n)) vWind = options.v_wind_domain;
    } catch (const std::exception& e) {
        out.diagnostics.wind_error = std::string(e.what());
        out.diagnostics.wind_fallback = "zero_wind";
        if (options.u_wind_domain.size() == static_cast<std::size_t>(n)) uWind = options.u_wind_domain;
        if (options.v_wind_domain.size() == static_cast<std::size_t>(n)) vWind = options.v_wind_domain;
    }
    out.provenance.wind_proxy_used = (options.u_wind_domain.empty() || options.v_wind_domain.empty());

    // Stage 6: ocean
    OceanDomainsResult oceanRes;
    try {
        OceanDomainsOptions oopt;
        oopt.u_wind = &uWind;
        oopt.v_wind = &vWind;
        oopt.t_sfc = &tempDom;
        oopt.is_water = &isWaterU8;
        oopt.lat_deg = &lats;
        oopt.lon_deg = &lons;
        oopt.height_m = &heightDom;
        oopt.steps = std::max(1, n_steps_ocean);
        oopt.dt_seconds = dt;
        oceanRes = oceanCirculationDomains(graph, oopt);
        out.stages.ocean = true;
        out.diagnostics.ocean["speed_mean"] = oceanRes.diagnostics.speed_mean;
        out.diagnostics.ocean["divergence_after_max"] = oceanRes.diagnostics.divergence_after_max;
        out.diagnostics.ocean["divergence_before_max"] = oceanRes.diagnostics.divergence_before_max;
        out.diagnostics.ocean["flux_residual"] = oceanRes.diagnostics.flux_residual;
        out.diagnostics.ocean["mass_conservation"] = oceanRes.diagnostics.mass_conservation;
        out.diagnostics.ocean["n_ocean_domains"] = static_cast<double>(oceanRes.diagnostics.n_ocean_domains);
        out.diagnostics.ocean["speed_max"] = oceanRes.diagnostics.speed_max;
        out.diagnostics.ocean["sst_min"] = oceanRes.diagnostics.sst_min;
        out.diagnostics.ocean["sst_max"] = oceanRes.diagnostics.sst_max;
        if (oceanRes.t_ocean.size() == static_cast<std::size_t>(n)) {
            for (int i = 0; i < n; ++i) {
                if (isWater[static_cast<std::size_t>(i)]) {
                    tempDom[static_cast<std::size_t>(i)] = 0.7 * tempDom[static_cast<std::size_t>(i)] + 0.3 * oceanRes.t_ocean[static_cast<std::size_t>(i)];
                }
            }
        }
    } catch (const std::exception& e) {
        out.diagnostics.ocean_error = std::string(e.what());
        out.diagnostics.ocean_fallback = "no_ocean_transport";
    }

    // Stage 6b: sea-ice (V3b-5d hook) -- real domain sea-ice from SST proxy.
    // Normalization/provenance only (NOT physics): missing/wrong-shape/all-zero annual
    // -> no real sea-ice (fallback) so consumers keep honest proxy/unavailable path.
    out.stages.sea_ice = true;
    try {
        std::optional<climate::ice::SeaIceFields> candidate;
        if (n > 0) {
            SeaIceDomainsOptions siopt;
            siopt.t_sfc = &tempDom;
            siopt.is_water = &isWaterU8;
            candidate = seaIceFieldsDomains(graph, siopt);
        }
        if (!candidate.has_value()) {
            out.diagnostics.sea_ice.enabled = true;
            out.diagnostics.sea_ice.fallback = "no_sea_ice";
            out.diagnostics.sea_ice.n_domains = n;
            out.diagnostics.sea_ice.note = "no ice_fraction_annual";
            out.sea_ice.reset();
        } else {
            const auto& sia = candidate->ice_fraction_annual;
            if (static_cast<int>(sia.size()) != n) {
                out.diagnostics.sea_ice.enabled = true;
                out.diagnostics.sea_ice.fallback = "no_sea_ice";
                out.diagnostics.sea_ice.n_domains = n;
                out.diagnostics.sea_ice.note = "ice_fraction_annual_shape_mismatch";
                out.diagnostics.sea_ice.ice_fraction_annual_size = static_cast<int>(sia.size());
                out.sea_ice.reset();
            } else {
                bool nonFinite = false;
                for (double v : sia) { if (!std::isfinite(v)) { nonFinite = true; break; } }
                // all_zero check over water mask (or all if no water)
                std::vector<double> check;
                check.reserve(sia.size());
                bool anyWater = false;
                for (int i = 0; i < n; ++i) if (isWater[static_cast<std::size_t>(i)]) { anyWater = true; break; }
                if (anyWater) { for (int i = 0; i < n; ++i) if (isWater[static_cast<std::size_t>(i)]) check.push_back(sia[static_cast<std::size_t>(i)]); }
                else check = sia;
                bool allZero = !check.empty();
                double maxAbs = 0.0;
                for (double v : check) { if (!std::isfinite(v)) { allZero = false; break; } maxAbs = std::max(maxAbs, std::abs(v)); }
                if (allZero) allZero = (maxAbs <= 1e-9);
                if (nonFinite) {
                    out.diagnostics.sea_ice.enabled = true;
                    out.diagnostics.sea_ice.fallback = "no_sea_ice";
                    out.diagnostics.sea_ice.n_domains = n;
                    out.diagnostics.sea_ice.note = "ice_fraction_annual_non_finite";
                    out.sea_ice.reset();
                } else if (allZero) {
                    double mn = sia.empty() ? 0.0 : sia[0], mx = sia.empty() ? 0.0 : sia[0], sum = 0.0;
                    for (double v : sia) { mn = std::min(mn, v); mx = std::max(mx, v); sum += v; }
                    out.diagnostics.sea_ice.enabled = true;
                    out.diagnostics.sea_ice.fallback = "all_zero";
                    out.diagnostics.sea_ice.n_domains = n;
                    out.diagnostics.sea_ice.ice_fraction_annual_min = mn;
                    out.diagnostics.sea_ice.ice_fraction_annual_max = mx;
                    out.diagnostics.sea_ice.ice_fraction_annual_mean = sia.empty() ? 0.0 : (sum / static_cast<double>(sia.size()));
                    out.sea_ice.reset();
                } else {
                    double mn = sia.empty() ? 0.0 : sia[0], mx = sia.empty() ? 0.0 : sia[0], sum = 0.0;
                    for (double v : sia) { mn = std::min(mn, v); mx = std::max(mx, v); sum += v; }
                    out.diagnostics.sea_ice.enabled = true;
                    out.diagnostics.sea_ice.has_result = true;
                    out.diagnostics.sea_ice.n_domains = n;
                    out.diagnostics.sea_ice.ice_fraction_annual_min = mn;
                    out.diagnostics.sea_ice.ice_fraction_annual_max = mx;
                    out.diagnostics.sea_ice.ice_fraction_annual_mean = sia.empty() ? 0.0 : (sum / static_cast<double>(sia.size()));
                    out.sea_ice = *candidate;
                }
            }
        }
    } catch (const std::exception& e) {
        out.diagnostics.sea_ice.enabled = true;
        out.diagnostics.sea_ice.error = std::string(e.what());
        out.diagnostics.sea_ice.fallback = "no_sea_ice";
        out.sea_ice.reset();
    }

    // Stage 7: moisture
    MoistureBudgetResult moistRes;
    bool moistOk = false;
    try {
        MoistureBudgetOptions mopt;
        mopt.moisture0.assign(static_cast<std::size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) mopt.moisture0[static_cast<std::size_t>(i)] = std::max(precipDom[static_cast<std::size_t>(i)] / 50.0, 0.0);
        mopt.u = uWind;
        mopt.v = vWind;
        mopt.height_m = heightDom;
        mopt.temperature = tempDom;
        // is_water as vector<double> (>0.5 => water)
        mopt.is_water.assign(static_cast<std::size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) mopt.is_water[static_cast<std::size_t>(i)] = isWater[static_cast<std::size_t>(i)] ? 1.0 : 0.0;
        mopt.dt_seconds = dt;
        mopt.steps = std::max(1, n_steps_moisture);
        moistRes = moistureBudgetDomains(graph, mopt);
        out.stages.moisture = true;
        moistOk = true;
        out.diagnostics.moisture["mass_residual"] = moistRes.mass_residual;
        out.diagnostics.moisture["mass_residual_abs"] = moistRes.mass_residual_abs;
        out.diagnostics.moisture["mass_residual_rel"] = moistRes.mass_residual_rel;
        out.diagnostics.moisture["n_sub"] = static_cast<double>(moistRes.n_sub);
        out.diagnostics.moisture["cfl_max"] = moistRes.cfl_max;
        out.diagnostics.moisture["cfl_macro"] = moistRes.cfl_macro;
        out.diagnostics.moisture["water_mass_residual"] = moistRes.mass_residual;
        out.diagnostics.cfl_moisture = moistRes.cfl_max;
        out.diagnostics.cfl_n_sub_moisture = moistRes.n_sub;
        if (moistRes.precipitation_mm_year.size() == static_cast<std::size_t>(n)) precipDom = moistRes.precipitation_mm_year;
        else if (!moistRes.precip_month.empty() && moistRes.precip_month.size() == static_cast<std::size_t>(12) * static_cast<std::size_t>(n)) {
            std::vector<double> pm(static_cast<std::size_t>(n), 0.0);
            for (int m = 0; m < 12; ++m) for (int i = 0; i < n; ++i) pm[static_cast<std::size_t>(i)] += moistRes.precip_month[static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + static_cast<std::size_t>(i)];
            for (double& v : pm) v /= 12.0;
            precipDom = pm;
        }
    } catch (const std::exception& e) {
        out.diagnostics.moisture_error = std::string(e.what());
        out.diagnostics.moisture_fallback = "kept_aggregated_precip";
    }

    // Stage 8: water transport
    TransportWaterResult waterRes;
    bool waterOk = false;
    try {
        std::vector<double> edgeFlux;
        if (windOk && windRes.flux.size() == static_cast<std::size_t>(ne)) {
            edgeFlux = windRes.flux;
        } else {
            // derive from uv via transport velocity_to_flux
            climate::Vec3Field uvx(static_cast<std::size_t>(n), std::array<double, 3>{0.0, 0.0, 0.0});
            for (int i = 0; i < n; ++i) {
                const double latr = lats[static_cast<std::size_t>(i)] * 3.14159265358979323846 / 180.0;
                const double lonr = lons[static_cast<std::size_t>(i)] * 3.14159265358979323846 / 180.0;
                const double ue = uWind[static_cast<std::size_t>(i)];
                const double vn = vWind[static_cast<std::size_t>(i)];
                const double eastx = -std::sin(lonr);
                const double easty = std::cos(lonr);
                const double eastz = 0.0;
                const double northx = -std::sin(latr) * std::cos(lonr);
                const double northy = -std::sin(latr) * std::sin(lonr);
                const double northz = std::cos(latr);
                uvx[static_cast<std::size_t>(i)] = std::array<double, 3>{ue * eastx + vn * northx, ue * easty + vn * northy, ue * eastz + vn * northz};
            }
            edgeFlux = climate::velocityToFlux(toCellGraph(graph), uvx);
        }
        std::vector<double> w0(static_cast<std::size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) w0[static_cast<std::size_t>(i)] = std::max(precipDom[static_cast<std::size_t>(i)] / 100.0, 0.0);
        waterRes = transportWater(graph, w0, edgeFlux, dt, std::max(1, n_steps_water), TRANSPORT_CFL_LIMIT,
                                  nullptr, nullptr, nullptr, true, TRANSPORT_MAX_SUBSTEPS_DEFAULT,
                                  nullptr, &precipDom, nullptr, false);
        out.stages.water_transport = true;
        waterOk = true;
        out.diagnostics.water["mass_residual"] = waterRes.mass_residual;
        out.diagnostics.water["n_sub"] = static_cast<double>(waterRes.n_sub);
        // pull rich fields from last history step
        if (!waterRes.history.empty()) {
            const auto& last = waterRes.history.back();
            out.diagnostics.water["mass_residual"] = last.mass_residual;
            out.diagnostics.water["mass_residual_abs"] = last.mass_residual_abs;
            out.diagnostics.water["mass_residual_rel"] = last.mass_residual_rel;
            out.diagnostics.water["n_sub"] = static_cast<double>(last.n_sub);
            out.diagnostics.water["dt_sub"] = last.dt_sub;
            out.diagnostics.water["cfl_max"] = last.cfl_max;
            out.diagnostics.water["max_rate"] = last.max_rate;
            out.diagnostics.water["cfl_macro"] = last.cfl_macro;
            // negative_cells/clipped_negative not directly exposed; infer
            int neg = 0; int clipped = 0;
            for (double wv : last.w) { if (wv < -TRANSPORT_NEG_TOL) ++neg; }
            out.diagnostics.water["negative_cells"] = static_cast<double>(neg);
            out.diagnostics.water["clipped_negative"] = static_cast<double>(clipped);
            out.diagnostics.cfl_water_transport = last.cfl_max;
            out.diagnostics.cfl_n_sub_water = last.n_sub;
        } else {
            // compute cfl
            try {
                CflSubstepInfo cfl = cflSubstepCount(graph, edgeFlux, dt);
                out.diagnostics.water["cfl_max"] = cfl.cfl_max;
                out.diagnostics.water["cfl_macro"] = cfl.cfl_macro;
                out.diagnostics.water["max_rate"] = cfl.max_rate;
                out.diagnostics.water["dt_sub"] = cfl.dt_sub;
                out.diagnostics.water["n_sub"] = static_cast<double>(cfl.n_sub);
                out.diagnostics.cfl_water_transport = cfl.cfl_max;
                out.diagnostics.cfl_n_sub_water = cfl.n_sub;
            } catch (...) {}
        }
        if (!out.diagnostics.cfl_water_transport.has_value()) {
            try { CflSubstepInfo cfl = cflSubstepCount(graph, edgeFlux, dt); out.diagnostics.cfl_water_transport = cfl.cfl_max; if(!out.diagnostics.water.count("cfl_max")) out.diagnostics.water["cfl_max"]=cfl.cfl_max; if(!out.diagnostics.water.count("n_sub")) out.diagnostics.water["n_sub"]=static_cast<double>(cfl.n_sub); out.diagnostics.cfl_n_sub_water = cfl.n_sub; } catch(...) { out.diagnostics.cfl_water_transport = 0.0; }
        }
        if (!out.diagnostics.cfl_n_sub_water.has_value()) out.diagnostics.cfl_n_sub_water = static_cast<int>(out.diagnostics.water.count("n_sub") ? out.diagnostics.water["n_sub"] : 1.0);
    } catch (const std::exception& e) {
        out.diagnostics.water_error = std::string(e.what());
        out.diagnostics.water_fallback = "no_water_transport";
    }
    if (!out.diagnostics.water.count("mass_residual")) out.diagnostics.water["mass_residual"] = 0.0;
    if (!out.diagnostics.cfl_water_transport.has_value()) out.diagnostics.cfl_water_transport = 0.0;
    if (!out.diagnostics.cfl_n_sub_water.has_value()) out.diagnostics.cfl_n_sub_water = 1;

    // Stage 9: classify
    ClimateDomainsResult classRes;
    try {
        ClassifyDomainsOptions copts;
        copts.is_water = isWater; // vector<bool>
        copts.height_m = heightDom;
        copts.temperature_c = tempDom;
        copts.precipitation_mm_yr = precipDom;
        copts.scheme = "koppen";
        classRes = classifyDomains(graph, copts);
        out.stages.classify = true;
        out.koppen = classRes.codes;
        out.biomes = classRes.biome_codes;
        // ensure biomes aligned to koppen keys (land-only); fallback -1
        for (const auto& kv : out.koppen) {
            if (out.biomes.find(kv.first) == out.biomes.end()) out.biomes[kv.first] = -1;
        }
    } catch (const std::exception& e) {
        // keep empty codes
        (void)e;
    }

    // Stage 10: export
    out.diagnostics.export_enabled = options.export_polygons;
    if (options.export_polygons) {
        try {
            ClimateVectorExport ex = exportClimatePolygons(graph, out.koppen, isWater);
            out.polygons = ex;
            out.diagnostics.export_ok = true;
            // feature count
            const auto& fc = ex.featureCollection;
            if (fc.is_object() && fc.contains("features") && fc.get("features").is_array()) {
                out.diagnostics.export_feature_count = fc.get("features").as_array().size();
            }
        } catch (const std::exception& e) {
            out.diagnostics.export_ok = false;
            out.diagnostics.export_error = std::string(e.what());
            // keep polygons nullopt
        }
    }

    // diagnostics/provenance/meta
    const double sphereArea = 4.0 * 3.14159265358979323846 * graph.radius_m * graph.radius_m;
    double domainAreaSum = 0.0;
    for (const auto& d : graph.domains) domainAreaSum += d.area_m2;
    const double areaRelErr = (sphereArea > 0.0) ? (std::abs(domainAreaSum - sphereArea) / sphereArea) : 0.0;
    int landCount = 0;
    int missingLand = 0;
    for (int i = 0; i < n; ++i) {
        if (!isWater[static_cast<std::size_t>(i)]) {
            landCount++;
            if (!std::isfinite(tempDom[static_cast<std::size_t>(i)])) missingLand++;
        }
    }

    // canonical top-level mass residual
    double massResidualTop = 0.0;
    bool massResidualSet = false;
    auto pickResidual = [&](const std::map<std::string, double>& src) {
        if (massResidualSet) return;
        for (const char* k : {"mass_residual", "mass_residual_abs", "relative_error", "mass_delta", "energy_residual", "residual"}) {
            auto it = src.find(k);
            if (it != src.end() && std::isfinite(it->second)) { massResidualTop = it->second; massResidualSet = true; return; }
        }
    };
    pickResidual(out.diagnostics.water);
    pickResidual(out.diagnostics.moisture);
    pickResidual(out.diagnostics.energy_transport);
    pickResidual(out.diagnostics.ocean);
    if (!massResidualSet) massResidualTop = 0.0;

    out.diagnostics.mass_residual_top = massResidualTop;
    out.diagnostics.missing_land = missingLand;
    out.diagnostics.land_domain_count = landCount;
    out.diagnostics.domain_area_sum_m2 = domainAreaSum;
    out.diagnostics.sphere_area_m2 = sphereArea;
    out.diagnostics.area_rel_error = areaRelErr;
    out.diagnostics.area_passes_1e_3 = (areaRelErr <= 1e-3);
    if (!out.diagnostics.cfl_energy.has_value()) out.diagnostics.cfl_energy = 0.0;
    if (!out.diagnostics.cfl_moisture.has_value()) out.diagnostics.cfl_moisture = moistOk ? out.diagnostics.moisture["cfl_max"] : 0.0;
    if (!out.diagnostics.cfl_water_transport.has_value()) out.diagnostics.cfl_water_transport = waterOk ? out.diagnostics.water["cfl_max"] : 0.0;
    if (!out.diagnostics.cfl_n_sub_moisture.has_value()) out.diagnostics.cfl_n_sub_moisture = moistOk ? static_cast<int>(out.diagnostics.moisture["n_sub"]) : 1;
    if (!out.diagnostics.cfl_n_sub_water.has_value()) out.diagnostics.cfl_n_sub_water = waterOk ? static_cast<int>(out.diagnostics.water["n_sub"]) : 1;
    if (!out.diagnostics.cfl_n_sub_energy.has_value()) out.diagnostics.cfl_n_sub_energy = static_cast<int>(out.diagnostics.energy_transport.count("n_sub") ? out.diagnostics.energy_transport["n_sub"] : 1.0);
    out.diagnostics.notes.push_back(kNotComparable);
    out.diagnostics.notes.push_back("CLI default not changed; legacy mesh/grid pipeline retained.");
    out.diagnostics.notes.push_back("No production climate modules modified by this orchestrator.");

    out.provenance.builder_strategy = graph.strategy.empty() ? kPipelineStrategy : graph.strategy;
    out.provenance.strategy = kPipelineStrategy;
    out.provenance.stage_map = stageMap();
    out.provenance.coverage["domain_count"] = static_cast<double>(n);
    out.provenance.coverage["edge_count"] = static_cast<double>(ne);
    out.provenance.coverage["area_sum_m2"] = domainAreaSum;
    out.provenance.coverage["sphere_area_m2"] = sphereArea;
    out.provenance.coverage["area_rel_error"] = areaRelErr;
    out.provenance.precip_proxy_used = options.precipitation_domain.empty();

    out.meta.seed = seed;
    out.meta.stage_map = stageMap();
    out.meta.n_domains = n;
    out.meta.n_edges = ne;
    out.meta.shape_ny = ny;
    out.meta.shape_nx = nx;

    // fields
    out.fields.height = heightDom;
    out.fields.water.assign(static_cast<std::size_t>(n), 0);
    out.fields.is_water = isWater;
    for (int i = 0; i < n; ++i) out.fields.water[static_cast<std::size_t>(i)] = isWater[static_cast<std::size_t>(i)] ? 1 : 0;
    out.fields.temperature = tempDom;
    out.fields.wind_u = uWind;
    out.fields.wind_v = vWind;
    if (oceanRes.u.size() == static_cast<std::size_t>(n)) out.fields.ocean_u = oceanRes.u; else out.fields.ocean_u.assign(static_cast<std::size_t>(n), 0.0);
    if (oceanRes.v.size() == static_cast<std::size_t>(n)) out.fields.ocean_v = oceanRes.v; else out.fields.ocean_v.assign(static_cast<std::size_t>(n), 0.0);
    if (moistOk && moistRes.w.size() == static_cast<std::size_t>(n)) out.fields.moisture = moistRes.w; else out.fields.moisture.assign(static_cast<std::size_t>(n), 0.0);
    out.fields.precipitation = precipDom;
    if (out.sea_ice.has_value() && out.sea_ice->ice_fraction_annual.size() == static_cast<std::size_t>(n)) out.fields.sea_ice_fraction = out.sea_ice->ice_fraction_annual;
    else out.fields.sea_ice_fraction.assign(static_cast<std::size_t>(n), 0.0);

    out.graph = graph;
    return out;
}

// Exposed helper for tests (normalization S1 / V4c-s1): given a candidate
// annual ice_fraction_annual and water mask, returns diagnostics and whether
// result should be accepted. Mirrors pipeline normalization.
struct SeaIceNormalizationResult {
    bool accepted = false;
    SeaIceDiagnostics diagnostics;
};

inline SeaIceNormalizationResult normalizeSeaIceResult(const std::vector<double>* annual,
                                                       const std::vector<std::uint8_t>* is_water,
                                                       int n_domains) {
    SeaIceNormalizationResult r;
    r.diagnostics.enabled = true;
    r.diagnostics.n_domains = n_domains;
    if (n_domains == 0) {
        r.diagnostics.fallback = "no_sea_ice";
        return r;
    }
    if (annual == nullptr) {
        r.diagnostics.fallback = "no_sea_ice";
        r.diagnostics.note = "no ice_fraction_annual";
        return r;
    }
    const auto& sia = *annual;
    if (static_cast<int>(sia.size()) != n_domains) {
        r.diagnostics.fallback = "no_sea_ice";
        r.diagnostics.note = "ice_fraction_annual_shape_mismatch";
        r.diagnostics.ice_fraction_annual_size = static_cast<int>(sia.size());
        return r;
    }
    bool nonFinite = false;
    for (double v : sia) { if (!std::isfinite(v)) { nonFinite = true; break; } }
    if (nonFinite) {
        r.diagnostics.fallback = "no_sea_ice";
        r.diagnostics.note = "ice_fraction_annual_non_finite";
        return r;
    }
    std::vector<double> check;
    bool anyWater = false;
    if (is_water != nullptr && static_cast<int>(is_water->size()) == n_domains) {
        for (int i = 0; i < n_domains; ++i) if ((*is_water)[static_cast<std::size_t>(i)] != 0) { anyWater = true; break; }
        if (anyWater) { for (int i = 0; i < n_domains; ++i) if ((*is_water)[static_cast<std::size_t>(i)] != 0) check.push_back(sia[static_cast<std::size_t>(i)]); }
        else check = sia;
    } else {
        check = sia;
    }
    double maxAbs = 0.0;
    for (double v : check) maxAbs = std::max(maxAbs, std::abs(v));
    double mn = sia.empty() ? 0.0 : sia[0], mx = sia.empty() ? 0.0 : sia[0], sum = 0.0;
    for (double v : sia) { mn = std::min(mn, v); mx = std::max(mx, v); sum += v; }
    r.diagnostics.ice_fraction_annual_min = mn;
    r.diagnostics.ice_fraction_annual_max = mx;
    r.diagnostics.ice_fraction_annual_mean = sia.empty() ? 0.0 : (sum / static_cast<double>(sia.size()));
    if (maxAbs <= 1e-9) {
        r.diagnostics.fallback = "all_zero";
        return r;
    }
    r.accepted = true;
    r.diagnostics.has_result = true;
    return r;
}

} // namespace riftfall::sgm::vector_regions
