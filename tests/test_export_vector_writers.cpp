#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/export/overlays.hpp"
#include "riftfall/sgm/export/sha256.hpp"
#include "riftfall/sgm/export/vector_writers.hpp"
#include "riftfall/sgm/vector_regions/relief_builder.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace riftfall::sgm::exporters;
namespace worldsim = riftfall::sgm::worldsim;

namespace {
std::filesystem::path makeSkeletonMaps(const std::filesystem::path& maps) {
    std::filesystem::create_directories(maps / "graticule");
    // hillshade
    {
        std::ofstream f(maps / "relief-hillshade.geojson", std::ios::binary | std::ios::trunc);
        f << "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"color\":\"#334455\",\"level\":0},\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,1],[0,0]]]}}]}";
    }
    // coast
    {
        std::ofstream f(maps / "coast.geojson", std::ios::binary | std::ios::trunc);
        f << "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{},\"geometry\":{\"type\":\"LineString\",\"coordinates\":[[0,0],[1,1]]}}]}";
    }
    writeGraticuleFiles(maps);
    return maps;
}

riftfall::sgm::vector_regions::DomainGraph makeGraph() {
    std::vector<std::vector<double>> field(16, std::vector<double>(32));
    std::mt19937 rng(7);
    std::normal_distribution<double> nd(0.0, 800.0);
    for (auto& row : field) for (double& x : row) x = nd(rng);
    auto g = riftfall::sgm::vector_regions::buildReliefDomainGraph(field);
    return g;
}

VectorWriterInput makeInput(const riftfall::sgm::vector_regions::DomainGraph& g) {
    VectorWriterInput in;
    in.graph = &g;
    int n = g.n_domains();
    in.temperature = std::vector<double>(n, 15.0);
    in.precip = std::vector<double>(n, 800.0);
    in.u_wind = std::vector<double>(n, 2.0);
    in.v_wind = std::vector<double>(n, 1.0);
    in.ocean_u = std::vector<double>(n, 0.3);
    in.ocean_v = std::vector<double>(n, 0.2);
    in.is_water = std::vector<double>(n, 0.0);
    // mark some water
    for (int i = 0; i < n; i += 3) in.is_water->at(i) = 1.0;
    return in;
}
} // namespace

