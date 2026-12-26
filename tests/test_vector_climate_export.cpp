#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W29g: domain climate classification + direct dissolved climate vector export.
// Port of tests/test_vector_climate_export.py (20 cases) + selected
// test_climate_polygons.py helper cases (categorical/banded/colors/band step).
// [G] Geometry/dissolve uses the std-only combinatorial port (no spherely).

#include "riftfall/sgm/climate/polygons.hpp"
#include "riftfall/sgm/vector_regions/domain_climate.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/relief_builder.hpp"
#include "riftfall/sgm/vector_regions/vector_export.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace riftfall::sgm;
using namespace riftfall::sgm::vector_regions;

namespace {

std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>> smallHeightWater() {
    std::vector<std::vector<double>> height = {
        {-100.0, -100.0, 100.0, 200.0},
        {-100.0, -100.0, 150.0, 250.0},
    };
    std::vector<std::vector<double>> water = {
        {1.0, 1.0, 0.0, 0.0},
        {1.0, 1.0, 0.0, 0.0},
    };
    return {height, water};
}

bool isWaterKind(const Domain& d) {
    const std::string k = detail_raster::lowerAscii(d.kind);
    return d.is_water.value_or(false) || k == "ocean" || k == "shelf" || k == "lake" || k == "water";
}

std::vector<int> landDomainIds(const DomainGraph& g) {
    std::vector<int> out;
    for (const Domain& d : g.domains) if (!isWaterKind(d)) out.push_back(d.id);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<int> waterDomainIds(const DomainGraph& g) {
    std::vector<int> out;
    for (const Domain& d : g.domains) if (isWaterKind(d)) out.push_back(d.id);
    std::sort(out.begin(), out.end());
    return out;
}

DomainGraph makeSmallGraph() {
    auto [height, water] = smallHeightWater();
    ReliefBuildOptions opt;
    opt.sea_level = 0.0;
    return buildReliefDomainGraph(height, water, opt);
}

} // namespace

TEST_CASE("classify basic") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);

    const std::vector<int> water_ids = waterDomainIds(g);
    for (int wid : water_ids) {
        CHECK(res.codes.find(wid) == res.codes.end());
    }
    const std::vector<int> land_ids = landDomainIds(g);
    CHECK(!land_ids.empty());
    for (int lid : land_ids) {
        CHECK(res.codes.find(lid) != res.codes.end());
    }
    CHECK((res.temperatureSource == "provided" || res.temperatureSource == "proxy-lapse"));
    CHECK((res.precipitationSource == "provided" || res.precipitationSource == "none"));
    CHECK(!res.provenance.temperatureSource.empty());
    CHECK(!res.provenance.precipitationSource.empty());
}

TEST_CASE("classify proxy provenance") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height; // no temp/precip
    const ClimateDomainsResult res = classifyDomains(g, opt);
    CHECK(res.temperatureSource == "proxy-lapse");
    CHECK(res.precipitationSource == "none");
    CHECK(res.provenance.temperatureSource == "proxy-lapse");
    CHECK(res.provenance.precipitationSource == "none");
}

TEST_CASE("classify provided temp precip") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    std::vector<std::vector<double>> temp = {{5.0, 5.0, 15.0, 20.0}, {5.0, 5.0, 18.0, 22.0}};
    std::vector<std::vector<double>> precip = {{200.0, 200.0, 800.0, 1200.0}, {200.0, 200.0, 900.0, 1300.0}};
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.temperature_c = temp;
    opt.precipitation_mm_yr = precip;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    CHECK(res.temperatureSource == "provided");
    CHECK(res.precipitationSource == "provided");
}

TEST_CASE("classify determinism") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult r1 = classifyDomains(g, opt);
    const ClimateDomainsResult r2 = classifyDomains(g, opt);
    CHECK(r1.codes == r2.codes);
    CHECK(r1.labels == r2.labels);
    CHECK(r1.biome_codes == r2.biome_codes);
    CHECK(r1.temperatureSource == r2.temperatureSource);
    CHECK(r1.precipitationSource == r2.precipitationSource);
    CHECK(r1.provenance.temperatureSource == r2.provenance.temperatureSource);
    CHECK(r1.provenance.precipitationSource == r2.provenance.precipitationSource);
}

