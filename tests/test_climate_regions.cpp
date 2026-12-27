#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/climate/regions.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace riftfall::sgm::climate;
namespace vr = riftfall::sgm::vector_regions;
namespace ws = riftfall::sgm::worldsim;

namespace {

Mesh makeGridMesh(const std::vector<std::pair<std::vector<int>, std::array<double, 4>>>& spec) {
    // spec element: {neighbors, {lon, lat, area, unused}}
    Mesh m;
    m.radius_m = 6371000.0;
    m.strategy = GRID_STRATEGY;
    m.params = ws::JsonValue(ws::JsonObject{});
    m.cells.clear();
    m.edges.clear();
    m.cells.reserve(spec.size());
    for (std::size_t i = 0; i < spec.size(); ++i) {
        const auto& nbrs = spec[i].first;
        const double lon = spec[i].second[0];
        const double lat = spec[i].second[1];
        const double area = spec[i].second[2];
        Cell c;
        c.id = static_cast<int>(i);
        c.center_lon = lon;
        c.center_lat = lat;
        c.area_m2 = area;
        // 1deg x 1deg square ring around center (same as Python test helper)
        const double h = 0.5;
        vr::Ring ring;
        ring.push_back(vr::LonLat{lon - h, lat - h});
        ring.push_back(vr::LonLat{lon + h, lat - h});
        ring.push_back(vr::LonLat{lon + h, lat + h});
        ring.push_back(vr::LonLat{lon - h, lat + h});
        ring.push_back(vr::LonLat{lon - h, lat - h});
        vr::PolygonPiece piece;
        piece.push_back(ring);
        c.polygon.clear();
        c.polygon.push_back(piece);
        c.neighbors = nbrs;
        m.cells.push_back(std::move(c));
    }
    return m;
}

Mesh makeChainMesh() {
    // Python test chain_spec:
    // ([1], 0,0,1), ([0,2],10,0,2), ([1,3],20,0,3), ([2,4],30,0,4), ([3,5],40,0,5), ([4],50,0,6)
    std::vector<std::pair<std::vector<int>, std::array<double, 4>>> spec;
    spec.push_back({{1}, {0.0, 0.0, 1.0, 0.0}});
    spec.push_back({{0, 2}, {10.0, 0.0, 2.0, 0.0}});
    spec.push_back({{1, 3}, {20.0, 0.0, 3.0, 0.0}});
    spec.push_back({{2, 4}, {30.0, 0.0, 4.0, 0.0}});
    spec.push_back({{3, 5}, {40.0, 0.0, 5.0, 0.0}});
    spec.push_back({{4}, {50.0, 0.0, 6.0, 0.0}});
    return makeGridMesh(spec);
}

std::vector<int> chainCodes() {
    return std::vector<int>{5, 5, 7, 5, 7, 7};
}

bool regionEq(const Region& a, const Region& b) {
    if (a.id != b.id) return false;
    if (a.class_code != b.class_code) return false;
    if (a.min_cell_id != b.min_cell_id) return false;
    if (a.cells != b.cells) return false;
    if (a.n_cells != b.n_cells) return false;
    if (a.area_m2 != b.area_m2) return false;
    if (a.center.lon != b.center.lon) return false;
    if (a.center.lat != b.center.lat) return false;
    if (a.has_polygon != b.has_polygon) return false;
    if (a.polygon.size() != b.polygon.size()) return false;
    for (std::size_t p = 0; p < a.polygon.size(); ++p) {
        if (a.polygon[p].size() != b.polygon[p].size()) return false;
        for (std::size_t r = 0; r < a.polygon[p].size(); ++r) {
            if (a.polygon[p][r].size() != b.polygon[p][r].size()) return false;
            for (std::size_t k = 0; k < a.polygon[p][r].size(); ++k) {
                if (a.polygon[p][r][k].lon != b.polygon[p][r][k].lon) return false;
                if (a.polygon[p][r][k].lat != b.polygon[p][r][k].lat) return false;
            }
        }
    }
    return true;
}

bool regionsEq(const std::vector<Region>& a, const std::vector<Region>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!regionEq(a[i], b[i])) return false;
    }
    return true;
}


} // namespace

