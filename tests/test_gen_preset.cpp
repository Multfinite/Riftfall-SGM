#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// [G] Tests for planet generator preset loader (gen/preset.hpp).
// Preset JSON schema: planet.preset/1.

#include "riftfall/sgm/gen/preset.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <filesystem>
#include <fstream>
#include <string>

using namespace riftfall::sgm::gen;
namespace fs = std::filesystem;
namespace worldsim = riftfall::sgm::worldsim;

namespace {

fs::path writeTempPreset(const std::string& name, const std::string& content) {
    const fs::path p = fs::temp_directory_path() / name;
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    return p;
}

} // namespace

TEST_CASE("preset loader: full preset file applies options and params") {
    const std::string content = R"JSON({
  "schema": "planet.preset/1",
  "name": "unit-test",
  "description": "preset loader test",
  "seed": "0x1234",
  "width": 360.0,
  "height": 180.0,
  "rng": "pcg32",
  "exportFields": "annual",
  "fieldFormat": "json",
  "exportOnReady": false,
  "params": {
    "grid": "96 48",
    "plates_min": 96,
    "plates_max": 140,
    "plate_radius_min_deg": 2.0,
    "plate_radius_max_deg": 26.0,
    "plate_radius_weight": 4.0,
    "plate_area_spread_min": 0.02,
    "plate_area_spread_max": 50.0,
    "plate_points_min": 5,
    "plate_points_max": 60,
    "land_fraction": 0.35,
    "band_step_m": 1000,
    "landforms_enabled": false,
    "band_geometry": "isobands",
    "plugin.custom": "on"
  }
})JSON";
    const fs::path p = writeTempPreset("riftfall_test_preset_full.json", content);
    const LoadedPreset lp = load_preset(p);
    CHECK(lp.schema == "planet.preset/1");
    CHECK(lp.name == "unit-test");
    CHECK(lp.description == "preset loader test");
    CHECK(lp.options.seed == 0x1234ULL);
    CHECK(lp.options.width == doctest::Approx(360.0));
    CHECK(lp.options.height == doctest::Approx(180.0));
    CHECK(lp.options.algorithm == "pcg32");
    CHECK(lp.options.export_fields == "annual");
    CHECK(lp.options.field_format == "json");
    CHECK(lp.options.export_on_ready == false);
    CHECK(lp.params.grid[0] == 96);
    CHECK(lp.params.grid[1] == 48);
    CHECK(lp.params.plates_min == 96);
    CHECK(lp.params.plates_max == 140);
    CHECK(lp.params.plate_radius_min_deg == doctest::Approx(2.0));
    CHECK(lp.params.plate_radius_max_deg == doctest::Approx(26.0));
    CHECK(lp.params.plate_radius_weight == doctest::Approx(4.0));
    CHECK(lp.params.plate_area_spread_min == doctest::Approx(0.02));
    CHECK(lp.params.plate_area_spread_max == doctest::Approx(50.0));
    CHECK(lp.params.plate_points_min == 5);
    CHECK(lp.params.plate_points_max == 60);
    CHECK(lp.params.land_fraction == doctest::Approx(0.35));
    CHECK(lp.params.band_step_m == doctest::Approx(1000.0));
    CHECK(lp.params.landforms_enabled == false);
    CHECK(lp.params.band_geometry == "isobands");
    REQUIRE(lp.params.plugin_overrides.size() == 1);
    CHECK(lp.params.plugin_overrides[0] == "plugin.custom=on");
    CHECK(lp.applied_params.size() == 15);
    CHECK(lp.applied_params.front() == "grid");
    CHECK_NOTHROW(lp.params.validate());
    std::error_code ec;
    fs::remove(p, ec);
}

TEST_CASE("preset loader: snake_case aliases, numeric seed, defaults preserved") {
    const std::string content = R"JSON({
  "seed": 48879,
  "algorithm": "pcg64",
  "export_fields": "none",
  "field_format": "yaml",
  "export_on_ready": true,
  "params": { "plates_min": 80, "plates_max": 120 }
})JSON";
    const fs::path p = writeTempPreset("riftfall_test_preset_alias.json", content);
    const LoadedPreset lp = load_preset(p);
    CHECK(lp.options.seed == 0xBEEFULL);
    CHECK(lp.options.algorithm == "pcg64");
    CHECK(lp.options.export_fields == "none");
    CHECK(lp.options.field_format == "yaml");
    CHECK(lp.options.export_on_ready == true);
    CHECK(lp.options.width == doctest::Approx(360.0));
    CHECK(lp.options.height == doctest::Approx(180.0));
    CHECK(lp.params.grid[0] == 1440);
    CHECK(lp.params.grid[1] == 720);
    CHECK(lp.params.plates_min == 80);
    CHECK(lp.params.plates_max == 120);
    CHECK(lp.params.plate_radius_min_deg == doctest::Approx(6.0));
    std::error_code ec;
    fs::remove(p, ec);
}

TEST_CASE("preset loader: errors on bad input") {
    const fs::path p1 = writeTempPreset("riftfall_test_preset_bad1.json", R"JSON({
  "schema": "planet.preset/1",
  "params": { "no_such_param": 1 }
})JSON");
    CHECK_THROWS_AS(load_preset(p1), std::invalid_argument);

    const fs::path p2 = writeTempPreset("riftfall_test_preset_bad2.json", R"JSON({
  "schema": "wrong/9",
  "params": {}
})JSON");
    CHECK_THROWS_AS(load_preset(p2), std::invalid_argument);

    const fs::path p3 = writeTempPreset("riftfall_test_preset_bad3.json", R"JSON({
  "params": { "grid": [360, 180] }
})JSON");
    CHECK_THROWS_AS(load_preset(p3), std::invalid_argument);

    CHECK_THROWS_AS(load_preset(fs::temp_directory_path() / "riftfall_no_such_preset_xyz.json"),
                    std::runtime_error);

    std::error_code ec;
    fs::remove(p1, ec);
    fs::remove(p2, ec);
    fs::remove(p3, ec);
}

TEST_CASE("preset scalar text formatting") {
    CHECK(preset_scalar_text(worldsim::JsonValue("360 180")) == "360 180");
    CHECK(preset_scalar_text(worldsim::JsonValue(true)) == "true");
    CHECK(preset_scalar_text(worldsim::JsonValue(false)) == "false");
    CHECK(preset_scalar_text(worldsim::JsonValue(96)) == "96");
    CHECK(preset_scalar_text(worldsim::JsonValue(0.35)) == "0.35");
}
