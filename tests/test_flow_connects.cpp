#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W9 M4-prep: CONNECTS (flecs v4.0.4) + subterranean/portal flow + Ponor/Spring.
// The direct "flecs.h" include below is REQUIRED: the offline CMake path
// detects flecs suites by scanning the suite source for a flecs include.
#include "flecs.h"

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/flow/connect_flow.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace tin_ns = riftfall::sgm::tin;
namespace flow = riftfall::sgm::flow;

using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;
using tin_ns::FlowEdge;
using tin_ns::FlowGraph;
using tin_ns::FlowNode;
using tin_ns::Tin;
using tin_ns::TinFace;
using tin_ns::TinVertex;

namespace {

constexpr double kTwoPi = core::kTwoPi;
constexpr std::uint32_t kNoVertex = std::numeric_limits<std::uint32_t>::max();

void requireVersion4() {
    static_assert(FLECS_VERSION_MAJOR == 4, "flecs major version must be 4");
    static_assert(FLECS_VERSION_MINOR == 0, "flecs minor version must be 0");
    static_assert(FLECS_VERSION_PATCH == 4, "flecs patch version must be 4");
}

double signedDlon(double a, double b) {
    double d = std::fmod(a - b, kTwoPi);
    if (d <= -core::kPi) d += kTwoPi;
    if (d > core::kPi) d -= kTwoPi;
    return d;
}

TinVertex mkVertex(double lon, double lat, float h, NodeKind kind = NodeKind::Regular) {
    TinVertex v;
    v.pos.lon = lon;
    v.pos.lat = lat;
    v.baseElevation = h;
    v.kind = kind;
    return v;
}

// Ladder TIN: 2 rows x 4 columns, index = row * 4 + col.
//   row0 (lat 0.2): 0,1,2,3   at lon 0.5 + 0.6*c
//   row1 (lat 0.6): 4,5,6,7
// Faces per cell c: (c, c+1, 5+c), (c, 5+c, 4+c).
// Neighbours: 0:{1,4,5} 1:{0,2,5,6} 2:{1,3,6,7} 3:{2,7}
//             4:{0,5}   5:{0,1,4,6} 6:{1,2,5,7} 7:{2,3,6}
core::Result<Tin> buildLadderImpl(const float (&heights)[8], std::uint32_t specialVertex,
                                  NodeKind specialKind) {
    std::vector<TinVertex> vs;
    vs.reserve(8);
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 4; ++c) {
            const std::uint32_t idx = static_cast<std::uint32_t>(r * 4 + c);
            const double lon = 0.5 + 0.6 * static_cast<double>(c);
            const double lat = (r == 0) ? 0.2 : 0.6;
            const NodeKind k = (idx == specialVertex) ? specialKind : NodeKind::Regular;
            vs.push_back(mkVertex(lon, lat, heights[idx], k));
        }
    }
    std::vector<TinFace> fs;
    for (std::uint32_t c = 0; c < 3; ++c) {
        const std::uint32_t v00 = c;
        const std::uint32_t v01 = c + 1;
        const std::uint32_t v10 = 4 + c;
        const std::uint32_t v11 = 5 + c;
        fs.push_back(TinFace{v00, v01, v11});
        fs.push_back(TinFace{v00, v11, v10});
    }
    return Tin::build(std::move(vs), std::move(fs));
}

// Chain fixture heights: 0=5,1=3,2=4,3=1.5,4=0.5(sink),5=4,6=1,7=0(Ocean).
// Surface next: 0->4,1->6,2->7,3->7,5->4,6->7; sink 4; Ocean 7.
constexpr float kChainHeights[8] = {5.0f, 3.0f, 4.0f, 1.5f, 0.5f, 4.0f, 1.0f, 0.0f};

core::Result<Tin> buildLadder() {
    return buildLadderImpl(kChainHeights, kNoVertex, NodeKind::Regular);
}

// Derived-direction fixture: 4=1.0 (sink), 6=0.5 (lower than 4), 5->6.
constexpr float kDerivedHeights[8] = {5.0f, 3.0f, 4.0f, 1.5f, 1.0f, 4.0f, 0.5f, 0.0f};

core::Result<Tin> buildLadderDerived() {
    return buildLadderImpl(kDerivedHeights, kNoVertex, NodeKind::Regular);
}

core::Result<Tin> buildSeamTriangle() {
    return Tin::build({mkVertex(kTwoPi - 0.2, 0.0, 5.0f), mkVertex(0.1, 0.0, 1.0f),
                       mkVertex(0.2, 0.5, 3.0f)},
                      {{0, 1, 2}});
}

// Two TIN-disconnected triangles: A(0,1,2) with sink 0, B(3,4,5) with
// Ocean 3; 4 (h=5) and 5 (h=10) flow to 3.
core::Result<Tin> buildDisconnectedTriangles() {
    return Tin::build(
        {mkVertex(0.0, 0.0, 10.0f), mkVertex(1.0, 0.0, 20.0f), mkVertex(0.0, 1.0, 30.0f),
         mkVertex(3.0, 0.0, 0.0f), mkVertex(4.0, 0.0, 5.0f), mkVertex(3.0, 1.0, 10.0f)},
        {{0, 1, 2}, {3, 4, 5}});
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

void requireTopoValid(const FlowGraph& g) {
    const auto topo = g.topoSort();
    REQUIRE(topo.ok());
    const std::vector<std::uint32_t>& order = topo.value();
    CHECK(order.size() == g.nodes.size());
    std::vector<std::size_t> pos(g.nodes.size(), 0);
    for (std::size_t i = 0; i < order.size(); ++i) pos[order[i]] = i;
    for (const FlowEdge& e : g.edges) {
        CHECK(pos[e.from] < pos[e.to]);
    }
}

std::vector<double> graphSignature(const FlowGraph& g) {
    std::vector<double> sig;
    sig.reserve(g.nodes.size() * 6 + 1 + g.edges.size() * 8);
    for (const FlowNode& n : g.nodes) {
        sig.push_back(static_cast<double>(n.id));
        sig.push_back(n.pos.lon);
        sig.push_back(n.pos.lat);
        sig.push_back(static_cast<double>(n.elevation));
        sig.push_back(static_cast<double>(n.accumulation));
        sig.push_back(static_cast<double>(static_cast<int>(n.kind)));
    }
    sig.push_back(-1.0);
    for (const FlowEdge& e : g.edges) {
        sig.push_back(static_cast<double>(e.from));
        sig.push_back(static_cast<double>(e.to));
        sig.push_back(static_cast<double>(static_cast<int>(e.kind)));
        sig.push_back(static_cast<double>(e.length));
        sig.push_back(static_cast<double>(e.slope));
        sig.push_back(static_cast<double>(e.connect_id));
        sig.push_back(e.breached ? 1.0 : 0.0);
        sig.push_back(static_cast<double>(e.medium_type));
    }
    return sig;
}

const FlowEdge* surfaceEdgeFrom(const FlowGraph& g, std::uint32_t from) {
    for (const FlowEdge& e : g.edges) {
        if (e.from == from && e.kind == FlowEdgeKind::Surface) return &e;
    }
    return nullptr;
}

// Follows pure Tin steepest descent from start; true iff an Ocean vertex
// (elevation <= seaLevel) is reached without visiting a forbidden vertex and
// without stopping at a local sink.
bool steepestChainReachesOcean(const Tin& tin, float seaLevel, std::uint32_t start,
                               const std::vector<std::uint32_t>& forbidden) {
    std::uint32_t cur = start;
    for (std::size_t step = 0; step <= tin.vertices.size(); ++step) {
        for (std::uint32_t f : forbidden) {
            if (cur == f) return false;
        }
        if (tin.vertices[cur].baseElevation <= seaLevel) return true;
        const std::uint32_t nxt = tin.steepestDescent(cur);
        if (nxt == cur) return false;
        cur = nxt;
    }
    return false;
}

std::size_t countEdgesFrom(const FlowGraph& g, std::uint32_t from) {
    std::size_t c = 0;
    for (const FlowEdge& e : g.edges) {
        if (e.from == from) ++c;
    }
    return c;
}

std::size_t countSubterranean(const FlowGraph& g) {
    std::size_t c = 0;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) ++c;
    }
    return c;
}

} // namespace

// ---------------------------------------------------------------------------
// Flecs / ConnectGraph
// ---------------------------------------------------------------------------

TEST_CASE("Flecs: v4.0.4 amalgamation is linked and world copy/move semantics") {
    requireVersion4();
    CHECK(FLECS_VERSION_MAJOR == 4);
    CHECK(FLECS_VERSION_MINOR == 0);
    CHECK(FLECS_VERSION_PATCH == 4);

    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn(tin);
    const auto r0 = conn.addSubterranean(0, 1);
    REQUIRE(r0.ok());
    const std::uint64_t id0 = static_cast<std::uint64_t>(r0.value().id());
    CHECK(id0 != 0u);
    CHECK(conn.entityCount() == 1u);

    // flecs v4.0.4 world copy shares the underlying world (ref-counted).
    flow::ConnectGraph copy = conn;
    CHECK(copy.world().c_ptr() == conn.world().c_ptr());
    const auto r1 = copy.addPortal(1, 2);
    REQUIRE(r1.ok());
    CHECK(conn.entityCount() == 2u);       // visible through the original
    CHECK(copy.entityCount() == 2u);
    CHECK(static_cast<std::uint64_t>(r1.value().id()) > id0);

    // Move transfers the handle; the source world handle becomes null.
    flow::ConnectGraph moved = std::move(copy);
    CHECK(copy.world().c_ptr() == nullptr);
    CHECK(moved.world().c_ptr() == conn.world().c_ptr());
    CHECK(moved.entityCount() == 2u);
    const auto r2 = moved.addRoad(2, 3);
    REQUIRE(r2.ok());
    CHECK(conn.entityCount() == 3u);
    CHECK(moved.entityCount() == 3u);
    CHECK(conn.subterraneanEdges().size() == 2u);
}

