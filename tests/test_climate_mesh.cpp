// Port of tools/planet-gen/tests/test_climate_mesh.py (doctest).
// Covers planet.climate-mesh/1: constants/API, small freq=8 topology and golden
// values, polygons and areas, lookup (centers/random/poles/seam/boundary
// min-id), adaptive refinement (refine_field/refine_scores) and determinism,
// default freq=64 mesh, adaptive freq=64 budget, JSON round-trip, save/load
// mesh and fields (JSON adaptation of npz, see [G1]/[G2]/[G10] in mesh.hpp),
// validate() on valid and deliberately broken meshes.

#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace clim = riftfall::sgm::climate;
namespace ws = riftfall::sgm::worldsim;

namespace {

bool approxAbs(double a, double b, double tol) {
    return std::fabs(a - b) <= tol;
}

bool approxRel(double a, double b, double rel) {
    double scale = std::max(1.0, std::max(std::fabs(a), std::fabs(b)));
    return std::fabs(a - b) <= rel * scale;
}

double blob(const std::array<double,3>& p, double lon_deg, double lat_deg,
            double sigma, double amp) {
    double lon = lon_deg * clim::kPi / 180.0;
    double lat = lat_deg * clim::kPi / 180.0;
    double cx = std::cos(lat) * std::cos(lon);
    double cy = std::cos(lat) * std::sin(lon);
    double cz = std::sin(lat);
    double d2 = 2.0 * (1.0 - (p[0] * cx + p[1] * cy + p[2] * cz));
    return amp * std::exp(-d2 / (2.0 * sigma * sigma));
}

// Deterministic synthetic refinement score (2 continents + mountain), port of
// _synthetic_field() from test_climate_mesh.py.
std::vector<double> syntheticField(const std::vector<std::array<double,3>>& xyz) {
    std::vector<double> out(xyz.size());
    for (std::size_t i = 0; i < xyz.size(); ++i) {
        const auto& p = xyz[i];
        double land = blob(p, -100.0, 45.0, 0.55, 1.0) +
                      blob(p, 10.0, 20.0, 0.50, 0.95);
        double coast = std::exp(-std::pow((land - 0.55) / 0.10, 2.0));
        double mount = std::max(0.0, std::min(1.0,
            (blob(p, 80.0, 40.0, 0.10, 1.0) - 0.45) / 0.35));
        out[i] = std::max(0.0, std::min(1.0, std::max(coast, mount)));
    }
    return out;
}

clim::Mesh& smallMesh() {
    static clim::Mesh mesh = clim::buildMesh(6371.0, 8, 0);
    return mesh;
}

clim::Mesh& defaultMesh() {
    static clim::Mesh mesh = clim::buildMesh(6371.0, 64, 2);
    return mesh;
}

ws::JsonValue makeFieldArray(const std::vector<double>& vals) {
    ws::JsonArray arr;
    arr.reserve(vals.size());
    for (double v : vals) arr.push_back(ws::JsonValue(v));
    return ws::JsonValue(std::move(arr));
}

ws::JsonValue makeFieldTyped(const std::string& dtype,
                             const std::vector<double>& vals) {
    ws::JsonValue o(ws::JsonObject{});
    o.set("dtype", dtype);
    o.set("values", makeFieldArray(vals));
    return o;
}

ws::JsonValue withoutKey(ws::JsonValue v, const std::string& key) {
    if (v.is_object()) {
        auto& o = v.as_object();
        o.erase(std::remove_if(o.begin(), o.end(),
                               [&](const auto& kv) { return kv.first == key; }),
                o.end());
    }
    return v;
}

void eraseKeyInObject(ws::JsonValue& obj, const std::string& key) {
    auto& o = obj.as_object();
    o.erase(std::remove_if(o.begin(), o.end(),
                           [&](const auto& kv) { return kv.first == key; }),
            o.end());
}

bool jsonDocEqual(const ws::JsonValue& a, const ws::JsonValue& b) {
    return clim::mesh_detail::dumpJsonPrecise(a) ==
           clim::mesh_detail::dumpJsonPrecise(b);
}

double jsonNumber(const ws::JsonValue& obj, const std::string& key) {
    const ws::JsonValue* p = obj.find(key);
    REQUIRE(p != nullptr);
    return p->as_number();
}

std::pair<double, int> checkPolygonArea(const clim::Mesh& m, int sample) {
    double max_rel = 0.0;
    int worst = -1;
    for (std::size_t i = 0; i < m.cells.size(); i += static_cast<std::size_t>(sample)) {
        const clim::Cell& c = m.cells[i];
        auto pr = clim::checkCellPolygonArea(c);
        if (!pr.first) return {std::numeric_limits<double>::infinity(), c.id};
        double pa = pr.second * m.radius_m * m.radius_m;
        double rel = std::fabs(pa - c.area_m2) / c.area_m2;
        if (rel > max_rel) { max_rel = rel; worst = c.id; }
    }
    return {max_rel, worst};
}

// Port of _all_basic_invariants(): returns empty string if all invariants hold.
std::string basicInvariantErrors(const clim::Mesh& m, clim::MeshValidateReport* out) {
    std::ostringstream err;
    int n = m.nCells();
    int e = m.nEdges();
    if (!(n > 0 && e > 0)) err << "empty mesh; ";
    for (int i = 0; i < n; ++i) {
        const clim::Cell& c = m.cells[static_cast<std::size_t>(i)];
        if (c.id != i) err << "id[" << i << "]=" << c.id << "; ";
        if (!(c.center_lon >= -180.0 && c.center_lon < 180.0))
            err << "center_lon[" << i << "]=" << c.center_lon << "; ";
        if (!(c.center_lat >= -90.0 && c.center_lat <= 90.0))
            err << "center_lat[" << i << "]=" << c.center_lat << "; ";
        if (!(c.area_m2 > 0.0 && std::isfinite(c.area_m2)))
            err << "area[" << i << "]=" << c.area_m2 << "; ";
        if (c.neighbors.size() < 3) err << "deg[" << i << "]=" << c.neighbors.size() << "; ";
        std::vector<int> s = c.neighbors;
        std::sort(s.begin(), s.end());
        s.erase(std::unique(s.begin(), s.end()), s.end());
        if (s != c.neighbors || std::find(s.begin(), s.end(), i) != s.end())
            err << "neighbors order/self[" << i << "]; ";
        for (int j : c.neighbors) {
            if (j < 0 || j >= n) { err << "neighbor range[" << i << "]=" << j << "; "; continue; }
            const auto& nj = m.cells[static_cast<std::size_t>(j)].neighbors;
            if (std::find(nj.begin(), nj.end(), i) == nj.end())
                err << "asymmetric " << i << "-" << j << "; ";
        }
        if (err.tellp() > 4000) return err.str();
    }
    double total = 0.0;
    for (const clim::Cell& c : m.cells) total += c.area_m2;
    double sphere = 4.0 * clim::kPi * m.radius_m * m.radius_m;
    double rel = std::fabs(total - sphere) / sphere;
    if (!(rel <= 1e-9)) err << "area_rel=" << rel << "; ";

    std::set<std::pair<int,int>> pairs;
    bool have_prev = false;
    std::pair<int,int> prev{0, 0};
    for (const clim::Edge& ed : m.edges) {
        if (!(0 <= ed.a && ed.a < ed.b && ed.b < n))
            err << "edge orientation " << ed.a << "," << ed.b << "; ";
        std::pair<int,int> pr{ed.a, ed.b};
        if (!pairs.insert(pr).second) err << "dup edge " << ed.a << "," << ed.b << "; ";
        if (have_prev && !(prev < pr))
            err << "edge order " << ed.a << "," << ed.b << "; ";
        prev = pr;
        have_prev = true;
        if (!(ed.length_m > 0.0 && ed.shared_length_m > 0.0 &&
              std::isfinite(ed.length_m) && std::isfinite(ed.shared_length_m)))
            err << "edge length " << ed.a << "," << ed.b << "; ";
    }
    if (static_cast<int>(pairs.size()) != e) err << "pairs=" << pairs.size() << " e=" << e << "; ";
    std::set<std::pair<int,int>> from_cells;
    for (int i = 0; i < n; ++i)
        for (int j : m.cells[static_cast<std::size_t>(i)].neighbors)
            from_cells.insert(i < j ? std::make_pair(i, j) : std::make_pair(j, i));
    if (pairs != from_cells) err << "edge set != cell pairs; ";
    int f = 2 * n - 4;
    if (e != 3 * n - 6) err << "Euler E=" << e << " expected " << 3 * n - 6 << "; ";
    if (n - e + f != 2) err << "Euler N-E+F=" << (n - e + f) << "; ";

    clim::MeshValidateReport rep = m.validate();
    if (out) *out = rep;
    if (!rep.ok) err << "validate.ok=false; ";
    if (rep.schema != clim::SCHEMA) err << "schema=" << rep.schema << "; ";
    if (rep.n_cells != n || rep.n_edges != e || rep.n_faces != f)
        err << "report counts; ";
    if (!(rep.area_rel_error <= 1e-9)) err << "report area_rel=" << rep.area_rel_error << "; ";
    if (rep.cells_lt3 != 0) err << "cells_lt3=" << rep.cells_lt3 << "; ";
    if (rep.neighbors_min < 3) err << "neighbors_min=" << rep.neighbors_min << "; ";
    if (!(rep.ids_ok && rep.neighbors_symmetric && rep.edge_orientation_ok &&
          rep.edges_match_cells && rep.polygons_ok && rep.centers_inside))
        err << "report flags; ";
    return err.str();
}

} // namespace

