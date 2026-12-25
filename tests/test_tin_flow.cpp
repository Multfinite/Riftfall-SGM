#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace riftfall::sgm::tin;

namespace core = riftfall::sgm::core;
using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

constexpr double kTwoPi = core::kTwoPi;

double signedDlon(double a, double b) {
    double d = std::fmod(a - b, kTwoPi);
    if (d <= -core::kPi) d += kTwoPi;
    if (d > core::kPi) d -= kTwoPi;
    return d;
}

TinVertex mkVertex(double lon, double lat, float h,
                   NodeKind kind = NodeKind::Regular) {
    TinVertex v;
    v.pos.lon = lon;
    v.pos.lat = lat;
    v.baseElevation = h;
    v.kind = kind;
    return v;
}

core::Result<Tin> buildTriangle() {
    // (0,0)=10, (1,0)=20, (0,1)=40
    return Tin::build({mkVertex(0.0, 0.0, 10.0f), mkVertex(1.0, 0.0, 20.0f),
                       mkVertex(0.0, 1.0, 40.0f)},
                      {{0, 1, 2}});
}

// Seam-straddling 2-triangle quad: lon in [2pi-0.2, 0.1], lat in [0, 0.5].
core::Result<Tin> buildSeamQuad() {
    return Tin::build({mkVertex(kTwoPi - 0.2, 0.0, 0.0f),
                       mkVertex(0.1, 0.0, 10.0f),
                       mkVertex(kTwoPi - 0.2, 0.5, 20.0f),
                       mkVertex(0.1, 0.5, 30.0f)},
                      {{0, 1, 2}, {1, 3, 2}});
}

std::size_t countTinDepressions(const Tin& tin, float seaLevel) {
    std::size_t count = 0;
    for (std::uint32_t v = 0; v < tin.vertices.size(); ++v) {
        if (tin.vertices[v].baseElevation <= seaLevel) continue;
        if (tin.vertices[v].kind == NodeKind::Ponor) continue;
        if (tin.steepestDescent(v) == v) ++count;
    }
    return count;
}

double oceanAccumulationSum(const FlowGraph& g) {
    double sum = 0.0;
    for (const FlowNode& n : g.nodes) {
        if (n.kind == NodeKind::Ocean) sum += static_cast<double>(n.accumulation);
    }
    return sum;
}

std::size_t countOcean(const FlowGraph& g) {
    std::size_t c = 0;
    for (const FlowNode& n : g.nodes) {
        if (n.kind == NodeKind::Ocean) ++c;
    }
    return c;
}

void requireTopoValid(const FlowGraph& g) {
    const auto topo = g.topoSort();
    REQUIRE(topo.ok());
    const std::vector<std::uint32_t>& order = topo.value();
    CHECK(order.size() == g.nodes.size());
    std::vector<std::size_t> pos(g.nodes.size(), 0);
    for (std::size_t i = 0; i < order.size(); ++i) pos[order[i]] = i;
    std::vector<char> seen(g.nodes.size(), 0);
    for (std::uint32_t v : order) {
        CHECK(v < g.nodes.size());
        seen[v] = 1;
    }
    for (char s : seen) CHECK(s == 1);
    for (const FlowEdge& e : g.edges) {
        CHECK(pos[e.from] < pos[e.to]);
    }
}

double bowlHeight(const CylCoord& p) {
    const double dx = signedDlon(p.lon, core::kPi);
    const double dy = p.lat - 0.4;
    const double bowl = 0.8 + 0.35 * (dx * dx + dy * dy);
    const double wx = signedDlon(p.lon, 0.0);
    const double well = -6.0 * std::exp(-(wx * wx + p.lat * p.lat) / 0.35);
    return bowl + well;
}

double doubleBowlHeight(const CylCoord& p) {
    auto d2 = [&](double lon0, double lat0) {
        const double dx = signedDlon(p.lon, lon0);
        const double dy = p.lat - lat0;
        return dx * dx + dy * dy;
    };
    const double bowl1 = 0.55 * (1.0 - std::exp(-d2(1.2, 0.3) / 0.20));
    const double bowl2 = 0.55 * (1.0 - std::exp(-d2(5.08, 0.3) / 0.20));
    const double well = -4.0 * std::exp(-d2(0.0, -1.0) / 0.25);
    return 0.8 + bowl1 + bowl2 + well;
}

} // namespace

// ---------------------------------------------------------------------------
// Tin::build validation
// ---------------------------------------------------------------------------

TEST_CASE("Tin: build rejects empty vertices") {
    const auto r = Tin::build({}, {});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("no vertices") != std::string::npos);
}

TEST_CASE("Tin: build rejects out-of-range face indices") {
    const auto r = Tin::build({mkVertex(0, 0, 1), mkVertex(1, 0, 2), mkVertex(0, 1, 3)},
                              {{0, 1, 9}});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("face 0") != std::string::npos);
    CHECK(r.error().find("out of range") != std::string::npos);
}

TEST_CASE("Tin: build rejects duplicate vertices in face") {
    const auto r = Tin::build({mkVertex(0, 0, 1), mkVertex(1, 0, 2), mkVertex(0, 1, 3)},
                              {{0, 2, 2}});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("duplicate vertices") != std::string::npos);

    const auto r2 = Tin::build({mkVertex(0, 0, 1), mkVertex(1, 0, 2), mkVertex(0, 1, 3)},
                               {{1, 1, 1}});
    CHECK_FALSE(r2.ok());
}

TEST_CASE("Tin: build rejects non-finite coordinates and heights") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const float fnan = std::numeric_limits<float>::quiet_NaN();

    auto r = Tin::build({mkVertex(nan, 0, 1), mkVertex(1, 0, 2), mkVertex(0, 1, 3)}, {});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("non-finite coordinates") != std::string::npos);

    r = Tin::build({mkVertex(0, inf, 1), mkVertex(1, 0, 2), mkVertex(0, 1, 3)}, {});
    CHECK_FALSE(r.ok());

    r = Tin::build({mkVertex(0, 0, fnan), mkVertex(1, 0, 2), mkVertex(0, 1, 3)}, {});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("non-finite baseElevation") != std::string::npos);
}

TEST_CASE("Tin: build rejects degenerate and ambiguous faces") {
    // Collinear in lon/lat.
    auto r = Tin::build({mkVertex(0, 0, 1), mkVertex(1, 0, 2), mkVertex(2, 0, 3)},
                        {{0, 1, 2}});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("degenerate") != std::string::npos);

    // Same point twice -> zero area.
    r = Tin::build({mkVertex(0, 0, 1), mkVertex(0, 0, 2), mkVertex(0, 1, 3)},
                   {{0, 1, 2}});
    CHECK_FALSE(r.ok());

    // Face spanning exactly pi in longitude is ambiguous on the cylinder.
    r = Tin::build({mkVertex(0, 0, 1), mkVertex(core::kPi, 0, 2),
                    mkVertex(0.1, 1, 3)},
                   {{0, 1, 2}});
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("spans") != std::string::npos);
}

