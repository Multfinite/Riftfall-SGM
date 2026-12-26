#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/export/vector_cli.hpp"
#include "riftfall/sgm/export/vector_regions_schema.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <vector>

using riftfall::sgm::exporters::CliParams;
using riftfall::sgm::exporters::CliVectorInput;
using riftfall::sgm::exporters::SeaIceInput;
using riftfall::sgm::exporters::nearestDomainIndex;
using riftfall::sgm::exporters::toJson;
using riftfall::sgm::exporters::fromJson;
using riftfall::sgm::exporters::vectorResultToCliClimate;
using riftfall::sgm::vector_regions::BoundaryEdge;
using riftfall::sgm::vector_regions::Domain;
using riftfall::sgm::vector_regions::DomainGraph;

namespace {

DomainGraph makeTwoDomainGraph() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    g.strategy = "relief-anchored";
    const double sphere = 4.0 * std::numbers::pi * g.radius_m * g.radius_m;
    Domain a;
    a.id = 0;
    a.centroid_lon = 20.0;
    a.centroid_lat = 10.0;
    a.area_m2 = sphere / 2.0;
    a.neighbors = {1};
    a.kind = "land";
    a.is_water = false;
    a.elevation_mean_m = 100.0;
    Domain b;
    b.id = 1;
    b.centroid_lon = -20.0;
    b.centroid_lat = -10.0;
    b.area_m2 = sphere / 2.0;
    b.neighbors = {0};
    b.kind = "ocean";
    b.is_water = true;
    b.elevation_mean_m = -200.0;
    g.domains = {a, b};
    BoundaryEdge e;
    e.a = 0; e.b = 1; e.length_m = 1000.0; e.shared_length_m = 1000.0; e.kind = "coast";
    g.edges = {e};
    return g;
}

DomainGraph makeTinyCliGraph() {
    // Same centroids as Python tests: (10,20) and (-10,-20).
    DomainGraph g;
    g.radius_m = 6371000.0;
    g.strategy = "mesh-adapter";
    const double sphere = 4.0 * std::numbers::pi * g.radius_m * g.radius_m;
    Domain a; a.id = 0; a.centroid_lat = 10.0; a.centroid_lon = 20.0; a.area_m2 = sphere / 2.0; a.neighbors = {1};
    Domain b; b.id = 1; b.centroid_lat = -10.0; b.centroid_lon = -20.0; b.area_m2 = sphere / 2.0; b.neighbors = {0};
    g.domains = {a, b};
    BoundaryEdge e; e.a = 0; e.b = 1; e.length_m = 1.0; e.shared_length_m = 1.0; g.edges = {e};
    return g;
}

} // namespace

TEST_CASE("nearestDomainIndex golden 2-domain") {
    auto g = makeTinyCliGraph();
    // Query points: near domain 0 (10,20), near domain 1 (-10,-20), equator/meridian tie-ish but closer to 0.
    std::vector<double> lat = {10.0, -10.0, 9.0, -9.0};
    std::vector<double> lon = {20.0, -20.0, 21.0, -21.0};
    auto idx = nearestDomainIndex(g, lat, lon);
    REQUIRE(idx.size() == 4);
    CHECK(idx[0] == 0);
    CHECK(idx[1] == 1);
    CHECK(idx[2] == 0);
    CHECK(idx[3] == 1);
}

TEST_CASE("nearestDomainIndex deterministic tie smallest index") {
    // Two identical centroids at same location -> tie should pick index 0.
    DomainGraph g;
    g.radius_m = 1.0;
    Domain a; a.id = 0; a.centroid_lat = 0.0; a.centroid_lon = 0.0; a.area_m2 = 1.0; a.neighbors = {1};
    Domain b; b.id = 1; b.centroid_lat = 0.0; b.centroid_lon = 0.0; b.area_m2 = 1.0; b.neighbors = {0};
    g.domains = {a, b};
    BoundaryEdge e; e.a = 0; e.b = 1; e.length_m = 1.0; e.shared_length_m = 1.0; g.edges = {e};
    auto idx = nearestDomainIndex(g, {5.0, -5.0}, {10.0, -10.0});
    REQUIRE(idx.size() == 2);
    CHECK(idx[0] == 0);
    CHECK(idx[1] == 0);
}