TEST_CASE("climate mesh: module constants and API") {
    CHECK(std::string(clim::SCHEMA) == "planet.climate-mesh/1");
    CHECK(clim::VERSION == 1);
    CHECK(std::string(clim::GRID_STRATEGY) == "icosahedral_geodesic");
    CHECK(clim::DEFAULT_RADIUS_KM == 6371.0);
    CHECK(clim::DEFAULT_FREQ == 64);
    CHECK(clim::DEFAULT_REFINE_LEVELS == 2);
    CHECK(clim::DEFAULT_REFINE_THRESHOLD == 0.85);
    CHECK(std::string(clim::LOOKUP_METHOD) == "spherical-point-in-polygon");
    CHECK(std::string(clim::NEAREST_METHOD) == "nearest-center");
    CHECK(std::string(clim::TIE_RULE) == "min-cell-id");
    CHECK(std::string(clim::SOLVER_DECISION) == "own-cg");
    CHECK(std::string(clim::FIELD_DTYPES[0]) == "float64");
    CHECK(std::string(clim::FIELD_DTYPES[1]) == "uint8");
    CHECK(std::string(clim::FIELD_NAME_RE) == "^[a-z0-9_]+$");
    CHECK(clim::INDEX_BIN_DEG == 5.0);
    CHECK(clim::AREA_REL_TOL == 1e-9);
    CHECK(clim::nFaces(3) == 2);
    CHECK(clim::nFaces(0) == 0);
    // snake_case alias produces the same small mesh
    clim::Mesh alias = clim::build_mesh(6371.0, 8, 0);
    CHECK(alias.nCells() == 642);
    CHECK(alias.nEdges() == 1920);
    CHECK(jsonDocEqual(alias.to_dict(), smallMesh().to_dict()));
}

TEST_CASE("climate mesh: accessors and empty mesh") {
    auto& m = smallMesh();
    auto nb = m.neighbors(0);
    CHECK(nb == m.cells[0].neighbors);
    nb.push_back(-12345);
    CHECK(m.cells[0].neighbors != nb);

    clim::Mesh empty;
    empty.radius_m = clim::DEFAULT_RADIUS_KM * 1000.0;
    auto rep = empty.validate();
    CHECK_FALSE(rep.ok);
    CHECK(rep.ids_ok);
    CHECK(rep.schema == clim::SCHEMA);
    CHECK_THROWS_AS(empty.cellIndex(0.0, 0.0), std::invalid_argument);
    CHECK_THROWS_AS(empty.nearestCenterIndex(0.0, 0.0), std::invalid_argument);
}

