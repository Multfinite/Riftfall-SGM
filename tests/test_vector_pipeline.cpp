#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "riftfall/sgm/vector_regions/vector_pipeline.hpp"

namespace {

using riftfall::sgm::vector_regions::PipelineOptions;
using riftfall::sgm::vector_regions::PipelineResult;
using riftfall::sgm::vector_regions::normalizeSeaIceResult;
using riftfall::sgm::vector_regions::runPipelineVector;
using riftfall::sgm::vector_regions::stageMap;

struct HW {
    std::vector<std::vector<double>> h;
    std::vector<std::vector<std::uint8_t>> w;
};

HW makeHeightWater(int ny = 12, int nx = 24, double /*sea_level*/ = 0.0, int seed = 7) {
    // Deterministic synthetic planet (port of python _make_height_water).
    // Simple LCG for deterministic roughness (no <random> platform variance).
    auto lcg = [state = static_cast<uint32_t>(seed * 1664525u + 1013904223u)]() mutable {
        state = state * 1664525u + 1013904223u;
        return static_cast<double>((state >> 8) & 0xFFFFFF) / static_cast<double>(0xFFFFFF) * 2.0 - 1.0;
    };
    std::vector<std::vector<double>> h(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j) {
        const double lat = (90.0 - 90.0 / static_cast<double>(ny)) + (static_cast<double>(j) * (-180.0 + 180.0 / static_cast<double>(ny) - (90.0 - 90.0 / static_cast<double>(ny))) / static_cast<double>(ny - 1));
        for (int i = 0; i < nx; ++i) {
            const double lon = (-180.0 + 180.0 / static_cast<double>(nx)) + (static_cast<double>(i) * (360.0 - 360.0 / static_cast<double>(nx)) / static_cast<double>(nx - 1));
            const double latr = lat * 3.14159265358979323846 / 180.0;
            const double lonr = lon * 3.14159265358979323846 / 180.0;
            double v = 800.0 * std::sin(latr * 1.3)
                     + 600.0 * std::cos(lonr * 2.0) * std::cos(latr)
                     + 250.0 * std::sin((lonr - 30.0 * 3.14159265358979323846 / 180.0) * 3.0) * std::sin(latr * 2.0)
                     - 200.0;
            v += lcg() * 30.0;
            h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = v;
        }
    }
    // force some ocean
    for (int j = 0; j < std::min(2, ny); ++j) for (int i = 0; i < nx; ++i) h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] -= 500.0;
    for (int j = std::max(0, ny - 2); j < ny; ++j) for (int i = 0; i < nx; ++i) h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] -= 400.0;
    std::vector<std::vector<std::uint8_t>> w(static_cast<std::size_t>(ny), std::vector<std::uint8_t>(static_cast<std::size_t>(nx), 0));
    bool anyW = false, anyL = false;
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        w[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = (h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= 0.0) ? 1 : 0;
        if (w[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) anyW = true; else anyL = true;
    }
    REQUIRE(anyW);
    REQUIRE(anyL);
    return {h, w};
}

bool allFinite(const std::vector<double>& v) {
    for (double x : v) if (!std::isfinite(x)) return false;
    return true;
}

} // namespace