TEST_CASE("Tin: build rejects faces whose full longitude span wraps >= pi") {
    // Counterexample: pairwise shortest arcs are all < pi (2.5, 2.5, 1.283),
    // yet the face loops around the cylinder with full span 5 rad > pi.
    // All six face orderings cover the three possible anchor bases and both
    // windings.
    const std::uint32_t orders[6][3] = {{0, 1, 2}, {1, 2, 0}, {2, 0, 1},
                                        {0, 2, 1}, {2, 1, 0}, {1, 0, 2}};
    for (const auto& ord : orders) {
        const auto r = Tin::build(
            {mkVertex(0.0, 0.0, 1.0f), mkVertex(2.5, 0.0, 2.0f),
             mkVertex(-2.5, 1.0, 3.0f)},
            {{ord[0], ord[1], ord[2]}});
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("spans") != std::string::npos);
    }

    // Valid face across the seam: unwrapped span ~0.283 rad < pi.
    const auto ok1 = Tin::build(
        {mkVertex(0.1, 0.0, 1.0f), mkVertex(6.2, 0.0, 2.0f),
         mkVertex(0.2, 1.0, 3.0f)},
        {{0, 1, 2}});
    REQUIRE(ok1.ok());
    CHECK(ok1.value().faces.size() == 1u);
    CHECK(ok1.value().edgeCount() == 3u);

    // Same valid seam face with a rotated (different anchor) winding.
    const auto ok2 = Tin::build(
        {mkVertex(0.1, 0.0, 1.0f), mkVertex(6.2, 0.0, 2.0f),
         mkVertex(0.2, 1.0, 3.0f)},
        {{1, 2, 0}});
    CHECK(ok2.ok());
}

TEST_CASE("Tin: build normalizes ids and wraps coordinates (B5)") {
    auto r = Tin::build({mkVertex(-0.5, 2.0, 1.0f), mkVertex(kTwoPi + 0.3, -2.0, 2.0f)},
                        {});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    REQUIRE(t.vertices.size() == 2u);
    CHECK(t.vertices[0].id == 0u);
    CHECK(t.vertices[1].id == 1u);
    CHECK(t.vertices[0].pos.lon == doctest::Approx(kTwoPi - 0.5).epsilon(1e-12));
    CHECK(t.vertices[1].pos.lon == doctest::Approx(0.3).epsilon(1e-12));
    CHECK(t.vertices[0].pos.lat == doctest::Approx(core::kHalfPi));
    CHECK(t.vertices[1].pos.lat == doctest::Approx(-core::kHalfPi));
    CHECK(t.vertices[0].pos.lon >= 0.0);
    CHECK(t.vertices[0].pos.lon < kTwoPi);
    CHECK(t.vertices[1].pos.lon >= 0.0);
    CHECK(t.vertices[1].pos.lon < kTwoPi);
}

// ---------------------------------------------------------------------------
// Tin adjacency / edges
// ---------------------------------------------------------------------------

TEST_CASE("Tin: single triangle edges and symmetric neighbors") {
    auto r = buildTriangle();
    REQUIRE(r.ok());
    const Tin& t = r.value();
    REQUIRE(t.faces.size() == 1u);
    REQUIRE(t.edgeCount() == 3u);
    CHECK(t.edges()[0].u == 0u);
    CHECK(t.edges()[0].v == 1u);
    CHECK(t.edges()[0].length == doctest::Approx(1.0).epsilon(1e-12));
    CHECK(t.edges()[1].u == 0u);
    CHECK(t.edges()[1].v == 2u);
    CHECK(t.edges()[2].u == 1u);
    CHECK(t.edges()[2].v == 2u);
    CHECK(t.edges()[2].length == doctest::Approx(std::sqrt(2.0)).epsilon(1e-12));

    for (std::uint32_t v = 0; v < 3; ++v) {
        for (std::uint32_t u : t.neighbors(v)) {
            const auto& back = t.neighbors(u);
            CHECK(std::find(back.begin(), back.end(), v) != back.end());
        }
        const auto& nb = t.neighbors(v);
        CHECK(nb.size() == 2u);
        for (std::size_t i = 1; i < nb.size(); ++i) CHECK(nb[i - 1] < nb[i]);
    }
    CHECK(t.neighbors(99).empty());
}

TEST_CASE("Tin: duplicate faces collapse unique edges and neighbors") {
    const auto r = Tin::build(
        {mkVertex(0, 0, 0), mkVertex(1, 0, 0), mkVertex(0, 1, 0), mkVertex(1, 1, 0)},
        {{0, 1, 2}, {1, 3, 2}, {2, 1, 0}});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CHECK(t.faces.size() == 3u);
    // Quad edges 0-1, 0-2, 1-2, 1-3, 2-3 -> 5 unique.
    CHECK(t.edgeCount() == 5u);
    for (std::uint32_t v = 0; v < 4; ++v) {
        const auto& nb = t.neighbors(v);
        for (std::size_t i = 1; i < nb.size(); ++i) CHECK(nb[i - 1] < nb[i]);
        CHECK(std::adjacent_find(nb.begin(), nb.end()) == nb.end());
    }
    CHECK(t.neighbors(1).size() == 3u);
    CHECK(t.neighbors(2).size() == 3u);
}

TEST_CASE("Tin: seam face links vertices and wraps edge distance") {
    auto r = buildSeamQuad();
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CHECK(t.edgeCount() == 5u);
    CHECK(t.neighbors(0).size() == 2u);
    CHECK(std::find(t.neighbors(0).begin(), t.neighbors(0).end(), 1u) !=
          t.neighbors(0).end());
    CHECK(std::find(t.neighbors(2).begin(), t.neighbors(2).end(), 3u) !=
          t.neighbors(2).end());
    bool foundSeamEdge = false;
    for (const TinEdge& e : t.edges()) {
        if (e.u == 0u && e.v == 1u) {
            foundSeamEdge = true;
            CHECK(e.length == doctest::Approx(0.3).epsilon(1e-12));
            CHECK(e.length < 1.0);  // wrap, not ~2*pi-0.3
        }
    }
    CHECK(foundSeamEdge);
}

// ---------------------------------------------------------------------------
// Tin steepestDescent
// ---------------------------------------------------------------------------

TEST_CASE("Tin: steepestDescent picks lowest neighbor and tie-breaks by id") {
    //   0(h=5) -- 1(h=1) -- 2(h=1)
    //      \______ 3(h=4)
    // Faces: (0,1,3), (1,2,3)? keep simple: all four in two triangles.
    const auto r = Tin::build(
        {mkVertex(0.0, 0.0, 5.0f), mkVertex(0.3, 0.0, 1.0f),
         mkVertex(0.6, 0.0, 1.0f), mkVertex(0.3, 0.3, 4.0f)},
        {{0, 1, 3}, {1, 2, 3}});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    // Vertex 0 neighbors {1,3}: lowest is 1 (h=1) -> 1.
    CHECK(t.steepestDescent(0) == 1u);
    // Vertex 1 neighbors {0,2,3}: candidates 0? no; 2(h=1) equal not lower
    // than 1(h=1); 3 higher -> local min -> self.
    CHECK(t.steepestDescent(1) == 1u);
    // Vertex 3 neighbors {0,1,2}: lowest h=1 (tie ids 1 and 2) -> id 1.
    CHECK(t.steepestDescent(3) == 1u);
    // Vertex 2 neighbors {1,3}: 1 (h=1) not strictly lower than 2(h=1) -> self.
    CHECK(t.steepestDescent(2) == 2u);
    // Out-of-range -> itself (defensive).
    CHECK(t.steepestDescent(99) == 99u);
}