TEST_CASE("export basic") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    CHECK(fc.get("type").as_string() == "FeatureCollection");
    REQUIRE(fc.contains("features"));
    const auto& features = fc.find("features")->as_array();
    CHECK(!features.empty());
    std::set<int> unique_codes;
    for (const auto& kv : res.codes) unique_codes.insert(kv.second);
    CHECK(features.size() <= unique_codes.size() + 1);
    for (const auto& f : features) {
        CHECK(f.get("type").as_string() == "Feature");
        CHECK(f.contains("geometry"));
        CHECK(f.get("geometry").get("type").as_string() == "MultiPolygon");
        CHECK(f.contains("properties"));
        const auto& p = f.get("properties");
        CHECK(p.contains("code"));
        CHECK(p.contains("label"));
        CHECK(p.contains("color"));
    }
}

TEST_CASE("export water excluded") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const auto& features = fc.find("features")->as_array();
    int total_land_domains = 0;
    for (const auto& f : features) {
        total_land_domains += static_cast<int>(f.get("properties").get("domains").as_number(0.0));
    }
    const int land_count = static_cast<int>(landDomainIds(g).size());
    CHECK(total_land_domains == land_count);
}

TEST_CASE("export determinism") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const std::string j1 = worldsim::dump(exportClimatePolygons(g, res, WaterInput{water}).featureCollection);
    const std::string j2 = worldsim::dump(exportClimatePolygons(g, res, WaterInput{water}).featureCollection);
    CHECK(j1 == j2);
}

TEST_CASE("export antimeridian safe") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}, {}, true).featureCollection;
    const auto& features = fc.find("features")->as_array();
    for (const auto& f : features) {
        const worldsim::JsonValue coords = f.get("geometry").get("coordinates");
        const auto& polys = coords.as_array();
        for (const auto& poly : polys) {
            const auto& ringArr = poly.as_array();
            for (const auto& ring : ringArr) {
                const auto& r = ring.as_array();
                for (std::size_t i = 1; i < r.size(); ++i) {
                    const double lon0 = r[i - 1].as_array()[0].as_number();
                    const double lon1 = r[i].as_array()[0].as_number();
                    CHECK(std::fabs(lon1 - lon0) <= 180.0 + 1e-9);
                }
            }
        }
    }
}

TEST_CASE("export precip banded") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    std::vector<std::vector<double>> precip = {{100.0, 100.0, 800.0, 1200.0}, {100.0, 100.0, 900.0, 1300.0}};
    const worldsim::JsonValue fc = exportClimatePolygons(g, std::map<int, int>{}, WaterInput{water},
                                                         DomainInput{precip}).featureCollection;
    CHECK(fc.get("type").as_string() == "FeatureCollection");
    const auto& features = fc.find("features")->as_array();
    CHECK(!features.empty());
    for (const auto& f : features) {
        const auto& p = f.get("properties");
        CHECK(p.contains("level"));
        CHECK(p.contains("high"));
        CHECK(p.contains("unit"));
        CHECK(p.contains("band"));
        CHECK(p.contains("domains"));
    }
}

TEST_CASE("integration relief builder") {
    std::vector<std::vector<double>> field = {
        {100.0, 100.0, -100.0, -100.0},
        {100.0, 100.0, -100.0, -100.0},
        {100.0, 100.0, -100.0, -100.0},
    };
    std::vector<std::vector<double>> water = {
        {0.0, 0.0, 1.0, 1.0},
        {0.0, 0.0, 1.0, 1.0},
        {0.0, 0.0, 1.0, 1.0},
    };
    ReliefBuildOptions ropt;
    ropt.sea_level = 0.0;
    DomainGraph g = buildReliefDomainGraph(field, water, ropt);
    ClassifyDomainsOptions opt;
    opt.height_m = field;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const auto& features = fc.find("features")->as_array();
    CHECK(!features.empty());
    CHECK(static_cast<int>(features.size()) <= g.n_domains());
    int total = 0;
    for (const auto& f : features) total += static_cast<int>(f.get("properties").get("domains").as_number(0.0));
    CHECK(total == static_cast<int>(landDomainIds(g).size()));
}

TEST_CASE("schema metadata") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    CHECK(!res.provenance.temperatureSource.empty());
    CHECK(!res.provenance.precipitationSource.empty());
    CHECK(res.summary.n_domains == g.n_domains());
    const auto& features = fc.find("features")->as_array();
    for (const auto& f : features) {
        const auto& p = f.get("properties");
        CHECK(p.contains("code"));
        CHECK(p.contains("label"));
        CHECK(p.contains("color"));
        CHECK(p.contains("level"));
    }
}

TEST_CASE("json valid") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const std::string text = worldsim::dump(fc);
    const worldsim::JsonValue parsed = worldsim::parse(text);
    CHECK(parsed.get("type").as_string() == "FeatureCollection");
    CHECK(parsed.contains("features"));
}