TEST_CASE("vector_pipeline e2e shape determinism and polygons") {
    auto hw = makeHeightWater(12, 24, 0.0, 11);
    PipelineOptions opt;
    opt.seed = 42;
    opt.width = 24;
    opt.height = 12;
    opt.field_nested = hw.h;
    opt.water_mask_nested = hw.w;
    opt.has_water_mask = true;
    opt.sea_level = 0.0;
    opt.export_polygons = true;

    const PipelineResult r1 = runPipelineVector(opt);
    const PipelineResult r2 = runPipelineVector(opt);

    // stage presence
    CHECK(r1.stages.aggregation);
    CHECK(r1.stages.energy);
    CHECK(r1.stages.energy_transport);
    CHECK(r1.stages.wind);
    CHECK(r1.stages.ocean);
    CHECK(r1.stages.sea_ice);
    CHECK(r1.stages.moisture);
    CHECK(r1.stages.water_transport);
    CHECK(r1.stages.classify);

    CHECK(r1.graph.n_domains() > 0);
    CHECK(r1.graph.n_edges() > 0);
    const int n = r1.graph.n_domains();

    // fields present and finite, sized to n_domains
    CHECK(static_cast<int>(r1.fields.height.size()) == n);
    CHECK(static_cast<int>(r1.fields.water.size()) == n);
    CHECK(static_cast<int>(r1.fields.temperature.size()) == n);
    CHECK(static_cast<int>(r1.fields.wind_u.size()) == n);
    CHECK(static_cast<int>(r1.fields.wind_v.size()) == n);
    CHECK(static_cast<int>(r1.fields.ocean_u.size()) == n);
    CHECK(static_cast<int>(r1.fields.ocean_v.size()) == n);
    CHECK(static_cast<int>(r1.fields.moisture.size()) == n);
    CHECK(static_cast<int>(r1.fields.precipitation.size()) == n);
    CHECK(static_cast<int>(r1.fields.sea_ice_fraction.size()) == n);
    CHECK(allFinite(r1.fields.height));
    CHECK(allFinite(r1.fields.temperature));
    CHECK(allFinite(r1.fields.wind_u));
    CHECK(allFinite(r1.fields.wind_v));
    CHECK(allFinite(r1.fields.ocean_u));
    CHECK(allFinite(r1.fields.ocean_v));
    CHECK(allFinite(r1.fields.moisture));
    CHECK(allFinite(r1.fields.precipitation));
    CHECK(allFinite(r1.fields.sea_ice_fraction));

    // determinism
    CHECK(r1.meta.seed == r2.meta.seed);
    CHECK(r1.provenance.builder_strategy == r2.provenance.builder_strategy);
    CHECK(r1.fields.temperature == r2.fields.temperature);
    CHECK(r1.fields.precipitation == r2.fields.precipitation);
    CHECK(r1.koppen == r2.koppen);
    CHECK(r1.biomes == r2.biomes);

    // koppen/biomes land-only and aligned
    std::map<int, bool> landById;
    for (const auto& d : r1.graph.domains) landById[d.id] = !d.is_water.value_or(false);
    bool hasLand = false, hasWater = false;
    for (const auto& kv : landById) { if (kv.second) hasLand = true; else hasWater = true; }
    CHECK(hasLand);
    CHECK(hasWater);
    for (const auto& kv : r1.koppen) {
        auto it = landById.find(kv.first);
        CHECK(it != landById.end());
        if (it != landById.end()) CHECK(it->second == true);
    }
    CHECK(r1.koppen.size() == r1.biomes.size());
    for (const auto& kv : r1.koppen) {
        CHECK(r1.biomes.find(kv.first) != r1.biomes.end());
    }

    // provenance / diagnostics
    CHECK(r1.provenance.strategy == "relief-anchored");
    CHECK(r1.provenance.builder_strategy == "relief-anchored");
    CHECK(!r1.provenance.stage_map.empty());
    CHECK(r1.provenance.coverage.at("domain_count") == static_cast<double>(n));
    CHECK(r1.diagnostics.area_rel_error <= 1e-3);
    CHECK(r1.diagnostics.area_passes_1e_3);
    CHECK(r1.diagnostics.missing_land == 0);
    CHECK(std::isfinite(r1.diagnostics.mass_residual_top));

    // required diagnostics keys
    CHECK(r1.diagnostics.water.count("mass_residual") == 1);
    CHECK(r1.diagnostics.moisture.count("mass_residual_rel") == 1);
    CHECK(r1.diagnostics.moisture.count("cfl_max") == 1);
    CHECK(r1.diagnostics.moisture.count("n_sub") == 1);
    CHECK(r1.diagnostics.ocean.count("speed_mean") == 1);
    CHECK(r1.diagnostics.ocean.count("mass_conservation") == 1);
    CHECK(r1.diagnostics.ocean.count("flux_residual") == 1);
    CHECK(r1.diagnostics.ocean.count("n_ocean_domains") == 1);
    CHECK(r1.diagnostics.ocean.count("divergence_before_max") == 1);
    CHECK(r1.diagnostics.energy_transport.count("mass_residual") == 1);
    CHECK(r1.diagnostics.energy_transport.count("n_sub") == 1);
    CHECK(r1.diagnostics.cfl_energy.has_value());
    CHECK(r1.diagnostics.cfl_moisture.has_value());
    CHECK(r1.diagnostics.cfl_water_transport.has_value());
    CHECK(r1.diagnostics.cfl_n_sub_moisture.has_value());
    CHECK(r1.diagnostics.cfl_n_sub_water.has_value());
    CHECK(r1.diagnostics.cfl_n_sub_energy.has_value());
    CHECK(std::isfinite(*r1.diagnostics.cfl_energy));
    CHECK(std::isfinite(*r1.diagnostics.cfl_moisture));
    CHECK(std::isfinite(*r1.diagnostics.cfl_water_transport));

    // polygons
    REQUIRE(r1.polygons.has_value());
    const auto& fc = r1.polygons->featureCollection;
    CHECK(fc.is_object());
    CHECK(fc.get("type").as_string() == "FeatureCollection");
    const auto featsVal = fc.get("features");
    REQUIRE(featsVal.is_array());
    const auto& feats = featsVal.as_array();
    CHECK(feats.size() > 0);
    CHECK(static_cast<int>(feats.size()) < n);
    for (const auto& f : feats) {
        CHECK(f.get("type").as_string() == "Feature");
        CHECK(f.get("geometry").is_object());
        const std::string gtype = f.get("geometry").get("type").as_string();
        CHECK((gtype == "Polygon" || gtype == "MultiPolygon"));
        CHECK(f.get("properties").is_object());
        const auto& props = f.get("properties");
        const bool hasCode = props.contains("code") || props.contains("koppen") || props.contains("class") || props.contains("biome") || props.contains("value");
        CHECK(hasCode);
    }
    // determinism polygons
    REQUIRE(r2.polygons.has_value());
    CHECK(riftfall::sgm::worldsim::dump(r1.polygons->featureCollection) == riftfall::sgm::worldsim::dump(r2.polygons->featureCollection));
}