TEST_CASE("ConnectGraph: addEdge stores kind and endpoints on flecs entities") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn(tin);
    const auto l = conn.addLand(0, 1);
    const auto w = conn.addWaterSurface(1, 2);
    const auto r = conn.addRoad(2, 3);
    const auto s = conn.addSubterranean(3, 4);
    const auto p = conn.addPortal(4, 5);
    REQUIRE(l.ok());
    REQUIRE(w.ok());
    REQUIRE(r.ok());
    REQUIRE(s.ok());
    REQUIRE(p.ok());

    const flecs::entity entities[5] = {l.value(), w.value(), r.value(), s.value(), p.value()};
    std::uint64_t prevId = 0;
    for (const flecs::entity& e : entities) {
        CHECK(e.id() != 0u);
        CHECK(e.is_alive());
        CHECK(e.has<flow::ConnectEdge>());
        CHECK(e.has<flow::ConnectFlow>());
        CHECK(static_cast<std::uint64_t>(e.id()) > prevId);
        prevId = static_cast<std::uint64_t>(e.id());
    }
    CHECK(conn.entityCount() == 5u);

    CHECK(conn.kind(l.value()) == std::optional{flow::ConnectKind::Land});
    CHECK(conn.kind(w.value()) == std::optional{flow::ConnectKind::WaterSurface});
    CHECK(conn.kind(r.value()) == std::optional{flow::ConnectKind::Road});
    CHECK(conn.kind(s.value()) == std::optional{flow::ConnectKind::Subterranean});
    CHECK(conn.kind(p.value()) == std::optional{flow::ConnectKind::Portal});

    CHECK(conn.endpoints(l.value()) == std::pair<std::uint32_t, std::uint32_t>{0u, 1u});
    CHECK(conn.endpoints(w.value()) == std::pair<std::uint32_t, std::uint32_t>{1u, 2u});
    CHECK(conn.endpoints(r.value()) == std::pair<std::uint32_t, std::uint32_t>{2u, 3u});
    CHECK(conn.endpoints(s.value()) == std::pair<std::uint32_t, std::uint32_t>{3u, 4u});
    CHECK(conn.endpoints(p.value()) == std::pair<std::uint32_t, std::uint32_t>{4u, 5u});

    // ConnectEdge.kind stores the raw ConnectKind code; direction starts unset.
    CHECK(l.value().get<flow::ConnectEdge>()->kind ==
          static_cast<std::uint8_t>(flow::ConnectKind::Land));
    CHECK(s.value().get<flow::ConnectEdge>()->kind ==
          static_cast<std::uint8_t>(flow::ConnectKind::Subterranean));
    CHECK(p.value().get<flow::ConnectEdge>()->kind ==
          static_cast<std::uint8_t>(flow::ConnectKind::Portal));
    for (const flecs::entity& e : entities) {
        CHECK(e.get<flow::ConnectFlow>()->direction == 0);
    }

    // allEdges sorted ascending by flecs entity id.
    const std::vector<flecs::entity> all = conn.allEdges();
    REQUIRE(all.size() == 5u);
    for (std::size_t i = 1; i < all.size(); ++i) {
        CHECK(all[i - 1].id() < all[i].id());
    }
    CHECK(all[0].id() == l.value().id());
    CHECK(all[4].id() == p.value().id());

    // subterraneanEdges = Subterranean + Portal only, ascending id.
    const std::vector<flecs::entity> sub = conn.subterraneanEdges();
    REQUIRE(sub.size() == 2u);
    CHECK(sub[0].id() == s.value().id());
    CHECK(sub[1].id() == p.value().id());
    CHECK(conn.kind(sub[0]) == std::optional{flow::ConnectKind::Subterranean});
    CHECK(conn.kind(sub[1]) == std::optional{flow::ConnectKind::Portal});

    // Explicit direction is stored at creation.
    const auto ex = conn.addSubterranean(0, 2, 1);
    REQUIRE(ex.ok());
    CHECK(ex.value().get<flow::ConnectFlow>()->direction == 1);
}

TEST_CASE("ConnectGraph: addEdge rejects invalid input and creates no entities") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    const auto badKind = conn.addEdge(static_cast<flow::ConnectKind>(99), 0, 1);
    CHECK_FALSE(badKind.ok());
    CHECK(badKind.error().find("unknown connect kind") != std::string::npos);
    CHECK(conn.entityCount() == 0u);

    const auto badA = conn.addSubterranean(0, 8);
    CHECK_FALSE(badA.ok());
    CHECK(badA.error().find("out of range") != std::string::npos);
    CHECK(badA.error().find("vertices=8") != std::string::npos);
    CHECK(conn.entityCount() == 0u);

    const auto badB = conn.addPortal(8, 0);
    CHECK_FALSE(badB.ok());
    CHECK(badB.error().find("out of range") != std::string::npos);
    CHECK(conn.entityCount() == 0u);

    const auto badBoth = conn.addLand(9, 12);
    CHECK_FALSE(badBoth.ok());
    CHECK(badBoth.error().find("out of range") != std::string::npos);

    const auto selfLoop = conn.addSubterranean(3, 3);
    CHECK_FALSE(selfLoop.ok());
    CHECK(selfLoop.error().find("self-loop") != std::string::npos);
    CHECK(selfLoop.error().find("3") != std::string::npos);
    CHECK(conn.entityCount() == 0u);

    const auto badDirPlus = conn.addSubterranean(0, 1, 2);
    CHECK_FALSE(badDirPlus.ok());
    CHECK(badDirPlus.error().find("explicit direction") != std::string::npos);
    const auto badDirMinus = conn.addSubterranean(0, 1, -2);
    CHECK_FALSE(badDirMinus.ok());
    CHECK(conn.entityCount() == 0u);

    // Direction 0 means "unset": accepted, resolves later from heights.
    const auto unset = conn.addSubterranean(0, 4, 0);
    REQUIRE(unset.ok());
    CHECK(conn.entityCount() == 1u);
    CHECK(unset.value().get<flow::ConnectFlow>()->direction == 0);
    CHECK(conn.flowDirection(unset.value()) == 1);  // h0=5 > h4=0.5
}

TEST_CASE("ConnectGraph: convenient adders map to kinds, non-flow kinds stay out of flow") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    REQUIRE(conn.addLand(0, 1).ok());
    REQUIRE(conn.addWaterSurface(1, 2).ok());
    REQUIRE(conn.addRoad(2, 3).ok());
    REQUIRE(conn.addSubterranean(3, 4).ok());
    REQUIRE(conn.addPortal(4, 5).ok());
    CHECK(conn.entityCount() == 5u);
    CHECK(conn.subterraneanEdges().size() == 2u);
    CHECK(conn.kind(conn.subterraneanEdges()[0]) ==
          std::optional{flow::ConnectKind::Subterranean});
    CHECK(conn.kind(conn.subterraneanEdges()[1]) == std::optional{flow::ConnectKind::Portal});

    CHECK(flow::to_string(flow::ConnectKind::Land) == "Land");
    CHECK(flow::to_string(flow::ConnectKind::WaterSurface) == "WaterSurface");
    CHECK(flow::to_string(flow::ConnectKind::Road) == "Road");
    CHECK(flow::to_string(flow::ConnectKind::Subterranean) == "Subterranean");
    CHECK(flow::to_string(flow::ConnectKind::Portal) == "Portal");
    CHECK(flow::to_string(static_cast<flow::ConnectKind>(77)) == "Unknown");

    CHECK(flow::parse_connect_kind("Land") == std::optional{flow::ConnectKind::Land});
    CHECK(flow::parse_connect_kind("WaterSurface") ==
          std::optional{flow::ConnectKind::WaterSurface});
    CHECK(flow::parse_connect_kind("Road") == std::optional{flow::ConnectKind::Road});
    CHECK(flow::parse_connect_kind("Subterranean") ==
          std::optional{flow::ConnectKind::Subterranean});
    CHECK(flow::parse_connect_kind("Portal") == std::optional{flow::ConnectKind::Portal});
    CHECK_FALSE(flow::parse_connect_kind("Tunnel").has_value());

    CHECK(flow::is_flow_connect_kind(flow::ConnectKind::Subterranean));
    CHECK(flow::is_flow_connect_kind(flow::ConnectKind::Portal));
    CHECK_FALSE(flow::is_flow_connect_kind(flow::ConnectKind::Land));
    CHECK_FALSE(flow::is_flow_connect_kind(flow::ConnectKind::WaterSurface));
    CHECK_FALSE(flow::is_flow_connect_kind(flow::ConnectKind::Road));

    CHECK(flow::is_known_connect_kind(flow::ConnectKind::Land));
    CHECK(flow::is_known_connect_kind(flow::ConnectKind::Portal));
    CHECK_FALSE(flow::is_known_connect_kind(static_cast<flow::ConnectKind>(99)));
}

TEST_CASE("ConnectGraph: length wraps across the cylinder seam") {
    const auto rt = buildSeamTriangle();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    const auto e = conn.addSubterranean(0, 1);
    REQUIRE(e.ok());
    // lon 2*pi-0.2 to 0.1: shortest arc is 0.3 rad (not ~2*pi-0.3).
    const float seamLen = conn.length(e.value());
    CHECK(seamLen == doctest::Approx(0.3f).epsilon(1e-6));
    CHECK(seamLen < 1.0f);
    CHECK(seamLen == doctest::Approx(tin.vertices[0].pos.distanceTo(tin.vertices[1].pos)));

    const auto p = conn.addPortal(1, 2);
    REQUIRE(p.ok());
    // (0.1, 0.0) to (0.2, 0.5): sqrt(0.1^2 + 0.5^2).
    CHECK(conn.length(p.value()) ==
          doctest::Approx(static_cast<float>(std::sqrt(0.26))).epsilon(1e-6));

    // Same length regardless of endpoint order (symmetric metric).
    const auto rev = conn.addPortal(1, 0);
    REQUIRE(rev.ok());
    CHECK(conn.length(rev.value()) == doctest::Approx(seamLen).epsilon(1e-7));
}

TEST_CASE("ConnectGraph: setFlowDirection validates, overrides and clears the pin") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    const auto e = conn.addSubterranean(4, 6);  // h4=0.5 < h6=1.0 -> derived -1
    REQUIRE(e.ok());

    CHECK(conn.setFlowDirection(e.value(), 1).ok());
    CHECK(e.value().get<flow::ConnectFlow>()->direction == 1);
    CHECK(conn.flowDirection(e.value()) == 1);

    CHECK(conn.setFlowDirection(e.value(), -1).ok());
    CHECK(conn.flowDirection(e.value()) == -1);

    const auto bad = conn.setFlowDirection(e.value(), 2);
    CHECK_FALSE(bad.ok());
    CHECK(bad.error().find("must be -1, 0 or +1") != std::string::npos);
    CHECK(conn.flowDirection(e.value()) == -1);  // unchanged

    // Clearing the pin makes the next resolve derive from the current heights.
    CHECK(conn.setFlowDirection(e.value(), 0).ok());
    CHECK(e.value().get<flow::ConnectFlow>()->direction == 0);
    const std::int8_t derived = conn.flowDirection(e.value());
    CHECK(derived == -1);  // h6=1.0 > h4=0.5 -> b(6) -> a(4)
    CHECK(e.value().get<flow::ConnectFlow>()->direction == -1);  // pinned again

    const flecs::entity plain = conn.world().entity();
    const auto plainRes = conn.setFlowDirection(plain, 1);
    CHECK_FALSE(plainRes.ok());
    const flecs::entity none;
    CHECK_FALSE(conn.setFlowDirection(none, 1).ok());
}