TEST_CASE("Tin: steepestDescent tie-break picks smaller id on equal lowest height") {
    // Center 0 elevated 5, three lower neighbors of height 1 in a fan.
    const auto r = Tin::build(
        {mkVertex(0.5, 0.5, 5.0f), mkVertex(0.0, 0.0, 1.0f),
         mkVertex(1.0, 0.0, 1.0f), mkVertex(0.5, 1.0, 1.0f)},
        {{0, 1, 2}, {0, 2, 3}, {0, 3, 1}});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CHECK(t.neighbors(0).size() == 3u);
    CHECK(t.steepestDescent(0) == 1u);
}

TEST_CASE("Tin: steepestDescent does not mutate elevations") {
    const auto r = Tin::build({mkVertex(0.0, 0.0, 5.0f), mkVertex(1.0, 0.0, 1.0f),
                               mkVertex(0.0, 1.0, 3.0f)},
                              {{0, 1, 2}});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    const std::vector<float> before = {t.vertices[0].baseElevation,
                                       t.vertices[1].baseElevation,
                                       t.vertices[2].baseElevation};
    CHECK(t.steepestDescent(0) == 1u);
    CHECK(t.steepestDescent(1) == 1u);
    CHECK(t.steepestDescent(2) == 1u);
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(t.vertices[i].baseElevation == before[i]);
    }
}

// ---------------------------------------------------------------------------
// Tin locateFace / interpolateHeight / sample
// ---------------------------------------------------------------------------

TEST_CASE("Tin: locateFace inside face and barycentric height") {
    auto r = buildTriangle();
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CylCoord p;
    p.lon = 0.25;
    p.lat = 0.25;
    const auto f = t.locateFace(p);
    REQUIRE(f.has_value());
    CHECK(*f == 0u);
    // 0.5*10 + 0.25*20 + 0.25*40 = 20
    CHECK(t.interpolateHeight(*f, p) == doctest::Approx(20.0f).epsilon(1e-5));
    const auto s = t.sample(p);
    REQUIRE(s.has_value());
    CHECK(*s == doctest::Approx(20.0f).epsilon(1e-5));
}

TEST_CASE("Tin: locateFace boundary is stable and deterministic") {
    // Shared diagonal edge 1-2 between faces (0,1,2) and (1,3,2).
    const auto r = Tin::build(
        {mkVertex(0, 0, 10.0f), mkVertex(1, 0, 20.0f), mkVertex(0, 1, 40.0f),
         mkVertex(1, 1, 50.0f)},
        {{0, 1, 2}, {1, 3, 2}});
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CylCoord mid;
    mid.lon = 0.5;
    mid.lat = 0.5;
    const auto a = t.locateFace(mid);
    const auto b = t.locateFace(mid);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == 0u);  // first face by index
    CHECK(*a == *b);
    CHECK(t.interpolateHeight(0u, mid) == doctest::Approx(30.0f).epsilon(1e-5));
    CHECK(t.interpolateHeight(1u, mid) == doctest::Approx(30.0f).epsilon(1e-5));

    // Vertex point: (1,0) is vertex 1 (height 20).
    CylCoord vtx;
    vtx.lon = 1.0;
    vtx.lat = 0.0;
    const auto fv = t.locateFace(vtx);
    REQUIRE(fv.has_value());
    CHECK(t.interpolateHeight(*fv, vtx) == doctest::Approx(20.0f).epsilon(1e-5));

    // Vertex (1,1): only face 1.
    CylCoord vtx3;
    vtx3.lon = 1.0;
    vtx3.lat = 1.0;
    const auto f3 = t.locateFace(vtx3);
    REQUIRE(f3.has_value());
    CHECK(*f3 == 1u);
    CHECK(t.interpolateHeight(*f3, vtx3) == doctest::Approx(50.0f).epsilon(1e-5));
}

TEST_CASE("Tin: locateFace outside returns nullopt") {
    auto r = buildTriangle();
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CylCoord p;
    p.lon = 2.0;
    p.lat = 2.0;
    CHECK_FALSE(t.locateFace(p).has_value());
    p.lon = 0.5;
    p.lat = core::kHalfPi + 0.1;  // lat out of range
    CHECK_FALSE(t.locateFace(p).has_value());
    p.lat = -core::kHalfPi - 0.1;
    CHECK_FALSE(t.locateFace(p).has_value());
    p.lon = core::kPi;  // opposite side of cylinder
    p.lat = 0.25;
    CHECK_FALSE(t.locateFace(p).has_value());
    p.lon = std::numeric_limits<double>::quiet_NaN();
    p.lat = 0.25;
    CHECK_FALSE(t.locateFace(p).has_value());
    CHECK_FALSE(t.sample(p).has_value());
}

TEST_CASE("Tin: locateFace across seam and interpolation matches linear height") {
    auto r = buildSeamQuad();
    REQUIRE(r.ok());
    const Tin& t = r.value();

    // Midpoint of seam diagonal (vertex 1 at lon 0.1 and vertex 2 at 2pi-0.2):
    // lon = 2pi - 0.05, height = (10 + 20)/2 = 15.
    CylCoord mid;
    mid.lon = kTwoPi - 0.05;
    mid.lat = 0.25;
    const auto f = t.locateFace(mid);
    REQUIRE(f.has_value());
    CHECK(*f == 0u);
    CHECK(t.interpolateHeight(*f, mid) == doctest::Approx(15.0f).epsilon(1e-5));

    // Same physical point given as raw negative lon.
    CylCoord midRaw;
    midRaw.lon = -0.05;
    midRaw.lat = 0.25;
    const auto fRaw = t.locateFace(midRaw);
    REQUIRE(fRaw.has_value());
    CHECK(*fRaw == *f);
    CHECK(t.interpolateHeight(*fRaw, midRaw) == doctest::Approx(15.0f).epsilon(1e-5));

    // Interior of face 1 across the seam: lon = 0 (canonical), lat = 0.25.
    // barycentric: w(1)=0.5, w(3)=1/6, w(2)=1/3 -> 5 + 5 + 6.6667 = 16.6667
    CylCoord q;
    q.lon = 0.0;
    q.lat = 0.25;
    const auto fq = t.locateFace(q);
    REQUIRE(fq.has_value());
    CHECK(*fq == 1u);
    CHECK(t.interpolateHeight(*fq, q) == doctest::Approx(50.0f / 3.0f).epsilon(1e-4));
}