TEST_CASE("vector_pipeline invalid inputs raise") {
    PipelineOptions opt;
    opt.seed = 1;
    opt.sea_level = 0.0;
    opt.has_water_mask = true;

    opt.width = 4; opt.height = 1;
    opt.field_nested = {{1.0, 1.0, 1.0, 1.0}};
    opt.water_mask_nested = {{0,0,0,0}};
    CHECK_THROWS_AS(runPipelineVector(opt), std::invalid_argument);
    try { runPipelineVector(opt); } catch (const std::invalid_argument& e) { CHECK(std::string(e.what()).find("shape (ny>=2, nx>=2)") != std::string::npos); }

    opt.width = 1; opt.height = 4;
    opt.field_nested = {{1.0},{1.0},{1.0},{1.0}};
    opt.water_mask_nested = {{0},{0},{0},{0}};
    CHECK_THROWS_AS(runPipelineVector(opt), std::invalid_argument);

    opt.width = 4; opt.height = 4;
    opt.field_nested = {{1,1,1,1},{1,1,1,1},{1,1,1,1},{1,1,1,1}};
    opt.field_nested[0][0] = std::numeric_limits<double>::quiet_NaN();
    opt.water_mask_nested = {{0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,0,0}};
    try { runPipelineVector(opt); FAIL("expected"); } catch (const std::invalid_argument& e) { CHECK(std::string(e.what()).find("NaN/inf") != std::string::npos); }

    opt.field_nested = {{1,1,1,1},{1,1,1,1},{1,1,1,1}}; // 3x4
    opt.water_mask_nested = {{0,0,0,0},{0,0,0,0},{0,0,0,0}};
    opt.width = 2; opt.height = 2; // real mismatch
    try { runPipelineVector(opt); FAIL("expected"); } catch (const std::invalid_argument& e) { CHECK(std::string(e.what()).find("do not match field shape") != std::string::npos); }
}

