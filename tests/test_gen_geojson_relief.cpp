#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// [G] Golden/structure tests for gen/{geojson,palette,bands,isobands}.hpp
// Ported from tools/planet-gen/tests/test_geojson.py and test_relief.py (bands/isobands parts).
// Goldens collected with W:\Python\Python311 (numpy 2.4.6), PYTHONPATH=.../tools/planet-gen.

#include "riftfall/sgm/gen/bands.hpp"
#include "riftfall/sgm/gen/geojson.hpp"
#include "riftfall/sgm/gen/isobands.hpp"
#include "riftfall/sgm/gen/palette.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using riftfall::sgm::gen::Band;
using riftfall::sgm::gen::BandsResult;
using riftfall::sgm::gen::Isoband;
using riftfall::sgm::gen::LakeView;
using riftfall::sgm::gen::PlateView;
using riftfall::sgm::worldsim::JsonValue;

namespace {

double ring_area(const std::vector<std::pair<double,double>>& ring) {
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
        const double x0 = ring[i].first;
        const double y0 = ring[i].second;
        const double x1 = ring[i + 1].first;
        const double y1 = ring[i + 1].second;
        total += x0 * y1 - x1 * y0;
    }
    return std::fabs(total) / 2.0;
}

double polygon_area(const std::vector<std::vector<std::pair<double,double>>>& poly) {
    if (poly.empty()) return 0.0;
    double a = ring_area(poly[0]);
    for (std::size_t i = 1; i < poly.size(); ++i) a -= ring_area(poly[i]);
    return a;
}

double polygons_area(const std::vector<std::vector<std::vector<std::pair<double,double>>>>& polys) {
    double total = 0.0;
    for (const auto& p : polys) total += polygon_area(p);
    return total;
}

bool json_has_key(const JsonValue& v, const std::string& key) {
    return v.is_object() && v.find(key) != nullptr;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return s;
}

} // namespace