TEST_CASE("ConnectGraph: flowDirection derives higher->lower and pins ConnectFlow") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    const auto e1 = conn.addSubterranean(0, 4);  // h0=5 > h4=0.5 -> +1
    const auto e2 = conn.addSubterranean(4, 0);  // h4 < h0 -> -1 (0 -> 4)
    const auto e3 = conn.addLand(0, 4);          // resolution also applies to non-flow
    REQUIRE(e1.ok());
    REQUIRE(e2.ok());
    REQUIRE(e3.ok());

    CHECK(conn.flowDirection(e1.value()) == 1);
    CHECK(e1.value().get<flow::ConnectFlow>()->direction == 1);
    CHECK(conn.flowDirection(e1.value()) == 1);  // idempotent
    CHECK(e1.value().get<flow::ConnectFlow>()->direction == 1);

    CHECK(conn.flowDirection(e2.value()) == -1);
    CHECK(e2.value().get<flow::ConnectFlow>()->direction == -1);
    CHECK(conn.endpoints(e2.value()) == std::pair<std::uint32_t, std::uint32_t>{4u, 0u});

    CHECK(conn.flowDirection(e3.value()) == 1);
    CHECK(e3.value().get<flow::ConnectFlow>()->direction == 1);
}

TEST_CASE("ConnectGraph: equal-height tie-break lets the smaller vertex id direct") {
    const auto rt = Tin::build({mkVertex(0.0, 0.0, 2.0f), mkVertex(0.5, 0.0, 2.0f),
                                mkVertex(0.0, 0.5, 0.0f)},
                               {{0, 1, 2}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.vertices[0].baseElevation == tin.vertices[1].baseElevation);

    flow::ConnectGraph conn(tin);
    const auto e01 = conn.addSubterranean(0, 1);  // a=0 < b=1 and equal -> +1
    const auto e10 = conn.addSubterranean(1, 0);  // a=1 > b=0 and equal -> -1
    REQUIRE(e01.ok());
    REQUIRE(e10.ok());

    CHECK(conn.flowDirection(e01.value()) == 1);   // 0 -> 1
    CHECK(conn.flowDirection(e10.value()) == -1);  // b(0) -> a(1)
    CHECK(e10.value().get<flow::ConnectFlow>()->direction == -1);

    // Both resolve to the same directed pair: smaller id (0) -> larger id (1).
    const auto pick = [&](const auto& r) -> std::uint32_t {
        const auto ab = conn.endpoints(r.value());
        return conn.flowDirection(r.value()) == 1 ? ab.first : ab.second;
    };
    CHECK(pick(e01) == 0u);
    CHECK(pick(e10) == 0u);
}

TEST_CASE("ConnectGraph: pin survives later Tin elevation edits; clearing re-derives") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    Tin tin = rt.value();  // mutable local copy
    flow::ConnectGraph conn(tin);

    const auto e = conn.addSubterranean(0, 1);  // h0=5 > h1=3 -> +1
    REQUIRE(e.ok());
    CHECK(conn.flowDirection(e.value()) == 1);
    CHECK(e.value().get<flow::ConnectFlow>()->direction == 1);

    // Flip heights: now vertex 0 is lower than vertex 1.
    tin.vertices[0].baseElevation = 1.0f;
    tin.vertices[1].baseElevation = 8.0f;
    // Pinned direction is returned unchanged (Q3): still 0 -> 1 (+1).
    CHECK(conn.flowDirection(e.value()) == 1);
    CHECK(e.value().get<flow::ConnectFlow>()->direction == 1);

    // Clearing the pin re-derives from the edited heights: 1 -> 0 (-1 for a=0,b=1).
    REQUIRE(conn.setFlowDirection(e.value(), 0).ok());
    CHECK(conn.flowDirection(e.value()) == -1);
    CHECK(e.value().get<flow::ConnectFlow>()->direction == -1);
}

TEST_CASE("ConnectGraph: neutral accessors and explicit uphill direction") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    // Explicit uphill: a=4 (0.5) -> b=6 (1.0), derived would be 6 -> 4.
    const auto up = conn.addSubterranean(4, 6, 1);
    REQUIRE(up.ok());
    CHECK(conn.flowDirection(up.value()) == 1);
    CHECK(conn.endpoints(up.value()) == std::pair<std::uint32_t, std::uint32_t>{4u, 6u});

    const flecs::entity plain = conn.world().entity();
    CHECK_FALSE(conn.kind(plain).has_value());
    CHECK(conn.endpoints(plain) == std::pair<std::uint32_t, std::uint32_t>{0u, 0u});
    CHECK(conn.length(plain) == 0.0f);
    CHECK(conn.flowDirection(plain) == 0);

    const flecs::entity none;
    CHECK_FALSE(conn.kind(none).has_value());
    CHECK(conn.endpoints(none) == std::pair<std::uint32_t, std::uint32_t>{0u, 0u});
    CHECK(conn.length(none) == 0.0f);
    CHECK(conn.flowDirection(none) == 0);
}

// ---------------------------------------------------------------------------
// FlowConnect: surface + CONNECTS
// ---------------------------------------------------------------------------

TEST_CASE("FlowConnect: empty CONNECTS matches W8 surface-only graph") {
    const auto generate = [](const auto& heightFn, std::uint32_t latBands, std::uint32_t lonBands) {
        const auto rt = tin_ns::buildSyntheticCylinderTin(latBands, lonBands, heightFn);
        REQUIRE(rt.ok());
        const Tin& tin = rt.value();
        const auto r8 = tin_ns::buildFlowGraph(tin, 0.0f);
        REQUIRE(r8.ok());
        const FlowGraph& g8 = r8.value();
        flow::ConnectGraph conn(tin);
        const auto r9 = flow::buildFlowGraph(tin, conn, 0.0f);
        REQUIRE(r9.ok());
        const FlowGraph& g9 = r9.value();

        REQUIRE(g9.nodes.size() == g8.nodes.size());
        REQUIRE(g9.edges.size() == g8.edges.size());
        for (std::size_t i = 0; i < g8.nodes.size(); ++i) {
            CHECK(g9.nodes[i].id == g8.nodes[i].id);
            CHECK(g9.nodes[i].pos.lon == g8.nodes[i].pos.lon);
            CHECK(g9.nodes[i].pos.lat == g8.nodes[i].pos.lat);
            CHECK(g9.nodes[i].elevation == g8.nodes[i].elevation);
            CHECK(g9.nodes[i].kind == g8.nodes[i].kind);
        }
        // W8 leaves slopes at 0 until the caller runs rebuildSlopes(); W9
        // rebuilds slopes during build. Compare slopes after rebuilding both.
        FlowGraph g8s = g8;
        g8s.rebuildSlopes();
        for (std::size_t i = 0; i < g8.edges.size(); ++i) {
            CHECK(g9.edges[i].from == g8.edges[i].from);
            CHECK(g9.edges[i].to == g8.edges[i].to);
            CHECK(g9.edges[i].kind == g8.edges[i].kind);
            CHECK(g9.edges[i].length == g8.edges[i].length);
            CHECK(g9.edges[i].slope == g8s.edges[i].slope);
            CHECK(g9.edges[i].connect_id == 0u);
            CHECK(g9.edges[i].breached == g8.edges[i].breached);
            CHECK(g9.edges[i].medium_type == 0u);
        }
        const auto t8 = g8.topoSort();
        const auto t9 = g9.topoSort();
        REQUIRE(t8.ok());
        REQUIRE(t9.ok());
        CHECK(t9.value() == t8.value());

        FlowGraph a = g8;
        FlowGraph b = g9;
        a.accumulate();
        b.accumulate();
        for (std::size_t i = 0; i < a.nodes.size(); ++i) {
            CHECK(b.nodes[i].accumulation == doctest::Approx(a.nodes[i].accumulation));
        }
        CHECK(flow::allSubterraneanHaveConnect(b));
        CHECK(flow::allSurfaceEdgesArePlain(b));
        CHECK(flow::allNonOceanSingleOut(b));
        CHECK(flow::massConserved(b));
        CHECK(flow::oceanAccumulationSum(b) ==
              doctest::Approx(static_cast<double>(b.nodes.size())).epsilon(1e-4));
    };

    // Tilted cylinder: h = -lat, 6x12 = 72 nodes, 36 Ocean, no breaching.
    generate([](const CylCoord& p) { return -p.lat; }, 6, 12);
    // Bowl cylinder with breaching: 8x12 = 96 nodes.
    generate(bowlHeight, 8, 12);
}

TEST_CASE("FlowConnect: non-flow CONNECTS kinds never create FlowEdges") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph empty(tin);
    const auto rEmpty = flow::buildFlowGraph(tin, empty, 0.0f);
    REQUIRE(rEmpty.ok());
    const std::vector<double> refSig = graphSignature(rEmpty.value());

    flow::ConnectGraph conn(tin);
    REQUIRE(conn.addLand(0, 1).ok());
    REQUIRE(conn.addWaterSurface(1, 2).ok());
    REQUIRE(conn.addRoad(2, 3).ok());
    REQUIRE(conn.addLand(0, 6, 1).ok());  // explicit direction, still non-flow
    REQUIRE(conn.addRoad(6, 4, -1).ok());
    CHECK(conn.entityCount() == 5u);
    CHECK(conn.subterraneanEdges().empty());

    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    // Without a flow CONNECTS edge the sink 4 is breached (W8 rule), so every
    // non-Ocean vertex (7 of 8) has one outgoing surface edge: 7 surface edges.
    CHECK(g.edges.size() == 7u);
    CHECK(g.nodes[4].kind == NodeKind::Regular);
    for (const FlowEdge& e : g.edges) {
        CHECK(e.kind == FlowEdgeKind::Surface);
        CHECK(e.connect_id == 0u);
        CHECK(e.medium_type == 0u);
    }
    CHECK(countSubterranean(g) == 0u);
    CHECK(graphSignature(g) == refSig);
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK(flow::allSurfaceEdgesArePlain(g));
}

