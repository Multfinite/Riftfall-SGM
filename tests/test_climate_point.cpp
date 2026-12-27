#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include <filesystem>
#include <fstream>
#include <string>

#include "riftfall/sgm/climate/point.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

using namespace riftfall::sgm;
using namespace riftfall::sgm::climate;

static worldsim::JsonValue parseJson(const std::string& s) { return worldsim::parse(s); }

TEST_CASE("climate point grid mode basic (golden from Python)") {
    const char* doc = R"({
      "schema":"planet.climate-points/1",
      "grid":{"nx":4,"ny":2,"lonMin":-180.0,"latMax":90.0,"lonStep":90.0,"latStep":90.0},
      "legend":{"33":"Af","105":"Cfb"},
      "koppen":[[33,33,105,105],[33,33,105,105]],
      "biome_id":[[1,1,2,2],[1,1,2,2]],
      "is_water":[[1,1,0,0],[1,1,0,0]]
    })";
    auto pts = parseJson(doc);
    auto ocean = climate_at(pts, 0.0, -135.0);
    CHECK(ocean.lat == doctest::Approx(0.0));
    CHECK(ocean.lon == doctest::Approx(-135.0));
    CHECK(ocean.has_rowcol == true);
    CHECK(ocean.row == 1);
    CHECK(ocean.col == 0);
    CHECK(ocean.ocean == true);
    CHECK(ocean.surface == "ocean");
    CHECK(ocean.koppenCode == 33);
    CHECK(ocean.koppen == "Af");
    CHECK(ocean.has_biome_id == true);
    CHECK(ocean.biomeId == 1);
    CHECK(ocean.biome == "TropicalRainForest");
    CHECK(formatAnswer(ocean) == std::string("Точка lat=0.0, lon=-135.0: океан/море; климат Кёппена Af (код 33), биом TropicalRainForest (id 1)"));

    auto land = climate_at(pts, 45.0, 45.0);
    CHECK(land.row == 0);
    CHECK(land.col == 2);
    CHECK(land.ocean == false);
    CHECK(land.surface == "land");
    CHECK(land.koppen == "Cfb");
    CHECK(land.biomeId == 2);
    CHECK(land.biome == "TropicalSeasonalForest");
    CHECK(formatAnswer(land) == std::string("Точка lat=45.0, lon=45.0: суша; климат Кёппена Cfb (код 105), биом TropicalSeasonalForest (id 2)"));
}

TEST_CASE("climate point rounding to 3 decimals (banker's) and lon normalization") {
    const char* doc = R"({
      "schema":"planet.climate-points/1",
      "grid":{"nx":4,"ny":2,"lonMin":-180.0,"latMax":90.0,"lonStep":90.0,"latStep":90.0},
      "legend":{"33":"Af"},
      "koppen":[[33,33,33,33],[33,33,33,33]],
      "biome_id":[[1,1,1,1],[1,1,1,1]],
      "is_water":[[0,0,0,0],[0,0,0,0]]
    })";
    auto pts = parseJson(doc);
    // lon wraps
    auto a = climate_at(pts, 0.0, 181.0);
    CHECK(a.lon == doctest::Approx(-179.0));
    // lat clamped
    auto b = climate_at(pts, 100.0, 0.0);
    CHECK(b.lat == doctest::Approx(90.0));
    // banker's rounding: 0.0005 rounds to 0.0 (even), 0.0015 rounds to 0.002
    auto c = climate_at(pts, 0.0005, 0.0015);
    CHECK(c.lat == doctest::Approx(0.0));
    CHECK(c.lon == doctest::Approx(0.002));
}

TEST_CASE("climate point legend/biome fallback and koppen_name fallback") {
    const char* doc = R"({
      "schema":"planet.climate-points/1",
      "grid":{"nx":1,"ny":1,"lonMin":-180.0,"latMax":90.0,"lonStep":360.0,"latStep":180.0},
      "legend":{},
      "legendBiomes":{},
      "koppen":[[33]],
      "biome_id":[[1]],
      "is_water":[[0]]
    })";
    auto pts = parseJson(doc);
    auto a = climate_at(pts, 0.0, 0.0);
    // no legend entry -> fallback to koppen_str
    CHECK(a.koppen == std::string("Af"));
    // no biome legend entry -> fallback to biome_name
    CHECK(a.biome == std::string("TropicalRainForest"));

    // explicit override
    const char* doc2 = R"({
      "schema":"planet.climate-points/1",
      "grid":{"nx":1,"ny":1,"lonMin":-180.0,"latMax":90.0,"lonStep":360.0,"latStep":180.0},
      "legend":{"33":"CustomK"},
      "legendBiomes":{"1":"CustomBiome"},
      "koppen":[[33]],
      "biome_id":[[1]],
      "is_water":[[0]]
    })";
    auto pts2 = parseJson(doc2);
    auto b = climate_at(pts2, 0.0, 0.0);
    CHECK(b.koppen == std::string("CustomK"));
    CHECK(b.biome == std::string("CustomBiome"));
}