TEST_CASE("classify aridity") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    opt.scheme = "aridity";
    const ClimateDomainsResult res = classifyDomains(g, opt);
    for (const auto& kv : res.codes) {
        const int did = kv.first;
        const int code = kv.second;
        const auto it = res.labels.find(did);
        REQUIRE(it != res.labels.end());
        CHECK(it->second == ("aridity-" + std::to_string(code)));
    }
}

TEST_CASE("export units parameter") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    std::vector<std::vector<double>> precip = {{100.0, 100.0, 800.0, 1200.0}, {100.0, 100.0, 900.0, 1300.0}};
    const worldsim::JsonValue fc = exportClimatePolygons(g, std::map<int, int>{}, WaterInput{water},
                                                         DomainInput{precip}, true, nullptr, {}, "mm/yr").featureCollection;
    const auto& features = fc.find("features")->as_array();
    REQUIRE(!features.empty());
    for (const auto& f : features) {
        CHECK(f.get("properties").get("unit").as_string() == "mm/yr");
        const std::string label = f.get("properties").get("label").as_string();
        CHECK(label.find("mm/yr") != std::string::npos);
    }
    const worldsim::JsonValue fc2 = exportClimatePolygons(g, std::map<int, int>{}, WaterInput{water},
                                                          DomainInput{precip}).featureCollection;
    const auto& features2 = fc2.find("features")->as_array();
    REQUIRE(!features2.empty());
    for (const auto& f : features2) {
        CHECK(f.get("properties").get("unit").as_string() == "mm/year");
    }
}

TEST_CASE("export 2d water mask") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water; // 2D raster
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const auto& features = fc.find("features")->as_array();
    int total = 0;
    for (const auto& f : features) total += static_cast<int>(f.get("properties").get("domains").as_number(0.0));
    CHECK(total == static_cast<int>(landDomainIds(g).size()));
}

TEST_CASE("2d raster failure raises") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    std::vector<std::vector<double>> bad = {{1.0, 2.0}, {3.0, std::numeric_limits<double>::quiet_NaN()}};
    ClassifyDomainsOptions opt;
    opt.height_m = bad;
    opt.is_water = water;
    CHECK_THROWS_AS((void)classifyDomains(g, opt), std::invalid_argument);
}

TEST_CASE("export antimeridian crossing") {
    Domain d;
    d.id = 0;
    d.centroid_lon = 0.0;
    d.centroid_lat = 0.5;
    d.area_m2 = 1.0;
    d.polygon = {PolygonPiece{Ring{{-179.0, 0.0}, {179.0, 0.0}, {179.0, 1.0}, {-179.0, 1.0}, {-179.0, 0.0}}}};
    d.neighbors = {};
    d.representative_xyz = climate::Vec3{1.0, 0.0, 0.0};
    d.kind = "land";
    DomainGraph g;
    g.radius_m = 1.0;
    g.domains = {d};
    g.edges = {};

    const worldsim::JsonValue fc = exportClimatePolygons(g, std::map<int, int>{{0, 1}}, WaterInput{false}, {}, true).featureCollection;
    const auto& features = fc.find("features")->as_array();
    REQUIRE(!features.empty());
    for (const auto& f : features) {
        const worldsim::JsonValue coords = f.get("geometry").get("coordinates");
        const auto& polys = coords.as_array();
        for (const auto& poly : polys) {
            const auto& ringArr = poly.as_array();
            for (const auto& ring : ringArr) {
                const auto& r = ring.as_array();
                for (std::size_t i = 1; i < r.size(); ++i) {
                    const double lon0 = r[i - 1].as_array()[0].as_number();
                    const double lon1 = r[i].as_array()[0].as_number();
                    CHECK(std::fabs(lon1 - lon0) <= 180.0 + 1e-9);
                }
            }
        }
    }
}

TEST_CASE("polygon count less than domains") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const auto& features = fc.find("features")->as_array();
    CHECK(static_cast<int>(features.size()) <= g.n_domains());
}

TEST_CASE("area coverage land only") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.is_water = water;
    const ClimateDomainsResult res = classifyDomains(g, opt);
    const worldsim::JsonValue fc = exportClimatePolygons(g, res, WaterInput{water}).featureCollection;
    const auto& features = fc.find("features")->as_array();
    int total = 0;
    for (const auto& f : features) total += static_cast<int>(f.get("properties").get("domains").as_number(0.0));
    CHECK(total == static_cast<int>(landDomainIds(g).size()));
}

