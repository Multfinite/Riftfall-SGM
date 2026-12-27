#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/artifacts.hpp"
#include "riftfall/sgm/gen/plates.hpp"
#include "riftfall/sgm/gen/params.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <cmath>
#include <numbers>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace riftfall::sgm::gen;
namespace fs = std::filesystem;

static std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static std::vector<std::vector<double>> make_field(int nx, int ny) {
    std::vector<std::vector<double>> field(ny + 1, std::vector<double>(nx + 1, 0.0));
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            field[j][i] = 2000.0 * std::sin(2.0 * std::numbers::pi * i / nx) * std::cos(2.0 * std::numbers::pi * j / ny)
                        + 1000.0 * std::cos(std::numbers::pi * i / nx) * std::sin(std::numbers::pi * j / ny);
    return field;
}

static PlanetParams make_params(int nx, int ny, const std::string& geom) {
    PlanetParams params;
    params.grid = {nx, ny};
    params.band_step_m = 1000.0;
    params.band_range_low_m = -4000.0;
    params.band_range_high_m = 4000.0;
    params.vector_lat_clamp_deg = 90.0;
    params.band_geometry = geom;
    return params;
}

TEST_CASE("gen artifacts lake_mask_from_lakes") {
    Lake lk;
    lk.cells = { {0,0}, {1,2} };
    std::vector<Lake> lakes = {lk};
    auto m = lake_mask_from_lakes(lakes, 3, 4);
    CHECK(m.size() == 4);
    CHECK(m[0].size() == 3);
    CHECK(m[0][0] == 1);
    CHECK(m[2][1] == 1);
    CHECK(m[1][0] == 0);
}