TEST_CASE("vectorResultToCliClimate projects 24x12 smoke and config/diagnostics") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0};
    in.precip = {800.0, 200.0};
    in.u_wind = {1.0, -1.0};
    in.v_wind = {0.5, -0.5};
    in.ocean_u = {0.1, -0.1};
    in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1};
    in.height_m = {100.0, -200.0};
    in.koppen = {{0, 1}, {1, 2}};
    in.biomes = {{0, 3}, {1, 4}};
    in.width = 24;
    in.height = 12;
    in.meta_pipeline = "vector-climate-pipeline";
    in.meta_version = "v4b-3a";
    in.provenance = {{"p", "1"}};

    CliParams p;
    p.grid_w = 24;
    p.grid_h = 12;
    p.rotation_period_seconds = 86400.0;
    p.p0_hpa = 1013.25;
    p.gravity_m_s2 = 9.81;
    p.planet_radius_km = 6371.0;
    p.rotation_axis_tilt_deg = 23.5;
    p.orbit_eccentricity = 0.0;
    p.rotation_tidal_lock = false;
    p.rotation_retrograde = false;

    auto c = vectorResultToCliClimate(in, p, 7, "pcg32");
    CHECK(c.nx == 24);
    CHECK(c.ny == 12);
    CHECK(c.temperature_c.size() == 288);
    CHECK(c.precip_mm_year.size() == 288);
    CHECK(c.precip_month.size() == 288 * 12);
    CHECK(c.wind_u.size() == 288);
    CHECK(c.u_month.size() == 288 * 12);
    CHECK(c.is_water.size() == 288);
    CHECK(c.koppen.size() == 288);
    CHECK(c.biome_id.size() == 288);
    CHECK(c.t_ocean.size() == 288);
    CHECK(c.t_anomaly.size() == 288);
    CHECK(c.salinity_ppt.size() == 288);
    CHECK(c.current_kind.size() == 288);

    // Spot checks: cells near (10,20) map to domain 0, near (-10,-20) to domain 1.
    // Grid lat/lon for ny=12,nx=24: lat[j]=90-(j+0.5)*15, lon[i]=-180+(i+0.5)*15.
    // j=5 -> lat 7.5 (closer to 10 than -10), i=13 -> lon 22.5 (closer to 20) => domain 0.
    const std::size_t k0 = 5 * 24 + 13;
    CHECK(c.temperature_c[k0] == doctest::Approx(15.0));
    CHECK(c.precip_mm_year[k0] == doctest::Approx(800.0));
    CHECK(c.is_water[k0] == 0);
    CHECK(c.koppen[k0] == 1);
    CHECK(c.biome_id[k0] == 3);
    // j=6 -> lat -7.5 closer to -10, i=10 -> lon -22.5 closer to -20 => domain 1.
    const std::size_t k1 = 6 * 24 + 10;
    CHECK(c.temperature_c[k1] == doctest::Approx(5.0));
    CHECK(c.precip_mm_year[k1] == doctest::Approx(200.0));
    CHECK(c.is_water[k1] == 1);
    CHECK(c.koppen[k1] == 2);
    CHECK(c.biome_id[k1] == 4);

    // Monthly repeats.
    CHECK(c.precip_month[k0] == doctest::Approx(800.0));
    CHECK(c.precip_month[11 * 288 + k0] == doctest::Approx(800.0));
    CHECK(c.u_month[k1] == doctest::Approx(-1.0));
    CHECK(c.u_month[5 * 288 + k1] == doctest::Approx(-1.0));

    // Diagnostics/config.
    CHECK(c.diagnostics_engine == "vector");
    CHECK(c.diagnostics_projection == "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)");
    CHECK(c.vector_meta_pipeline == "vector-climate-pipeline");
    CHECK(c.vector_meta_version == "v4b-3a");
    CHECK(c.vector_meta_n_domains == 2);
    CHECK(c.vector_meta_n_edges == 1);
    CHECK(c.vector_config_width == 24);
    CHECK(c.vector_config_height == 12);
    CHECK(c.vector_provenance.at("p") == "1");

    CHECK(c.config.s0Wm2 == doctest::Approx(1361.0));
    CHECK(c.config.s0Scale == doctest::Approx(1.0));
    CHECK(c.config.s0Source == "vector-cli-adapter");
    CHECK(c.config.tiltDeg == doctest::Approx(23.5));
    CHECK(c.config.periodSeconds == doctest::Approx(86400.0));
    CHECK(c.config.eccentricity == doctest::Approx(0.0));
    CHECK(c.config.greenhouseForcingWm2 == doctest::Approx(0.0));
    CHECK(c.config.pressurePa == doctest::Approx(101325.0));
    CHECK(c.config.gravityMs2 == doctest::Approx(9.81));
    CHECK(c.config.salinityPpt == doctest::Approx(35.0));
    CHECK(c.config.landAlbedo == doctest::Approx(0.2));
    CHECK(c.config.oceanAlbedo == doctest::Approx(0.06));
    CHECK(c.config.iceAlbedo == doctest::Approx(0.6));
    CHECK(c.config.cloudinessDefault == doctest::Approx(0.5));
    CHECK(c.config.moisturePrepassMode == "vector-adapter");
    CHECK(c.config.computeBackend == "cpu");
    CHECK(c.config.transportDWm2K == doctest::Approx(0.0));
    CHECK(c.config.transportBWm2K == doctest::Approx(4.0));
    CHECK(c.config.radiusKm == doctest::Approx(6371.0));
    CHECK(c.config.tidalLock == false);
    CHECK(c.config.retrograde == false);

    // Weather model placeholder.
    CHECK(c.weather_model.seed == 7);
    CHECK(c.weather_model.rng_algorithm == "pcg32");
    CHECK(c.weather_model.period_seconds == doctest::Approx(86400.0));
    CHECK(c.weather_model.pressure_pa == doctest::Approx(101325.0));
    CHECK(c.weather_model.radius_m == doctest::Approx(6371000.0));
    CHECK(c.weather_model.gravity_m_s2 == doctest::Approx(9.81));
}