TEST_CASE("regions: buildRegions chain basic ordering/ids/areas") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> regs = buildRegions(chain, codes);

    REQUIRE(regs.size() == 4);
    CHECK(regs[0].id == 0);
    CHECK(regs[0].class_code == 5);
    CHECK(regs[0].cells == std::vector<int>({0, 1}));
    CHECK(regs[1].id == 1);
    CHECK(regs[1].class_code == 7);
    CHECK(regs[1].cells == std::vector<int>({2}));
    CHECK(regs[2].id == 2);
    CHECK(regs[2].class_code == 5);
    CHECK(regs[2].cells == std::vector<int>({3}));
    CHECK(regs[3].id == 3);
    CHECK(regs[3].class_code == 7);
    CHECK(regs[3].cells == std::vector<int>({4, 5}));

    CHECK(regs[0].min_cell_id == 0);
    CHECK(regs[0].n_cells == 2);
    CHECK(regs[1].min_cell_id == 2);
    CHECK(regs[1].n_cells == 1);
    CHECK(regs[2].min_cell_id == 3);
    CHECK(regs[2].n_cells == 1);
    CHECK(regs[3].min_cell_id == 4);
    CHECK(regs[3].n_cells == 2);

    CHECK(regs[0].area_m2 == doctest::Approx(3.0));
    CHECK(regs[1].area_m2 == doctest::Approx(3.0));
    CHECK(regs[2].area_m2 == doctest::Approx(4.0));
    CHECK(regs[3].area_m2 == doctest::Approx(11.0));
}

TEST_CASE("regions: chain center is area-weighted spherical centroid (golden)") {
    Mesh chain = makeChainMesh();
    std::vector<Region> regs = buildRegions(chain, chainCodes());
    REQUIRE(regs.size() == 4);
    // Golden from Python: region 0 center lon=6.670436944697684 lat=0.0
    // region 3 center lon=45.45569322547013 lat=0.0
    CHECK(regs[0].center.lon == doctest::Approx(6.670436944697684).epsilon(1e-12));
    CHECK(regs[0].center.lat == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(regs[1].center.lon == doctest::Approx(20.0).epsilon(1e-12));
    CHECK(regs[1].center.lat == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(regs[2].center.lon == doctest::Approx(30.0).epsilon(1e-12));
    CHECK(regs[3].center.lon == doctest::Approx(45.45569322547013).epsilon(1e-12));
    CHECK(regs[3].center.lat == doctest::Approx(0.0).epsilon(1e-12));
}

TEST_CASE("regions: chain polygon is concatenation of cell polygons in cell order") {
    Mesh chain = makeChainMesh();
    std::vector<Region> regs = buildRegions(chain, chainCodes());
    REQUIRE(regs.size() == 4);
    REQUIRE(regs[0].has_polygon);
    // region 0 cells [0,1] -> polygon = cell0.polygon + cell1.polygon
    REQUIRE(regs[0].polygon.size() == 2);
    // cell 0 ring
    REQUIRE(regs[0].polygon[0].size() == 1);
    REQUIRE(regs[0].polygon[0][0].size() == 5);
    CHECK(regs[0].polygon[0][0][0].lon == doctest::Approx(-0.5));
    CHECK(regs[0].polygon[0][0][0].lat == doctest::Approx(-0.5));
    CHECK(regs[0].polygon[0][0][2].lon == doctest::Approx(0.5));
    CHECK(regs[0].polygon[0][0][2].lat == doctest::Approx(0.5));
    // cell 1 ring
    REQUIRE(regs[0].polygon[1].size() == 1);
    CHECK(regs[0].polygon[1][0][0].lon == doctest::Approx(9.5));
    CHECK(regs[0].polygon[1][0][0].lat == doctest::Approx(-0.5));

    // region 3 has cells [4,5]
    REQUIRE(regs[3].polygon.size() == 2);
    CHECK(regs[3].polygon[0][0][0].lon == doctest::Approx(39.5));
    CHECK(regs[3].polygon[1][0][0].lon == doctest::Approx(49.5));
}

TEST_CASE("regions: cells are sorted unique and determinism holds") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> a = buildRegions(chain, codes);
    std::vector<Region> b = buildRegions(chain, codes);
    CHECK(regionsEq(a, b));
    for (const auto& r : a) {
        std::vector<int> sorted = r.cells;
        std::sort(sorted.begin(), sorted.end());
        auto last = std::unique(sorted.begin(), sorted.end());
        sorted.erase(last, sorted.end());
        CHECK(r.cells == sorted);
    }
}

TEST_CASE("regions: mergeRegions alias equals buildRegions") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> a = buildRegions(chain, codes);
    std::vector<Region> b = mergeRegions(chain, codes);
    CHECK(regionsEq(a, b));
}