TEST_CASE("climate mesh: small freq=8 counts, graph, polygons and golden values") {
    clim::Mesh& m = smallMesh();
    int n = m.nCells();
    int e = m.nEdges();
    CHECK(n == 10 * 8 * 8 + 2);
    CHECK(n == 642);
    CHECK(e == 3 * n - 6);
    CHECK(e == 1920);
    clim::MeshValidateReport rep;
    std::string errs = basicInvariantErrors(m, &rep);
    CHECK_MESSAGE(errs.empty(), errs);
    CHECK(rep.neighbors_min >= 5);
    CHECK(approxAbs(rep.neighbors_mean, 5.981308411214953, 1e-9));
    CHECK(approxAbs(rep.neighbors_mean, 6.0, 0.5));
    CHECK(approxAbs(rep.area_rel_error, 6.616810591342096e-15, 1e-13));

    // golden cell 0 / edges 0 and first 5 cells (Python reference dump)
    const clim::Cell& c0 = m.cells[0];
    CHECK(approxAbs(c0.center_lon, -180.0, 1e-12));
    CHECK(approxAbs(c0.center_lat, 0.0, 1e-12));
    CHECK(approxRel(c0.area_m2, 824738846086.95, 1e-12));
    CHECK(c0.polygon.size() == 2);
    CHECK(c0.polygon[0][0].size() == 8);
    CHECK(c0.polygon[1][0].size() == 8);
    CHECK(c0.neighbors == std::vector<int>({1, 2, 3, 4, 5, 6}));
    CHECK(m.edges[0].a == 0);
    CHECK(m.edges[0].b == 1);
    CHECK(approxRel(m.edges[0].length_m, 975441.3838897848, 1e-12));
    CHECK(approxRel(m.edges[0].shared_length_m, 568587.9811258358, 1e-12));
    const double g_lon[5] = {-180.0, -172.521686044801, -172.521686044801,
                             172.52168604480096, 172.52168604480096};
    const double g_lat[5] = {0.0, -4.598839114112129, 4.598839114112129,
                             -4.598839114112129, 4.598839114112129};
    const double g_area[5] = {824738846086.95, 864551691476.2228,
                              864551691476.2228, 864551691476.2227,
                              864551691476.2229};
    for (int i = 0; i < 5; ++i) {
        CHECK(approxAbs(m.cells[i].center_lon, g_lon[i], 1e-9));
        CHECK(approxAbs(m.cells[i].center_lat, g_lat[i], 1e-9));
        CHECK(approxRel(m.cells[i].area_m2, g_area[i], 1e-12));
    }
    CHECK(m.cells[1].polygon.size() == 1);
    CHECK(m.cells[1].polygon[0][0].size() == 13);

    // polygon area equals cell area (<= 1e-9 relative)
    auto [max_rel, worst] = checkPolygonArea(m, 1);
    CHECK_MESSAGE(max_rel <= 1e-9, "worst=" << worst << " rel=" << max_rel);
    CHECK(max_rel <= 1e-9);

    // polygon structure: non-empty, closed, in range, one ring per piece
    int bad_poly = 0;
    for (const clim::Cell& c : m.cells) {
        if (c.polygon.empty()) { ++bad_poly; continue; }
        for (const auto& piece : c.polygon) {
            if (piece.size() != 1) { ++bad_poly; continue; }
            const auto& ring = piece[0];
            if (ring.size() < 4) { ++bad_poly; continue; }
            if (!(ring.front().lon == ring.back().lon &&
                  ring.front().lat == ring.back().lat)) ++bad_poly;
            for (const auto& pt : ring) {
                if (pt.lon < -180.0 || pt.lon > 180.0 ||
                    pt.lat < -90.0 || pt.lat > 90.0) ++bad_poly;
            }
        }
    }
    CHECK(bad_poly == 0);

    // ordinary dual ring shape: 2*valence vertices (+ closing duplicate)
    int ordinary = 0;
    int ordinary_bad = 0;
    for (const clim::Cell& c : m.cells) {
        bool has_pole = false;
        if (!c.polygon.empty() && !c.polygon[0].empty())
            for (const auto& pt : c.polygon[0][0])
                if (std::fabs(std::fabs(pt.lat) - 90.0) <= 1e-9) has_pole = true;
        if (c.polygon.size() == 1 &&
            std::fabs(std::fabs(c.center_lat) - 90.0) > 1e-9 && !has_pole) {
            ++ordinary;
            int ring_len = static_cast<int>(c.polygon[0][0].size()) - 1;
            if (ring_len != 2 * static_cast<int>(c.neighbors.size())) ++ordinary_bad;
        }
    }
    CHECK(ordinary > n / 2);
    CHECK(ordinary_bad == 0);

    // edge length = arc between cell centers (first 200)
    int edge_len_bad = 0;
    for (int k = 0; k < 200 && k < e; ++k) {
        const clim::Edge& ed = m.edges[static_cast<std::size_t>(k)];
        const clim::Cell& ca = m.cells[static_cast<std::size_t>(ed.a)];
        const clim::Cell& cb = m.cells[static_cast<std::size_t>(ed.b)];
        auto pa = clim::xyzScalar(ca.center_lon, ca.center_lat);
        auto pb = clim::xyzScalar(cb.center_lon, cb.center_lat);
        double ang = clim::arcAngle({pa}, {pb})[0];
        if (std::fabs(ed.length_m - ang * m.radius_m) >
            1e-6 * ed.length_m + 1e-6) ++edge_len_bad;
    }
    CHECK(edge_len_bad == 0);

    // sum of shared_length over a cell's edges = polygon perimeter (first 200 ordinary)
    std::map<std::pair<int,int>, double> emap;
    for (const clim::Edge& ed : m.edges)
        emap[{std::min(ed.a, ed.b), std::max(ed.a, ed.b)}] = ed.shared_length_m;
    int perim_checked = 0;
    int perim_bad = 0;
    for (const clim::Cell& c : m.cells) {
        if (perim_checked >= 200) break;
        if (!(c.polygon.size() == 1 &&
              std::fabs(std::fabs(c.center_lat) - 90.0) > 1e-9)) continue;
        bool has_pole = false;
        for (const auto& pt : c.polygon[0][0])
            if (std::fabs(std::fabs(pt.lat) - 90.0) <= 1e-9) has_pole = true;
        if (has_pole) continue;
        ++perim_checked;
        double sh = 0.0;
        for (int j : c.neighbors) {
            auto it = emap.find({std::min(c.id, j), std::max(c.id, j)});
            if (it != emap.end()) sh += it->second;
        }
        const auto& ring = c.polygon[0][0];
        std::vector<std::array<double,3>> ra, rb;
        for (std::size_t k = 0; k + 1 < ring.size(); ++k) {
            ra.push_back(clim::xyzScalar(ring[k].lon, ring[k].lat));
            rb.push_back(clim::xyzScalar(ring[k + 1].lon, ring[k + 1].lat));
        }
        double perim = 0.0;
        auto arcs = clim::arcAngle(ra, rb);
        for (double a : arcs) perim += a;
        perim *= m.radius_m;
        if (std::fabs(sh - perim) > 1e-9 * perim) ++perim_bad;
    }
    CHECK(perim_checked > 100);
    CHECK(perim_bad == 0);

    // antimeridian split cells and two polar cells (closing through pole)
    std::vector<int> split_ids;
    std::vector<int> polar_ids;
    for (const clim::Cell& c : m.cells) {
        if (c.polygon.size() > 1) split_ids.push_back(c.id);
        if (std::fabs(std::fabs(c.center_lat) - 90.0) < 1e-9) polar_ids.push_back(c.id);
    }
    CHECK(static_cast<int>(split_ids.size()) == 15);
    CHECK(static_cast<int>(polar_ids.size()) == 2);
    CHECK(polar_ids == std::vector<int>({320, 321}));
    std::vector<int> first_split = {0, 5, 6, 13, 14, 31, 32, 46, 47, 85};
    for (std::size_t i = 0; i < first_split.size() && i < split_ids.size(); ++i)
        CHECK(split_ids[i] == first_split[i]);
    for (int pid : polar_ids) {
        const auto& ring = m.cells[static_cast<std::size_t>(pid)].polygon[0][0];
        double mx = 0.0;
        for (const auto& pt : ring) mx = std::max(mx, std::fabs(pt.lat));
        CHECK(mx == 90.0);
    }
    CHECK(m.cellIndex(90.0, 0.0) == 321);
    CHECK(m.cellIndex(-90.0, 0.0) == 320);
}