TEST_CASE("monthly koppen determinism and full land coverage") {
    auto [height, water] = smallHeightWater();
    DomainGraph g = makeSmallGraph();
    std::vector<std::vector<double>> temp = {{5.0, 5.0, 15.0, 20.0}, {5.0, 5.0, 18.0, 22.0}};
    std::vector<std::vector<double>> precip = {{200.0, 200.0, 800.0, 1200.0}, {200.0, 200.0, 900.0, 1300.0}};
    ClassifyDomainsOptions opt;
    opt.height_m = height;
    opt.temperature_c = temp;
    opt.precipitation_mm_yr = precip;
    opt.is_water = water;
    const ClimateDomainsResult r1 = classifyDomains(g, opt);
    const ClimateDomainsResult r2 = classifyDomains(g, opt);
    CHECK(r1.codes == r2.codes);
    const std::vector<int> land_ids = landDomainIds(g);
    CHECK(static_cast<int>(r1.codes.size()) == static_cast<int>(land_ids.size()));
    for (int did : land_ids) {
        const auto it = r1.codes.find(did);
        REQUIRE(it != r1.codes.end());
        CHECK(it->second >= 0);
    }
    CHECK(r1.provenance.proxy.sbar_w_m2 == "monthly_insolation (insolation.monthly_flux_cells)");
    CHECK(r1.provenance.proxy.precip_month == "monthly_precip_climatology_cells");
}

// --- climate/polygons helpers (from test_climate_polygons.py) ---

TEST_CASE("climate polygons colorHex and bandColor") {
    const std::string c0 = climate::colorHex(0, 4);
    const std::string c1 = climate::colorHex(1, 4);
    CHECK(c0.size() == 7);
    CHECK(c0[0] == '#');
    CHECK(c1.size() == 7);
    CHECK(c0 != c1);
    const std::string b0 = climate::bandColor(0.0);
    const std::string b1 = climate::bandColor(1.0);
    CHECK(b0.size() == 7);
    CHECK(b1.size() == 7);
    CHECK(b0 != b1);
}

TEST_CASE("climate polygons precipBandStep") {
    std::vector<double> precip = {100.0, 100.0, 800.0, 1200.0, 100.0, 100.0, 900.0, 1300.0};
    std::vector<bool> land = {false, false, true, true, false, false, true, true};
    const climate::PrecipBandStep st = climate::precipBandStep(precip, &land);
    CHECK(st.step > 0.0);
    CHECK(st.lo <= 800.0);
    CHECK(st.hi >= 1300.0);
}

TEST_CASE("climate polygons categorical collection has polygons per code") {
    // 8x4 grid: left half code 33, right half 105.
    std::vector<std::vector<int>> grid(4, std::vector<int>(8, 0));
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 8; ++i) grid[j][i] = (i < 4) ? 33 : 105;
    }
    auto labeler = [](int c) -> std::string {
        if (c == 33) return "Af";
        if (c == 105) return "Cfb";
        return std::to_string(c);
    };
    const worldsim::JsonValue coll = climate::categorical_collection(grid, labeler, 0.3);
    CHECK(coll.get("type").as_string() == "FeatureCollection");
    const auto& features = coll.find("features")->as_array();
    CHECK(features.size() == 2);
    std::vector<std::string> got;
    for (const auto& f : features) {
        CHECK(f.get("geometry").get("type").as_string() == "MultiPolygon");
        CHECK(!f.get("geometry").get("coordinates").as_array().empty());
        const std::string color = f.get("properties").get("color").as_string();
        CHECK(color.size() == 7);
        CHECK(color[0] == '#');
        got.push_back(f.get("properties").get("label").as_string());
    }
    std::sort(got.begin(), got.end());
    CHECK(got == std::vector<std::string>({"Af", "Cfb"}));
}

TEST_CASE("climate polygons banded collection gradient") {
    std::vector<std::vector<double>> grid(4, std::vector<double>(8, 0.0));
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 8; ++i) grid[j][i] = 100.0 * static_cast<double>(i) / 7.0;
    }
    const worldsim::JsonValue coll = climate::banded_collection(grid, 25.0, "mm/year", 0.3, 90.0);
    const auto& features = coll.find("features")->as_array();
    CHECK(features.size() >= 2);
    for (const auto& f : features) {
        CHECK(f.get("geometry").get("type").as_string() == "MultiPolygon");
        CHECK(f.get("properties").contains("level"));
        CHECK(f.get("properties").contains("label"));
    }
}