TEST_CASE("gen artifacts run_relief_stage polygons") {
    const int nx = 12, ny = 6;
    auto plates = build_plates(0x5eedULL, 360.0, 180.0, 6);
    auto field = make_field(nx, ny);
    auto params = make_params(nx, ny, "polygons");

    fs::path base = fs::temp_directory_path() / "artifacts_poly";
    fs::remove_all(base);
    fs::create_directories(base);
    fs::path maps1 = base / "run1";
    fs::path maps2 = base / "run2";

    auto res = run_relief_stage(maps1, 0x5eedULL, plates, field, 360.0, 180.0, "pcg32", params);

    // file existence
    for (const char* f : {"tectonics.svg","relief.svg","water.svg","plates.geojson","plate-poles.geojson",
                          "relief.geojson","coast.geojson","water.geojson","relief-hillshade.geojson",
                          "pole-north-relief.geojson","pole-south-relief.geojson",
                          "pole-north-hillshade.geojson","pole-south-hillshade.geojson",
                          "pole-north-coast.geojson","pole-south-coast.geojson",
                          "spin.json","velocity-field.json","velocity-arrows.geojson"}) {
        CHECK(fs::exists(maps1 / f));
    }

    CHECK(res.tectonics_svg_path == (maps1 / "tectonics.svg").string());
    CHECK(res.relief_svg_path == (maps1 / "relief.svg").string());
    CHECK(res.water_svg_path == (maps1 / "water.svg").string());

    // relief_info golden
    CHECK(res.relief_info.get("fieldMinM").as_number() == doctest::Approx(-2000.0));
    CHECK(res.relief_info.get("fieldMaxM").as_number() == doctest::Approx(2000.0));
    CHECK(res.relief_info.get("bands").as_number() == doctest::Approx(8.0));
    CHECK(res.relief_info.get("rectangles").as_number() == doctest::Approx(0.0));
    CHECK(res.relief_info.get("polygons").as_number() == doctest::Approx(8.0));
    CHECK(res.relief_info.get("bandStepM").as_number() == doctest::Approx(1000.0));
    CHECK(res.relief_info.get("bandGeometry").as_string() == "polygons");
    auto ph = res.relief_info.get("poleHeightsM");
    CHECK(ph.as_array()[0].as_number() == doctest::Approx(0.0));
    CHECK(ph.as_array()[1].as_number() == doctest::Approx(0.0));

    // water_info golden
    CHECK(res.water_info.get("lakes").as_number() == doctest::Approx(2.0));
    CHECK(res.water_info.get("lakesTotal").as_number() == doctest::Approx(2.0));
    CHECK(res.water_info.get("rivers").as_number() == doctest::Approx(4.0));
    CHECK(res.water_info.get("largestLakeCells").as_number() == doctest::Approx(11.0));

    // geojson sizes golden
    CHECK(res.geojson_maps.get("plates").as_number() == doctest::Approx(5907.0));
    CHECK(res.geojson_maps.get("platePoles").as_number() == doctest::Approx(1120.0));
    CHECK(res.geojson_maps.get("relief").as_number() == doctest::Approx(11834.0));
    CHECK(res.geojson_maps.get("coast").as_number() == doctest::Approx(746.0));
    CHECK(res.geojson_maps.get("water").as_number() == doctest::Approx(3431.0));
    CHECK(res.geojson_maps.get("hasRelief").as_bool() == true);

    // file bytes recorded in blocks (relief/coast/hillshade files grow after polar merge)
    CHECK(res.geojson_maps.get("plates").as_number() == (double)std::filesystem::file_size(maps1 / "plates.geojson"));

    // hillshade_vector
    CHECK(res.hillshade_vector.get("bytes").as_number() == doctest::Approx(18629.0));
    CHECK(res.hillshade_vector.get("levels").as_number() == doctest::Approx(12.0));

    // pole_relief_vectors numbers
    auto pr = res.pole_relief_vectors;
    CHECK(pr.get("relief").as_object().size() == 2);

    // velocity_field
    CHECK(res.velocity_field.get("maxSpeedMS").as_number() == doctest::Approx(694.968));
    CHECK(res.velocity_field.get("points").as_number() == doctest::Approx(2664.0));
    auto arrows = res.velocity_field.get("arrows");
    CHECK(arrows.get("features").as_number() == doctest::Approx(2664.0));

    // lake_mask
    int masksum = 0;
    for (auto& row : res.lake_mask) for (auto v : row) masksum += v;
    CHECK(masksum == 17);
    CHECK(res.lakes.size() == 2);
    CHECK(res.rivers.size() == 4);

    // JSON parse check
    auto parsed = riftfall::sgm::worldsim::parse(read_file(maps1 / "spin.json"));
    CHECK(parsed.get("schema").as_string() == "planet.spin/1");

    // determinism: rerun byte-identical
    auto res2 = run_relief_stage(maps2, 0x5eedULL, plates, field, 360.0, 180.0, "pcg32", params);
    for (const char* f : {"tectonics.svg","relief.svg","water.svg","plates.geojson","plate-poles.geojson",
                          "relief.geojson","coast.geojson","water.geojson","relief-hillshade.geojson",
                          "spin.json","velocity-field.json","velocity-arrows.geojson"}) {
        CHECK(read_file(maps1 / f) == read_file(maps2 / f));
    }

    // merge polar: relief.geojson has polar features after run
    auto relief_json = riftfall::sgm::worldsim::parse(read_file(maps1 / "relief.geojson"));
    // count polar
    int polar = 0, total = 0;
    auto rfeatures = relief_json.get("features");
    for (auto& f : rfeatures.as_array()) {
        total++;
        auto props = f.get("properties");
        if (props.contains("polar") && props.get("polar").as_bool()) polar++;
    }
    CHECK(polar > 0);

    fs::remove_all(base);
}

TEST_CASE("gen artifacts run_relief_stage rectangles") {
    const int nx = 12, ny = 6;
    auto plates = build_plates(0x5eedULL, 360.0, 180.0, 6);
    auto field = make_field(nx, ny);
    auto params = make_params(nx, ny, "rectangles");

    fs::path maps = fs::temp_directory_path() / "artifacts_rect";
    fs::remove_all(maps);
    fs::create_directories(maps);

    auto res = run_relief_stage(maps, 0x5eedULL, plates, field, 360.0, 180.0, "pcg32", params);

    CHECK(res.relief_info.get("bands").as_number() == doctest::Approx(4.0));
    CHECK(res.relief_info.get("rectangles").as_number() == doctest::Approx(24.0));
    CHECK(res.relief_info.get("polygons").as_number() == doctest::Approx(0.0));
    CHECK(res.geojson_maps.get("hasRelief").as_bool() == false);
    CHECK(!fs::exists(maps / "relief.geojson"));
    CHECK(fs::exists(maps / "water.geojson"));

    fs::remove_all(maps);
}