TEST_CASE("Tin: interpolateHeight clamps outside points and rejects invalid face") {
    auto r = buildTriangle();
    REQUIRE(r.ok());
    const Tin& t = r.value();
    CylCoord out;
    out.lon = 2.0;
    out.lat = 0.0;
    // Clamped to nearest vertex 1 (height 20).
    CHECK(t.interpolateHeight(0u, out) == doctest::Approx(20.0f).epsilon(1e-4));
    CylCoord nanp;
    nanp.lon = std::numeric_limits<double>::quiet_NaN();
    nanp.lat = 0.0;
    CHECK(std::isnan(t.interpolateHeight(0u, nanp)));
    CHECK(std::isnan(t.interpolateHeight(7u, out)));
}

// ---------------------------------------------------------------------------
// Synthetic cylindrical TIN
// ---------------------------------------------------------------------------

TEST_CASE("SyntheticTIN: 6x12 grid counts, B5 and connectivity") {
    const auto r = buildSyntheticCylinderTin(
        6, 12, [](const CylCoord& p) { return -p.lat; });
    REQUIRE(r.ok());
    const Tin& t = r.value();
    // [W24/F9] closed cylinder: 6*12 grid + 2 pole vertices; side
    // 2*5*12=120 triangles + 2*12 cap fans = 144 faces; E=3*72=216.
    CHECK(t.vertices.size() == 74u);
    CHECK(t.faces.size() == 144u);
    CHECK(t.edgeCount() == 216u);

    for (const TinVertex& v : t.vertices) {
        CHECK(v.pos.lon >= 0.0);
        CHECK(v.pos.lon < kTwoPi);
        CHECK(v.pos.lat >= -core::kHalfPi);
        CHECK(v.pos.lat <= core::kHalfPi);
    }
    for (std::size_t fi = 0; fi < t.faces.size(); ++fi) {
        const TinFace& f = t.faces[fi];
        CHECK(f.v0 < 74u);
        CHECK(f.v1 < 74u);
        CHECK(f.v2 < 74u);
        CHECK(f.v0 != f.v1);
        CHECK(f.v1 != f.v2);
        CHECK(f.v0 != f.v2);
    }

    // BFS over TIN adjacency reaches every vertex.
    std::vector<char> seen(t.vertices.size(), 0);
    std::vector<std::uint32_t> stack = {0};
    seen[0] = 1;
    std::size_t reached = 0;
    while (!stack.empty()) {
        const std::uint32_t v = stack.back();
        stack.pop_back();
        ++reached;
        for (std::uint32_t u : t.neighbors(v)) {
            if (!seen[u]) {
                seen[u] = 1;
                stack.push_back(u);
            }
        }
    }
    CHECK(reached == 74u);

    // [W24/F9] polar caps: pole vertices + fan adjacency, locateFace and
    // interpolation cover the cap regions up to +-pi/2 (no nullopt at poles).
    const std::uint32_t poleN = 72u;
    const std::uint32_t poleS = 73u;
    CHECK(t.vertices[poleN].pos.lat == doctest::Approx(core::kHalfPi));
    CHECK(t.vertices[poleS].pos.lat == doctest::Approx(-core::kHalfPi));
    CHECK(t.neighbors(poleN).size() == 12u);
    CHECK(t.neighbors(poleS).size() == 12u);
    const double topRingLat = -core::kHalfPi + (5.0 + 0.5) * (core::kPi / 6.0);
    const double capNLat = (topRingLat + core::kHalfPi) * 0.5;
    const double capSLat = -capNLat;
    for (double lon : {0.0, 0.3, 3.1, 6.2}) {
        CylCoord pn; pn.lon = lon; pn.lat = capNLat; pn.z = 0.0;
        CylCoord ps; ps.lon = lon; ps.lat = capSLat; ps.z = 0.0;
        auto fn = t.locateFace(pn);
        auto fs = t.locateFace(ps);
        CHECK(fn.has_value());
        CHECK(fs.has_value());
        if (fn) CHECK(std::isfinite(t.interpolateHeight(*fn, pn)));
        if (fs) CHECK(std::isfinite(t.interpolateHeight(*fs, ps)));
    }
    CylCoord atN; atN.lon = 0.0; atN.lat = core::kHalfPi; atN.z = 0.0;
    CylCoord atS; atS.lon = 0.0; atS.lat = -core::kHalfPi; atS.z = 0.0;
    CHECK(t.locateFace(atN).has_value());
    CHECK(t.locateFace(atS).has_value());
}

TEST_CASE("SyntheticTIN: seam connectivity and wrap-aware edge length") {
    const auto r = buildSyntheticCylinderTin(
        6, 12, [](const CylCoord&) { return 0.0; });
    REQUIRE(r.ok());
    const Tin& t = r.value();
    const double dLon = kTwoPi / 12.0;
    for (std::uint32_t j = 0; j < 6; ++j) {
        const std::uint32_t left = j * 12u + 0u;
        const std::uint32_t right = j * 12u + 11u;
        const auto& nb = t.neighbors(left);
        CHECK(std::find(nb.begin(), nb.end(), right) != nb.end());
        const double len = t.vertices[left].pos.distanceTo(t.vertices[right].pos);
        CHECK(len == doctest::Approx(dLon).epsilon(1e-12));
    }
    // Interior vertex has degree 6, boundary rows have degree >= 3.
    CHECK(t.neighbors(12u + 5u).size() == 6u);
    CHECK(t.neighbors(5u).size() >= 3u);
    CHECK(t.neighbors(5u * 12u + 5u).size() >= 3u);
}

TEST_CASE("SyntheticTIN: invalid parameters and non-finite height fail") {
    auto r = buildSyntheticCylinderTin(1, 6, [](const CylCoord&) { return 0.0; });
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("latBands") != std::string::npos);

    r = buildSyntheticCylinderTin(4, 2, [](const CylCoord&) { return 0.0; });
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("lonBands") != std::string::npos);

    r = buildSyntheticCylinderTin(4, 6, [](const CylCoord&) {
        return std::numeric_limits<double>::quiet_NaN();
    });
    CHECK_FALSE(r.ok());

    r = buildSyntheticCylinderTin(4, 6, [](const CylCoord&) {
        return std::numeric_limits<double>::infinity();
    });
    CHECK_FALSE(r.ok());
}

TEST_CASE("SyntheticTIN: constant height makes every vertex a local minimum") {
    const auto r = buildSyntheticCylinderTin(
        4, 8, [](const CylCoord&) { return 5.0; });
    REQUIRE(r.ok());
    const Tin& t = r.value();
    for (std::uint32_t v = 0; v < t.vertices.size(); ++v) {
        CHECK(t.steepestDescent(v) == v);
    }
}

// ---------------------------------------------------------------------------
// FlowGraph: surface routing
// ---------------------------------------------------------------------------