TEST_CASE("palette: defaults and field_color goldens") {
    const auto defs = riftfall::sgm::gen::default_glyph_palette();
    CHECK(defs.at("velocity") == "#f0d264");
    CHECK(defs.at("wind") == "#5ec8d8");
    CHECK(defs.at("current") == "#4a90d9");

    const auto norm = riftfall::sgm::gen::normalize_palette(nullptr);
    CHECK(norm.at("velocity") == "#f0d264");

    CHECK(riftfall::sgm::gen::field_color("velocity", 0.0, 10.0) == "#bead71");
    CHECK(riftfall::sgm::gen::field_color("velocity", 5.0, 10.0) == "#d7c06a");
    CHECK(riftfall::sgm::gen::field_color("velocity", 10.0, 10.0) == "#f0d264");
    CHECK(riftfall::sgm::gen::field_color("wind", 3.0, 10.0) == "#69b1bc");
    CHECK(riftfall::sgm::gen::field_color("current", 10.0, 10.0) == "#4a90d9");

    bool threw = false;
    try {
        std::map<std::string,std::string> bad;
        bad["velocity"] = "bad";
        (void)riftfall::sgm::gen::normalize_palette(&bad);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("bands: levels/index/bands_from_cells goldens") {
    const auto levels = riftfall::sgm::gen::band_levels(-2000.0, 2000.0, 250.0);
    REQUIRE(levels.size() == 17);
    CHECK(levels[0] == doctest::Approx(-2000.0));
    CHECK(levels[1] == doctest::Approx(-1750.0));
    CHECK(levels[2] == doctest::Approx(-1500.0));
    CHECK(levels[16] == doctest::Approx(2000.0));

    const auto idx = riftfall::sgm::gen::band_index(-100.0, levels);
    REQUIRE(idx.has_value());
    CHECK(idx.value() == 7);
    CHECK_FALSE(riftfall::sgm::gen::band_index(-3000.0, levels).has_value());
    CHECK_FALSE(riftfall::sgm::gen::band_index(2000.0, levels).has_value());

    const std::vector<std::vector<double>> vals = {
        {0.0, 0.0, 0.0},
        {0.0, 10.0, 10.0},
        {0.0, 10.0, 10.0}
    };
    const BandsResult br = riftfall::sgm::gen::bands_from_cells(vals, 2, 2, {0.0, 5.0, 10.0});
    CHECK(br.rect_count == 3);
    REQUIRE(br.bands.size() == 2);
    CHECK(br.bands[0].low == doctest::Approx(0.0));
    CHECK(br.bands[0].high == doctest::Approx(5.0));
    REQUIRE(br.bands[0].rects.size() == 1);
    CHECK(br.bands[0].rects[0].x0 == doctest::Approx(0.0));
    CHECK(br.bands[0].rects[0].y0 == doctest::Approx(0.0));
    CHECK(br.bands[0].rects[0].x1 == doctest::Approx(1.0));
    CHECK(br.bands[0].rects[0].y1 == doctest::Approx(1.0));
    CHECK(br.bands[1].low == doctest::Approx(5.0));
    CHECK(br.bands[1].high == doctest::Approx(10.0));
    REQUIRE(br.bands[1].rects.size() == 2);
    CHECK(br.bands[1].rects[0].x0 == doctest::Approx(1.0));
    CHECK(br.bands[1].rects[0].y0 == doctest::Approx(0.0));
    CHECK(br.bands[1].rects[0].x1 == doctest::Approx(2.0));
    CHECK(br.bands[1].rects[0].y1 == doctest::Approx(1.0));
    CHECK(br.bands[1].rects[1].x0 == doctest::Approx(0.0));
    CHECK(br.bands[1].rects[1].y0 == doctest::Approx(1.0));
    CHECK(br.bands[1].rects[1].x1 == doctest::Approx(1.0));
    CHECK(br.bands[1].rects[1].y1 == doctest::Approx(2.0));
}

TEST_CASE("isobands: build_bands synthetic field (determinism + structure)") {
    const int nx = 60;
    const int ny = 30;
    std::vector<std::vector<double>> field(static_cast<std::size_t>(ny + 1),
                                           std::vector<double>(static_cast<std::size_t>(nx + 1), 0.0));
    for (int j = 0; j <= ny; ++j) {
        for (int i = 0; i <= nx; ++i) {
            const double dx = static_cast<double>(i - 30);
            const double dy = static_cast<double>(j - 15);
            field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 500.0 - 25.0 * std::sqrt(dx * dx + dy * dy);
        }
    }
    const auto levels = riftfall::sgm::gen::band_levels(-2000.0, 2000.0, 250.0);
    const auto bands = riftfall::sgm::gen::build_bands(field, nx, ny, levels, 360.0, 180.0, 0.05, 1);

    std::vector<Isoband> filled;
    for (const auto& b : bands) {
        if (!b.polygons.empty()) filled.push_back(b);
    }
    CHECK(filled.size() >= 3);

    // highest band has smaller area than whole world
    const Isoband* top = &filled[0];
    for (const auto& b : filled) {
        if (b.low > top->low) top = &b;
    }
    double top_area = 0.0;
    for (const auto& poly : top->polygons) top_area += polygon_area(poly);
    CHECK(top_area > 0.0);
    CHECK(top_area < 0.25 * 360.0 * 180.0);

    // base band covers whole world
    REQUIRE(bands.size() > 0);
    double base_area = 0.0;
    for (const auto& poly : bands[0].polygons) base_area += polygon_area(poly);
    CHECK(std::fabs(base_area - 360.0 * 180.0) < 1.0);

    // determinism
    const auto bands2 = riftfall::sgm::gen::build_bands(field, nx, ny, levels, 360.0, 180.0, 0.05, 1);
    REQUIRE(bands2.size() == bands.size());
    for (std::size_t i = 0; i < bands.size(); ++i) {
        CHECK(bands2[i].polygons.size() == bands[i].polygons.size());
        CHECK(bands2[i].low == doctest::Approx(bands[i].low));
    }
}

TEST_CASE("isobands: polar cap closure (test_relief port)") {
    const int cap_nx = 120;
    const int cap_ny = 60;
    std::vector<std::vector<double>> cap_field(static_cast<std::size_t>(cap_ny + 1),
                                               std::vector<double>(static_cast<std::size_t>(cap_nx + 1), 0.0));
    for (int j = 0; j <= cap_ny; ++j) {
        const double v = 210.0 - 21.0 * (static_cast<double>(j) * 180.0 / static_cast<double>(cap_ny));
        for (int i = 0; i <= cap_nx; ++i) cap_field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = v;
    }
    const auto cap_bands = riftfall::sgm::gen::build_bands(cap_field, cap_nx, cap_ny, {0.0, 250.0},
                                                           360.0, 180.0, 0.0, 1, {0.0}, 85.0);
    REQUIRE(cap_bands.size() == 1);

    const double drop = std::round((90.0 - 85.0) / 180.0 * static_cast<double>(cap_ny));
    const double cap_top = 90.0 - drop * 180.0 / static_cast<double>(cap_ny);
    const double expected = 360.0 * (cap_top - 80.0);
    const double cap_area = polygons_area(cap_bands[0].polygons);
    CHECK(std::fabs(cap_area - expected) < 0.05 * expected);

    double longest = 0.0;
    for (const auto& b : cap_bands) {
        for (const auto& poly : b.polygons) {
            for (const auto& ring : poly) {
                for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
                    const double jump = std::fabs(ring[i + 1].first - ring[i].first);
                    const double maxlat = std::max(std::fabs(ring[i].second), std::fabs(ring[i + 1].second));
                    if (maxlat < 78.0) {
                        if (jump > longest) longest = jump;
                    }
                }
            }
        }
    }
    CHECK(longest < 45.0);
}

TEST_CASE("geojson: split_antimeridian") {
    const std::vector<std::pair<double,double>> line = {{179.0,0.0},{-179.0,1.0},{-178.0,2.0}};
    const auto parts = riftfall::sgm::gen::split_antimeridian(line);
    REQUIRE(parts.size() == 1);
    REQUIRE(parts[0].size() == 2);
    CHECK(parts[0][0].first == doctest::Approx(-179.0));
    CHECK(parts[0][0].second == doctest::Approx(1.0));
    CHECK(parts[0][1].first == doctest::Approx(-178.0));
    CHECK(parts[0][1].second == doctest::Approx(2.0));

    const std::vector<std::pair<double,double>> line2 = {{0.0,0.0},{1.0,1.0}};
    const auto parts2 = riftfall::sgm::gen::split_antimeridian(line2);
    REQUIRE(parts2.size() == 1);
    REQUIRE(parts2[0].size() == 2);
}

TEST_CASE("geojson: coast and water collections structure") {
    const std::vector<std::vector<std::pair<double,double>>> chains = {
        {{0.0,0.0},{1.0,1.0}},
        {{-10.0,5.0},{-9.0,6.0},{-8.0,7.0}}
    };
    const JsonValue coast = riftfall::sgm::gen::coast_collection(chains);
    CHECK(coast.get("type").as_string() == "FeatureCollection");
    REQUIRE(coast.get("features").is_array());
    CHECK(coast.get("features").as_array().size() == 2);
    const JsonValue feats0 = coast.get("features"); const auto& f0 = feats0.as_array()[0];
    CHECK(f0.get("geometry").get("type").as_string() == "LineString");
    CHECK(f0.get("properties").get("kind").as_string() == "coast");

    std::vector<std::vector<std::vector<std::pair<double,double>>>> land;
    std::vector<LakeView> lakes;
    LakeView lk;
    lk.cx = 3.0; lk.cy = 4.0; lk.area_cells = 12; lk.level = 120.0;
    lakes.push_back(lk);
    std::vector<std::vector<std::pair<double,double>>> rivers = {{{0.0,0.0},{1.0,0.5}}};
    const JsonValue water = riftfall::sgm::gen::water_collection(land, lakes, rivers, 60, 30, 360.0, 180.0);
    const JsonValue wf0 = water.get("features"); const auto& wf = wf0.as_array();
    REQUIRE(wf.size() == 3);
    CHECK(wf[0].get("properties").get("kind").as_string() == "ocean");
    CHECK(wf[1].get("properties").get("kind").as_string() == "lake");
    CHECK(wf[2].get("properties").get("kind").as_string() == "river");

    // lake coords golden: [-159.0, 63.0]
    const JsonValue lc0 = wf[1].get("geometry").get("coordinates"); const auto& lc = lc0.as_array();
    REQUIRE(lc.size() == 2);
    CHECK(lc[0].as_number() == doctest::Approx(-159.0));
    CHECK(lc[1].as_number() == doctest::Approx(63.0));
    CHECK(wf[1].get("properties").get("areaCells").as_number() == doctest::Approx(12.0));
    CHECK(wf[1].get("properties").get("surfaceM").as_number() == doctest::Approx(120.0));
}

TEST_CASE("geojson: plates_collection and plate_poles_collection") {
    std::vector<PlateView> plates;
    PlateView a;
    a.plate_id = 1;
    a.crust = "continental";
    a.pole_lat = 10.0;
    a.pole_lon = 20.0;
    a.omega_deg_my = 0.5;
    a.radius_deg = 30.0;
    a.mean_height_m = 400.0;
    a.area_value = 32400.0; // half world
    a.outline = { {{0.0,0.0},{180.0,0.0},{180.0,180.0},{0.0,180.0},{0.0,0.0}} };
    plates.push_back(a);
    PlateView b;
    b.plate_id = 2;
    b.crust = "oceanic";
    b.pole_lat = -10.0;
    b.pole_lon = -30.0;
    b.omega_deg_my = -0.25;
    b.radius_deg = 20.0;
    b.mean_height_m = -3000.0;
    b.area_value = 32400.0;
    b.outline = { {{180.0,0.0},{360.0,0.0},{360.0,180.0},{180.0,180.0},{180.0,0.0}} };
    plates.push_back(b);

    const double total_area = 64800.0;
    const JsonValue col = riftfall::sgm::gen::plates_collection(plates, total_area);
    CHECK(col.get("type").as_string() == "FeatureCollection");
    const JsonValue featsV = col.get("features"); const auto& feats = featsV.as_array();
    REQUIRE(feats.size() == 2);

    // area fractions sum ~1
    double sum = 0.0;
    for (const auto& f : feats) sum += f.get("properties").get("areaFraction").as_number();
    CHECK(std::fabs(sum - 1.0) < 5e-3);

    // coords in degrees range
    for (const auto& f : feats) {
        const JsonValue polysV = f.get("geometry").get("coordinates"); const auto& polys = polysV.as_array();
        for (const auto& poly : polys) {
            for (const auto& ring : poly.as_array()) {
                for (const auto& pt : ring.as_array()) {
                    const double lon = pt.as_array()[0].as_number();
                    const double lat = pt.as_array()[1].as_number();
                    CHECK(lon >= -180.0001);
                    CHECK(lon <= 180.0001);
                    CHECK(lat >= -90.0001);
                    CHECK(lat <= 90.0001);
                }
            }
        }
    }

    // poles
    const JsonValue poles = riftfall::sgm::gen::plate_poles_collection(plates);
    const JsonValue pfV = poles.get("features"); const auto& pf = pfV.as_array();
    REQUIRE(pf.size() == 2);
    for (const auto& f : pf) {
        CHECK(f.get("geometry").get("type").as_string() == "Point");
        const auto& props = f.get("properties");
        CHECK(json_has_key(props, "plateId"));
        CHECK(json_has_key(props, "crust"));
        CHECK(json_has_key(props, "poleLat"));
        CHECK(json_has_key(props, "poleLon"));
        CHECK(json_has_key(props, "omegaDegMy"));
        const JsonValue cV = f.get("geometry").get("coordinates");        const auto& c = cV.as_array();
        CHECK(c[0].as_number() == doctest::Approx(props.get("poleLon").as_number()));
        CHECK(c[1].as_number() == doctest::Approx(props.get("poleLat").as_number()));
    }

    // dict-like overload from properties
    JsonValue::Storage arrStorage = riftfall::sgm::worldsim::JsonArray{};
    JsonValue arr(std::get<riftfall::sgm::worldsim::JsonArray>(arrStorage));
    riftfall::sgm::worldsim::JsonArray arr2;
    for (const auto& f : feats) {
        arr2.push_back(f.get("properties"));
    }
    const JsonValue poles2 = riftfall::sgm::gen::plate_poles_collection(arr2);
    CHECK(riftfall::sgm::gen::dump_geojson(poles2) == riftfall::sgm::gen::dump_geojson(poles));

    // determinism
    const JsonValue poles3 = riftfall::sgm::gen::plate_poles_collection(plates);
    CHECK(riftfall::sgm::gen::dump_geojson(poles3) == riftfall::sgm::gen::dump_geojson(poles));
}

TEST_CASE("geojson: relief_collection and write_collection round-trip") {
    // build small isobands then relief collection
    const int nx = 60;
    const int ny = 30;
    std::vector<std::vector<double>> field(static_cast<std::size_t>(ny + 1),
                                           std::vector<double>(static_cast<std::size_t>(nx + 1), 0.0));
    for (int j = 0; j <= ny; ++j) {
        for (int i = 0; i <= nx; ++i) {
            const double dx = static_cast<double>(i - 30);
            const double dy = static_cast<double>(j - 15);
            field[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = 500.0 - 25.0 * std::sqrt(dx * dx + dy * dy);
        }
    }
    const auto levels = riftfall::sgm::gen::band_levels(-2000.0, 2000.0, 250.0);
    const auto bands = riftfall::sgm::gen::build_bands(field, nx, ny, levels, 360.0, 180.0, 0.05, 1);

    std::vector<Isoband> filled;
    for (const auto& b : bands) {
        if (!b.polygons.empty()) filled.push_back(b);
    }
    REQUIRE(filled.size() >= 3);

    std::vector<std::string> colors(filled.size(), "#112233");
    const JsonValue relief = riftfall::sgm::gen::relief_collection(filled, colors);
    CHECK(relief.get("type").as_string() == "FeatureCollection");
    const JsonValue rfV = relief.get("features"); const auto& rf = rfV.as_array();
    CHECK(rf.size() == filled.size());
    bool has_props = true;
    for (const auto& f : rf) {
        const bool ok = json_has_key(f.get("properties"), "levelM");
        const bool ok2 = json_has_key(f.get("properties"), "color");
        if (!ok) has_props = false;
        if (!ok2) has_props = false;
    }
    CHECK(has_props);

    // write_collection round-trip
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "riftfall_test_geojson_relief.json";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    const std::size_t nbytes = riftfall::sgm::gen::write_collection(tmp.string(), relief);
    CHECK(nbytes > 0);
    const std::string text = read_file(tmp);
    CHECK(text.size() == nbytes);
    // round-trip parse
    const JsonValue parsed = riftfall::sgm::worldsim::parse(text);
    CHECK(parsed.get("type").as_string() == "FeatureCollection");
    CHECK(parsed.get("features").as_array().size() == rf.size());
    // compact format: no spaces after ':' or ',' (starts with {"type":...)
    CHECK(text.find("\"type\":\"FeatureCollection\"") != std::string::npos);
    std::filesystem::remove(tmp, ec);
}
