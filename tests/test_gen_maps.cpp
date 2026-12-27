#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/maps.hpp"
#include "riftfall/sgm/gen/plates.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace riftfall::sgm::gen;

static std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

TEST_CASE("maps parse_seed") {
    CHECK(parse_seed("0x5eed") == 0x5eedULL);
    CHECK(parse_seed("feed") == 65261ULL);
    CHECK(parse_seed("12345") == 12345ULL);
    CHECK(parse_seed(" 0X5EED ") == 0x5eedULL);
    CHECK(parse_seed("0x5EED") == 0x5eedULL);
    CHECK_THROWS_AS(parse_seed("zzz"), std::invalid_argument);
    CHECK_THROWS_AS(parse_seed(""), std::invalid_argument);
    CHECK_THROWS_AS(parse_seed("12 3"), std::invalid_argument);
}

TEST_CASE("maps parse_seed roundtrip hex") {
    CHECK(seed_hex(0x5eedULL) == "0x5eed");
    CHECK(seed_hex(0ULL) == "0x0");
}

TEST_CASE("maps coverage") {
    Plate p;
    p.plate_id = 1;
    p.cells = { { {0.0,0.0}, {360.0,0.0}, {360.0,180.0}, {0.0,180.0} } };
    std::vector<Plate> plates = {p};
    auto r = coverage(plates, 360.0, 180.0, 2);
    CHECK(r.samples == 4);
    CHECK(r.exact == 4);
    CHECK(r.ambiguous == 0);
    CHECK(r.missing == 0);
    CHECK(r.fraction == doctest::Approx(1.0));
}

TEST_CASE("maps build_tectonics_svg") {
    Plate p1, p2;
    p1.plate_id = 1; p1.crust = "continental"; p1.pole_lat = 5.0; p1.pole_lon = 6.0; p1.omega_deg_my = 0.1;
    p1.cells = { { {0.0,0.0}, {10.0,0.0}, {10.0,10.0}, {0.0,10.0} } };
    p1.outline = p1.cells;
    p2.plate_id = 2; p2.crust = "oceanic"; p2.pole_lat = 7.0; p2.pole_lon = 8.0; p2.omega_deg_my = 0.2;
    p2.cells = { { {10.0,0.0}, {20.0,0.0}, {20.0,10.0}, {10.0,10.0} } };
    p2.outline = p2.cells;
    std::vector<Plate> plates = {p1, p2};
    std::string svg = build_tectonics_svg(0x5EEDULL, plates, 40.0, 20.0, "alg");
    CHECK(svg.find("Riftfall \xE2\x80\x94 tectonics, 0x5eed, alg") != std::string::npos);
    CHECK(svg.find("data-plate=\"1\"") != std::string::npos);
    CHECK(svg.find("data-plate=\"2\"") != std::string::npos);
    CHECK(svg.find("</svg>") != std::string::npos);
}

TEST_CASE("maps build_relief_svg rectangles") {
    int nx = 4, ny = 3;
    std::vector<std::vector<double>> field(ny + 1, std::vector<double>(nx + 1));
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            field[j][i] = static_cast<double>(i + j);
    PlanetParams params;
    params.grid = {nx, ny};
    params.band_step_m = 2.0;
    params.band_range_low_m = 0.0;
    params.band_range_high_m = 8.0;
    params.band_geometry = "rectangles";
    auto res = build_relief_svg(0x5EEDULL, {}, field, 40.0, 20.0, "alg", params);
    const std::string& svg = res.first;
    const JsonValue& info = res.second;
    CHECK(info.get("fieldMinM").as_number() == doctest::Approx(0.0));
    CHECK(info.get("fieldMaxM").as_number() == doctest::Approx(7.0));
    CHECK(info.get("bands").as_number() == doctest::Approx(4.0));
    CHECK(info.get("rectangles").as_number() == doctest::Approx(8.0));
    CHECK(info.get("polygons").as_number() == doctest::Approx(0.0));
    CHECK(svg.find("elevation-band") != std::string::npos);
}