TEST_CASE("FlowGraph: tilted surface to ocean routes everything (B1/B2/B4/B5)") {
    const auto rt = buildSyntheticCylinderTin(
        6, 12, [](const CylCoord& p) { return -p.lat; });
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(countTinDepressions(tin, 0.0f) == 0u);

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();
    CHECK(g.nodes.size() == 74u);
    // rows 3..5 (lat > 0) = 36 Ocean + north pole (h=-pi/2 < 0); south pole
    // is high land and routes to the bottom ring [W24/F9].
    CHECK(countOcean(g) == 37u);
    // rows 0..2 route downhill (36) + south pole out-edge (1) = 37.
    CHECK(g.edges.size() == 37u);
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());

    for (const FlowNode& n : g.nodes) {
        CHECK(n.pos.lon >= 0.0);
        CHECK(n.pos.lon < kTwoPi);
        if (n.elevation <= 0.0f) {
            CHECK(n.kind == NodeKind::Ocean);
        } else {
            CHECK(n.kind == NodeKind::Regular);
        }
    }
    for (const FlowEdge& e : g.edges) {
        CHECK(e.kind == FlowEdgeKind::Surface);
        CHECK(e.connect_id == 0u);
        CHECK_FALSE(e.breached);
        CHECK(e.from < 74u);
        CHECK(e.to < 74u);
    }
    // No breaching was needed: flow-next equals Tin steepestDescent.
    for (const FlowEdge& e : g.edges) {
        CHECK(tin.steepestDescent(e.from) == e.to);
    }

    g.rebuildSlopes();
    for (const FlowEdge& e : g.edges) {
        CHECK(e.slope >= 0.0f);
        CHECK(std::isfinite(e.slope));
        const float expected =
            (g.nodes[e.from].elevation - g.nodes[e.to].elevation) / e.length;
        CHECK(e.slope == doctest::Approx(expected).epsilon(1e-6));
    }

    requireTopoValid(g);

    FlowGraph g2 = rg.value();
    g2.accumulate();
    CHECK(oceanAccumulationSum(g2) == doctest::Approx(74.0).epsilon(1e-3));
    // Idempotent: repeat accumulate yields the same field.
    std::vector<float> first;
    for (const FlowNode& n : g2.nodes) first.push_back(n.accumulation);
    g2.accumulate();
    for (std::size_t i = 0; i < first.size(); ++i) {
        CHECK(g2.nodes[i].accumulation == doctest::Approx(first[i]).epsilon(1e-6));
    }
    CHECK(oceanAccumulationSum(g2) == doctest::Approx(74.0).epsilon(1e-3));
}

TEST_CASE("FlowGraph: depression bowl is breached without relief change (B2/B4)") {
    const auto rt = buildSyntheticCylinderTin(8, 12, bowlHeight);
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    const std::size_t depressions = countTinDepressions(tin, 0.0f);
    CHECK(depressions >= 1u);

    std::vector<float> elevationsBefore;
    std::vector<std::uint32_t> descentsBefore;
    for (std::uint32_t v = 0; v < tin.vertices.size(); ++v) {
        elevationsBefore.push_back(tin.vertices[v].baseElevation);
        descentsBefore.push_back(tin.steepestDescent(v));
    }

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();
    CHECK(g.nodes.size() == tin.vertices.size());
    CHECK(countOcean(g) >= 1u);
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());

    // Relief unchanged: FlowNode elevation == Tin baseElevation and Tin
    // steepestDescent/elevations were not modified by flow construction.
    for (std::uint32_t v = 0; v < tin.vertices.size(); ++v) {
        CHECK(g.nodes[v].elevation == elevationsBefore[v]);
        CHECK(tin.vertices[v].baseElevation == elevationsBefore[v]);
        CHECK(tin.steepestDescent(v) == descentsBefore[v]);
    }

    // At least one breached edge; it starts at a Tin sink (B1 tension).
    std::size_t breached = 0;
    std::uint32_t breachedFrom = std::numeric_limits<std::uint32_t>::max();
    for (const FlowEdge& e : g.edges) {
        CHECK(e.kind == FlowEdgeKind::Surface);
        if (e.breached) {
            ++breached;
            breachedFrom = e.from;
        }
    }
    CHECK(breached >= 1u);
    REQUIRE(breachedFrom < tin.vertices.size());
    CHECK(tin.steepestDescent(breachedFrom) == breachedFrom);  // Tin still sink
    CHECK(g.outEdgesOf(breachedFrom).size() == 1u);            // flow routes it
    CHECK(tin.vertices[breachedFrom].baseElevation > 0.0f);

    g.rebuildSlopes();
    for (const FlowEdge& e : g.edges) {
        CHECK(std::isfinite(e.slope));
    }

    requireTopoValid(g);

    FlowGraph g2 = rg.value();
    g2.accumulate();
    CHECK(oceanAccumulationSum(g2) ==
          doctest::Approx(static_cast<double>(g2.nodes.size())).epsilon(1e-3));

    // Determinism: rebuild gives identical nodes/edges.
    const auto rg2 = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg2.ok());
    const FlowGraph& gb = rg2.value();
    REQUIRE(gb.nodes.size() == g.nodes.size());
    REQUIRE(gb.edges.size() == g.edges.size());
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        CHECK(gb.nodes[i].id == g.nodes[i].id);
        CHECK(gb.nodes[i].elevation == g.nodes[i].elevation);
        CHECK(gb.nodes[i].kind == g.nodes[i].kind);
    }
    for (std::size_t i = 0; i < g.edges.size(); ++i) {
        CHECK(gb.edges[i].from == g.edges[i].from);
        CHECK(gb.edges[i].to == g.edges[i].to);
        CHECK(gb.edges[i].breached == g.edges[i].breached);
        CHECK(gb.edges[i].length == g.edges[i].length);
    }
}

TEST_CASE("FlowGraph: multiple depressions are all breached") {
    const auto rt = buildSyntheticCylinderTin(8, 12, doubleBowlHeight);
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    const std::size_t depressions = countTinDepressions(tin, 0.0f);
    CHECK(depressions >= 2u);

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(countOcean(g) >= 1u);
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());

    std::size_t breached = 0;
    for (const FlowEdge& e : g.edges) {
        if (e.breached) ++breached;
    }
    CHECK(breached >= 2u);

    requireTopoValid(g);
    FlowGraph g2 = rg.value();
    g2.accumulate();
    CHECK(oceanAccumulationSum(g2) ==
          doctest::Approx(static_cast<double>(g2.nodes.size())).epsilon(1e-3));
}

TEST_CASE("FlowGraph: J-shaped confluence accumulation exact values") {
    // 0 (h=4) -> 2, 1 (h=3.5) -> 2, 2 (h=3) -> 4 (Ocean), 3 (h=3.4) -> 4.
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 4.0f), mkVertex(0.2, 0.1, 3.5f),
         mkVertex(0.4, 0.0, 3.0f), mkVertex(0.8, 0.1, 3.4f),
         mkVertex(1.2, 0.0, 0.0f)},
        {{0, 1, 2}, {2, 4, 3}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.steepestDescent(0) == 2u);
    CHECK(tin.steepestDescent(1) == 2u);
    CHECK(tin.steepestDescent(2) == 4u);
    CHECK(tin.steepestDescent(3) == 4u);
    CHECK(tin.steepestDescent(4) == 4u);

    const auto rg = buildFlowGraph(tin, 0.5f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();
    CHECK(countOcean(g) == 1u);
    CHECK(g.nodes[4].kind == NodeKind::Ocean);
    CHECK(g.nodes[0].kind == NodeKind::Regular);
    CHECK(g.edges.size() == 4u);
    CHECK(g.allReachOcean());
    CHECK(g.allNonOceanRouted());
    CHECK(g.oceanHasNoOutgoing());

    g.accumulate();
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(3.0f));  // 1 + 1 + 1
    CHECK(g.nodes[3].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(5.0f));  // 1 + 3 + 1
    CHECK(oceanAccumulationSum(g) == doctest::Approx(5.0));
}