TEST_CASE("sea ice strict projection: wrong annual length => no ice block") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0};
    in.precip = {800.0, 200.0};
    in.u_wind = {1.0, -1.0};
    in.v_wind = {0.5, -0.5};
    in.ocean_u = {0.1, -0.1};
    in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1};
    in.height_m = {100.0, -200.0};
    in.width = 24; in.height = 12;
    SeaIceInput si;
    si.ice_fraction_annual = {0.5, 0.2, 0.1}; // wrong length
    in.sea_ice = si;
    CliParams p; p.grid_w = 24; p.grid_h = 12;
    auto c = vectorResultToCliClimate(in, p);
    CHECK_FALSE(c.ice.has_value());
}

TEST_CASE("sea ice strict projection: bad thickness annual length skipped, annual fraction preserved") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0};
    in.precip = {0.0, 0.0};
    in.u_wind = {0.0, 0.0}; in.v_wind = {0.0, 0.0};
    in.ocean_u = {0.0, 0.0}; in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1}; in.height_m = {0.0, 0.0};
    in.width = 24; in.height = 12;
    SeaIceInput si;
    si.ice_fraction_annual = {0.0, 0.8}; // valid
    si.ice_thickness_annual = {0.0, 1.5, 2.0}; // wrong domain count
    in.sea_ice = si;
    CliParams p; p.grid_w = 24; p.grid_h = 12;
    auto c = vectorResultToCliClimate(in, p);
    REQUIRE(c.ice.has_value());
    CHECK(c.ice->ice_fraction_annual.size() == 288);
    CHECK(c.ice->has_ice_thickness_annual == false);
    // fraction preserved and projected: some cells near domain 1 should be 0.8
    double mx = 0.0;
    for (double v : c.ice->ice_fraction_annual) if (v > mx) mx = v;
    CHECK(mx == doctest::Approx(0.8));
}

TEST_CASE("sea ice strict projection: wrong-shape monthly skipped, valid annual kept") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0}; in.precip = {0.0, 0.0};
    in.u_wind = {0.0, 0.0}; in.v_wind = {0.0, 0.0};
    in.ocean_u = {0.0, 0.0}; in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1}; in.height_m = {0.0, 0.0};
    in.width = 24; in.height = 12;
    SeaIceInput si;
    si.ice_fraction_annual = {0.0, 0.8};
    si.ice_thickness_annual = {0.0, 1.5};
    si.ice_fraction = std::vector<double>(11 * 2, 0.0); // wrong month count
    si.ice_thickness_m = std::vector<double>(12 * 3, 0.0); // wrong domain count
    in.sea_ice = si;
    CliParams p; p.grid_w = 24; p.grid_h = 12;
    auto c = vectorResultToCliClimate(in, p);
    REQUIRE(c.ice.has_value());
    CHECK(c.ice->ice_fraction_annual.size() == 288);
    CHECK(c.ice->has_ice_thickness_annual == true);
    CHECK(c.ice->ice_thickness_annual.size() == 288);
    CHECK(c.ice->has_ice_fraction == false);
    CHECK(c.ice->has_ice_thickness_m == false);
}