TEST_CASE("vector_pipeline water dominant graceful") {
    std::vector<std::vector<double>> h(10, std::vector<double>(20, -100.0));
    for (int j = 4; j < 6; ++j) for (int i = 8; i < 12; ++i) h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 200.0;
    std::vector<std::vector<std::uint8_t>> w(10, std::vector<std::uint8_t>(20, 0));
    for (int j = 0; j < 10; ++j) for (int i = 0; i < 20; ++i) w[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = (h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] <= 0.0) ? 1 : 0;

    PipelineOptions opt;
    opt.seed = 2; opt.width = 20; opt.height = 10; opt.field_nested = h; opt.water_mask_nested = w; opt.has_water_mask = true; opt.sea_level = 0.0; opt.export_polygons = true;
    const PipelineResult r = runPipelineVector(opt);
    CHECK(r.polygons.has_value());
    CHECK(r.provenance.builder_strategy == "relief-anchored");
    CHECK(r.diagnostics.land_domain_count > 0);
    CHECK(std::isfinite(r.diagnostics.mass_residual_top));
}

TEST_CASE("vector_pipeline stage_map symbols present") {
    const auto& sm = stageMap();
    CHECK(!sm.empty());
    CHECK(sm.count("aggregation") == 1);
    CHECK(sm.count("energy") == 1);
    CHECK(sm.count("export") == 1);
}

TEST_CASE("vector_pipeline sea ice normalization warm/all_zero fallback") {
    // Direct normalization helper (deterministic, no dependence on physics internals)
    std::vector<double> annual = {0.0, 0.0, 0.0, 0.0};
    std::vector<std::uint8_t> water = {1, 1, 0, 0};
    auto res = normalizeSeaIceResult(&annual, &water, 4);
    CHECK(res.accepted == false);
    CHECK(res.diagnostics.fallback == "all_zero");

    // wrong size
    std::vector<double> bad = {0.0, 0.1};
    auto res2 = normalizeSeaIceResult(&bad, &water, 4);
    CHECK(res2.accepted == false);
    CHECK(res2.diagnostics.note == "ice_fraction_annual_shape_mismatch");

    // non-finite
    std::vector<double> nf = {0.0, std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
    auto res3 = normalizeSeaIceResult(&nf, &water, 4);
    CHECK(res3.accepted == false);
    CHECK(res3.diagnostics.note == "ice_fraction_annual_non_finite");

    // cold/nonzero accepted
    std::vector<double> cold = {0.0, 0.8, 0.0, 0.0};
    auto res4 = normalizeSeaIceResult(&cold, &water, 4);
    CHECK(res4.accepted == true);
    CHECK(res4.diagnostics.has_result == true);

    // pipeline warm case: very warm heights -> sea ice should be absent/fallback and field zeros
    std::vector<std::vector<double>> h(3, std::vector<double>(4, 500.0));
    std::vector<std::vector<std::uint8_t>> wm(3, std::vector<std::uint8_t>(4, 0));
    // make some water
    for (int j=0;j<3;++j) for(int i=0;i<2;++i){ h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = -200.0; wm[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 1; }
    PipelineOptions opt; opt.seed=42; opt.width=4; opt.height=3; opt.field_nested=h; opt.water_mask_nested=wm; opt.has_water_mask=true; opt.sea_level=0.0; opt.export_polygons=false;
    // pass warm temperature to force no-ice
    // run pipeline (it computes its own temp; but warm world should yield all_zero or no ice) - accept either fallback
    const PipelineResult r = runPipelineVector(opt);
    CHECK(r.stages.sea_ice);
    CHECK((r.diagnostics.sea_ice.fallback == "all_zero" || r.diagnostics.sea_ice.fallback == "no_sea_ice" || r.diagnostics.sea_ice.has_result));
    // if fallback, sea_ice must be nullopt and field zeros
    if (!r.diagnostics.sea_ice.fallback.empty()) {
        CHECK(!r.sea_ice.has_value());
        CHECK(allFinite(r.fields.sea_ice_fraction));
        bool allZero = true; for (double v : r.fields.sea_ice_fraction) if (std::abs(v) > 1e-9) allZero = false;
        CHECK(allZero);
    }
}