TEST_CASE("FlowGraph: branching splits accumulation equally across 2 out-edges") {
    // Hand-built DAG: 0 branches to 1 and 2, both merge into Ocean 3.
    // Variant C [G] 10: out-degree 2 -> share = acc[0] / 2 = 0.5 each.
    FlowGraph g;
    g.nodes.resize(4);
    for (std::uint32_t i = 0; i < 4; ++i) {
        g.nodes[i].id = i;
        g.nodes[i].elevation = static_cast<float>(10 - i);
    }
    g.nodes[3].kind = NodeKind::Ocean;
    auto mkEdge = [](std::uint32_t a, std::uint32_t b) {
        FlowEdge e;
        e.from = a;
        e.to = b;
        e.length = 1.0f;
        return e;
    };
    g.edges = {mkEdge(0, 1), mkEdge(0, 2), mkEdge(1, 3), mkEdge(2, 3)};
    g.rebuildAdjacency();

    g.accumulate();
    CHECK(g.allReachOcean());
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.5f));  // 1 + 0.5
    CHECK(g.nodes[2].accumulation == doctest::Approx(1.5f));  // 1 + 0.5
    CHECK(g.nodes[3].accumulation == doctest::Approx(4.0f));  // 1 + 1.5 + 1.5
    CHECK(oceanAccumulationSum(g) == doctest::Approx(4.0).epsilon(1e-6));

    // Determinism + idempotence: repeat accumulate yields the same field.
    g.accumulate();
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.5f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(1.5f));
    CHECK(g.nodes[3].accumulation == doctest::Approx(4.0f));
    CHECK(oceanAccumulationSum(g) == doctest::Approx(4.0).epsilon(1e-6));
}

TEST_CASE("FlowGraph: branching tree with merge and out-degree 3 conserves mass (B4)") {
    // 0 -> {1,2,3}, each -> 4, 4 -> 5 (Ocean). Node 0 has out-degree 3.
    // 0: 1; 1,2,3: 1 + 1/3; 4: 1 + 3*(4/3) = 5; 5: 1 + 5 = 6 == |V|.
    FlowGraph g;
    g.nodes.resize(6);
    for (std::uint32_t i = 0; i < 6; ++i) {
        g.nodes[i].id = i;
        g.nodes[i].elevation = static_cast<float>(12 - i);
    }
    g.nodes[5].kind = NodeKind::Ocean;
    auto mkEdge = [](std::uint32_t a, std::uint32_t b) {
        FlowEdge e;
        e.from = a;
        e.to = b;
        e.length = 1.0f;
        return e;
    };
    g.edges = {mkEdge(0, 1), mkEdge(0, 2), mkEdge(0, 3), mkEdge(1, 4),
               mkEdge(2, 4), mkEdge(3, 4), mkEdge(4, 5)};
    g.rebuildAdjacency();

    g.accumulate();
    CHECK(g.allReachOcean());
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    for (std::uint32_t v = 1; v <= 3; ++v) {
        CHECK(g.nodes[v].accumulation == doctest::Approx(4.0f / 3.0f));
    }
    CHECK(g.nodes[4].accumulation == doctest::Approx(5.0f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(6.0f));
    CHECK(oceanAccumulationSum(g) == doctest::Approx(6.0).epsilon(1e-6));

    // Two accumulate passes are bitwise identical (determinism).
    std::vector<float> first;
    for (const FlowNode& n : g.nodes) first.push_back(n.accumulation);
    g.accumulate();
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        CHECK(g.nodes[i].accumulation == first[i]);
    }
}

TEST_CASE("FlowGraph: parallel out-edges count as separate shares") {
    // 0 has two parallel edges to Ocean 1: k = 2, each gets 0.5, total 2 == |V|.
    FlowGraph g;
    g.nodes.resize(2);
    g.nodes[0].id = 0;
    g.nodes[0].elevation = 5.0f;
    g.nodes[1].id = 1;
    g.nodes[1].elevation = 0.0f;
    g.nodes[1].kind = NodeKind::Ocean;
    auto mkEdge = [](std::uint32_t a, std::uint32_t b) {
        FlowEdge e;
        e.from = a;
        e.to = b;
        e.length = 1.0f;
        return e;
    };
    g.edges = {mkEdge(0, 1), mkEdge(0, 1)};
    g.rebuildAdjacency();
    g.accumulate();
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(2.0f));
    CHECK(oceanAccumulationSum(g) == doctest::Approx(2.0));
}

TEST_CASE("FlowGraph: ocean classification and no outgoing ocean edges") {
    const auto rt = buildTriangle();  // heights 10, 20, 40
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    const auto rg = buildFlowGraph(tin, 15.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[0].kind == NodeKind::Ocean);   // 10 <= 15
    CHECK(g.nodes[1].kind == NodeKind::Regular); // 20
    CHECK(g.nodes[2].kind == NodeKind::Regular); // 40
    CHECK(g.oceanHasNoOutgoing());
    CHECK(g.edges.size() == 2u);  // 1->0 and 2->0
    for (const FlowEdge& e : g.edges) CHECK(e.from != 0u);
    CHECK(g.allReachOcean());
}

TEST_CASE("FlowGraph: seaLevel below all elevations fails honestly") {
    const auto rt = buildTriangle();
    REQUIRE(rt.ok());
    const auto rg = buildFlowGraph(rt.value(), -100.0f);
    CHECK_FALSE(rg.ok());
    CHECK(rg.error().find("no Ocean") != std::string::npos);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto rnan = buildFlowGraph(rt.value(), nan);
    CHECK_FALSE(rnan.ok());
    CHECK(rnan.error().find("non-finite seaLevel") != std::string::npos);
}