TEST_CASE("FlowConnect: Subterranean chain Surface->Ponor->Sub->Spring->Surface->Ocean") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(4, 6, 1);  // explicit uphill cave 4 -> 6
    REQUIRE(ce.ok());
    const std::uint64_t cid = static_cast<std::uint64_t>(ce.value().id());
    CHECK(cid != 0u);

    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    REQUIRE(g.nodes.size() == 8u);
    CHECK(g.nodes[0].kind == NodeKind::Regular);
    CHECK(g.nodes[1].kind == NodeKind::Regular);
    CHECK(g.nodes[2].kind == NodeKind::Regular);
    CHECK(g.nodes[3].kind == NodeKind::Regular);
    CHECK(g.nodes[4].kind == NodeKind::Ponor);
    CHECK(g.nodes[5].kind == NodeKind::Regular);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    CHECK(g.nodes[7].kind == NodeKind::Ocean);
    for (const FlowNode& n : g.nodes) {
        CHECK(n.id < g.nodes.size());
        CHECK(n.pos.lon >= 0.0);
        CHECK(n.pos.lon < kTwoPi);
    }

    // 6 surface edges + 1 Subterranean edge.
    REQUIRE(g.edges.size() == 7u);
    CHECK(countSubterranean(g) == 1u);

    // Surface edges: ascending from id, pure steepest descent (no breach).
    const std::uint32_t expectedNext[8] = {4u, 6u, 7u, 7u, kNoVertex, 4u, 7u, kNoVertex};
    for (std::uint32_t v = 0; v < 8u; ++v) {
        const FlowEdge* e = surfaceEdgeFrom(g, v);
        if (expectedNext[v] == kNoVertex) {
            CHECK(e == nullptr);
        } else {
            REQUIRE(e != nullptr);
            CHECK(e->to == expectedNext[v]);
            CHECK(e->kind == FlowEdgeKind::Surface);
            CHECK(e->connect_id == 0u);
            CHECK(e->medium_type == 0u);
            CHECK_FALSE(e->breached);
            CHECK(tin.steepestDescent(v) == expectedNext[v]);
            CHECK(e->length ==
                  doctest::Approx(static_cast<float>(tin.vertices[v].pos.distanceTo(
                      tin.vertices[expectedNext[v]].pos))));
            CHECK(std::isfinite(e->slope));
        }
    }
    CHECK(g.outEdgesOf(4).empty() == false);
    CHECK(countEdgesFrom(g, 4) == 1u);
    CHECK(countEdgesFrom(g, 7) == 0u);

    // The single Subterranean edge is 4 -> 6 (explicit uphill), full metadata.
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 4u);
    CHECK(sub->to == 6u);
    CHECK(sub->medium_type == 1u);
    CHECK(sub->connect_id == cid);
    CHECK_FALSE(sub->breached);
    CHECK(sub->length == doctest::Approx(1.2f).epsilon(1e-6));  // lon 0.5 -> 1.7, same lat
    CHECK(sub->slope == doctest::Approx((0.5f - 1.0f) / 1.2f).epsilon(1e-6));  // uphill < 0
    CHECK(sub->slope < 0.0f);
    REQUIRE(g.outEdgesOf(4).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(4)[0]].kind == FlowEdgeKind::Subterranean);
    CHECK(g.inEdgesOf(6).size() == 2u);  // surface 1->6 + sub 4->6

    // B1/B2/B3/B4 + helper invariants.
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());
    const std::vector<char> reach = g.reachableToOcean();
    for (char r : reach) CHECK(r == 1);
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK(flow::allSurfaceEdgesArePlain(g));
    CHECK(flow::allNonOceanSingleOut(g));
    CHECK(flow::branchingNodes(g).empty());
    requireTopoValid(g);

    // Exact deterministic topological order.
    const auto topo = g.topoSort();
    REQUIRE(topo.ok());
    const std::vector<std::uint32_t> expectedOrder = {0u, 1u, 2u, 3u, 5u, 4u, 6u, 7u};
    CHECK(topo.value() == expectedOrder);
    CHECK(g.topoSort().value() == topo.value());

    // Exact accumulation + mass conservation (B4) + idempotence.
    g.accumulate();
    const float expectedAcc[8] = {1.0f, 1.0f, 1.0f, 1.0f, 3.0f, 1.0f, 5.0f, 8.0f};
    for (std::size_t i = 0; i < 8; ++i) {
        CHECK(g.nodes[i].accumulation == doctest::Approx(expectedAcc[i]).epsilon(1e-6));
    }
    CHECK(g.nodes[4].accumulation == doctest::Approx(3.0f));  // basin {0,5,4}
    CHECK(g.nodes[6].accumulation == doctest::Approx(5.0f));  // self + 1 + 4's 3
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-5));
    CHECK(flow::massConserved(g));
    const std::vector<float> firstAcc = [&g] {
        std::vector<float> a;
        for (const FlowNode& n : g.nodes) a.push_back(n.accumulation);
        return a;
    }();
    g.accumulate();
    for (std::size_t i = 0; i < 8; ++i) {
        CHECK(g.nodes[i].accumulation == doctest::Approx(firstAcc[i]));
    }
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-5));

    // Pinned direction remains explicit +1 after build.
    CHECK(ce.value().get<flow::ConnectFlow>()->direction == 1);
}

TEST_CASE("FlowConnect: Portal is a Subterranean FlowEdge with medium_type 2") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph subConn(tin);
    const auto subE = subConn.addSubterranean(4, 6, 1);
    REQUIRE(subE.ok());
    const auto rSub = flow::buildFlowGraph(tin, subConn, 0.0f);
    REQUIRE(rSub.ok());

    flow::ConnectGraph portalConn(tin);
    const auto portalE = portalConn.addPortal(4, 6, 1);
    REQUIRE(portalE.ok());
    const auto rPortal = flow::buildFlowGraph(tin, portalConn, 0.0f);
    REQUIRE(rPortal.ok());
    const FlowGraph& g = rPortal.value();

    CHECK(g.nodes[4].kind == NodeKind::Ponor);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    REQUIRE(countSubterranean(g) == 1u);
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 4u);
    CHECK(sub->to == 6u);
    CHECK(sub->medium_type == 2u);  // [G] Portal -> 2
    CHECK(sub->connect_id == static_cast<std::uint64_t>(portalE.value().id()));
    CHECK(sub->connect_id != 0u);
    CHECK(sub->length == doctest::Approx(1.2f).epsilon(1e-6));
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());

    // Same topology as the Subterranean variant; only medium/connect id differ.
    REQUIRE(g.edges.size() == rSub.value().edges.size());
    for (std::size_t i = 0; i < g.edges.size(); ++i) {
        const FlowEdge& a = g.edges[i];
        const FlowEdge& b = rSub.value().edges[i];
        CHECK(a.from == b.from);
        CHECK(a.to == b.to);
        CHECK(a.kind == b.kind);
        CHECK(a.length == b.length);
        if (a.kind == FlowEdgeKind::Subterranean) {
            CHECK(a.medium_type == 2u);
            CHECK(b.medium_type == 1u);
        } else {
            CHECK(a.medium_type == 0u);
            CHECK(b.medium_type == 0u);
        }
    }
    FlowGraph acc = g;
    acc.accumulate();
    CHECK(flow::massConserved(acc));
    CHECK(flow::oceanAccumulationSum(acc) == doctest::Approx(8.0).epsilon(1e-5));
}

TEST_CASE("FlowConnect: derived direction on CONNECTS edge and pin across rebuilds") {
    const auto rt = buildLadderDerived();  // h4=1.0 sink, h6=0.5
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(4, 6);  // no explicit: derive 4 -> 6
    REQUIRE(ce.ok());
    CHECK(ce.value().get<flow::ConnectFlow>()->direction == 0);

    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(ce.value().get<flow::ConnectFlow>()->direction == 1);  // pinned during build

    CHECK(g.nodes[4].kind == NodeKind::Ponor);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 4u);
    CHECK(sub->to == 6u);
    CHECK(sub->medium_type == 1u);
    CHECK(sub->slope == doctest::Approx((1.0f - 0.5f) / 1.2f).epsilon(1e-6));  // downhill > 0
    CHECK(sub->slope > 0.0f);
    // Surface 5 -> 6 now (h6=0.5 is lowest neighbour of 5).
    const FlowEdge* e5 = surfaceEdgeFrom(g, 5u);
    REQUIRE(e5 != nullptr);
    CHECK(e5->to == 6u);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    CHECK(g.nodes[5].kind == NodeKind::Regular);
    CHECK(g.allReachOcean());
    CHECK(flow::allNonOceanSingleOut(g));

    FlowGraph acc = g;
    acc.accumulate();
    CHECK(acc.nodes[6].accumulation == doctest::Approx(5.0f));
    CHECK(acc.nodes[7].accumulation == doctest::Approx(8.0f));
    CHECK(flow::massConserved(acc));

    // Rebuild returns the pinned direction and an identical graph.
    const auto rg2 = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg2.ok());
    CHECK(graphSignature(rg2.value()) == graphSignature(g));
    CHECK(ce.value().get<flow::ConnectFlow>()->direction == 1);
}

TEST_CASE("FlowConnect: validation failures (empty tin, seaLevel, tin mismatch, revalidation)") {
    // Empty default-constructed Tin.
    Tin emptyTin;
    flow::ConnectGraph emptyConn(emptyTin);
    const auto rEmpty = flow::buildFlowGraph(emptyTin, emptyConn, 0.0f);
    CHECK_FALSE(rEmpty.ok());
    CHECK(rEmpty.error().find("no vertices") != std::string::npos);

    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    flow::ConnectGraph conn(tin);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto rNan = flow::buildFlowGraph(tin, conn, nan);
    CHECK_FALSE(rNan.ok());
    CHECK(rNan.error().find("non-finite seaLevel") != std::string::npos);
    const auto rInf = flow::buildFlowGraph(tin, conn, inf);
    CHECK_FALSE(rInf.ok());
    CHECK(rInf.error().find("non-finite seaLevel") != std::string::npos);
    const auto rNinf = flow::buildFlowGraph(tin, conn, -inf);
    CHECK_FALSE(rNinf.ok());

    // seaLevel below all elevations -> no Ocean node.
    const auto rNoOcean = flow::buildFlowGraph(tin, conn, -100.0f);
    CHECK_FALSE(rNoOcean.ok());
    CHECK(rNoOcean.error().find("no Ocean node") != std::string::npos);
    // seaLevel above all elevations -> every node is Ocean, zero edges.
    const auto rAllOcean = flow::buildFlowGraph(tin, conn, 100.0f);
    REQUIRE(rAllOcean.ok());
    CHECK(rAllOcean.value().edges.empty());
    CHECK(rAllOcean.value().allReachOcean());

    // Connect graph attached to a different Tin instance.
    const auto rt2 = buildLadder();
    REQUIRE(rt2.ok());
    const auto rMismatch = flow::buildFlowGraph(rt2.value(), conn, 0.0f);
    CHECK_FALSE(rMismatch.ok());
    CHECK(rMismatch.error().find("different tin") != std::string::npos);

    // Endpoint revalidation at build: shrink the TIN after adding the edge.
    Tin shrunk = rt.value();
    flow::ConnectGraph shrunkConn(shrunk);
    REQUIRE(shrunkConn.addSubterranean(4, 6, 1).ok());
    shrunk.vertices[0].baseElevation = 0.0f;  // keep an Ocean node after resize
    shrunk.vertices.resize(5);                 // endpoint 6 is now out of range
    const auto rShrunk = flow::buildFlowGraph(shrunk, shrunkConn, 0.0f);
    CHECK_FALSE(rShrunk.ok());
    CHECK(rShrunk.error().find("out of range") != std::string::npos);
    CHECK(rShrunk.error().find("vertices=5") != std::string::npos);
}