TEST_CASE("maps build_relief_svg polygons") {
    int nx = 4, ny = 3;
    std::vector<std::vector<double>> field(ny + 1, std::vector<double>(nx + 1));
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            field[j][i] = static_cast<double>(i + j);
    PlanetParams params;
    params.grid = {nx, ny};
    params.band_step_m = 2.0;
    params.band_range_low_m = 0.0;
    params.band_range_high_m = 8.0;
    params.band_geometry = "polygons";
    params.band_grid_step = 1;
    auto res = build_relief_svg(0x5EEDULL, {}, field, 40.0, 20.0, "alg", params);
    const JsonValue& info = res.second;
    CHECK(info.get("bandGeometry").as_string() == "polygons");
    CHECK(info.get("polygons").as_number() > 0.0);
}

TEST_CASE("maps build_water_svg") {
    int nx = 4, ny = 3;
    std::vector<std::vector<double>> field(ny + 1, std::vector<double>(nx + 1, 0.0));
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            field[j][i] = (i - 2.0) * (i - 2.0) + (j - 1.5) * (j - 1.5);
    PlanetParams params;
    params.grid = {nx, ny};
    params.lake_depth_min_m = 0.5;
    params.lake_depth_max_m = 10.0;
    params.lake_min_area_divisor = 2;
    params.max_lakes = 10;
    params.max_rivers = 10;
    params.river_min_width_m = 1.0;
    params.river_min_depth_m = 0.1;
    params.planet_radius_km = 100.0;
    auto res = build_water_svg(0x5EEDULL, {}, field, 40.0, 20.0, "alg", params);
    const JsonValue& info = res.info;
    CHECK(info.get("lakes").as_number() >= 1.0);
    CHECK(info.get("lakesTotal").as_number() >= 1.0);
    CHECK(info.get("ocean").as_object().size() == 3);
    CHECK(res.svg.find("water-body") != std::string::npos);
    CHECK(res.lakes.size() >= 1);
}

TEST_CASE("maps polar_profile") {
    int nx = 3, ny = 2;
    std::vector<std::vector<double>> field = {
        {1.0, 2.0, 3.0, 4.0},
        {4.0, 5.0, 6.0, 7.0},
        {7.0, 8.0, 9.0, 10.0}
    };
    JsonValue pp = polar_profile(field, nx, ny, 80.0, 2, 3);
    CHECK(pp.is_object());
    CHECK(pp.get("north").as_array().size() == 2);
    CHECK(pp.get("south").as_array().size() == 2);
    CHECK(pp.get("north").as_array()[0].get("heightsM").as_array().size() == 3);
}

TEST_CASE("maps write_geojson_maps") {
    Plate p;
    p.plate_id = 1; p.crust = "continental"; p.pole_lat = 5.0; p.pole_lon = 6.0; p.omega_deg_my = 0.1;
    p.radius_deg = 1.0; p.mean_height_m = 2.0; p.area_value = 100.0;
    p.cells = { { {0.0,0.0}, {10.0,0.0}, {10.0,10.0}, {0.0,10.0} } };
    p.outline = p.cells;
    std::vector<Plate> plates = {p};
    std::vector<std::vector<std::pair<double,double>>> coast = { { {0.0,0.0}, {10.0,10.0} } };
    PlanetParams params;
    params.grid = {4, 3};
    params.river_simplify_deg = 0.03;
    auto tmp = std::filesystem::temp_directory_path() / "w33m_maps_test";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    auto res = write_geojson_maps(tmp, plates, nullptr, coast, {}, {}, params, 40.0, 20.0);
    CHECK(res.plates > 0);
    CHECK(res.platePoles > 0);
    CHECK(res.coast > 0);
    CHECK(res.water > 0);
    CHECK(res.hasRelief == false);
    CHECK(std::filesystem::exists(tmp / "plates.geojson"));
    CHECK(std::filesystem::exists(tmp / "plate-poles.geojson"));
    CHECK(std::filesystem::exists(tmp / "coast.geojson"));
    CHECK(std::filesystem::exists(tmp / "water.geojson"));
    // round-trip
    JsonValue jv = riftfall::sgm::worldsim::parse(read_file(tmp / "plates.geojson"));
    CHECK(jv.get("type").as_string() == "FeatureCollection");
    CHECK(jv.get("features").as_array().size() == 1);
    std::filesystem::remove_all(tmp);
}

TEST_CASE("maps py_round banker") {
    CHECK(py_round(2.5, 0) == doctest::Approx(2.0));
    CHECK(py_round(3.5, 0) == doctest::Approx(4.0));
}