TEST_CASE("climate mesh: lookup centers, random, poles, seam, boundary min-id") {
    clim::Mesh& m = smallMesh();
    for (const clim::Cell& c : m.cells) {
        CHECK(m.cellIndex(c.center_lat, c.center_lon) == c.id);
        CHECK(m.nearestCenterIndex(c.center_lat, c.center_lon) == c.id);
    }
    // poles: one physical point, any lon gives the same cell
    for (double lat : {90.0, -90.0}) {
        int base = m.cellIndex(lat, 0.0);
        for (double lon : {-180.0, -77.0, 33.0, 180.0, 540.0, -1000.0})
            CHECK(m.cellIndex(lat, lon) == base);
        int polar_first = -1;
        for (const clim::Cell& c : m.cells)
            if (std::fabs(c.center_lat - lat) < 1e-9) { polar_first = c.id; break; }
        CHECK(polar_first >= 0);
        CHECK(base == polar_first);
    }
    // antimeridian seam: lon=180, -180, 540 same physical point
    for (double lat : {-70.0, -33.0, 0.0, 12.5, 45.0, 70.0}) {
        CHECK(m.cellIndex(lat, 180.0) == m.cellIndex(lat, -180.0));
        CHECK(m.cellIndex(lat, 180.0) == m.cellIndex(lat, 540.0));
    }
    for (double lat : {-30.0, 0.0, 30.0}) {
        int base = m.cellIndex(lat, 40.0);
        CHECK(m.cellIndex(lat, 400.0) == base);
        CHECK(m.cellIndex(lat, -680.0) == base);
    }
    // boundary midpoints (between cell centers) -> min cell id rule
    int boundary_bad = 0;
    for (const clim::Edge& ed : m.edges) {
        const clim::Cell& ca = m.cells[static_cast<std::size_t>(ed.a)];
        const clim::Cell& cb = m.cells[static_cast<std::size_t>(ed.b)];
        auto pa = clim::xyzScalar(ca.center_lon, ca.center_lat);
        auto pb = clim::xyzScalar(cb.center_lon, cb.center_lat);
        std::array<double,3> mid = {pa[0] + pb[0], pa[1] + pb[1], pa[2] + pb[2]};
        double nrm = std::sqrt(mid[0]*mid[0] + mid[1]*mid[1] + mid[2]*mid[2]);
        mid = {mid[0]/nrm, mid[1]/nrm, mid[2]/nrm};
        double lon = std::atan2(mid[1], mid[0]) * clim::kRadToDeg;
        double lat = std::asin(std::max(-1.0, std::min(1.0, mid[2]))) * clim::kRadToDeg;
        int got = m.cellIndex(lat, lon);
        if (got != std::min(ed.a, ed.b)) ++boundary_bad;
    }
    CHECK(boundary_bad == 0);

    // random points on the small mesh: valid ids, coverage > half of cells
    std::mt19937_64 rng(20261216ULL);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::vector<int> hits;
    hits.reserve(3000);
    for (int i = 0; i < 3000; ++i) {
        double lat = std::asin(2.0 * u01(rng) - 1.0) * clim::kRadToDeg;
        double lon = u01(rng) * 360.0 - 180.0;
        int idx = m.cellIndex(lat, lon);
        CHECK(idx >= 0);
        CHECK(idx < m.nCells());
        hits.push_back(idx);
    }
    std::set<int> unique_hits(hits.begin(), hits.end());
    CHECK(unique_hits.size() > static_cast<std::size_t>(m.nCells() / 2));
    for (int i = 0; i < 200; ++i) {
        double lat = std::asin(2.0 * u01(rng) - 1.0) * clim::kRadToDeg;
        double lon = u01(rng) * 360.0 - 180.0;
        int idx = m.nearestCenterIndex(lat, lon);
        CHECK(idx >= 0);
        CHECK(idx < m.nCells());
    }
    // invalid coordinates throw
    CHECK_THROWS_AS(m.cellIndex(91.0, 0.0), std::invalid_argument);
    CHECK_THROWS_AS(m.cellIndex(-91.0, 0.0), std::invalid_argument);
    CHECK_THROWS_AS(m.cellIndex(std::numeric_limits<double>::quiet_NaN(), 0.0),
                    std::invalid_argument);
    CHECK_THROWS_AS(m.cellIndex(0.0, std::numeric_limits<double>::infinity()),
                    std::invalid_argument);
    CHECK_THROWS_AS(m.nearestCenterIndex(91.0, 0.0), std::invalid_argument);
    CHECK_THROWS_AS(m.nearestCenterIndex(0.0,
                      std::numeric_limits<double>::infinity()), std::invalid_argument);
}

TEST_CASE("climate mesh: adaptive refinement and determinism") {
    clim::Mesh base = clim::buildMesh(6371.0, 16, 0);
    CHECK(base.nCells() == 10 * 16 * 16 + 2);
    CHECK(base.nCells() == 2562);
    clim::RefineFieldFn field = syntheticField;
    clim::Mesh adapt = clim::buildMesh(6371.0, 16, 2, 0.85, std::nullopt, field);
    CHECK(adapt.nCells() > base.nCells());
    CHECK(adapt.nCells() == 4314); // Python golden
    CHECK(adapt.nEdges() == 12936);
    CHECK(jsonNumber(adapt.params, "refineLevels") == 2.0);
    CHECK(approxAbs(jsonNumber(adapt.params, "refineThreshold"), 0.85, 1e-12));
    std::string errs = basicInvariantErrors(adapt, nullptr);
    CHECK_MESSAGE(errs.empty(), errs);
    auto [max_rel, worst] = checkPolygonArea(adapt, 1);
    CHECK_MESSAGE(max_rel <= 1e-9, "worst=" << worst << " rel=" << max_rel);
    CHECK(approxAbs(adapt.cells[0].center_lon, -180.0, 1e-12));
    CHECK(approxAbs(adapt.cells[0].center_lat, 0.0, 1e-12));
    CHECK(approxRel(adapt.cells[0].area_m2, 201686191032.35843, 1e-12));

    // determinism: two builds produce identical dicts and centers_xyz
    clim::Mesh adapt2 = clim::buildMesh(6371.0, 16, 2, 0.85, std::nullopt, field);
    CHECK(jsonDocEqual(adapt.toDict(), adapt2.toDict()));
    CHECK(adapt.centers_xyz == adapt2.centers_xyz);
    CHECK(adapt.nCells() == adapt2.nCells());

    // refine_scores path (vertex scores on base grid)
    std::vector<double> scores = syntheticField(clim::icosaGrid(16).first);
    clim::Mesh adapt_s = clim::buildMesh(6371.0, 16, 2, 0.85, scores);
    std::string errs_s = basicInvariantErrors(adapt_s, nullptr);
    CHECK_MESSAGE(errs_s.empty(), errs_s);
    CHECK(adapt_s.nCells() > base.nCells());
    CHECK(adapt_s.nCells() == 3862); // Python golden
    CHECK(adapt_s.nEdges() == 11580);
    clim::Mesh adapt_s2 = clim::buildMesh(6371.0, 16, 2, 0.85, scores);
    CHECK(jsonDocEqual(adapt_s.toDict(), adapt_s2.toDict()));

    // invalid parameters throw
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 0, 0), std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 4, -1), std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(0.0, 4, 0), std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(-1.0, 4, 0), std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(std::numeric_limits<double>::quiet_NaN(), 4, 0),
                    std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 4, 0, 0.85, std::vector<double>{0.0, 0.0, 0.0}),
                    std::invalid_argument);
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 4, 0, 0.85, scores, field),
                    std::invalid_argument);
    std::vector<double> bad_scores(static_cast<std::size_t>(clim::icosaGrid(4).first.size()),
                                   std::numeric_limits<double>::quiet_NaN());
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 4, 1, 0.85, bad_scores),
                    std::invalid_argument);
    clim::RefineFieldFn bad_field = [](const std::vector<std::array<double,3>>& xyz) {
        return std::vector<double>(xyz.size() - 1, 0.0);
    };
    CHECK_THROWS_AS(clim::buildMesh(6371.0, 4, 1, 0.85, std::nullopt, bad_field),
                    std::invalid_argument);
}