TEST_CASE("FlowGraph: tiny and degenerate TINs") {
    // Single vertex at sea.
    const auto r1 = Tin::build({mkVertex(0.0, 0.0, 5.0f)}, {});
    REQUIRE(r1.ok());
    const auto g1 = buildFlowGraph(r1.value(), 10.0f);
    REQUIRE(g1.ok());
    CHECK(g1.value().nodes.size() == 1u);
    CHECK(g1.value().nodes[0].kind == NodeKind::Ocean);
    CHECK(g1.value().edges.empty());
    CHECK(g1.value().allReachOcean());
    CHECK(g1.value().allNonOceanRouted());
    FlowGraph g1m = g1.value();
    g1m.accumulate();
    CHECK(g1m.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(oceanAccumulationSum(g1m) == doctest::Approx(1.0));

    // Single vertex above sea: no Ocean -> failure.
    const auto g2 = buildFlowGraph(r1.value(), 0.0f);
    CHECK_FALSE(g2.ok());

    // Single triangle all ocean.
    const auto r3 = Tin::build({mkVertex(0, 0, 0), mkVertex(1, 0, 0), mkVertex(0, 1, 0)},
                               {{0, 1, 2}});
    REQUIRE(r3.ok());
    const auto g3 = buildFlowGraph(r3.value(), 1.0f);
    REQUIRE(g3.ok());
    CHECK(g3.value().edges.empty());
    CHECK(countOcean(g3.value()) == 3u);
    FlowGraph g3m = g3.value();
    g3m.accumulate();
    CHECK(oceanAccumulationSum(g3m) == doctest::Approx(3.0));
}

// ---------------------------------------------------------------------------
// FlowGraph: slopes, topo sort, accumulation, artificial graphs
// ---------------------------------------------------------------------------

TEST_CASE("FlowGraph: rebuildSlopes signed slope and zero-length guard") {
    FlowGraph g;
    g.nodes.resize(3);
    g.nodes[0].id = 0;
    g.nodes[0].elevation = 5.0f;
    g.nodes[1].id = 1;
    g.nodes[1].elevation = 1.0f;
    g.nodes[2].id = 2;
    g.nodes[2].elevation = 3.0f;

    FlowEdge downhill;
    downhill.from = 0;
    downhill.to = 1;
    downhill.length = 2.0f;
    FlowEdge uphill;
    uphill.from = 1;
    uphill.to = 2;
    uphill.length = 4.0f;
    FlowEdge zeroLen;
    zeroLen.from = 0;
    zeroLen.to = 2;
    zeroLen.length = 0.0f;
    FlowEdge tinyLen;
    tinyLen.from = 2;
    tinyLen.to = 0;
    tinyLen.length = 1e-12f;
    g.edges = {downhill, uphill, zeroLen, tinyLen};

    g.rebuildSlopes();
    CHECK(g.edges[0].slope == doctest::Approx(2.0f).epsilon(1e-6));  // (5-1)/2
    CHECK(g.edges[1].slope == doctest::Approx(-0.5f).epsilon(1e-6)); // honest signed
    CHECK(g.edges[2].slope == 0.0f);
    CHECK(g.edges[3].slope == 0.0f);
    for (const FlowEdge& e : g.edges) CHECK(std::isfinite(e.slope));
}

TEST_CASE("FlowGraph: rebuildSlopes guards non-finite length and slope") {
    FlowGraph g;
    g.nodes.resize(4);
    for (std::uint32_t i = 0; i < 4; ++i) {
        g.nodes[i].id = i;
        g.nodes[i].elevation = 10.0f - static_cast<float>(i);  // 10, 9, 8, 7
    }
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    auto mkEdge = [](std::uint32_t a, std::uint32_t b, float len) {
        FlowEdge e;
        e.from = a;
        e.to = b;
        e.length = len;
        e.slope = 123.0f;  // sentinel: must be overwritten
        return e;
    };
    g.edges = {
        mkEdge(0, 1, nan),    // non-finite length -> 0
        mkEdge(0, 1, inf),    // infinite length -> 0
        mkEdge(0, 1, -inf),   // negative infinite -> 0
        mkEdge(0, 1, 1e-9f),  // length <= 1e-9 eps -> 0
        mkEdge(0, 1, -2.0f),  // negative length -> 0
        mkEdge(0, 1, 1.0f),   // normal: (10 - 9) / 1 = 1
        mkEdge(0, 9, 3.0f),   // out-of-range endpoint -> 0
    };
    g.rebuildSlopes();
    for (const FlowEdge& e : g.edges) CHECK(std::isfinite(e.slope));
    CHECK(g.edges[0].slope == 0.0f);
    CHECK(g.edges[1].slope == 0.0f);
    CHECK(g.edges[2].slope == 0.0f);
    CHECK(g.edges[3].slope == 0.0f);
    CHECK(g.edges[4].slope == 0.0f);
    CHECK(g.edges[5].slope == doctest::Approx(1.0f).epsilon(1e-6));
    CHECK(g.edges[6].slope == 0.0f);

    // Non-finite elevation difference yields non-finite slope -> 0.
    g.nodes[2].elevation = inf;
    g.edges = {mkEdge(2, 3, 1.0f)};  // (inf - 7) / 1 = inf
    g.rebuildSlopes();
    CHECK(g.edges[0].slope == 0.0f);

    g.nodes[3].elevation = inf;
    g.edges = {mkEdge(2, 3, 1.0f)};  // (inf - inf) = nan
    g.rebuildSlopes();
    CHECK(g.edges[0].slope == 0.0f);
}

TEST_CASE("FlowGraph: topoSort order, determinism and all nodes covered") {
    FlowGraph g;
    g.nodes.resize(4);
    for (std::uint32_t i = 0; i < 4; ++i) g.nodes[i].id = i;
    auto mkEdge = [](std::uint32_t a, std::uint32_t b) {
        FlowEdge e;
        e.from = a;
        e.to = b;
        e.length = 1.0f;
        return e;
    };
    // Independent node 1 and chain 0 -> 2 -> 3.
    g.edges = {mkEdge(0, 2), mkEdge(2, 3)};
    g.rebuildAdjacency();

    const auto a = g.topoSort();
    const auto b = g.topoSort();
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(a.value().size() == 4u);
    CHECK(a.value() == b.value());
    // Kahn min-heap by id: 0, 1, 2, 3.
    CHECK(a.value()[0] == 0u);
    CHECK(a.value()[1] == 1u);
    CHECK(a.value()[2] == 2u);
    CHECK(a.value()[3] == 3u);
    CHECK(g.outEdgesOf(0).size() == 1u);
    CHECK(g.inEdgesOf(3).size() == 1u);
    CHECK(g.outEdgesOf(9).empty());
}

TEST_CASE("FlowGraph: topoSort and accumulate fail on a cycle") {
    FlowGraph g;
    g.nodes.resize(2);
    g.nodes[0].id = 0;
    g.nodes[0].elevation = 1.0f;
    g.nodes[0].accumulation = 7.0f;
    g.nodes[1].id = 1;
    g.nodes[1].elevation = 2.0f;
    g.nodes[1].accumulation = 7.0f;
    FlowEdge e0;
    e0.from = 0;
    e0.to = 1;
    e0.length = 1.0f;
    FlowEdge e1;
    e1.from = 1;
    e1.to = 0;
    e1.length = 1.0f;
    g.edges = {e0, e1};
    g.rebuildAdjacency();

    const auto topo = g.topoSort();
    CHECK_FALSE(topo.ok());
    CHECK(topo.error().find("cycle") != std::string::npos);

    g.accumulate();
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.0f));

    // Self-loop is also a cycle.
    FlowGraph gs;
    gs.nodes.resize(1);
    gs.nodes[0].id = 0;
    FlowEdge loop;
    loop.from = 0;
    loop.to = 0;
    gs.edges = {loop};
    CHECK_FALSE(gs.topoSort().ok());
}