TEST_CASE("sea ice strict projection: valid annual+monthly projected") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0}; in.precip = {0.0, 0.0};
    in.u_wind = {0.0, 0.0}; in.v_wind = {0.0, 0.0};
    in.ocean_u = {0.0, 0.0}; in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1}; in.height_m = {0.0, 0.0};
    in.width = 24; in.height = 12;
    SeaIceInput si;
    si.ice_fraction_annual = {0.0, 0.9};
    si.ice_thickness_annual = {0.0, 1.2};
    si.ice_bridge_mask_annual = {0, 1};
    si.flow_mask_annual = {1, 0};
    // monthly 12x2 month-major: month m, domain d => m*2+d
    si.ice_fraction.assign(12 * 2, 0.0);
    si.ice_thickness_m.assign(12 * 2, 0.0);
    si.fast_ice_mask.assign(12 * 2, 0);
    si.ice_bridge_mask.assign(12 * 2, 0);
    si.flow_mask_month.assign(12 * 2, 0);
    for (int m = 0; m < 12; ++m) {
        si.ice_fraction[m * 2 + 1] = 0.5; // domain 1 (water) has ice
        si.ice_thickness_m[m * 2 + 1] = 1.2;
        si.ice_bridge_mask[m * 2 + 1] = 1;
        si.flow_mask_month[m * 2 + 0] = 1; // domain 0 open
    }
    in.sea_ice = si;
    CliParams p; p.grid_w = 24; p.grid_h = 12;
    auto c = vectorResultToCliClimate(in, p);
    REQUIRE(c.ice.has_value());
    CHECK(c.ice->has_ice_fraction == true);
    CHECK(c.ice->has_ice_thickness_m == true);
    CHECK(c.ice->has_ice_bridge_mask_annual == true);
    CHECK(c.ice->has_flow_mask_annual == true);
    CHECK(c.ice->ice_fraction.size() == 12 * 288);
    CHECK(c.ice->ice_thickness_m.size() == 12 * 288);
    // domain 1 maps to some cells: check a known domain-1 cell (k1 from earlier)
    const std::size_t k1 = 6 * 24 + 10; // near (-10,-20) => domain 1
    CHECK(c.ice->ice_fraction_annual[k1] == doctest::Approx(0.9));
    CHECK(c.ice->ice_thickness_annual[k1] == doctest::Approx(1.2));
    CHECK(c.ice->ice_bridge_mask_annual[k1] == 1);
    CHECK(c.ice->flow_mask_annual[k1] == 0);
    CHECK(c.ice->ice_fraction[0 * 288 + k1] == doctest::Approx(0.5));
    CHECK(c.ice->ice_fraction[11 * 288 + k1] == doctest::Approx(0.5));
    CHECK(c.ice->ice_bridge_mask[3 * 288 + k1] == 1);
    // domain 0 cell
    const std::size_t k0 = 5 * 24 + 13;
    CHECK(c.ice->ice_fraction_annual[k0] == doctest::Approx(0.0));
    CHECK(c.ice->flow_mask_month[2 * 288 + k0] == 1);
}

TEST_CASE("schema roundtrip toJson/fromJson/validate ok on synthetic graph") {
    auto g = makeTwoDomainGraph();
    g.params = {{"p", "3"}, {"mode", "test"}};
    g.anchors = {{"a", "1"}};
    g.provenance = {{"src", "unit"}};

    auto j = toJson(g, true);
    CHECK(j.get("schema").as_string() == "planet.vector-regions/1");
    CHECK(static_cast<int>(j.get("version").as_number()) == 1);
    CHECK(j.get("strategy").as_string() == "relief-anchored");
    CHECK(j.get("radius_m").as_number() == doctest::Approx(6371000.0));
    REQUIRE(j.get("domains").is_array());
    REQUIRE(j.get("edges").is_array());
    CHECK(j.get("domains").as_array().size() == 2);
    CHECK(j.get("edges").as_array().size() == 1);
    CHECK(j.get("anchors").is_object());
    CHECK(j.get("provenance").is_object());
    CHECK(j.get("params").is_object());
    CHECK(j.get("validate").is_object());
    CHECK(j.get("validate").get("ok").as_bool() == true);
    CHECK(j.get("validate").get("n_domains").as_number() == 2);
    CHECK(j.get("validate").get("n_edges").as_number() == 1);

    // Roundtrip
    auto g2 = fromJson(j);
    CHECK(g2.radius_m == doctest::Approx(g.radius_m));
    CHECK(g2.strategy == g.strategy);
    CHECK(g2.domains.size() == g.domains.size());
    CHECK(g2.edges.size() == g.edges.size());
    CHECK(g2.params == g.params);
    CHECK(g2.anchors == g.anchors);
    CHECK(g2.provenance == g.provenance);
    CHECK(g2.domains[0].id == 0);
    CHECK(g2.domains[1].id == 1);
    CHECK(g2.domains[0].centroid_lon == doctest::Approx(20.0));
    CHECK(g2.domains[0].centroid_lat == doctest::Approx(10.0));
    CHECK(g2.domains[1].centroid_lon == doctest::Approx(-20.0));
    CHECK(g2.domains[1].centroid_lat == doctest::Approx(-10.0));
    CHECK(g2.domains[0].neighbors == std::vector<int>({1}));
    CHECK(g2.domains[1].neighbors == std::vector<int>({0}));
    CHECK(g2.domains[0].kind == "land");
    CHECK(g2.domains[1].is_water.has_value());
    CHECK(*g2.domains[1].is_water == true);
    CHECK(g2.edges[0].a == 0);
    CHECK(g2.edges[0].b == 1);
    CHECK(g2.edges[0].length_m == doctest::Approx(1000.0));
    CHECK(g2.edges[0].shared_length_m == doctest::Approx(1000.0));

    auto rep = g2.validate();
    CHECK(rep.ok == true);
    CHECK(rep.errors.empty());

    // Roundtrip JSON text stability for representative fields.
    auto j2 = toJson(g2, true);
    CHECK(j2.get("schema").as_string() == j.get("schema").as_string());
    CHECK(j2.get("version").as_number() == j.get("version").as_number());
    CHECK(j2.get("strategy").as_string() == j.get("strategy").as_string());
    CHECK(j2.get("radius_m").as_number() == j.get("radius_m").as_number());
    CHECK(j2.get("params").get("p").as_string() == "3");
    CHECK(j2.get("anchors").get("a").as_string() == "1");
    CHECK(j2.get("provenance").get("src").as_string() == "unit");
}