TEST_CASE("regions: region_labels round-trip and full coverage") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> regs = buildRegions(chain, codes);
    std::vector<std::int64_t> labs = regionLabels(regs, 6);
    CHECK(labs == std::vector<std::int64_t>({0, 0, 1, 2, 3, 3}));

    // round-trip: label set for each region == cells
    for (const auto& r : regs) {
        std::set<int> fromLabels;
        for (int i = 0; i < 6; ++i) {
            if (labs[static_cast<std::size_t>(i)] == static_cast<std::int64_t>(r.id)) {
                fromLabels.insert(i);
            }
        }
        std::set<int> cellSet(r.cells.begin(), r.cells.end());
        CHECK(fromLabels == cellSet);
    }
    // union of all region cells is 0..N-1
    std::vector<int> all;
    for (const auto& r : regs) {
        for (int c : r.cells) all.push_back(c);
    }
    std::sort(all.begin(), all.end());
    CHECK(all == std::vector<int>({0, 1, 2, 3, 4, 5}));
}

TEST_CASE("regions: include_polygons=false omits polygon") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> regs = buildRegions(chain, codes, false);
    REQUIRE(regs.size() == 4);
    for (const auto& r : regs) {
        CHECK_FALSE(r.has_polygon);
        CHECK(r.polygon.empty());
    }
    // other fields match
    std::vector<Region> regs2 = buildRegions(chain, codes, true);
    for (std::size_t i = 0; i < regs.size(); ++i) {
        CHECK(regs[i].id == regs2[i].id);
        CHECK(regs[i].class_code == regs2[i].class_code);
        CHECK(regs[i].cells == regs2[i].cells);
        CHECK(regs[i].area_m2 == doctest::Approx(regs2[i].area_m2));
    }
}

TEST_CASE("regions: min_cells filters small regions and renumbers ids") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<Region> regs = buildRegions(chain, codes, true, 2);
    REQUIRE(regs.size() == 2);
    CHECK(regs[0].id == 0);
    CHECK(regs[0].class_code == 5);
    CHECK(regs[0].cells == std::vector<int>({0, 1}));
    CHECK(regs[1].id == 1);
    CHECK(regs[1].class_code == 7);
    CHECK(regs[1].cells == std::vector<int>({4, 5}));

    std::vector<std::int64_t> labs = regionLabels(regs, 6);
    CHECK(labs == std::vector<std::int64_t>({0, 0, -1, -1, 1, 1}));
}