TEST_CASE("climate mesh: default freq=64 mesh and determinism") {
    clim::Mesh& m = defaultMesh();
    int n = m.nCells();
    int e = m.nEdges();
    int f = 2 * n - 4;
    CHECK(n == 10 * 64 * 64 + 2);
    CHECK(n == 40962);
    CHECK(e == 3 * n - 6);
    CHECK(e == 122880);
    CHECK(f == 81920);
    clim::MeshValidateReport rep;
    std::string errs = basicInvariantErrors(m, &rep);
    CHECK_MESSAGE(errs.empty(), errs);
    CHECK(rep.neighbors_min >= 5);
    CHECK(approxAbs(rep.neighbors_mean, 5.999707045554416, 1e-9));
    CHECK(approxAbs(rep.neighbors_mean, 6.0, 0.1));
    auto [max_rel, worst] = checkPolygonArea(m, 41);
    CHECK_MESSAGE(max_rel <= 1e-9, "worst=" << worst << " rel=" << max_rel);
    CHECK(approxAbs(m.cells[0].center_lon, -180.0, 1e-12));
    CHECK(approxAbs(m.cells[0].center_lat, 0.0, 1e-12));
    CHECK(approxRel(m.cells[0].area_m2, 12344404362.02668, 1e-12));
    CHECK(m.cells[0].polygon.size() == 2);
    CHECK(approxRel(m.edges[0].length_m, 117713.59367642604, 1e-12));
    CHECK(approxRel(m.edges[0].shared_length_m, 70096.50408728128, 1e-12));

    // centers sample and random points
    for (std::size_t i = 0; i < m.cells.size(); i += 137)
        CHECK(m.cellIndex(m.cells[i].center_lat, m.cells[i].center_lon) ==
              static_cast<int>(i));
    std::mt19937_64 rng(777ULL);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::set<int> unique_hits;
    for (int i = 0; i < 10000; ++i) {
        double lat = std::asin(2.0 * u01(rng) - 1.0) * clim::kRadToDeg;
        double lon = u01(rng) * 360.0 - 180.0;
        int idx = m.cellIndex(lat, lon);
        CHECK(idx >= 0);
        CHECK(idx < n);
        unique_hits.insert(idx);
        if (i < 1000 && (idx < 0 || idx >= n)) break;
    }
    CHECK(unique_hits.size() > 1500);
    // poles and seam
    CHECK(m.cellIndex(90.0, 0.0) == m.cellIndex(90.0, -120.0));
    CHECK(m.cellIndex(-90.0, 0.0) == m.cellIndex(-90.0, 77.0));
    CHECK(m.cellIndex(12.0, 180.0) == m.cellIndex(12.0, -180.0));

    // determinism of the full freq=64 mesh
    clim::Mesh m2 = clim::buildMesh(6371.0, 64, 2);
    CHECK(jsonDocEqual(m.toDict(false), m2.toDict(false)));
    CHECK(m.centers_xyz == m2.centers_xyz);
}

TEST_CASE("climate mesh: adaptive freq=64 budget") {
    clim::RefineFieldFn field = syntheticField;
    clim::Mesh m = clim::buildMesh(6371.0, 64, 2, 0.85, std::nullopt, field);
    int n = m.nCells();
    CHECK(n >= 40000);
    CHECK(n <= 160000);
    CHECK(n > 40962);
    CHECK(n == 66529); // Python golden
    CHECK(m.nEdges() == 199581);
    CHECK(2 * n - 4 == 133054);
    std::string errs = basicInvariantErrors(m, nullptr);
    CHECK_MESSAGE(errs.empty(), errs);
    auto [max_rel, worst] = checkPolygonArea(m, 53);
    CHECK_MESSAGE(max_rel <= 1e-9, "worst=" << worst << " rel=" << max_rel);
    for (std::size_t i = 0; i < m.cells.size(); i += 173)
        CHECK(m.cellIndex(m.cells[i].center_lat, m.cells[i].center_lon) ==
              static_cast<int>(i));
    std::mt19937_64 rng(4242ULL);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    for (int i = 0; i < 1500; ++i) {
        double lat = std::asin(2.0 * u01(rng) - 1.0) * clim::kRadToDeg;
        double lon = u01(rng) * 360.0 - 180.0;
        int idx = m.cellIndex(lat, lon);
        CHECK(idx >= 0);
        CHECK(idx < n);
    }
}