TEST_CASE("schema fromJson accepts numeric/string map values and rejects bad schema/version") {
    auto g = makeTwoDomainGraph();
    auto j = toJson(g, false);
    // Inject numeric anchor/provenance values (as Python test does) by rebuilding JSON.
    std::string txt = R"({"schema":"planet.vector-regions/1","version":1,"strategy":"relief-anchored","radius_m":6371000.0,"domains":[],"edges":[],"anchors":{"a":1},"provenance":{"p":2},"params":{"x":3}})";
    auto parsed = riftfall::sgm::worldsim::parse(txt);
    auto g2 = fromJson(parsed);
    CHECK(g2.anchors.at("a") == "1");
    CHECK(g2.provenance.at("p") == "2");
    CHECK(g2.params.at("x") == "3");

    // Bad schema
    auto bad = parsed;
    bad.set("schema", riftfall::sgm::worldsim::JsonValue("wrong"));
    CHECK_THROWS_AS(fromJson(bad), std::invalid_argument);
    // Bad version
    auto badv = parsed;
    badv.set("version", riftfall::sgm::worldsim::JsonValue(2));
    CHECK_THROWS_AS(fromJson(badv), std::invalid_argument);
}

TEST_CASE("schema include_polygons false omits polygon field") {
    auto g = makeTwoDomainGraph();
    auto j = toJson(g, false);
    const auto d0 = j.get("domains").as_array()[0];
    CHECK(d0.find("polygon") == nullptr);
    // fromJson missing polygon -> empty
    auto g2 = fromJson(j);
    CHECK(g2.domains[0].polygon.empty());
}

TEST_CASE("determinism: nearestDomainIndex and projection stable") {
    auto g = makeTinyCliGraph();
    CliVectorInput in;
    in.graph = &g;
    in.temperature = {15.0, 5.0}; in.precip = {800.0, 200.0};
    in.u_wind = {1.0, -1.0}; in.v_wind = {0.5, -0.5};
    in.ocean_u = {0.1, -0.1}; in.ocean_v = {0.0, 0.0};
    in.is_water = {0, 1}; in.height_m = {100.0, -200.0};
    in.koppen = {{0, 1}, {1, 2}}; in.biomes = {{0, 3}, {1, 4}};
    in.width = 24; in.height = 12;
    CliParams p; p.grid_w = 24; p.grid_h = 12;
    auto a = vectorResultToCliClimate(in, p, 42, "pcg32");
    auto b = vectorResultToCliClimate(in, p, 42, "pcg32");
    CHECK(a.temperature_c == b.temperature_c);
    CHECK(a.precip_mm_year == b.precip_mm_year);
    CHECK(a.wind_u == b.wind_u);
    CHECK(a.wind_v == b.wind_v);
    CHECK(a.koppen == b.koppen);
    CHECK(a.biome_id == b.biome_id);
    CHECK(a.precip_month == b.precip_month);
}