TEST_CASE("sha256 vectors") {
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("export vector writers contract") {
    auto g = makeGraph();
    auto in = makeInput(g);
    std::filesystem::path base = std::filesystem::temp_directory_path() / "w30a_test1";
    std::filesystem::remove_all(base);
    std::filesystem::create_directories(base);
    std::filesystem::path maps = base / "maps";
    makeSkeletonMaps(maps);

    auto out = writeVectorPipelineArtifacts(maps, in, "0x7", "pcg32");
    CHECK(out.engine == "vector");
    // files
    for (const char* name : {
        "climate/temperature-annual.geojson",
        "climate/precipitation-annual.geojson",
        "climate/temperature-annual.json",
        "wind-field.json",
        "wind-arrows.geojson",
        "currents-lines.geojson",
        "overlays.json",
        "layers.json"
    }) {
        CHECK(std::filesystem::exists(maps / name));
    }
    // overlays ids
    JsonValue overlays;
    {
        std::ifstream f(maps/"overlays.json");
        std::ostringstream ss; ss << f.rdbuf();
        overlays = worldsim::parse(ss.str());
    }
    std::vector<std::string> ids;
    { JsonValue _t = overlays.get("layers"); for (auto& l : _t.as_array()) ids.push_back(l.get("id").as_string()); }
    CHECK(std::find(ids.begin(), ids.end(), "currents.lines") != ids.end());
    CHECK(std::find(ids.begin(), ids.end(), "temperature.annual") != ids.end());
    CHECK(std::find(ids.begin(), ids.end(), "precipitation.annual") != ids.end());

    // currents props
    {
        std::ifstream f(maps/"currents-lines.geojson");
        std::ostringstream ss; ss << f.rdbuf();
        JsonValue cur = worldsim::parse(ss.str());
        CHECK(cur.get("type").as_string() == "FeatureCollection");
        JsonValue _features = cur.get("features");
        for (auto& feat : _features.as_array()) {
            JsonValue p = feat.get("properties");
            for (const char* k : {"kind","code","color","level","speed_ms","length_deg"}) {
                CHECK(p.contains(k));
            }
        }
    }
    // wind
    {
        std::ifstream f(maps/"wind-field.json");
        std::ostringstream ss; ss << f.rdbuf();
        JsonValue w = worldsim::parse(ss.str());
        CHECK(w.get("schema").as_string() == "planet.wind/1");
        CHECK(w.get("points").as_array().size() > 0);
    }
    CHECK(out.currentsLines.get("overlay").as_string() == "currents.lines");
    // manifest not clobbered
    std::vector<std::string> required = {"hillshade","coast","meridians","parallels","temperature.annual","precipitation.annual","wind.stems","wind.heads","currents.lines"};
    for (auto& r : required) CHECK(std::find(ids.begin(), ids.end(), r) != ids.end());
    CHECK(ids.size() == required.size());
    CHECK(out.overlays.get("layers").as_number() == (double)required.size());
    CHECK(out.layers.size() == 5);

    // skeleton buildManifest extra=[] == 4
    JsonValue skel = buildManifest("0x7","pcg32", maps, {});
    std::vector<std::string> skelIds;
    JsonValue _sk = skel.get("layers");
    for (auto& l : _sk.as_array()) skelIds.push_back(l.get("id").as_string());
    CHECK(skelIds == std::vector<std::string>{"hillshade","coast","meridians","parallels"});

    // layers.json ids match
    {
        std::ifstream f(maps/"layers.json");
        std::ostringstream ss; ss << f.rdbuf();
        JsonValue lj = worldsim::parse(ss.str());
        std::vector<std::string> ljs;
        JsonValue _lj = lj.get("layers");
        for (auto& l : _lj.as_array()) ljs.push_back(l.get("id").as_string());
        CHECK(ljs == ids);
    }

    std::filesystem::remove_all(base);
}

TEST_CASE("empty currents layer present") {
    auto g = makeGraph();
    auto in = makeInput(g);
    int n = g.n_domains();
    in.is_water = std::vector<double>(n, 0.0);
    in.ocean_u = std::vector<double>(n, 0.0);
    in.ocean_v = std::vector<double>(n, 0.0);
    std::filesystem::path base = std::filesystem::temp_directory_path() / "w30a_test2";
    std::filesystem::remove_all(base);
    std::filesystem::create_directories(base);
    std::filesystem::path maps = base / "maps";
    makeSkeletonMaps(maps);
    auto out = writeVectorPipelineArtifacts(maps, in, "0x7", "pcg32");
    std::ifstream f(maps/"currents-lines.geojson");
    std::ostringstream ss; ss << f.rdbuf();
    JsonValue cur = worldsim::parse(ss.str());
    CHECK(cur.get("features").as_array().empty());
    // overlays ids include currents.lines
    std::ifstream f2(maps/"overlays.json");
    std::ostringstream ss2; ss2 << f2.rdbuf();
    JsonValue ov = worldsim::parse(ss2.str());
    std::vector<std::string> ids;
    JsonValue _ov = ov.get("layers");
    for (auto& l : _ov.as_array()) ids.push_back(l.get("id").as_string());
    CHECK(std::find(ids.begin(), ids.end(), "currents.lines") != ids.end());
    CHECK(out.currentsLines.get("features").as_number() == 0);
    f.close();  // Windows: open handles block remove_all
    f2.close();
    std::filesystem::remove_all(base);
}

TEST_CASE("validateManifest broken") {
    auto g = makeGraph();
    std::filesystem::path base = std::filesystem::temp_directory_path() / "w30a_test3";
    std::filesystem::remove_all(base);
    std::filesystem::create_directories(base);
    std::filesystem::path maps = base / "maps";
    makeSkeletonMaps(maps);
    // build valid manifest then corrupt
    JsonValue m = buildManifest("0x7","pcg32", maps, {});
    // remove a layer file to trigger
    std::filesystem::remove(maps / "relief-hillshade.geojson");
    auto errs = validateManifest(m, maps);
    CHECK(!errs.empty());
    std::filesystem::remove_all(base);
}

TEST_CASE("tempColor") {
    CHECK(tempColor(-100.0) == "#2846b4");
    // just ensure runs
    (void)tempColor(0.0);
}

TEST_CASE("domainValues") {
    riftfall::sgm::vector_regions::DomainGraph g = makeGraph();
    int n = g.n_domains();
    std::vector<double> v(n, 5.0);
    auto out = domainValues(g, v);
    CHECK(out.size() == n);
    CHECK(out[0] == 5.0);
}

TEST_CASE("validateSeedStepDeg") {
    CHECK(validateSeedStepDeg(2.5) == 2.5);
    bool threw = false;
    try { validateSeedStepDeg(0.0); } catch (...) { threw = true; }
    CHECK(threw);
}

TEST_CASE("overlays constants") {
    CHECK(!SKELETON_LAYERS.empty());
    CHECK(ORDER_BANDS.count("climate"));
    CHECK(std::find(BUILTIN_IDS.begin(), BUILTIN_IDS.end(), "hillshade") != BUILTIN_IDS.end());
    CHECK(std::find(EXCLUDED.begin(), EXCLUDED.end(), "relief") != EXCLUDED.end());
}