TEST_CASE("climate mesh: JSON toDict/fromDict roundtrip and field validation") {
    clim::Mesh& m = smallMesh();
    ws::JsonValue d = m.toDict();
    CHECK(d.find("schema")->as_string() == clim::SCHEMA);
    CHECK(d.find("version")->as_number() == clim::VERSION);
    CHECK(d.find("body")->find("radiusKm")->as_number() == m.radius_m / 1000.0);
    CHECK(d.find("body")->find("strategy")->as_string() == clim::GRID_STRATEGY);
    CHECK(d.find("counts")->find("cells")->as_number() == m.nCells());
    CHECK(d.find("counts")->find("edges")->as_number() == m.nEdges());
    CHECK(d.find("counts")->find("faces")->as_number() == 2 * m.nCells() - 4);
    CHECK(d.find("index")->find("method")->as_string() == clim::LOOKUP_METHOD);
    CHECK(d.find("index")->find("binDeg")->as_number() == 5.0);
    CHECK(d.find("fields")->is_object());
    CHECK(d.find("fields")->as_object().empty());
    const ws::JsonValue& c0 = d.find("cells")->as_array()[0];
    for (const char* key : {"id", "center", "areaM2", "polygon", "neighbors"})
        CHECK(c0.contains(key));
    CHECK(c0.find("center")->contains("lon"));
    CHECK(c0.find("center")->contains("lat"));
    const ws::JsonValue& e0 = d.find("edges")->as_array()[0];
    for (const char* key : {"a", "b", "lengthM", "sharedLengthM"})
        CHECK(e0.contains(key));

    // in-memory roundtrip
    clim::Mesh m2 = clim::Mesh::fromDict(d);
    CHECK(jsonDocEqual(m2.toDict(), d));
    CHECK(m2.validate().ok);
    for (std::size_t i = 0; i < m.cells.size(); i += 37)
        CHECK(m2.cellIndex(m.cells[i].center_lat, m.cells[i].center_lon) ==
              static_cast<int>(i));

    // optional polygon (include_polygons=False) is accepted, missing neighbors throws
    ws::JsonValue no_poly = d;
    eraseKeyInObject(no_poly.find("cells")->as_array()[0], "polygon");
    clim::Mesh m_no_poly = clim::Mesh::fromDict(no_poly);
    CHECK(m_no_poly.nCells() == m.nCells());
    CHECK(m_no_poly.cells[0].polygon.empty());
    ws::JsonValue no_nb = d;
    eraseKeyInObject(no_nb.find("cells")->as_array()[0], "neighbors");
    CHECK_THROWS_AS(clim::Mesh::fromDict(no_nb), std::invalid_argument);

    // bad schema / missing body / missing version / wrong version / empty polygon
    ws::JsonValue bad_schema = d;
    bad_schema.set("schema", "other/1");
    CHECK_THROWS_AS(clim::Mesh::fromDict(bad_schema), std::invalid_argument);
    CHECK_THROWS_AS(clim::Mesh::fromDict(withoutKey(d, "body")), std::invalid_argument);
    CHECK_THROWS_AS(clim::Mesh::fromDict(withoutKey(d, "version")), std::invalid_argument);
    ws::JsonValue bad_ver = d;
    bad_ver.set("version", 2);
    CHECK_THROWS_AS(clim::Mesh::fromDict(bad_ver), std::invalid_argument);
    CHECK_THROWS_AS(clim::Mesh::fromDict(withoutKey(d, "cells")), std::invalid_argument);
    CHECK_THROWS_AS(clim::Mesh::fromDict(withoutKey(d, "edges")), std::invalid_argument);
    ws::JsonValue bad_poly = d;
    bad_poly.find("cells")->as_array()[0].set("polygon", ws::JsonArray{});
    CHECK_THROWS_AS(clim::Mesh::fromDict(bad_poly), std::invalid_argument);
    ws::JsonValue bad_center2 = d;
    eraseKeyInObject(*bad_center2.find("cells")->as_array()[0].find("center"), "lon");
    CHECK_THROWS_AS(clim::Mesh::fromDict(bad_center2), std::invalid_argument);

    // include_polygons=False drops polygon but keeps counts
    ws::JsonValue compact = m.toDict(false);
    CHECK_FALSE(compact.find("cells")->as_array()[0].contains("polygon"));
    CHECK(compact.find("counts")->find("cells")->as_number() ==
          d.find("counts")->find("cells")->as_number());

    // fields in toDict: implicit float64 + explicit uint8
    int n = m.nCells();
    std::vector<double> temp(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        temp[static_cast<std::size_t>(i)] = 250.0 + 50.0 * i / std::max(1, n - 1);
    std::vector<double> code(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) code[static_cast<std::size_t>(i)] = i % 7;
    ws::JsonValue fields(ws::JsonObject{});
    fields.set("temp", makeFieldArray(temp));
    fields.set("koppen", makeFieldTyped("uint8", code));
    ws::JsonValue df = m.toDict(true, &fields);
    const ws::JsonValue& fdoc = *df.find("fields");
    CHECK(fdoc.find("temp")->find("dtype")->as_string() == "float64");
    CHECK(fdoc.find("koppen")->find("dtype")->as_string() == "uint8");
    CHECK(static_cast<int>(fdoc.find("temp")->find("values")->as_array().size()) == n);
    CHECK(fdoc.find("temp")->find("values")->as_array()[0].as_number() == temp[0]);
    CHECK(fdoc.find("koppen")->find("values")->as_array()[0].as_number() == code[0]);

    // bad fields throw
    ws::JsonValue bad_len(ws::JsonObject{});
    bad_len.set("temp", makeFieldArray(std::vector<double>(static_cast<std::size_t>(n - 1), 0.0)));
    CHECK_THROWS_AS(m.toDict(true, &bad_len), std::invalid_argument);
    ws::JsonValue bad_dtype(ws::JsonObject{});
    bad_dtype.set("temp", makeFieldTyped("float32",
                                         std::vector<double>(static_cast<std::size_t>(n), 0.0)));
    CHECK_THROWS_AS(m.toDict(true, &bad_dtype), std::invalid_argument);
    ws::JsonValue bad_name(ws::JsonObject{});
    bad_name.set("Bad-Name", makeFieldArray(std::vector<double>(static_cast<std::size_t>(n), 0.0)));
    CHECK_THROWS_AS(m.toDict(true, &bad_name), std::invalid_argument);
    ws::JsonValue bad_upper(ws::JsonObject{});
    bad_upper.set("Temp", makeFieldArray(std::vector<double>(static_cast<std::size_t>(n), 0.0)));
    CHECK_THROWS_AS(m.toDict(true, &bad_upper), std::invalid_argument);
    ws::JsonValue bad_nan(ws::JsonObject{});
    bad_nan.set("temp", makeFieldArray(std::vector<double>(static_cast<std::size_t>(n),
                                                           std::numeric_limits<double>::quiet_NaN())));
    CHECK_THROWS_AS(m.toDict(true, &bad_nan), std::invalid_argument);
    ws::JsonValue bad_u8(ws::JsonObject{});
    bad_u8.set("code", makeFieldTyped("uint8",
                                      std::vector<double>(static_cast<std::size_t>(n), 300.0)));
    CHECK_THROWS_AS(m.toDict(true, &bad_u8), std::invalid_argument);
}

TEST_CASE("climate mesh: save/load mesh and fields (JSON adaptation)") {
    clim::Mesh& m = smallMesh();
    int n = m.nCells();
    std::filesystem::path dir = std::filesystem::temp_directory_path();
    std::filesystem::path p = dir / "riftfall_climate_mesh_small.json";
    std::filesystem::path pf = dir / "riftfall_climate_fields_small.json";
    std::filesystem::path pm = dir / "riftfall_climate_mesh_fields_small.json";
    std::filesystem::path badp = dir / "riftfall_climate_bad_fields_small.json";
    std::filesystem::path badm = dir / "riftfall_climate_bad_mesh_small.json";

    clim::saveMesh(m, p.string());
    CHECK(std::filesystem::is_regular_file(p));
    clim::Mesh m2 = clim::loadMesh(p.string());
    // exact geometry round-trip (precise double writer, [G10])
    CHECK(jsonDocEqual(m2.toDict(), m.toDict()));
    CHECK(m2.validate().ok);
    CHECK(m2.radius_m == m.radius_m);
    CHECK(m2.strategy == m.strategy);
    CHECK(m2.cells[0].center_lon == m.cells[0].center_lon);
    CHECK(m2.cells[0].area_m2 == m.cells[0].area_m2);
    CHECK(m2.edges[0].length_m == m.edges[0].length_m);
    CHECK(m2.edges[0].shared_length_m == m.edges[0].shared_length_m);
    CHECK(m2.cells[0].polygon[0][0].front().lon ==
          m.cells[0].polygon[0][0].front().lon);
    for (std::size_t i = 0; i < m.cells.size(); i += 29)
        CHECK(m2.cellIndex(m.cells[i].center_lat, m.cells[i].center_lon) ==
              static_cast<int>(i));

    // fields: float64 + uint8, standalone saveFields/loadFields
    std::vector<double> f_temp(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        f_temp[static_cast<std::size_t>(i)] = 200.0 + 110.0 * i / std::max(1, n - 1);
    std::vector<double> f_code(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) f_code[static_cast<std::size_t>(i)] = i % 5;
    ws::JsonValue fields(ws::JsonObject{});
    fields.set("temp", makeFieldArray(f_temp));
    fields.set("koppen", makeFieldTyped("uint8", f_code));
    ws::JsonValue meta(ws::JsonObject{});
    ws::JsonValue temp_meta(ws::JsonObject{});
    temp_meta.set("units", "K");
    temp_meta.set("stage", "T04");
    meta.set("temp", temp_meta);
    clim::saveFields(pf.string(), fields, &meta);
    CHECK(std::filesystem::is_regular_file(pf));
    auto loaded = clim::loadFields(pf.string());
    CHECK(loaded.size() == 2);
    CHECK(loaded.count("temp") == 1);
    CHECK(loaded.count("koppen") == 1);
    CHECK(loaded["temp"].size() == static_cast<std::size_t>(n));
    CHECK(loaded["koppen"].size() == static_cast<std::size_t>(n));
    for (int i = 0; i < n; i += 17) {
        CHECK(loaded["temp"][static_cast<std::size_t>(i)] ==
              f_temp[static_cast<std::size_t>(i)]);
        CHECK(loaded["koppen"][static_cast<std::size_t>(i)] ==
              f_code[static_cast<std::size_t>(i)]);
    }

    // fields saved with mesh are readable by loadFields; loadMesh ignores them
    ws::JsonValue mesh_fields(ws::JsonObject{});
    mesh_fields.set("temp", makeFieldArray(f_temp));
    mesh_fields.set("is_water", makeFieldTyped("uint8", f_code));
    clim::saveMesh(m, pm.string(), &mesh_fields);
    auto loaded_m = clim::loadFields(pm.string());
    CHECK(loaded_m.size() == 2);
    CHECK(loaded_m["temp"] == f_temp);
    CHECK(loaded_m["is_water"] == f_code);
    CHECK(jsonDocEqual(clim::loadMesh(pm.string()).toDict(), m.toDict()));

    // invalid saveFields inputs throw
    ws::JsonValue b1(ws::JsonObject{});
    b1.set("temp", makeFieldTyped("float32", f_temp));
    CHECK_THROWS_AS(clim::saveFields(pf.string(), b1), std::invalid_argument);
    std::vector<double> inf_vals(static_cast<std::size_t>(n),
                                 std::numeric_limits<double>::infinity());
    ws::JsonValue b2(ws::JsonObject{});
    b2.set("temp", makeFieldArray(inf_vals));
    CHECK_THROWS_AS(clim::saveFields(pf.string(), b2), std::invalid_argument);
    ws::JsonValue b3(ws::JsonObject{});
    b3.set("Bad", makeFieldArray(f_temp));
    CHECK_THROWS_AS(clim::saveFields(pf.string(), b3), std::invalid_argument);
    ws::JsonValue b4(ws::JsonObject{});
    b4.set("t", makeFieldArray(f_temp));
    b4.set("c", makeFieldTyped("uint8",
                               std::vector<double>(static_cast<std::size_t>(n - 1), 0.0)));
    CHECK_THROWS_AS(clim::saveFields(pf.string(), b4), std::invalid_argument);
    ws::JsonValue b5(ws::JsonObject{});
    CHECK_THROWS_AS(clim::saveFields(pf.string(), b5), std::invalid_argument);

    // invalid loadFields: length mismatch vs counts.cells, bad dtype, bad name, empty
    auto writeText = [](const std::filesystem::path& file, const std::string& text) {
        std::ofstream out(file, std::ios::binary);
        REQUIRE(out.good());
        out << text;
    };
    writeText(badp, R"({"counts":{"cells":5},"fields":{"temp":{"dtype":"float64","values":[0,0,0]}}})");
    CHECK_THROWS_AS(clim::loadFields(badp.string()), std::invalid_argument);
    writeText(badp, R"({"counts":{"cells":5},"fields":{"temp":{"dtype":"float32","values":[0,0,0,0,0]}}})");
    CHECK_THROWS_AS(clim::loadFields(badp.string()), std::invalid_argument);
    writeText(badp, R"({"counts":{"cells":5},"fields":{"Bad":{"dtype":"float64","values":[0,0,0,0,0]}}})");
    CHECK_THROWS_AS(clim::loadFields(badp.string()), std::invalid_argument);
    writeText(badp, R"({"counts":{"cells":0},"fields":{}})");
    CHECK_THROWS_AS(clim::loadFields(badp.string()), std::invalid_argument);
    // bad schema/missing keys in loadMesh
    writeText(badm, R"({"schema":"planet.climate-mesh/0","version":1,"counts":{"cells":0,"edges":0}})");
    CHECK_THROWS_AS(clim::loadMesh(badm.string()), std::invalid_argument);
    writeText(badm, R"({"schema":"planet.climate-mesh/1","version":1,"cells":[],"edges":[]})");
    CHECK_THROWS_AS(clim::loadMesh(badm.string()), std::invalid_argument);
    CHECK_THROWS_AS(clim::loadMesh((dir / "riftfall_no_such_mesh.json").string()),
                    std::runtime_error);

    std::filesystem::remove(p);
    std::filesystem::remove(pf);
    std::filesystem::remove(pm);
    std::filesystem::remove(badp);
    std::filesystem::remove(badm);
}

TEST_CASE("climate mesh: validate reports invalid meshes without raising") {
    clim::Mesh& m = smallMesh();
    const clim::Cell& c0 = m.cells[0];

    // asymmetric neighbors
    clim::Mesh bad = m;
    bad.index.reset();
    bad.cells[0].neighbors.pop_back();
    auto rep = bad.validate();
    CHECK_FALSE(rep.ok);
    CHECK(rep.schema == clim::SCHEMA);
    CHECK_FALSE(rep.neighbors_symmetric);
    (void)rep.edges_match_cells; // pair_set is filled from either side in Python too

    // wrong area (sum != 4*pi*R^2)
    clim::Mesh bad2 = m;
    bad2.index.reset();
    bad2.cells[0].area_m2 = c0.area_m2 * 1.01;
    auto rep2 = bad2.validate();
    CHECK_FALSE(rep2.ok);
    CHECK(rep2.area_rel_error > 1e-9);

    // empty polygon
    clim::Mesh bad3 = m;
    bad3.index.reset();
    bad3.cells[0].polygon.clear();
    auto rep3 = bad3.validate();
    CHECK_FALSE(rep3.ok);
    CHECK_FALSE(rep3.polygons_ok);
    CHECK_FALSE(rep3.centers_inside);

    // reversed edge orientation (b < a)
    clim::Mesh bad4 = m;
    bad4.index.reset();
    std::swap(bad4.edges[0].a, bad4.edges[0].b);
    auto rep4 = bad4.validate();
    CHECK_FALSE(rep4.ok);
    CHECK_FALSE(rep4.edge_orientation_ok);

    // polygon ring with reversed orientation fails checkCellPolygon
    clim::Cell rev = c0;
    rev.polygon[0][0] = c0.polygon[0][0];
    std::reverse(rev.polygon[0][0].begin(), rev.polygon[0][0].end());
    CHECK_FALSE(clim::checkCellPolygon(rev, m.radius_m));
    CHECK(clim::checkCellPolygon(c0, m.radius_m));
    auto [ok_area, area_sr] = clim::checkCellPolygonArea(c0);
    CHECK(ok_area);
    CHECK(approxRel(area_sr * m.radius_m * m.radius_m, c0.area_m2, 1e-9));
}

TEST_CASE("climate mesh: helpers polygon JSON, fields, meta, pack, point in ring") {
    clim::Mesh& m = smallMesh();
    const clim::Cell& c0 = m.cells[0];

    // polygonToJson / polygonFromJson
    ws::JsonValue pj = clim::polygonToJson(c0.polygon);
    auto pback = clim::polygonFromJson(pj);
    CHECK(pback.size() == c0.polygon.size());
    REQUIRE(!pback.empty());
    REQUIRE(!pback[0].empty());
    CHECK(pback[0][0].size() == c0.polygon[0][0].size());
    CHECK(pback[0][0].front().lon == c0.polygon[0][0].front().lon);
    CHECK(pback[0][0].front().lat == c0.polygon[0][0].front().lat);
    CHECK_THROWS_AS(clim::polygonFromJson(ws::JsonValue(ws::JsonArray{})),
                    std::invalid_argument);
    CHECK_THROWS_AS(clim::_polygon_from_json(ws::JsonValue("x"), 3),
                    std::invalid_argument);

    // validateFieldArray
    std::vector<double> arr = {1.0, 2.0, 3.0};
    auto out = clim::validateFieldArray("temp", arr, 3);
    CHECK(out.size() == 3);
    CHECK_THROWS_AS(clim::validateFieldArray("bad-name", arr, 3), std::invalid_argument);
    CHECK_THROWS_AS(clim::validateFieldArray("Temp", arr, 3), std::invalid_argument);
    CHECK_THROWS_AS(clim::validateFieldArray("", arr, 3), std::invalid_argument);
    CHECK_THROWS_AS(clim::validateFieldArray("temp", arr, 2), std::invalid_argument);
    std::vector<double> nan_arr = {1.0, std::numeric_limits<double>::quiet_NaN(), 3.0};
    CHECK_THROWS_AS(clim::validateFieldArray("temp", nan_arr, 3), std::invalid_argument);

    // meshMeta
    ws::JsonValue meta = clim::meshMeta(m);
    CHECK(meta.find("schema")->as_string() == clim::SCHEMA);
    CHECK(meta.find("version")->as_number() == clim::VERSION);
    CHECK(meta.find("body")->find("radiusKm")->as_number() == m.radius_m / 1000.0);
    CHECK(meta.find("body")->find("strategy")->as_string() == m.strategy);
    CHECK(meta.find("counts")->find("cells")->as_number() == m.nCells());
    CHECK(meta.find("counts")->find("edges")->as_number() == m.nEdges());
    CHECK(meta.find("counts")->find("faces")->as_number() == 2 * m.nCells() - 4);
    CHECK(meta.find("index")->find("method")->as_string() == clim::LOOKUP_METHOD);
    CHECK(meta.find("index")->find("binDeg")->as_number() == 5.0);

    // packMeshArrays: all Python array keys as JSON lists
    ws::JsonValue packed = clim::packMeshArrays(m);
    for (const char* key : {"meta", "centers_lonlat", "centers_xyz", "areas_m2",
                            "neighbors_offsets", "neighbors_ids", "edges_ab",
                            "edges_length_m", "edges_shared_length_m",
                            "polygon_offsets", "polygon_piece_offsets",
                            "polygon_ring_sizes", "polygon_lonlat"})
        CHECK_MESSAGE(packed.contains(key), key);
    int n = m.nCells();
    int e = m.nEdges();
    CHECK(static_cast<int>(packed.find("centers_lonlat")->as_array().size()) == n);
    CHECK(static_cast<int>(packed.find("centers_xyz")->as_array().size()) == n);
    CHECK(static_cast<int>(packed.find("areas_m2")->as_array().size()) == n);
    CHECK(static_cast<int>(packed.find("neighbors_offsets")->as_array().size()) == n + 1);
    CHECK(packed.find("neighbors_offsets")->as_array().front().as_number() == 0.0);
    CHECK(static_cast<int>(packed.find("neighbors_ids")->as_array().size()) ==
          static_cast<int>(packed.find("neighbors_offsets")->as_array().back().as_number()));
    CHECK(static_cast<int>(packed.find("edges_ab")->as_array().size()) == e);
    CHECK(static_cast<int>(packed.find("edges_length_m")->as_array().size()) == e);
    CHECK(static_cast<int>(packed.find("edges_shared_length_m")->as_array().size()) == e);
    CHECK(static_cast<int>(packed.find("polygon_offsets")->as_array().size()) == n + 1);
    int p_count = static_cast<int>(packed.find("polygon_offsets")->as_array().back().as_number());
    CHECK(static_cast<int>(packed.find("polygon_piece_offsets")->as_array().size()) == p_count + 1);
    CHECK(static_cast<int>(packed.find("polygon_ring_sizes")->as_array().size()) == p_count);
    CHECK(static_cast<int>(packed.find("polygon_lonlat")->as_array().size()) ==
          static_cast<int>(packed.find("polygon_piece_offsets")->as_array().back().as_number()));
    // fields in pack
    ws::JsonValue pfields(ws::JsonObject{});
    pfields.set("temp", makeFieldArray(std::vector<double>(static_cast<std::size_t>(n), 1.0)));
    ws::JsonValue packed_f = clim::packMeshArrays(m, &pfields);
    CHECK(packed_f.contains("fields/temp"));
    CHECK(packed_f.contains("fields_meta"));
    CHECK(packed_f.find("fields_meta")->find("temp")->find("dtype")->as_string() == "float64");

    // point in ring and normalizeLon
    std::vector<std::array<double,3>> ring;
    std::vector<std::pair<double,double>> pts = {
        {-1.0,-1.0},{1.0,-1.0},{1.0,1.0},{-1.0,1.0},{-1.0,-1.0}};
    for (auto& pt : pts) ring.push_back(clim::xyzScalar(pt.first, pt.second));
    CHECK(clim::pointInRingXyz(clim::xyzScalar(0.0, 0.0), ring));
    CHECK_FALSE(clim::pointInRingXyz(clim::xyzScalar(10.0, 10.0), ring));
    CHECK(approxAbs(clim::normalizeLon(190.0), -170.0, 1e-12));
    CHECK(approxAbs(clim::normalizeLon(-190.0), 170.0, 1e-12));
    CHECK(approxAbs(clim::normalizeLon(180.0), -180.0, 1e-12));
}