TEST_CASE("FlowConnect: Ocean override, incoming cave allowed, Ocean-outgoing fails") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    // seaLevel 0.75: vertex 4 (0.5) is Ocean by elevation override, vertex 7
    // (0.0) is Ocean too; vertex 6 (1.0) stays land.
    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(6, 4, 1);  // 6 -> 4 (Ocean terminal)
    REQUIRE(ce.ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.75f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[4].kind == NodeKind::Ocean);   // override, despite cave inflow
    CHECK(g.nodes[7].kind == NodeKind::Ocean);
    CHECK(g.nodes[6].kind == NodeKind::Regular);  // has surface out + sub out
    CHECK(g.outEdgesOf(4).empty());
    CHECK(countEdgesFrom(g, 4) == 0u);
    CHECK(g.oceanHasNoOutgoing());
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 6u);
    CHECK(sub->to == 4u);
    CHECK(sub->medium_type == 1u);
    CHECK(g.allReachOcean());
    CHECK(flow::allSubterraneanHaveConnect(g));

    // Ocean-outgoing policy [G] 6: explicit edge leaving Ocean 7 -> failure.
    flow::ConnectGraph outConn(tin);
    REQUIRE(outConn.addSubterranean(7, 6, 1).ok());
    const auto rOut = flow::buildFlowGraph(tin, outConn, 0.0f);
    CHECK_FALSE(rOut.ok());
    CHECK(rOut.error().find("Ocean vertex 7") != std::string::npos);
    CHECK(rOut.error().find("no outgoing") != std::string::npos);

    // Reversed endpoint order with derived direction from an Ocean vertex is
    // NOT outgoing: h7=0 < h3=1.5 derives 3 -> 7, which is allowed (to Ocean).
    flow::ConnectGraph derivedIn(tin);
    REQUIRE(derivedIn.addSubterranean(7, 3).ok());
    const auto rIn = flow::buildFlowGraph(tin, derivedIn, 0.0f);
    REQUIRE(rIn.ok());
    bool found = false;
    for (const FlowEdge& e : rIn.value().edges) {
        if (e.kind == FlowEdgeKind::Subterranean && e.from == 3u && e.to == 7u) found = true;
    }
    CHECK(found);
    CHECK(rIn.value().allReachOcean());
}

TEST_CASE("FlowConnect: declared dry Tin Ponor fails honestly; with outlet it builds") {
    const auto rt = buildLadderImpl(kChainHeights, 4u, NodeKind::Ponor);
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.vertices[4].kind == NodeKind::Ponor);

    // No CONNECTS: vertex 4 stays a declared Ponor, is not breached, has no
    // out-edge -> B2 cannot hold -> honest build failure.
    flow::ConnectGraph dryConn(tin);
    const auto rDry = flow::buildFlowGraph(tin, dryConn, 0.0f);
    CHECK_FALSE(rDry.ok());
    CHECK(rDry.error().find("reach Ocean") != std::string::npos);
    CHECK(rDry.error().find("Ponor") != std::string::npos);

    // With a Subterranean outlet it builds and keeps kind Ponor.
    flow::ConnectGraph wetConn(tin);
    REQUIRE(wetConn.addSubterranean(4, 6, 1).ok());
    const auto rWet = flow::buildFlowGraph(tin, wetConn, 0.0f);
    REQUIRE(rWet.ok());
    const FlowGraph& g = rWet.value();
    CHECK(g.nodes[4].kind == NodeKind::Ponor);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    CHECK(g.allReachOcean());
    CHECK(countEdgesFrom(g, 4) == 1u);
    REQUIRE(g.outEdgesOf(4).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(4)[0]].kind == FlowEdgeKind::Subterranean);
    CHECK(flow::massConserved(([&g] {
        FlowGraph c = g;
        c.accumulate();
        return c;
    }())));
}

TEST_CASE("FlowConnect: Spring sink is breached; branching cave source splits mass (B4)") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    // Cave 3 -> 4 (derived: h3=1.5 > h4=0.5). Vertex 4 is a surface sink with
    // only Subterranean IN-flow -> Spring, not Ponor -> gets breached.
    flow::ConnectGraph conn(tin);
    REQUIRE(conn.addSubterranean(3, 4).ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    CHECK(g.nodes[4].kind == NodeKind::Spring);  // sub-in, no surface out, no sub-out
    CHECK(g.nodes[3].kind == NodeKind::Regular); // surface out 3->7 + sub out 3->4
    CHECK(g.nodes[6].kind == NodeKind::Regular);
    CHECK(g.nodes[7].kind == NodeKind::Ocean);

    REQUIRE(g.outEdgesOf(4).size() == 1u);
    const FlowEdge& breach = g.edges[g.outEdgesOf(4)[0]];
    CHECK(breach.kind == FlowEdgeKind::Surface);
    CHECK(breach.from == 4u);
    CHECK(breach.to == 5u);  // first minimax step 4->5 (bottleneck 4.0 < 5.0 via 0)
    CHECK(breach.breached);
    CHECK(breach.connect_id == 0u);
    CHECK(breach.medium_type == 0u);

    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 3u);
    CHECK(sub->to == 4u);
    CHECK(sub->medium_type == 1u);

    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());
    CHECK(flow::allSubterraneanHaveConnect(g));
    requireTopoValid(g);

    // Branching: vertex 3 now has surface out AND Subterranean out.
    CHECK(g.outEdgesOf(3).size() == 2u);
    CHECK_FALSE(flow::allNonOceanSingleOut(g));  // diagnostic only
    CHECK(flow::branchingNodes(g) == std::vector<std::uint32_t>{3u});
    g.accumulate();
    // Variant C [G] 8: equal split across 3's two out-edges (share 0.5 each).
    // Topology after breaching: 0->4, 3->7(S), 3->4(Sub), 6->7, 4->5, and
    // the minimax breach path 4->5->1->2->7 reorients 5->1 and 1->2.
    //   0:1, 3:1, 6:1,
    //   4 = 1 + 1(0) + 0.5(3) = 2.5,
    //   5 = 1 + 2.5(4) = 3.5,
    //   1 = 1 + 3.5(5) = 4.5,
    //   2 = 1 + 4.5(1) = 5.5,
    //   7(Ocean) = 1 + 1(6) + 0.5(3) + 5.5(2) = 8.0 == |V|.
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(4.5f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(5.5f));
    CHECK(g.nodes[3].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(2.5f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(3.5f));
    CHECK(g.nodes[6].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[7].accumulation == doctest::Approx(8.0f));
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-4));
    CHECK(flow::massConserved(g));
}

TEST_CASE("FlowConnect: explicit cycles fail topoSort (sub-sub and sub-surface)") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    // Sub-sub cycle: 4 -> 6 and 6 -> 4.
    flow::ConnectGraph connSS(tin);
    REQUIRE(connSS.addSubterranean(4, 6, 1).ok());
    REQUIRE(connSS.addSubterranean(6, 4, 1).ok());
    const auto rSS = flow::buildFlowGraph(tin, connSS, 0.0f);
    CHECK_FALSE(rSS.ok());
    CHECK(rSS.error().find("cycle") != std::string::npos);

    // Sub + surface cycle: surface 0 -> 4 and cave 4 -> 0.
    flow::ConnectGraph connS(tin);
    REQUIRE(connS.addSubterranean(4, 0, 1).ok());
    const auto rS = flow::buildFlowGraph(tin, connS, 0.0f);
    CHECK_FALSE(rS.ok());
    CHECK(rS.error().find("cycle") != std::string::npos);

    // Same endpoints in the SAME direction do not cycle (duplicates collapse).
    flow::ConnectGraph connSame(tin);
    REQUIRE(connSame.addSubterranean(4, 6, 1).ok());
    REQUIRE(connSame.addSubterranean(4, 6, 1).ok());
    const auto rSame = flow::buildFlowGraph(tin, connSame, 0.0f);
    CHECK(rSame.ok());
}

TEST_CASE("FlowConnect: breaching with CONNECTS on double bowl (Ponor not breached)") {
    const auto rt = tin_ns::buildSyntheticCylinderTin(8, 12, doubleBowlHeight);
    REQUIRE(rt.ok());
    Tin tin = rt.value();
    const std::size_t n = tin.vertices.size();
    REQUIRE(n == 98u);  // 8x12 grid + 2 polar cap vertices [W24/F9]

    std::vector<float> elevationsBefore;
    for (const TinVertex& v : tin.vertices) elevationsBefore.push_back(v.baseElevation);

    // W8 surface-only reference: find the depressions it has to breach.
    const auto r8 = tin_ns::buildFlowGraph(tin, 0.0f);
    REQUIRE(r8.ok());
    const FlowGraph& g8 = r8.value();
    // W8 output already contains breached edges for every sink, so detect the
    // original depressions on the TIN (steepest descent == self, above sea).
    std::vector<std::uint32_t> sinks;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (g8.nodes[v].kind == NodeKind::Ocean) continue;
        if (!(tin.vertices[v].baseElevation > 0.0f)) continue;
        if (tin.steepestDescent(v) == v) sinks.push_back(v);
    }
    REQUIRE(sinks.size() >= 2u);
    const std::uint32_t A = sinks[0];
    const std::uint32_t B = sinks[1];
    CHECK(tin.steepestDescent(A) == A);
    CHECK(tin.steepestDescent(B) == B);

    // Pick T: non-Ocean, not A/B, lower than A, and its pure steepest-descent
    // chain reaches Ocean without passing A or B (so A -> T is acyclic and
    // derived downhill).
    std::uint32_t T = kNoVertex;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (v == A || v == B) continue;
        if (g8.nodes[v].kind == NodeKind::Ocean) continue;
        if (!(g8.nodes[v].elevation < g8.nodes[A].elevation)) continue;
        if (steepestChainReachesOcean(tin, 0.0f, v, {A, B})) {
            T = v;
            break;
        }
    }
    REQUIRE(T != kNoVertex);

    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(A, T);  // derived higher -> lower
    REQUIRE(ce.ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    // A: basin sink with subterranean drain -> Ponor, NOT breached.
    CHECK(g.nodes[A].kind == NodeKind::Ponor);
    REQUIRE(g.outEdgesOf(A).size() == 1u);
    const FlowEdge& aOut = g.edges[g.outEdgesOf(A)[0]];
    CHECK(aOut.kind == FlowEdgeKind::Subterranean);
    CHECK(aOut.from == A);
    CHECK(aOut.to == T);
    CHECK(aOut.medium_type == 1u);
    CHECK(aOut.connect_id == static_cast<std::uint64_t>(ce.value().id()));
    CHECK_FALSE(aOut.breached);
    CHECK(countEdgesFrom(g, A) == 1u);  // no surface edge out of the Ponor
    CHECK(tin.steepestDescent(A) == A); // Tin still a sink (no relief change)

    // T receives the cave -> Spring.
    CHECK(g.nodes[T].kind == NodeKind::Spring);

    // B: depression without CONNECTS is breached by the minimax sea path.
    CHECK(g.nodes[B].kind == NodeKind::Regular);
    REQUIRE(g.outEdgesOf(B).size() == 1u);
    const FlowEdge& bOut = g.edges[g.outEdgesOf(B)[0]];
    CHECK(bOut.kind == FlowEdgeKind::Surface);
    CHECK(bOut.breached);
    CHECK(bOut.connect_id == 0u);
    CHECK(bOut.medium_type == 0u);

    // Relief unchanged.
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(tin.vertices[i].baseElevation == elevationsBefore[i]);
    }

    // Invariants: functional graph (A: 1 sub out, T: 1 surface out, rest
    // unchanged), so B2/B3/B4 all hold.
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK(flow::allSurfaceEdgesArePlain(g));
    REQUIRE(flow::allNonOceanSingleOut(g));
    requireTopoValid(g);
    g.accumulate();
    CHECK(flow::massConserved(g));
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(static_cast<double>(n)).epsilon(1e-3));
}