TEST_CASE("regions: toJson emits Python-compatible shape") {
    Mesh chain = makeChainMesh();
    std::vector<Region> regs = buildRegions(chain, chainCodes());
    REQUIRE(!regs.empty());
    ws::JsonValue j = regs[0].toJson();
    CHECK(j.is_object());
    CHECK(j.get("id").as_number() == 0.0);
    CHECK(j.get("class_code").as_number() == 5.0);
    CHECK(j.get("min_cell_id").as_number() == 0.0);
    CHECK(j.get("n_cells").as_number() == 2.0);
    CHECK(j.get("area_m2").as_number() == doctest::Approx(3.0));
    CHECK(j.contains("center"));
    CHECK(j.get("center").is_object());
    CHECK(j.get("center").get("lon").as_number() == doctest::Approx(6.670436944697684).epsilon(1e-12));
    CHECK(j.get("center").get("lat").as_number() == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(j.contains("cells"));
    CHECK(j.get("cells").is_array());
    CHECK(j.get("cells").as_array().size() == 2);
    CHECK(j.contains("polygon"));
    CHECK(j.get("polygon").is_array());

    // round-trip through json dump/parse (JSON text may round floats)
    std::string dumped = ws::dump(j);
    ws::JsonValue parsed = ws::parse(dumped);
    CHECK(parsed.get("id").as_number() == 0.0);
    CHECK(parsed.get("cells").as_array().size() == 2);
    CHECK(parsed.get("center").get("lon").as_number() == doctest::Approx(6.670436944697684).epsilon(1e-5));
}

TEST_CASE("regions: toJson omits polygon when include_polygons=false") {
    Mesh chain = makeChainMesh();
    std::vector<Region> regs = buildRegions(chain, chainCodes(), false);
    REQUIRE(!regs.empty());
    ws::JsonValue j = regs[0].toJson();
    CHECK_FALSE(j.contains("polygon"));
}

TEST_CASE("regions: validation errors (codes size/type/min_cells)") {
    Mesh chain = makeChainMesh();
    std::vector<int> codes = chainCodes();
    std::vector<int> shortCodes = {1, 2, 3};
    CHECK_THROWS_AS((void)buildRegions(chain, shortCodes), std::invalid_argument);
    CHECK_THROWS_AS((void)buildRegions(chain, codes, true, 0), std::invalid_argument);
    CHECK_THROWS_AS((void)buildRegions(chain, codes, true, -1), std::invalid_argument);
}
TEST_CASE("regions: invalid mesh errors") {
    // asymmetric neighbors
    Mesh badAsym;
    badAsym.radius_m = 1.0;
    badAsym.cells.resize(2);
    badAsym.cells[0].id = 0; badAsym.cells[0].center_lon = 0.0; badAsym.cells[0].center_lat = 0.0; badAsym.cells[0].area_m2 = 1.0;
    badAsym.cells[0].neighbors = {1};
    {
        vr::Ring ring;
        ring.push_back(vr::LonLat{-0.5,-0.5}); ring.push_back(vr::LonLat{0.5,-0.5});
        ring.push_back(vr::LonLat{0.5,0.5}); ring.push_back(vr::LonLat{-0.5,0.5}); ring.push_back(vr::LonLat{-0.5,-0.5});
        vr::PolygonPiece piece; piece.push_back(ring); badAsym.cells[0].polygon = {piece};
    }
    badAsym.cells[1].id = 1; badAsym.cells[1].center_lon = 10.0; badAsym.cells[1].center_lat = 0.0; badAsym.cells[1].area_m2 = 1.0;
    badAsym.cells[1].neighbors = {}; // missing back-link
    badAsym.cells[1].polygon = badAsym.cells[0].polygon;
    CHECK_THROWS_AS((void)buildRegions(badAsym, std::vector<int>({1,1})), std::invalid_argument);

    // self neighbor
    Mesh badSelf;
    badSelf.radius_m = 1.0;
    badSelf.cells.resize(1);
    badSelf.cells[0].id = 0; badSelf.cells[0].center_lon = 0.0; badSelf.cells[0].center_lat = 0.0; badSelf.cells[0].area_m2 = 1.0;
    badSelf.cells[0].neighbors = {0};
    badSelf.cells[0].polygon = badAsym.cells[0].polygon;
    CHECK_THROWS_AS((void)buildRegions(badSelf, std::vector<int>({1})), std::invalid_argument);

    // out of range neighbor
    Mesh badRange;
    badRange.radius_m = 1.0;
    badRange.cells.resize(1);
    badRange.cells[0].id = 0; badRange.cells[0].center_lon = 0.0; badRange.cells[0].center_lat = 0.0; badRange.cells[0].area_m2 = 1.0;
    badRange.cells[0].neighbors = {5};
    badRange.cells[0].polygon = badAsym.cells[0].polygon;
    CHECK_THROWS_AS((void)buildRegions(badRange, std::vector<int>({1})), std::invalid_argument);

    // bad area
    Mesh badArea;
    badArea.radius_m = 1.0;
    badArea.cells.resize(1);
    badArea.cells[0].id = 0; badArea.cells[0].center_lon = 0.0; badArea.cells[0].center_lat = 0.0; badArea.cells[0].area_m2 = 0.0;
    badArea.cells[0].neighbors = {};
    badArea.cells[0].polygon = badAsym.cells[0].polygon;
    CHECK_THROWS_AS((void)buildRegions(badArea, std::vector<int>({1})), std::invalid_argument);

    // empty mesh
    Mesh empty;
    empty.radius_m = 1.0;
    CHECK_THROWS_AS((void)buildRegions(empty, std::vector<int>({})), std::invalid_argument);
}

TEST_CASE("regions: region_labels validation errors") {
    Region r0;
    r0.id = 0;
    r0.cells = {0, 0}; // duplicate
    CHECK_THROWS_AS((void)regionLabels(std::vector<Region>({r0}), 2), std::invalid_argument);

    Region r1;
    r1.id = 0;
    r1.cells = {3}; // out of range
    CHECK_THROWS_AS((void)regionLabels(std::vector<Region>({r1}), 2), std::invalid_argument);

    Region r2a;
    r2a.id = 0;
    r2a.cells = {0};
    Region r2b;
    r2b.id = 0; // duplicate id
    r2b.cells = {1};
    CHECK_THROWS_AS((void)regionLabels(std::vector<Region>({r2a, r2b}), 2), std::invalid_argument);

    CHECK_THROWS_AS((void)regionLabels(std::vector<Region>({}), -1), std::invalid_argument);
}

TEST_CASE("regions: real mesh (freq=4, refine=0) uniform code -> 1 region") {
    Mesh m = buildMesh(6371.0, 4, 0);
    const int n = m.nCells();
    REQUIRE(n == 162); // icosahedral geodesic freq=4 gives 162 vertices/cells
    std::vector<int> codes(static_cast<std::size_t>(n), 33); // Af
    std::vector<Region> regs = buildRegions(m, codes);
    REQUIRE(regs.size() == 1);
    CHECK(regs[0].id == 0);
    CHECK(regs[0].class_code == 33);
    CHECK(regs[0].n_cells == n);
    CHECK(static_cast<int>(regs[0].cells.size()) == n);
    // cells are 0..n-1
    std::vector<int> expected(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) expected[static_cast<std::size_t>(i)] = i;
    CHECK(regs[0].cells == expected);

    // area sum matches mesh total (allow fp tolerance)
    double total = 0.0;
    for (const auto& c : m.cells) total += c.area_m2;
    CHECK(regs[0].area_m2 == doctest::Approx(total).epsilon(1e-12));
}

TEST_CASE("regions: real mesh split west/east -> 2 regions (golden)") {
    Mesh m = buildMesh(6371.0, 4, 0);
    const int n = m.nCells();
    REQUIRE(n == 162);
    std::vector<int> codes(static_cast<std::size_t>(n), 0);
    int westCount = 0;
    int eastCount = 0;
    for (int i = 0; i < n; ++i) {
        if (m.cells[static_cast<std::size_t>(i)].center_lon < 0.0) {
            codes[static_cast<std::size_t>(i)] = 33; // Af
            westCount++;
        } else {
            codes[static_cast<std::size_t>(i)] = 36; // BWh
            eastCount++;
        }
    }
    CHECK(westCount == 80);
    CHECK(eastCount == 82);

    std::vector<Region> regs = buildRegions(m, codes);
    REQUIRE(regs.size() == 2);
    // ordered by min cell id; find which is which
    CHECK(regs[0].class_code == 33);
    CHECK(regs[0].min_cell_id == 0);
    CHECK(regs[0].n_cells == 80);
    CHECK(regs[1].class_code == 36);
    CHECK(regs[1].n_cells == 82);

    // Golden areas from Python (math.fsum). Allow small fp delta.
    CHECK(regs[0].area_m2 == doctest::Approx(251657404828712.38).epsilon(1e-9));
    CHECK(regs[1].area_m2 == doctest::Approx(258407067081075.94).epsilon(1e-9));

    // region_labels round-trip
    std::vector<std::int64_t> labs = regionLabels(regs, n);
    for (const auto& r : regs) {
        std::set<int> fromLabels;
        for (int i = 0; i < n; ++i) {
            if (labs[static_cast<std::size_t>(i)] == static_cast<std::int64_t>(r.id)) fromLabels.insert(i);
        }
        std::set<int> cellSet(r.cells.begin(), r.cells.end());
        CHECK(fromLabels == cellSet);
    }

    // maximality: no adjacent same-code cells in different regions
    bool maximal = true;
    for (int i = 0; i < n; ++i) {
        const auto& nbrs = m.cells[static_cast<std::size_t>(i)].neighbors;
        for (int j : nbrs) {
            if (codes[static_cast<std::size_t>(j)] == codes[static_cast<std::size_t>(i)]) {
                if (labs[static_cast<std::size_t>(j)] != labs[static_cast<std::size_t>(i)]) {
                    maximal = false;
                }
            }
        }
    }
    CHECK(maximal);

    // determinism
    std::vector<Region> regs2 = buildRegions(m, codes);
    CHECK(regionsEq(regs, regs2));

    // total area conservation (tolerance as in Python test)
    double total = 0.0;
    for (const auto& c : m.cells) total += c.area_m2;
    double regArea = regs[0].area_m2 + regs[1].area_m2;
    CHECK(std::fabs(regArea - total) <= 1e-9 * total);
}

TEST_CASE("regions: real mesh regions cover all cells once and are connected/maximal") {
    Mesh m = buildMesh(6371.0, 4, 0);
    const int n = m.nCells();
    // deterministic synthetic code pattern based on latitude bands
    std::vector<int> codes(static_cast<std::size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        const double lat = m.cells[static_cast<std::size_t>(i)].center_lat;
        if (lat > 30.0) codes[static_cast<std::size_t>(i)] = 1;
        else if (lat < -30.0) codes[static_cast<std::size_t>(i)] = 2;
        else codes[static_cast<std::size_t>(i)] = 3;
    }
    std::vector<Region> regs = buildRegions(m, codes);
    // coverage
    std::vector<int> all;
    for (const auto& r : regs) for (int c : r.cells) all.push_back(c);
    std::sort(all.begin(), all.end());
    std::vector<int> expected(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) expected[static_cast<std::size_t>(i)] = i;
    CHECK(all == expected);

    // ids/order/sorted
    for (std::size_t idx = 0; idx < regs.size(); ++idx) {
        CHECK(regs[idx].id == static_cast<int>(idx));
        CHECK(regs[idx].cells.front() == regs[idx].min_cell_id);
        std::vector<int> sorted = regs[idx].cells;
        std::sort(sorted.begin(), sorted.end());
        auto last = std::unique(sorted.begin(), sorted.end());
        sorted.erase(last, sorted.end());
        CHECK(regs[idx].cells == sorted);
        CHECK(regs[idx].n_cells == static_cast<int>(regs[idx].cells.size()));
        if (idx + 1 < regs.size()) {
            CHECK(regs[idx].min_cell_id < regs[idx + 1].min_cell_id);
        }
    }

    // homogeneity + connectivity
    for (const auto& r : regs) {
        for (int c : r.cells) {
            CHECK(codes[static_cast<std::size_t>(c)] == r.class_code);
        }
        // connectivity BFS within region
        std::set<int> members(r.cells.begin(), r.cells.end());
        std::set<int> seen;
        std::vector<int> stack;
        stack.push_back(*members.begin());
        seen.insert(*members.begin());
        while (!stack.empty()) {
            int u = stack.back();
            stack.pop_back();
            for (int v : m.cells[static_cast<std::size_t>(u)].neighbors) {
                if (members.count(v) > 0 && seen.count(v) == 0) {
                    seen.insert(v);
                    stack.push_back(v);
                }
            }
        }
        CHECK(seen == members);
    }

    // maximality
    std::vector<std::int64_t> labs = regionLabels(regs, n);
    bool maximal = true;
    for (int i = 0; i < n; ++i) {
        for (int j : m.cells[static_cast<std::size_t>(i)].neighbors) {
            if (codes[static_cast<std::size_t>(j)] == codes[static_cast<std::size_t>(i)]) {
                if (labs[static_cast<std::size_t>(j)] != labs[static_cast<std::size_t>(i)]) maximal = false;
            }
        }
    }
    CHECK(maximal);

    // area sum
    double total = 0.0;
    for (const auto& c : m.cells) total += c.area_m2;
    double regArea = 0.0;
    for (const auto& r : regs) regArea += r.area_m2;
    CHECK(std::fabs(regArea - total) <= 1e-9 * total);

    // polygon concat matches
    for (const auto& r : regs) {
        std::size_t count = 0;
        for (int cid : r.cells) count += m.cells[static_cast<std::size_t>(cid)].polygon.size();
        CHECK(r.polygon.size() == count);
    }

    // determinism
    std::vector<Region> regs2 = buildRegions(m, codes);
    CHECK(regionsEq(regs, regs2));

    // round-trip class_code rebuild
    std::vector<int> back(static_cast<std::size_t>(n), -1);
    for (const auto& r : regs) {
        for (int c : r.cells) back[static_cast<std::size_t>(c)] = r.class_code;
    }
    CHECK(back == codes);
    std::vector<Region> regs3 = buildRegions(m, back);
    CHECK(regionsEq(regs, regs3));
}


TEST_CASE("regions: camelCase/snake_case aliases and uint8_t codes") {
    Mesh chain = makeChainMesh();
    std::vector<std::uint8_t> codes8 = {5, 5, 7, 5, 7, 7};
    std::vector<Region> regs = build_regions(chain, codes8);
    REQUIRE(regs.size() == 4);
    CHECK(regs[0].cells == std::vector<int>({0, 1}));
    std::vector<std::int64_t> labs = region_labels(regs, 6);
    CHECK(labs == std::vector<std::int64_t>({0, 0, 1, 2, 3, 3}));
    // merge alias
    std::vector<Region> regs2 = merge_regions(chain, codes8);
    CHECK(regionsEq(regs, regs2));
}

