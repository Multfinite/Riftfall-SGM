#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>


#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace clim = riftfall::sgm::climate;

static bool approx(double a, double b, double tol = 1e-6) {
    return std::fabs(a - b) <= tol;
}

// buildMesh(6371) is heavy (40962 cells); build once per test binary.
static clim::Mesh& defaultMesh() {
    static clim::Mesh mesh = clim::buildMesh(6371.0);
    return mesh;
}

TEST_CASE("climate mesh: build topology") {
    auto& m = defaultMesh();
    CHECK(m.nCells() == 40962);
    CHECK(m.nEdges() == 122880);
    CHECK(clim::nFaces(m.nCells()) == 81920);
    auto r = m.validate();
    CHECK(r.ok);
    CHECK(r.neighbors_min >= 5);
    CHECK(r.neighbors_max <= 6);
    CHECK(r.cells_lt3 == 0);
    CHECK(r.ids_ok);
    CHECK(r.neighbors_symmetric);
    CHECK(r.edge_orientation_ok);
    CHECK(r.edges_match_cells);
    CHECK(r.polygons_ok);
    CHECK(r.centers_inside);
}

TEST_CASE("climate mesh: golden first cell") {
    auto& m = defaultMesh();
    CHECK(approx(m.cells[0].center_lon, -180.0, 1e-9));
    CHECK(approx(m.cells[0].center_lat, 0.0, 1e-9));
    CHECK(approx(m.cells[0].area_m2, 12344404362.02668, 1.0));
    CHECK(m.cells[0].polygon.size() == 2);
    CHECK(m.cells[0].neighbors.size() >= 5);
}

TEST_CASE("climate mesh: area sum") {
    auto& m = defaultMesh();
    auto r = m.validate();
    CHECK(approx(r.area_sum_m2, r.sphere_area_m2, 1e3));
    CHECK(r.area_rel_error < 1e-12);
}

TEST_CASE("climate mesh: nearest center") {
    auto& m = defaultMesh();
    int idx = m.nearestCenterIndex(0.0, 0.0);
    CHECK(idx >= 0);
    CHECK(idx < m.nCells());
}

TEST_CASE("climate mesh: cell index round trip center") {
    auto& m = defaultMesh();
    for (int i = 0; i < 5; ++i) {
        int ci = m.cellIndex(m.cells[i].center_lat, m.cells[i].center_lon);
        CHECK(ci == i);
    }
}

TEST_CASE("climate mesh: point in ring") {
    std::vector<std::array<double,3>> ring;
    // simple around (0,0): lon/lat square
    std::vector<std::pair<double,double>> pts = {{-1.0,-1.0},{1.0,-1.0},{1.0,1.0},{-1.0,1.0},{-1.0,-1.0}};
    for (auto& p : pts) ring.push_back(clim::xyzScalar(p.first, p.second));
    auto q = clim::xyzScalar(0.0, 0.0);
    CHECK(clim::pointInRingXyz(q, ring));
    auto q2 = clim::xyzScalar(10.0, 10.0);
    CHECK_FALSE(clim::pointInRingXyz(q2, ring));
}

TEST_CASE("climate mesh: save load mesh round trip") {
    auto& m = defaultMesh();
    // use smaller freq for speed? Already built default; save subset? Use default.
    const std::string path =
        (std::filesystem::temp_directory_path() / "riftfall_climate_mesh_roundtrip.json").string();
    clim::saveMesh(m, path);
    auto m2 = clim::loadMesh(path);
    CHECK(m2.nCells() == m.nCells());
    CHECK(m2.nEdges() == m.nEdges());
    CHECK(approx(m2.cells[0].center_lon, m.cells[0].center_lon, 1e-9));
    CHECK(approx(m2.cells[0].area_m2, m.cells[0].area_m2, 1e-6));
    auto r2 = m2.validate();
    CHECK(r2.ok);
    std::filesystem::remove(path);
}

TEST_CASE("climate mesh: save load fields round trip") {
    auto& m = defaultMesh();
    std::vector<double> field(m.nCells(), 1.5);
    riftfall::sgm::worldsim::JsonValue fields(riftfall::sgm::worldsim::JsonObject{});
    riftfall::sgm::worldsim::JsonArray arr;
    for (double v : field) arr.push_back(v);
    fields.set("temperature", riftfall::sgm::worldsim::JsonValue(std::move(arr)));
    const std::string path =
        (std::filesystem::temp_directory_path() / "riftfall_climate_fields_roundtrip.json").string();
    clim::saveFields(path, fields);
    auto loaded = clim::loadFields(path);
    CHECK(loaded.count("temperature") == 1);
    CHECK((int)loaded["temperature"].size() == m.nCells());
    CHECK(approx(loaded["temperature"][0], 1.5, 1e-12));
    std::filesystem::remove(path);
}

TEST_CASE("climate mesh: to cell graph") {
    auto& m = defaultMesh();
    auto g = m.toCellGraph();
    CHECK((int)g.domains.size() == m.nCells());
    CHECK((int)g.edges.size() == m.nEdges());
}

TEST_CASE("climate mesh: normalize lon") {
    CHECK(approx(clim::normalizeLon(190.0), -170.0, 1e-12));
    CHECK(approx(clim::normalizeLon(-190.0), 170.0, 1e-12));
}

TEST_CASE("climate mesh: validate field array") {
    std::vector<double> arr = {1.0, 2.0, 3.0};
    auto out = clim::validateFieldArray("temp", arr, 3);
    CHECK(out.size() == 3);
    bool threw = false;
    try { clim::validateFieldArray("bad-name", arr, 3); }
    catch (...) { threw = true; }
    CHECK(threw);
}