TEST_CASE("FlowConnect: disconnected component drains via CONNECTS Spring; fails without") {
    const auto rt = buildDisconnectedTriangles();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    // Without CONNECTS the component cannot reach Ocean -> failure.
    flow::ConnectGraph empty(tin);
    const auto rNo = flow::buildFlowGraph(tin, empty, 0.0f);
    CHECK_FALSE(rNo.ok());
    CHECK(rNo.error().find("cannot reach Ocean") != std::string::npos);

    // Cave 0 (sink of triangle A, h=10) -> 4 (h=5, surface path 4 -> 3 Ocean).
    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(0, 4);
    REQUIRE(ce.ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    REQUIRE(g.nodes.size() == 6u);
    CHECK(g.nodes[0].kind == NodeKind::Ponor);
    CHECK(g.nodes[4].kind == NodeKind::Spring);
    CHECK(g.nodes[3].kind == NodeKind::Ocean);
    CHECK(g.nodes[1].kind == NodeKind::Regular);
    CHECK(g.nodes[2].kind == NodeKind::Regular);
    CHECK(g.nodes[5].kind == NodeKind::Regular);

    CHECK(g.outEdgesOf(0).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(0)[0]].kind == FlowEdgeKind::Subterranean);
    CHECK(g.edges[g.outEdgesOf(0)[0]].to == 4u);
    CHECK(g.edges[g.outEdgesOf(0)[0]].medium_type == 1u);
    CHECK(g.outEdgesOf(4).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(4)[0]].kind == FlowEdgeKind::Surface);
    CHECK(g.edges[g.outEdgesOf(4)[0]].to == 3u);
    CHECK_FALSE(g.edges[g.outEdgesOf(4)[0]].breached);
    CHECK(g.edges.size() == 5u);  // 1->0, 2->0, 4->3, 5->3 surface + 0->4 sub

    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());
    const std::vector<char> reach = g.reachableToOcean();
    for (char r : reach) CHECK(r == 1);
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK(flow::allNonOceanSingleOut(g));
    requireTopoValid(g);

    const auto topo = g.topoSort();
    REQUIRE(topo.ok());
    const std::vector<std::uint32_t> expectedOrder = {1u, 2u, 0u, 4u, 5u, 3u};
    CHECK(topo.value() == expectedOrder);

    g.accumulate();
    CHECK(g.nodes[0].accumulation == doctest::Approx(3.0f));  // 1+1+1
    CHECK(g.nodes[4].accumulation == doctest::Approx(4.0f));  // 1+3
    CHECK(g.nodes[3].accumulation == doctest::Approx(6.0f));  // 1+4+1
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(6.0).epsilon(1e-5));
    CHECK(flow::massConserved(g));
}

TEST_CASE("FlowConnect: duplicates collapse to smallest entity id; opposite directions cycle") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn(tin);
    const auto s1 = conn.addSubterranean(4, 6, 1);
    const auto s2 = conn.addSubterranean(4, 6, 1);
    const auto p3 = conn.addPortal(4, 6, 1);
    REQUIRE(s1.ok());
    REQUIRE(s2.ok());
    REQUIRE(p3.ok());
    CHECK(conn.entityCount() == 3u);
    CHECK(conn.subterraneanEdges().size() == 3u);

    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();
    REQUIRE(countSubterranean(g) == 1u);
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 4u);
    CHECK(sub->to == 6u);
    CHECK(sub->connect_id == static_cast<std::uint64_t>(s1.value().id()));  // smallest id wins
    CHECK(sub->medium_type == 1u);  // from the winning Subterranean entity
    CHECK(g.edges.size() == 7u);    // 6 surface + 1 collapsed sub
    CHECK(flow::allNonOceanSingleOut(g));
    CHECK(flow::massConserved(([&g] {
        FlowGraph c = g;
        c.accumulate();
        return c;
    }())));
    // Duplicates remain untouched in flecs.
    CHECK(conn.entityCount() == 3u);
    CHECK(s2.value().is_alive());
    CHECK(p3.value().is_alive());

    // First (smallest id) is a Portal -> Portal medium_type wins.
    flow::ConnectGraph portalFirst(tin);
    const auto pf = portalFirst.addPortal(4, 6, 1);
    const auto psecond = portalFirst.addSubterranean(4, 6, 1);
    REQUIRE(pf.ok());
    REQUIRE(psecond.ok());
    const auto rPF = flow::buildFlowGraph(tin, portalFirst, 0.0f);
    REQUIRE(rPF.ok());
    REQUIRE(countSubterranean(rPF.value()) == 1u);
    const FlowEdge* pfEdge = nullptr;
    for (const FlowEdge& e : rPF.value().edges) {
        if (e.kind == FlowEdgeKind::Subterranean) pfEdge = &e;
    }
    REQUIRE(pfEdge != nullptr);
    CHECK(pfEdge->connect_id == static_cast<std::uint64_t>(pf.value().id()));
    CHECK(pfEdge->medium_type == 2u);

    // Opposite directions on the same pair form a cycle -> failure.
    flow::ConnectGraph opp(tin);
    REQUIRE(opp.addSubterranean(4, 6, 1).ok());
    REQUIRE(opp.addSubterranean(6, 4, 1).ok());
    const auto rOpp = flow::buildFlowGraph(tin, opp, 0.0f);
    CHECK_FALSE(rOpp.ok());
    CHECK(rOpp.error().find("cycle") != std::string::npos);
}

TEST_CASE("FlowConnect: zero-length CONNECTS edge guard and helpers") {
    // Vertices 0 and 3 coincide at (0,0); 3 is Ocean (elevation 0). Vertex 0
    // has a surface edge 0->1, and a coincident Subterranean edge 0->3.
    const auto rt = Tin::build(
        {mkVertex(0.0, 0.0, 5.0f), mkVertex(1.0, 0.0, 1.0f), mkVertex(0.0, 1.0, 3.0f),
         mkVertex(0.0, 0.0, 0.0f)},
        {{0, 1, 2}, {1, 3, 2}});
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.vertices[0].pos.distanceTo(tin.vertices[3].pos) == 0.0);

    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(0, 3);  // derived: h0=5 > h3=0 -> 0 -> 3
    REQUIRE(ce.ok());
    CHECK(conn.length(ce.value()) == 0.0f);

    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    const FlowGraph& g = rg.value();
    CHECK(g.nodes[3].kind == NodeKind::Ocean);
    CHECK(g.nodes[1].kind == NodeKind::Regular);
    const FlowEdge* sub = nullptr;
    for (const FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) sub = &e;
    }
    REQUIRE(sub != nullptr);
    CHECK(sub->from == 0u);
    CHECK(sub->to == 3u);
    CHECK(sub->length == 0.0f);
    CHECK(sub->slope == 0.0f);  // zero-length guard despite 5.0 elevation drop
    CHECK(std::isfinite(sub->slope));
    CHECK(sub->medium_type == 1u);
    CHECK(sub->connect_id != 0u);
    for (const FlowEdge& e : g.edges) {
        CHECK(std::isfinite(e.slope));
        CHECK(std::isfinite(e.length));
    }
    // Vertex 0 keeps its surface edge 0->1 and gains the sub edge (branching).
    CHECK(g.outEdgesOf(0).size() == 2u);
    CHECK_FALSE(flow::allNonOceanSingleOut(g));  // diagnostic only
    CHECK(g.allReachOcean());
    CHECK(g.oceanHasNoOutgoing());
    requireTopoValid(g);

    // Variant C split: node 0's unit is split 0.5/0.5 across 0->1 and 0->3.
    //   1 = 1 + 0.5 = 1.5; 2 = 1; 3(Ocean) = 1 + 0.5(0) + 1.5(1) + 1(2) = 4.
    const FlowGraph split = ([&g] {
        FlowGraph c = g;
        c.accumulate();
        return c;
    }());
    CHECK(split.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(split.nodes[1].accumulation == doctest::Approx(1.5f));
    CHECK(split.nodes[2].accumulation == doctest::Approx(1.0f));
    CHECK(split.nodes[3].accumulation == doctest::Approx(4.0f));
    CHECK(flow::oceanAccumulationSum(split) == doctest::Approx(4.0));
    CHECK(flow::massConserved(split));
}