TEST_CASE("FlowGraph: out-of-range edge endpoint fails topoSort") {
    FlowGraph g;
    g.nodes.resize(2);
    FlowEdge bad;
    bad.from = 0;
    bad.to = 5;
    g.edges = {bad};
    const auto topo = g.topoSort();
    CHECK_FALSE(topo.ok());
    CHECK(topo.error().find("out of range") != std::string::npos);
}

TEST_CASE("FlowGraph: Ponor sink is not breached and is exempt from route B1") {
    // 0 = Ponor sink (0.5), 1 = 2.0 -> 3, 2 = 3.0 -> 3, 3 = Ocean (0.0).
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 0.5f, NodeKind::Ponor), mkVertex(1.0, 0.0, 2.0f),
         mkVertex(0.0, 1.0, 3.0f), mkVertex(1.0, 1.0, 0.0f)},
        {{0, 1, 2}, {1, 3, 2}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.steepestDescent(0) == 0u);
    CHECK(tin.steepestDescent(1) == 3u);
    CHECK(tin.steepestDescent(2) == 3u);

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[0].kind == NodeKind::Ponor);
    CHECK(g.nodes[3].kind == NodeKind::Ocean);
    CHECK(g.outEdgesOf(0).empty());
    CHECK(g.outEdgesOf(1).size() == 1u);
    CHECK(g.outEdgesOf(2).size() == 1u);
    CHECK(g.allNonOceanRouted());
    CHECK_FALSE(g.allReachOcean());  // Ponor outlet is W9 subterranean
    for (const FlowEdge& e : g.edges) CHECK_FALSE(e.breached);
}

TEST_CASE("FlowGraph: TIN Ponor with a lower neighbour routes by normal steepest descent") {
    // Header [G]3: step 1 routes every non-Ocean vertex with a lower TIN
    // neighbour, including a TIN-kind Ponor; only a Ponor surface sink stays
    // without an outgoing edge. Vertex 0 (Ponor, 10) has lower neighbours
    // 1 (5) and 2 (Ocean, 0), steepest descent goes to 2.
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 10.0f, NodeKind::Ponor), mkVertex(1.0, 0.0, 5.0f),
         mkVertex(0.0, 1.0, 0.0f)},
        {{0, 1, 2}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.steepestDescent(0) == 2u);

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[0].kind == NodeKind::Ponor);
    CHECK(g.nodes[2].kind == NodeKind::Ocean);
    REQUIRE(g.outEdgesOf(0).size() == 1u);
    const FlowEdge& e = g.edges[g.outEdgesOf(0)[0]];
    CHECK(e.from == 0u);
    CHECK(e.to == 2u);
    CHECK_FALSE(e.breached);
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    requireTopoValid(g);
}

TEST_CASE("FlowGraph: Ponor is excluded from breaching paths") {
    // Hexagon in cyclic order 0..5, triangulated as a fan from vertex 5:
    //   chain  0(sink,10) - 1(20) - 2(Ponor,5) - 3(20) - 4(Ocean,0)
    //   bypass 0 - 5(helper,30) - 4
    // The low-bottleneck minimax path to Ocean runs through the Ponor
    // (bottleneck 20); with the Ponor excluded the only valid sea path is the
    // bypass (bottleneck 30).
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 10.0f), mkVertex(1.0, 0.0, 20.0f),
         mkVertex(2.0, 0.2, 5.0f, NodeKind::Ponor), mkVertex(2.0, 1.0, 20.0f),
         mkVertex(1.0, 1.2, 0.0f), mkVertex(0.0, 1.0, 30.0f)},
        {{5, 0, 1}, {5, 1, 2}, {5, 2, 3}, {5, 3, 4}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.steepestDescent(0) == 0u);
    CHECK(tin.steepestDescent(1) == 2u);
    CHECK(tin.steepestDescent(2) == 2u);
    CHECK(tin.steepestDescent(3) == 4u);
    CHECK(tin.steepestDescent(5) == 4u);

    const auto rg = buildFlowGraph(tin, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[2].kind == NodeKind::Ponor);
    CHECK(g.nodes[4].kind == NodeKind::Ocean);
    // This Ponor is a surface sink (steepestDescent(2) == 2), so it gets no
    // outgoing edge at all and breaching never touches it. (A TIN-kind Ponor
    // with a lower neighbour would receive an ordinary steepest-descent
    // surface edge; only breaching excludes Ponor - header [G]3.)
    CHECK(g.outEdgesOf(2).empty());
    for (const FlowEdge& e : g.edges) CHECK(e.from != 2u);
    // Sink 0 reaches Ocean via the helper bypass 0 -> 5 -> 4.
    REQUIRE(g.outEdgesOf(0).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(0)[0]].to == 5u);
    REQUIRE(g.outEdgesOf(5).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(5)[0]].to == 4u);
    bool breached0 = false;
    for (const FlowEdge& e : g.edges) {
        if (e.from == 0u) breached0 = e.breached;
    }
    CHECK(breached0);
    CHECK(g.allNonOceanRouted());
    const auto reach = g.reachableToOcean();
    CHECK(reach[0] == 1);
    CHECK(reach[5] == 1);
    CHECK(reach[3] == 1);
    CHECK(reach[4] == 1);
    requireTopoValid(g);
}

TEST_CASE("FlowGraph: disconnected component without Ocean fails honestly") {
    // Triangle A (0,1,2) above sea with sink 0; triangle B (3,4,5) holds the
    // only Ocean vertex 3. Components are disconnected in TIN adjacency.
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 10.0f), mkVertex(1.0, 0.0, 20.0f),
         mkVertex(0.0, 1.0, 30.0f), mkVertex(3.0, 0.0, 0.0f),
         mkVertex(4.0, 0.0, 5.0f), mkVertex(3.0, 1.0, 10.0f)},
        {{0, 1, 2}, {3, 4, 5}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.neighbors(0).size() == 2u);
    CHECK(tin.steepestDescent(0) == 0u);
    const auto rg = buildFlowGraph(tin, 0.0f);
    CHECK_FALSE(rg.ok());
    CHECK(rg.error().find("cannot reach Ocean") != std::string::npos);
}

TEST_CASE("FlowGraph: sea-level edge equality is Ocean") {
    const auto r = Tin::build({mkVertex(0, 0, 1.0f), mkVertex(1, 0, 2.0f),
                               mkVertex(0, 1, 3.0f)},
                              {{0, 1, 2}});
    REQUIRE(r.ok());
    const auto g = buildFlowGraph(r.value(), 1.0f);
    REQUIRE(g.ok());
    CHECK(g.value().nodes[0].kind == NodeKind::Ocean);  // elevation == seaLevel
    CHECK(g.value().nodes[1].kind == NodeKind::Regular);
    CHECK(g.value().nodes[2].kind == NodeKind::Regular);
}