TEST_CASE("climate point mesh nearest-center (no polygons)") {
    const char* doc = R"({
      "schema":"planet.climate-points/1",
      "grid":{"mode":"mesh","nCells":3},
      "centers":[[0.0,0.0],[90.0,0.0],[-90.0,0.0]],
      "koppen":[33,105,33],
      "biome_id":[1,2,1],
      "is_water":[0,0,1],
      "legend":{"33":"Af","105":"Cfb"},
      "legendBiomes":{"1":"TropicalRainForest","2":"TropicalSeasonalForest"}
    })";
    auto pts = parseJson(doc);
    auto a = climate_at(pts, 1.0, 5.0);
    CHECK(a.has_cell == true);
    CHECK(a.cell == 0);
    CHECK(a.lookup == std::string("nearest-center"));
    CHECK(a.ocean == false);
    CHECK(a.koppenCode == 33);
    CHECK(a.koppen == std::string("Af"));
    CHECK(a.biomeId == 1);
    CHECK(a.biome == std::string("TropicalRainForest"));
    // format includes cell
    CHECK(formatAnswer(a) == std::string("Точка lat=1.0, lon=5.0, ячейка 0: суша; климат Кёппена Af (код 33), биом TropicalRainForest (id 1)"));

    // near second center
    auto b = climate_at(pts, 0.0, 89.0);
    CHECK(b.cell == 1);
    CHECK(b.lookup == std::string("nearest-center"));
}

TEST_CASE("climate point mesh with polygons uses cell_index") {
    const char* doc = R"({
      "schema":"planet.climate-points/1",
      "grid":{"mode":"mesh","nCells":4},
      "centers":[[-135.0,0.0],[-45.0,0.0],[45.0,0.0],[135.0,0.0]],
      "cells":[
        {"id":0,"center":{"lon":-135.0,"lat":0.0},"areaM2":1.0,"polygon":[[[[-180,-45],[-90,-45],[-90,45],[-180,45],[-180,-45]]]],"neighbors":[1,3]},
        {"id":1,"center":{"lon":-45.0,"lat":0.0},"areaM2":1.0,"polygon":[[[[-90,-45],[0,-45],[0,45],[-90,45],[-90,-45]]]],"neighbors":[0,2]},
        {"id":2,"center":{"lon":45.0,"lat":0.0},"areaM2":1.0,"polygon":[[[[0,-45],[90,-45],[90,45],[0,45],[0,-45]]]],"neighbors":[1,3]},
        {"id":3,"center":{"lon":135.0,"lat":0.0},"areaM2":1.0,"polygon":[[[[90,-45],[180,-45],[180,45],[90,45],[90,-45]]]],"neighbors":[2,0]}
      ],
      "koppen":[33,105,33,105],
      "biome_id":[1,2,1,2],
      "is_water":[1,0,0,1],
      "legend":{"33":"Af","105":"Cfb"}
    })";
    auto pts = parseJson(doc);
    auto a = climate_at(pts, 10.0, 20.0);
    CHECK(a.cell == 2);
    CHECK(a.lookup == std::string("cell_index"));
    CHECK(a.koppenCode == 33);
    CHECK(a.ocean == false);

    auto b = climate_at(pts, -10.0, 170.0);
    CHECK(b.cell == 3);
    CHECK(b.lookup == std::string("cell_index"));
    CHECK(b.ocean == true);
    CHECK(b.koppenCode == 105);

    // determinism
    auto c1 = climate_at(pts, 10.0, 20.0);
    auto c2 = climate_at(pts, 10.0, 20.0);
    CHECK(c1.cell == c2.cell);
    CHECK(c1.lookup == c2.lookup);
    CHECK(c1.koppenCode == c2.koppenCode);
}

TEST_CASE("climate point errors") {
    // unsupported schema
    const char* badSchema = R"({"schema":"planet.climate-points/2","grid":{"nx":1,"ny":1,"lonMin":0,"latMax":90,"lonStep":360,"latStep":180},"koppen":[[1]]})";
    CHECK_THROWS_AS((void)loadPoints(std::filesystem::path((std::filesystem::temp_directory_path()/"w28p_bad.json").string()).string()), std::exception);
    // better test via direct call
    auto bad = parseJson(badSchema);
    // climate_at doesn't check schema, loadPoints does; test loadPoints via temp file below

    // mesh without centers
    const char* noCenters = R"({"schema":"planet.climate-points/1","grid":{"mode":"mesh","nCells":0},"koppen":[]})";
    auto pts = parseJson(noCenters);
    CHECK_THROWS_AS((void)climate_at(pts, 0.0, 0.0), std::invalid_argument);
}

TEST_CASE("loadPoints round-trip and schema error") {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "riftfall_w28p_point_test";
    fs::create_directories(dir / "maps" / "climate");
    fs::path p = dir / "maps" / "climate" / "climate-points.json";
    {
        std::ofstream out(p, std::ios::binary);
        out << R"({"schema":"planet.climate-points/1","grid":{"nx":1,"ny":1,"lonMin":-180.0,"latMax":90.0,"lonStep":360.0,"latStep":180.0},"legend":{"33":"Af"},"koppen":[[33]],"biome_id":[[1]],"is_water":[[0]]})";
    }
    // load by file
    auto a = loadPoints(p.string());
    CHECK(a.get("schema").as_string() == std::string("planet.climate-points/1"));
    // load by dir
    auto b = loadPoints(dir.string());
    CHECK(b.get("grid").get("nx").as_number() == doctest::Approx(1.0));
    auto ans = climate_at(b, 0.0, 0.0);
    CHECK(ans.koppenCode == 33);

    // bad schema
    fs::path pbad = dir / "bad.json";
    {
        std::ofstream out(pbad, std::ios::binary);
        out << R"({"schema":"nope","grid":{}})";
    }
    CHECK_THROWS_AS((void)loadPoints(pbad.string()), std::invalid_argument);

    // cleanup
    std::error_code ec;
    fs::remove_all(dir, ec);
}