TEST_CASE("FlowConnect: determinism across builds and separate ConnectGraphs") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn1(tin);
    REQUIRE(conn1.addSubterranean(4, 6, 1).ok());
    const auto r1 = flow::buildFlowGraph(tin, conn1, 0.0f);
    REQUIRE(r1.ok());
    const std::vector<double> sig1 = graphSignature(r1.value());

    // Same ConnectGraph, second build.
    const auto r2 = flow::buildFlowGraph(tin, conn1, 0.0f);
    REQUIRE(r2.ok());
    CHECK(graphSignature(r2.value()) == sig1);

    // Fresh ConnectGraph in a fresh flecs world, same creation order and the
    // same API call sequence (addEdge-first; no prior query/entity calls).
    // e2.id() == conn1.subterraneanEdges()[0].id() below holds ONLY under
    // this precondition: connect_id is a flecs entity id and is NOT stable
    // across different call orders or flecs versions (connect_graph.hpp [G] 9).
    flow::ConnectGraph conn2(tin);
    const auto e2 = conn2.addSubterranean(4, 6, 1);
    REQUIRE(e2.ok());
    const auto r3 = flow::buildFlowGraph(tin, conn2, 0.0f);
    REQUIRE(r3.ok());
    CHECK(graphSignature(r3.value()) == sig1);
    CHECK(static_cast<std::uint64_t>(e2.value().id()) ==
          static_cast<std::uint64_t>(conn1.subterraneanEdges()[0].id()));

    // Accumulate idempotent on the mixed graph.
    FlowGraph g = r1.value();
    g.accumulate();
    const std::vector<float> first = [&g] {
        std::vector<float> a;
        for (const FlowNode& n : g.nodes) a.push_back(n.accumulation);
        return a;
    }();
    g.accumulate();
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        CHECK(g.nodes[i].accumulation == doctest::Approx(first[i]));
    }
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-5));
}

TEST_CASE("FlowConnect: B2/B3/B4 helper edge cases on hand-built graphs") {
    FlowGraph g;
    g.nodes.resize(2);
    g.nodes[0].id = 0;
    g.nodes[0].kind = NodeKind::Regular;
    g.nodes[0].elevation = 5.0f;
    g.nodes[1].id = 1;
    g.nodes[1].kind = NodeKind::Ocean;
    g.nodes[1].elevation = 0.0f;

    FlowEdge se;
    se.from = 0;
    se.to = 1;
    se.kind = FlowEdgeKind::Subterranean;
    se.length = 1.0f;
    se.connect_id = 0;
    se.medium_type = 1;

    // B3: connect_id must be non-zero, medium_type in {1, 2}.
    g.edges = {se};
    CHECK_FALSE(flow::allSubterraneanHaveConnect(g));
    se.connect_id = 7;
    se.medium_type = 0;
    g.edges = {se};
    CHECK_FALSE(flow::allSubterraneanHaveConnect(g));
    se.medium_type = 3;
    g.edges = {se};
    CHECK_FALSE(flow::allSubterraneanHaveConnect(g));
    se.medium_type = 2;
    g.edges = {se};
    CHECK(flow::allSubterraneanHaveConnect(g));
    se.medium_type = 1;
    g.edges = {se};
    CHECK(flow::allSubterraneanHaveConnect(g));

    // Surface edges: connect_id == 0 and medium_type == 0.
    FlowEdge surf = se;
    surf.kind = FlowEdgeKind::Surface;
    surf.connect_id = 0;
    surf.medium_type = 0;
    g.edges = {surf};
    CHECK(flow::allSurfaceEdgesArePlain(g));
    CHECK(flow::allSubterraneanHaveConnect(g));  // vacuously true (no sub edges)
    surf.connect_id = 5;
    g.edges = {surf};
    CHECK_FALSE(flow::allSurfaceEdgesArePlain(g));
    surf.connect_id = 0;
    surf.medium_type = 1;
    g.edges = {surf};
    CHECK_FALSE(flow::allSurfaceEdgesArePlain(g));

    // B4: 0 -> 1(Ocean) conserves mass: 1 + 1 = 2 == |V|.
    FlowEdge plain = surf;
    plain.medium_type = 0;
    g.edges = {plain};
    g.rebuildAdjacency();
    g.accumulate();
    CHECK(g.nodes[1].accumulation == doctest::Approx(2.0f));
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(2.0));
    CHECK(g.allReachOcean());
    CHECK(flow::massConserved(g));
    CHECK(flow::allNonOceanSingleOut(g));

    // Ocean outgoing edge: oceanHasNoOutgoing false; allReachOcean false;
    // B4 off (the Ocean node's unit is not propagated into itself).
    FlowEdge outOfOcean;
    outOfOcean.from = 1;
    outOfOcean.to = 0;
    outOfOcean.kind = FlowEdgeKind::Surface;
    outOfOcean.length = 1.0f;
    g.edges = {outOfOcean};
    g.rebuildAdjacency();
    CHECK_FALSE(g.oceanHasNoOutgoing());
    CHECK_FALSE(g.allReachOcean());
    CHECK_FALSE(flow::massConserved(g));

    // Two out-edges from one node -> equal split (variant C), B4 holds.
    g.nodes.resize(3);
    g.nodes[2].id = 2;
    g.nodes[2].kind = NodeKind::Ocean;
    g.nodes[2].elevation = 0.0f;
    FlowEdge e1 = plain;
    FlowEdge e2 = plain;
    e2.to = 2;
    g.edges = {e1, e2};
    g.rebuildAdjacency();
    CHECK_FALSE(flow::allNonOceanSingleOut(g));  // diagnostic only
    CHECK(flow::branchingNodes(g) == std::vector<std::uint32_t>{0u});
    g.accumulate();
    // Node 0's unit is split 0.5 + 0.5 across Ocean 1 and Ocean 2:
    // each Ocean gets base 1 + 0.5 = 1.5 -> sum 3.0 == |V| (3 nodes).
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.5f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(1.5f));
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(3.0));
    CHECK(flow::massConserved(g));

    // allNonOceanSingleOut()/branchingNodes() read g.edges directly, so a
    // hand-built graph does NOT need rebuildAdjacency() (g.outEdges empty).
    FlowGraph h;
    h.nodes.resize(3);
    h.nodes[0].id = 0;
    h.nodes[0].kind = NodeKind::Regular;
    h.nodes[1].id = 1;
    h.nodes[1].kind = NodeKind::Ocean;
    h.nodes[2].id = 2;
    h.nodes[2].kind = NodeKind::Ocean;
    FlowEdge h1 = plain;
    h1.from = 0;
    h1.to = 1;
    FlowEdge h2 = plain;
    h2.from = 0;
    h2.to = 2;
    h.edges = {h1};
    CHECK(h.outEdges.empty());  // cache deliberately stale
    CHECK(flow::allNonOceanSingleOut(h));
    CHECK(flow::branchingNodes(h).empty());
    h.edges = {h1, h2};  // out-degree 2 at node 0, cache still NOT rebuilt
    CHECK(h.outEdges.empty());
    CHECK_FALSE(flow::allNonOceanSingleOut(h));
    CHECK(flow::branchingNodes(h) == std::vector<std::uint32_t>{0u});
    // Ocean branching does not violate the non-Ocean single-out precondition.
    FlowEdge o1 = plain;
    o1.from = 1;
    o1.to = 0;
    FlowEdge o2 = plain;
    o2.from = 1;
    o2.to = 2;
    h.edges = {o1, o2};
    CHECK(h.outEdges.empty());
    CHECK(flow::branchingNodes(h) == std::vector<std::uint32_t>{1u});
    CHECK(flow::allNonOceanSingleOut(h));
}

TEST_CASE("FlowConnect: branching via multiple Subterranean out-edges") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn(tin);
    const auto a = conn.addSubterranean(4, 6, 1);  // 4 -> 6
    const auto b = conn.addSubterranean(4, 2, 1);  // 4 -> 2 (explicit uphill)
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    CHECK(g.nodes[4].kind == NodeKind::Ponor);   // sink + sub out
    CHECK(g.nodes[6].kind == NodeKind::Spring);  // sub in
    CHECK(g.nodes[2].kind == NodeKind::Spring);  // surface out + sub in
    CHECK(g.nodes[7].kind == NodeKind::Ocean);

    REQUIRE(g.outEdgesOf(4).size() == 2u);
    CHECK(g.edges[g.outEdgesOf(4)[0]].kind == FlowEdgeKind::Subterranean);
    CHECK(g.edges[g.outEdgesOf(4)[1]].kind == FlowEdgeKind::Subterranean);
    CHECK(countSubterranean(g) == 2u);
    CHECK(g.allReachOcean());
    CHECK(g.allNonOceanRouted());
    CHECK(g.oceanHasNoOutgoing());
    CHECK(flow::allSubterraneanHaveConnect(g));
    CHECK_FALSE(flow::allNonOceanSingleOut(g));
    CHECK(flow::branchingNodes(g) == std::vector<std::uint32_t>{4u});
    requireTopoValid(g);

    g.accumulate();
    // Variant C [G] 8: 0,5 -> 4 (acc 3); node 4 splits 3 equally (1.5 each)
    // across sub 4->6 and sub 4->2:
    //   0:1, 1:1, 3:1, 5:1,
    //   4 = 1 + 1(0) + 1(5) = 3,
    //   6 = 1 + 1(1) + 1.5(4) = 3.5,
    //   2 = 1 + 1.5(4) = 2.5,
    //   7(Ocean) = 1 + 1(3) + 2.5(2) + 3.5(6) = 8.0 == |V|.
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(2.5f));
    CHECK(g.nodes[3].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(3.0f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[6].accumulation == doctest::Approx(3.5f));
    CHECK(g.nodes[7].accumulation == doctest::Approx(8.0f));
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-4));
    CHECK(flow::massConserved(g));
}

TEST_CASE("FlowConnect: synthetic bowl TIN with CONNECTS (Ponor -> Spring, B1-B5)") {
    const auto rt = tin_ns::buildSyntheticCylinderTin(8, 12, bowlHeight);
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    const std::size_t n = tin.vertices.size();
    REQUIRE(n == 98u);  // 8x12 grid + 2 polar cap vertices [W24/F9]

    const auto r8 = tin_ns::buildFlowGraph(tin, 0.0f);
    REQUIRE(r8.ok());
    const FlowGraph& g8 = r8.value();
    std::uint32_t S = kNoVertex;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (g8.nodes[v].kind == NodeKind::Ocean) continue;
        if (!(tin.vertices[v].baseElevation > 0.0f)) continue;
        if (tin.steepestDescent(v) == v) {
            S = v;
            break;
        }
    }
    REQUIRE(S != kNoVertex);
    CHECK(tin.steepestDescent(S) == S);

    std::uint32_t T = kNoVertex;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (v == S) continue;
        if (g8.nodes[v].kind == NodeKind::Ocean) continue;
        if (!(g8.nodes[v].elevation < g8.nodes[S].elevation)) continue;
        if (steepestChainReachesOcean(tin, 0.0f, v, {S})) {
            T = v;
            break;
        }
    }
    REQUIRE(T != kNoVertex);

    flow::ConnectGraph conn(tin);
    const auto ce = conn.addSubterranean(S, T);
    REQUIRE(ce.ok());
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();

    CHECK(g.nodes.size() == n);
    CHECK(g.nodes[S].kind == NodeKind::Ponor);
    CHECK(g.nodes[T].kind == NodeKind::Spring);
    std::size_t oceanCount = 0;
    for (const FlowNode& node : g.nodes) {
        if (node.kind == NodeKind::Ocean) {
            ++oceanCount;
            CHECK(node.elevation <= 0.0f);
        }
    }
    CHECK(oceanCount >= 1u);

    REQUIRE(g.outEdgesOf(S).size() == 1u);
    const FlowEdge& sub = g.edges[g.outEdgesOf(S)[0]];
    CHECK(sub.kind == FlowEdgeKind::Subterranean);
    CHECK(sub.from == S);
    CHECK(sub.to == T);
    CHECK(sub.medium_type == 1u);
    CHECK(sub.connect_id == static_cast<std::uint64_t>(ce.value().id()));
    CHECK(sub.connect_id != 0u);
    CHECK_FALSE(sub.breached);
    CHECK(sub.length == doctest::Approx(conn.length(ce.value())));
    // No surface edge starts at the Ponor.
    for (const FlowEdge& e : g.edges) {
        if (e.from == S) CHECK(e.kind == FlowEdgeKind::Subterranean);
    }
    // T has only surface out (sub is incoming only).
    REQUIRE(g.outEdgesOf(T).size() == 1u);
    CHECK(g.edges[g.outEdgesOf(T)[0]].kind == FlowEdgeKind::Surface);

    CHECK(g.allNonOceanRouted());  // B1 route-level
    CHECK(g.allReachOcean());      // B2
    const std::vector<char> reach = g.reachableToOcean();
    for (char r : reach) CHECK(r == 1);
    CHECK(g.oceanHasNoOutgoing());
    CHECK(flow::allSubterraneanHaveConnect(g));  // B3
    CHECK(flow::allSurfaceEdgesArePlain(g));
    CHECK(flow::allNonOceanSingleOut(g));
    for (const FlowNode& node : g.nodes) {
        CHECK(node.id < n);
        CHECK(node.pos.lon >= 0.0);
        CHECK(node.pos.lon < kTwoPi);
        CHECK(node.pos.lat >= -core::kHalfPi);
        CHECK(node.pos.lat <= core::kHalfPi);
    }
    for (const FlowEdge& e : g.edges) {
        CHECK(std::isfinite(e.length));
        CHECK(std::isfinite(e.slope));
        CHECK(e.from < n);
        CHECK(e.to < n);
    }
    requireTopoValid(g);

    g.accumulate();
    CHECK(flow::massConserved(g));  // B4
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(static_cast<double>(n)).epsilon(1e-3));
    CHECK(g.nodes[S].accumulation > 1.0f);
    CHECK(g.nodes[T].accumulation > g.nodes[S].accumulation);
}

// ---------------------------------------------------------------------------
// Rev R7 findings (F2b/F3/F4)
// ---------------------------------------------------------------------------

TEST_CASE("ConnectGraph: fresh-world identical call sequence gives identical connect_id") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    // Precondition [G] 9: both graphs are fresh worlds (no queries or entity
    // creation before the first addEdge) and use the exact same sequence of
    // flecs API calls. Only then are flecs entity ids (connect_id) equal
    // across worlds; they are NOT stable across different call orders.
    flow::ConnectGraph a(tin);
    const auto a1 = a.addSubterranean(4, 6, 1);
    const auto a2 = a.addPortal(1, 2);
    const auto a3 = a.addLand(0, 1);
    REQUIRE(a1.ok());
    REQUIRE(a2.ok());
    REQUIRE(a3.ok());

    flow::ConnectGraph b(tin);
    const auto b1 = b.addSubterranean(4, 6, 1);
    const auto b2 = b.addPortal(1, 2);
    const auto b3 = b.addLand(0, 1);
    REQUIRE(b1.ok());
    REQUIRE(b2.ok());
    REQUIRE(b3.ok());

    CHECK(a1.value().id() != 0u);
    CHECK(a1.value().id() == b1.value().id());
    CHECK(a2.value().id() == b2.value().id());
    CHECK(a3.value().id() == b3.value().id());

    const auto ra = flow::buildFlowGraph(tin, a, 0.0f);
    const auto rb = flow::buildFlowGraph(tin, b, 0.0f);
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    CHECK(graphSignature(ra.value()) == graphSignature(rb.value()));
}

TEST_CASE("ConnectGraph: self-assignment, copy/move assignment and moved-from safety") {
    const auto rt = buildLadder();
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();

    flow::ConnectGraph conn(tin);
    const auto e = conn.addSubterranean(4, 6, 1);
    REQUIRE(e.ok());
    const std::uint64_t id = static_cast<std::uint64_t>(e.value().id());
    CHECK(id != 0u);

    // Self-copy-assignment is a no-op; data stays intact.
    flow::ConnectGraph& selfRef = conn;
    conn = selfRef;
    CHECK(conn.world().c_ptr() != nullptr);
    CHECK(conn.entityCount() == 1u);
    REQUIRE(conn.allEdges().size() == 1u);
    CHECK(conn.allEdges()[0].id() == id);
    CHECK(conn.kind(e.value()) == std::optional{flow::ConnectKind::Subterranean});
    CHECK(conn.endpoints(e.value()) == std::pair<std::uint32_t, std::uint32_t>{4u, 6u});

    // Self-move-assignment is a no-op; data stays intact.
    flow::ConnectGraph& selfMoveRef = conn;
    conn = std::move(selfMoveRef);
    CHECK(conn.world().c_ptr() != nullptr);
    CHECK(conn.entityCount() == 1u);
    REQUIRE(conn.allEdges().size() == 1u);
    CHECK(conn.allEdges()[0].id() == id);
    CHECK(conn.flowDirection(e.value()) == 1);

    // Copy assignment of a live graph shares the underlying flecs world.
    flow::ConnectGraph other(tin);
    other = conn;
    CHECK(other.world().c_ptr() == conn.world().c_ptr());
    CHECK(other.entityCount() == 1u);
    CHECK(other.kind(e.value()) == std::optional{flow::ConnectKind::Subterranean});
    const auto added = other.addRoad(2, 3);
    REQUIRE(added.ok());
    CHECK(conn.entityCount() == 2u);  // visible through the shared world

    // Move-from leaves a valid-but-empty source: safe queries, addEdge fails.
    flow::ConnectGraph moved = std::move(conn);
    CHECK(conn.world().c_ptr() == nullptr);
    CHECK(moved.world().c_ptr() != nullptr);
    CHECK(moved.entityCount() == 2u);
    CHECK(&conn.tin() == &tin);
    CHECK(conn.entityCount() == 0u);
    CHECK(conn.allEdges().empty());
    CHECK(conn.subterraneanEdges().empty());
    CHECK_FALSE(conn.kind(e.value()).has_value());
    CHECK(conn.endpoints(e.value()) == std::pair<std::uint32_t, std::uint32_t>{0u, 0u});
    CHECK(conn.length(e.value()) == 0.0f);
    CHECK(conn.flowDirection(e.value()) == 0);
    const auto setFrom = conn.setFlowDirection(e.value(), 1);
    CHECK_FALSE(setFrom.ok());
    CHECK(setFrom.error().find("moved-from") != std::string::npos);
    const auto addFrom = conn.addSubterranean(4, 6, 1);
    CHECK_FALSE(addFrom.ok());
    CHECK(addFrom.error().find("moved-from") != std::string::npos);
    CHECK(conn.entityCount() == 0u);

    // Copying a moved-from graph yields another empty (null-world) graph.
    flow::ConnectGraph emptyCopy(conn);
    CHECK(emptyCopy.world().c_ptr() == nullptr);
    CHECK(emptyCopy.entityCount() == 0u);
    CHECK(emptyCopy.allEdges().empty());
    CHECK_FALSE(emptyCopy.addLand(0, 1).ok());

    // Copy-assigning a moved-from graph makes the target empty as well.
    flow::ConnectGraph target(tin);
    REQUIRE(target.addRoad(0, 1).ok());
    CHECK(target.entityCount() == 1u);
    target = conn;
    CHECK(target.world().c_ptr() == nullptr);
    CHECK(target.entityCount() == 0u);

    // Self-move on a moved-from graph is a no-op; destructors run safely at
    // scope exit for all of conn/emptyCopy/target (null worlds).
    flow::ConnectGraph& emptyRef = conn;
    conn = std::move(emptyRef);
    CHECK(conn.world().c_ptr() == nullptr);
    CHECK(conn.entityCount() == 0u);
}

TEST_CASE("FlowConnect: TIN kind Ocean above seaLevel is a valid Ocean terminal") {
    // All elevations > seaLevel (0.0); vertex 7 is declared Ocean by TIN kind
    // with elevation 2.0 (above sea level). [G] 1: TIN Ocean is terminal
    // Ocean regardless of elevation.
    const float heights[8] = {5.0f, 3.0f, 4.0f, 1.5f, 0.5f, 4.0f, 1.0f, 2.0f};
    const auto rt = buildLadderImpl(heights, 7u, NodeKind::Ocean);
    REQUIRE(rt.ok());
    const Tin& tin = rt.value();
    CHECK(tin.vertices[7].kind == NodeKind::Ocean);
    CHECK(tin.vertices[7].baseElevation > 0.0f);
    for (const TinVertex& v : tin.vertices) {
        CHECK(v.baseElevation > 0.0f);
    }

    flow::ConnectGraph conn(tin);
    const auto rg = flow::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(rg.ok());
    FlowGraph g = rg.value();
    CHECK(g.nodes[7].kind == NodeKind::Ocean);
    CHECK(g.nodes[7].elevation == doctest::Approx(2.0f));
    CHECK(g.outEdgesOf(7).empty());
    CHECK(g.oceanHasNoOutgoing());         // B1 route-level / no Ocean outgoing
    CHECK(g.allNonOceanRouted());
    CHECK(g.allReachOcean());              // B2: everything drains to TIN Ocean 7
    CHECK(flow::allNonOceanSingleOut(g));
    CHECK(flow::branchingNodes(g).empty());
    requireTopoValid(g);
    g.accumulate();
    CHECK(flow::massConserved(g));         // B4: sum == |V| = 8
    CHECK(flow::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-5));

    // Negative: all elevations > seaLevel and NO TIN Ocean vertex -> failure.
    const auto rtDry = buildLadderImpl(heights, kNoVertex, NodeKind::Regular);
    REQUIRE(rtDry.ok());
    flow::ConnectGraph dryConn(rtDry.value());
    const auto rDry = flow::buildFlowGraph(rtDry.value(), dryConn, 0.0f);
    CHECK_FALSE(rDry.ok());
    CHECK(rDry.error().find("no Ocean node") != std::string::npos);
}
