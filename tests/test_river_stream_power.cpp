#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W13: M3/M4 Stage 5 RiverNetwork extraction + M5 Stage 6 Stream Power.
//
// The direct "flecs.h" include below is REQUIRED: the offline CMake path
// detects flecs suites by scanning the suite source for a flecs include.
// river/river_network.hpp and erosion/stream_power.hpp are std-only and do
// not include flecs; flecs is used only here to build real W9 CONNECTS
// mixed graphs (Subterranean/Portal) for the mixed-river tests.
#include "flecs.h"

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/erosion/stream_power.hpp"
#include "riftfall/sgm/flow/connect_flow.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/river/river_network.hpp"
#include "riftfall/sgm/runtime/chunk_gen.hpp"
#include "riftfall/sgm/runtime/rbf.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace tin_ns = riftfall::sgm::tin;
namespace river = riftfall::sgm::river;
namespace erosion = riftfall::sgm::erosion;
namespace flow_ns = riftfall::sgm::flow;
namespace bake_ns = riftfall::sgm::bake;
namespace noise = riftfall::sgm::noise;
namespace runtime = riftfall::sgm::runtime;

using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

constexpr double kTol = 1e-6;

// ---------------------------------------------------------------------------
// FlowGraph / Tin / scene helpers
// ---------------------------------------------------------------------------

tin_ns::FlowNode mkN(double lon, double lat, float elev,
                     NodeKind kind = NodeKind::Regular) {
    tin_ns::FlowNode n;
    n.pos.lon = lon;
    n.pos.lat = lat;
    n.pos.z = 0.0;
    n.elevation = elev;
    n.accumulation = 1.0f;
    n.kind = kind;
    return n;
}

using Link = std::tuple<std::uint32_t, std::uint32_t, FlowEdgeKind>;

tin_ns::FlowGraph makeGraph(std::vector<tin_ns::FlowNode> nodes,
                            const std::vector<Link>& links,
                            bool doAccumulate = true) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        nodes[i].id = static_cast<std::uint32_t>(i);
    }
    tin_ns::FlowGraph g;
    g.nodes = std::move(nodes);
    for (const Link& l : links) {
        const std::uint32_t from = std::get<0>(l);
        const std::uint32_t to = std::get<1>(l);
        const FlowEdgeKind kind = std::get<2>(l);
        tin_ns::FlowEdge e;
        e.from = from;
        e.to = to;
        e.kind = kind;
        e.length = static_cast<float>(g.nodes[from].pos.distanceTo(g.nodes[to].pos));
        if (kind == FlowEdgeKind::Subterranean) {
            e.connect_id = 1;
            e.medium_type = 1;
        }
        g.edges.push_back(e);
    }
    g.rebuildAdjacency();
    if (doAccumulate) g.accumulate();
    return g;
}

// Build a face-less Tin that mirrors the FlowGraph nodes (id == index, same
// positions/elevations/kinds). Enough for stream power elevation sync.
tin_ns::Tin makeTin(const tin_ns::FlowGraph& g) {
    std::vector<tin_ns::TinVertex> vs;
    vs.reserve(g.nodes.size());
    for (const tin_ns::FlowNode& n : g.nodes) {
        tin_ns::TinVertex v;
        v.pos = n.pos;
        v.baseElevation = n.elevation;
        v.kind = n.kind;
        vs.push_back(v);
    }
    auto r = tin_ns::Tin::build(std::move(vs), {});
    REQUIRE(r.ok());
    return std::move(r.value());
}

struct StreamScene {
    tin_ns::Tin tin;
    tin_ns::FlowGraph flow;
};

StreamScene makeStreamScene(std::vector<tin_ns::FlowNode> nodes,
                            const std::vector<Link>& links) {
    StreamScene s;
    s.flow = makeGraph(std::move(nodes), links, false);
    s.tin = makeTin(s.flow);
    return s;
}

// Tilted synthetic cylinder (W8 surface-only): 4 rows x 6 columns, h = -lat.
// Rows 2 and 3 (elevation < 0) are Ocean at seaLevel 0.
struct TiltScene {
    tin_ns::Tin tin;
    tin_ns::FlowGraph flow;
};

TiltScene makeTiltScene() {
    TiltScene s;
    auto tr = tin_ns::buildSyntheticCylinderTin(
        4, 6, [](const CylCoord& p) { return -p.lat; });
    REQUIRE(tr.ok());
    s.tin = std::move(tr.value());
    auto fr = tin_ns::buildFlowGraph(s.tin, 0.0f);
    REQUIRE(fr.ok());
    s.flow = std::move(fr.value());
    s.flow.rebuildSlopes();
    return s;
}

tin_ns::TinVertex mkLadderVertex(double lon, double lat, float h, NodeKind kind) {
    tin_ns::TinVertex v;
    v.pos.lon = lon;
    v.pos.lat = lat;
    v.pos.z = 0.0;
    v.baseElevation = h;
    v.kind = kind;
    return v;
}

// W9 ladder TIN (2 rows x 4 columns, 8 vertices, 6 faces). Heights:
// 0=5, 1=3, 2=4, 3=1.5, 4=0.5, 5=4, 6=1, 7=0 (Ocean at seaLevel 0).
core::Result<tin_ns::Tin> buildLadder() {
    const float heights[8] = {5.0f, 3.0f, 4.0f, 1.5f, 0.5f, 4.0f, 1.0f, 0.0f};
    std::vector<tin_ns::TinVertex> vs;
    vs.reserve(8);
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 4; ++c) {
            const std::uint32_t idx = static_cast<std::uint32_t>(r * 4 + c);
            const double lon = 0.5 + 0.6 * static_cast<double>(c);
            const double lat = (r == 0) ? 0.2 : 0.6;
            vs.push_back(mkLadderVertex(lon, lat, heights[idx], NodeKind::Regular));
        }
    }
    std::vector<tin_ns::TinFace> fs;
    for (std::uint32_t c = 0; c < 3; ++c) {
        const std::uint32_t v00 = c;
        const std::uint32_t v01 = c + 1;
        const std::uint32_t v10 = 4 + c;
        const std::uint32_t v11 = 5 + c;
        fs.push_back(tin_ns::TinFace{v00, v01, v11});
        fs.push_back(tin_ns::TinFace{v00, v11, v10});
    }
    return tin_ns::Tin::build(std::move(vs), std::move(fs));
}

struct MixedScene {
    tin_ns::Tin tin;
    tin_ns::FlowGraph flow;
};

// Ladder + optional cave 4 -> 6 (Ponor 4, Spring 6). portal=true makes that
// CONNECTS edge a Portal (medium_type 2) instead of Subterranean (1).
MixedScene makeLadderMixed(bool portal = false) {
    MixedScene s;
    auto tr = buildLadder();
    REQUIRE(tr.ok());
    s.tin = std::move(tr.value());
    flow_ns::ConnectGraph conn(s.tin);
    auto ce = portal ? conn.addPortal(4, 6, 1) : conn.addSubterranean(4, 6, 1);
    REQUIRE(ce.ok());
    auto fr = flow_ns::buildFlowGraph(s.tin, conn, 0.0f);
    REQUIRE(fr.ok());
    s.flow = std::move(fr.value());
    s.flow.accumulate();
    return s;
}

// ---------------------------------------------------------------------------
// River inspection helpers
// ---------------------------------------------------------------------------

using EdgeKey = std::tuple<std::uint32_t, std::uint32_t, std::uint8_t>;

std::uint32_t findNodeByPos(const tin_ns::FlowGraph& g, const CylCoord& p) {
    const double lon = core::wrapLon(p.lon);
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        const CylCoord& q = g.nodes[i].pos;
        double d = q.lon - lon;
        d = std::fmod(d, core::kTwoPi);
        if (d > core::kPi) d -= core::kTwoPi;
        if (d < -core::kPi) d += core::kTwoPi;
        if (std::abs(d) < 1e-9 && std::abs(q.lat - p.lat) < 1e-9) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return std::numeric_limits<std::uint32_t>::max();
}

std::vector<EdgeKey> coveredEdgeKeys(const river::RiverNetwork& net,
                                     const tin_ns::FlowGraph& g) {
    std::vector<EdgeKey> out;
    for (const river::RiverReach& r : net.reaches) {
        REQUIRE(r.polyline.size() >= 2);
        for (std::size_t k = 1; k < r.polyline.size(); ++k) {
            const std::uint32_t u = findNodeByPos(g, r.polyline[k - 1]);
            const std::uint32_t v = findNodeByPos(g, r.polyline[k]);
            REQUIRE(u != std::numeric_limits<std::uint32_t>::max());
            REQUIRE(v != std::numeric_limits<std::uint32_t>::max());
            out.emplace_back(u, v, static_cast<std::uint8_t>(r.kind));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<EdgeKey> channelEdgeKeys(const tin_ns::FlowGraph& g, float aCrit,
                                     bool includeSub = true) {
    std::vector<EdgeKey> out;
    for (const tin_ns::FlowEdge& e : g.edges) {
        if (!includeSub && e.kind == FlowEdgeKind::Subterranean) continue;
        if (g.nodes[e.from].kind == NodeKind::Ocean) continue;
        if (g.nodes[e.from].accumulation > aCrit) {
            out.emplace_back(e.from, e.to, static_cast<std::uint8_t>(e.kind));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

const river::RiverReach* findReach(const river::RiverNetwork& net,
                                   std::uint32_t up, std::uint32_t down,
                                   FlowEdgeKind kind = FlowEdgeKind::Surface) {
    for (const river::RiverReach& r : net.reaches) {
        if (r.upstream == up && r.downstream == down && r.kind == kind) return &r;
    }
    return nullptr;
}

bool sameNetwork(const river::RiverNetwork& a, const river::RiverNetwork& b) {
    if (a.reaches.size() != b.reaches.size()) return false;
    for (std::size_t i = 0; i < a.reaches.size(); ++i) {
        const river::RiverReach& x = a.reaches[i];
        const river::RiverReach& y = b.reaches[i];
        if (x.upstream != y.upstream || x.downstream != y.downstream ||
            x.strahler != y.strahler || x.kind != y.kind) {
            return false;
        }
        if (x.polyline.size() != y.polyline.size()) return false;
        for (std::size_t k = 0; k < x.polyline.size(); ++k) {
            if (x.polyline[k].lon != y.polyline[k].lon ||
                x.polyline[k].lat != y.polyline[k].lat ||
                x.polyline[k].z != y.polyline[k].z) {
                return false;
            }
        }
    }
    return true;
}

bool isCanonicalLon(double lon) {
    return std::isfinite(lon) && lon >= 0.0 && lon < core::kTwoPi;
}

bool passesB6(const river::RiverReach& r) {
    for (std::size_t k = 1; k < r.polyline.size(); ++k) {
        if (!(std::abs(r.polyline[k].lon - r.polyline[k - 1].lon) < core::kPi)) {
            return false;
        }
    }
    return true;
}

// Manual Y-tree graph used by several river tests:
//   0 -> 2, 1 -> 2, 2 -> 4, 3 -> 4, 4 -> 5, 5 -> 6(Ocean)
//   accum: 0:1, 1:1, 2:3, 3:1, 4:5, 5:6, 6:7
tin_ns::FlowGraph makeYTree() {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.10, 0.20, 10.0f),  // 0
        mkN(0.50, 0.10, 9.0f),   // 1
        mkN(0.30, 0.15, 7.0f),   // 2
        mkN(0.70, 0.20, 8.0f),   // 3
        mkN(0.40, 0.10, 6.0f),   // 4
        mkN(0.35, 0.05, 4.0f),   // 5
        mkN(0.35, -0.10, 0.0f, NodeKind::Ocean),  // 6
    };
    std::vector<Link> links = {
        {0, 2, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
        {2, 4, FlowEdgeKind::Surface}, {3, 4, FlowEdgeKind::Surface},
        {4, 5, FlowEdgeKind::Surface}, {5, 6, FlowEdgeKind::Surface},
    };
    return makeGraph(std::move(nodes), links);
}

// ---------------------------------------------------------------------------
// Stream power manual expected step (independent re-implementation)
// ---------------------------------------------------------------------------

std::vector<float> manualStreamPowerStep(const tin_ns::FlowGraph& initial,
                                         const erosion::StreamPowerParams& p) {
    tin_ns::FlowGraph g = initial;
    g.rebuildSlopes();
    const auto topo = g.topoSort();
    REQUIRE(topo.ok());
    g.accumulate();
    std::vector<float> expected(g.nodes.size(), 0.0f);
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        const tin_ns::FlowNode& n = g.nodes[i];
        if (n.kind == NodeKind::Ocean) {
            expected[i] = n.elevation;
            continue;
        }
        float sSum = 0.0f;
        float wSum = 0.0f;
        for (std::uint32_t ei : g.outEdgesOf(static_cast<std::uint32_t>(i))) {
            const tin_ns::FlowEdge& e = g.edges[ei];
            const float w = (e.kind == FlowEdgeKind::Surface) ? 1.0f : 0.5f;
            sSum += e.slope * w;
            wSum += w;
        }
        float s = sSum / std::max(wSum, 1e-6f);
        s = std::max(0.0f, s);
        const float K = (n.kind == NodeKind::Regular || n.kind == NodeKind::Spring)
                            ? p.K_surface
                            : p.K_subterranean;
        const float U = (n.kind == NodeKind::Regular) ? p.U_surface : p.U_subterranean;
        const float A = std::max(0.0f, n.accumulation);
        const float ero = K * std::pow(A, p.m) * std::pow(s, p.n);
        expected[i] = n.elevation + p.dt * (U - ero);
    }
    return expected;
}

// ===========================================================================
// RiverNetwork extraction (§5 Stage 5)
// ===========================================================================

TEST_CASE("river: channel threshold is strict (> aCrit) on from-node accumulation") {
    // Chain 0 -> 1 -> 2(Ocean): accum 0:1, 1:2, 2:3. Edge 1->2 leaves node 1
    // whose accumulation is exactly 2.0.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.1, 0.0, 10.0f), mkN(0.2, 0.0, 5.0f),
        mkN(0.3, 0.0, 0.0f, NodeKind::Ocean),
    };
    std::vector<Link> links = {
        {0, 1, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
    };
    const tin_ns::FlowGraph g = makeGraph(nodes, links);
    CHECK(g.nodes[1].accumulation == doctest::Approx(2.0f));

    auto atBoundary = river::extractRiverNetwork(g, 2.0f);
    REQUIRE(atBoundary.ok());
    CHECK(atBoundary.value().reaches.empty());  // 2.0 > 2.0 is false

    auto below = river::extractRiverNetwork(g, 1.999f);
    REQUIRE(below.ok());
    REQUIRE(below.value().reaches.size() == 1u);
    CHECK(below.value().reaches[0].upstream == 1u);
    CHECK(below.value().reaches[0].downstream == 2u);
    CHECK(below.value().totalPolylinePoints() == 2u);
    CHECK(coveredEdgeKeys(below.value(), g) == channelEdgeKeys(g, 1.999f));
}

TEST_CASE("river: Y-tree extraction - reaches, Strahler 1+1->2, 1 into 2 stays 2") {
    const tin_ns::FlowGraph g = makeYTree();
    CHECK(g.nodes[2].accumulation == doctest::Approx(3.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(5.0f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(6.0f));
    CHECK(g.nodes[6].accumulation == doctest::Approx(7.0f));

    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    const river::RiverNetwork& net = res.value();
    REQUIRE(net.reaches.size() == 5u);
    CHECK(coveredEdgeKeys(net, g) == channelEdgeKeys(g, 0.5f));
    CHECK(net.totalPolylinePoints() == 11u);  // 2+2+2+2+3 (6 edges + 5 reaches)

    // Deterministic order: sorted by topo rank of upstream.
    const std::uint32_t expectedUp[5] = {0u, 1u, 2u, 3u, 4u};
    for (std::size_t i = 0; i < 5u; ++i) {
        CHECK(net.reaches[i].upstream == expectedUp[i]);
    }

    // Sources: order 1, from leaf to confluence 2.
    const river::RiverReach* r02 = findReach(net, 0, 2);
    REQUIRE(r02 != nullptr);
    CHECK(r02->strahler == 1);
    CHECK(r02->kind == FlowEdgeKind::Surface);
    CHECK(r02->polyline.size() == 2u);
    CHECK(r02->polyline.front().lon == doctest::Approx(0.10).epsilon(kTol));
    CHECK(r02->polyline.front().lat == doctest::Approx(0.20).epsilon(kTol));
    CHECK(r02->polyline.back().lon == doctest::Approx(0.30).epsilon(kTol));
    CHECK(r02->polyline.back().lat == doctest::Approx(0.15).epsilon(kTol));

    const river::RiverReach* r12 = findReach(net, 1, 2);
    REQUIRE(r12 != nullptr);
    CHECK(r12->strahler == 1);
    CHECK(r12->polyline.size() == 2u);

    // 1 + 1 -> 2 at node 2; edge 2->4 starts a new reach with order 2.
    const river::RiverReach* r24 = findReach(net, 2, 4);
    REQUIRE(r24 != nullptr);
    CHECK(r24->strahler == 2);
    CHECK(r24->polyline.size() == 2u);

    // 1 (node 3) flows into 2 (node 2): order stays 2 at node 4.
    const river::RiverReach* r34 = findReach(net, 3, 4);
    REQUIRE(r34 != nullptr);
    CHECK(r34->strahler == 1);

    // Trunk continues 4->5->6 through the single-channel link (order 2).
    const river::RiverReach* r46 = findReach(net, 4, 6);
    REQUIRE(r46 != nullptr);
    CHECK(r46->strahler == 2);
    CHECK(r46->kind == FlowEdgeKind::Surface);
    REQUIRE(r46->polyline.size() == 3u);
    CHECK(r46->polyline[1].lon == doctest::Approx(0.35).epsilon(kTol));
    CHECK(r46->polyline[1].lat == doctest::Approx(0.05).epsilon(kTol));
    // Reach ends at Ocean with the Ocean node as last point.
    CHECK(r46->polyline[2].lon == doctest::Approx(0.35).epsilon(kTol));
    CHECK(r46->polyline[2].lat == doctest::Approx(-0.10).epsilon(kTol));
}

TEST_CASE("river: threshold behavior - higher aCrit empties, lower gives >= reaches") {
    const tin_ns::FlowGraph g = makeYTree();
    auto low = river::extractRiverNetwork(g, 0.5f);
    auto mid = river::extractRiverNetwork(g, 1.5f);
    auto high = river::extractRiverNetwork(g, 1000.0f);
    REQUIRE(low.ok());
    REQUIRE(mid.ok());
    REQUIRE(high.ok());

    CHECK(low.value().reaches.size() == 5u);
    // aCrit 1.5: only nodes 2 (acc 3), 4 (5), 5 (6) emit channels.
    REQUIRE(mid.value().reaches.size() == 1u);
    CHECK(mid.value().reaches[0].upstream == 2u);
    CHECK(mid.value().reaches[0].downstream == 6u);
    CHECK(mid.value().reaches[0].strahler == 1);
    REQUIRE(mid.value().reaches[0].polyline.size() == 4u);
    CHECK(coveredEdgeKeys(mid.value(), g) == channelEdgeKeys(g, 1.5f));
    CHECK(low.value().reaches.size() >= mid.value().reaches.size());
    CHECK(mid.value().reaches.size() >= high.value().reaches.size());
    CHECK(high.value().reaches.empty());
    CHECK(high.value().totalPolylinePoints() == 0u);
    CHECK(high.value().maxStrahler() == 0);

    // Default options overload (aCrit = 32): empty on this tiny tree.
    auto def = river::extractRiverNetwork(g, river::RiverExtractOptions{});
    REQUIRE(def.ok());
    CHECK(def.value().reaches.empty());
}

TEST_CASE("river: validation - aCrit negative / NaN / Inf -> failure") {
    const tin_ns::FlowGraph g = makeYTree();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    auto rNeg = river::extractRiverNetwork(g, -0.001f);
    CHECK_FALSE(rNeg.ok());
    auto rNan = river::extractRiverNetwork(g, nan);
    CHECK_FALSE(rNan.ok());
    auto rPosInf = river::extractRiverNetwork(g, inf);
    CHECK_FALSE(rPosInf.ok());
    auto rNegInf = river::extractRiverNetwork(g, -inf);
    CHECK_FALSE(rNegInf.ok());
    // Zero is valid (every non-Ocean node has accumulation >= 1 normally).
    auto rZero = river::extractRiverNetwork(g, 0.0f);
    CHECK(rZero.ok());
}

TEST_CASE("river: empty graph -> empty network ok") {
    tin_ns::FlowGraph empty;
    auto r = river::extractRiverNetwork(empty, 1.0f);
    REQUIRE(r.ok());
    CHECK(r.value().reaches.empty());
    CHECK(r.value().countOfKind(FlowEdgeKind::Surface) == 0u);
    CHECK(r.value().totalPolylinePoints() == 0u);
    CHECK(r.value().maxStrahler() == 0);
    auto r2 = river::RiverNetwork::extractFromFlowGraph(empty, river::RiverExtractOptions{});
    REQUIRE(r2.ok());
    CHECK(r2.value().reaches.empty());
}

TEST_CASE("river: cycle graph -> failure") {
    std::vector<tin_ns::FlowNode> nodes = {mkN(0.1, 0.0, 10.0f), mkN(0.2, 0.0, 5.0f)};
    std::vector<Link> links = {{0, 1, FlowEdgeKind::Surface}, {1, 0, FlowEdgeKind::Surface}};
    const tin_ns::FlowGraph g = makeGraph(nodes, links, false);
    auto r = river::extractRiverNetwork(g, 0.0f);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().find("cycle") != std::string::npos);
}

TEST_CASE("river: invalid edge endpoints -> failure") {
    std::vector<tin_ns::FlowNode> nodes = {mkN(0.1, 0.0, 10.0f),
                                           mkN(0.2, 0.0, 5.0f, NodeKind::Ocean)};
    tin_ns::FlowGraph g = makeGraph(nodes, {{0, 1, FlowEdgeKind::Surface}}, false);
    g.edges[0].to = 99u;
    auto r = river::extractRiverNetwork(g, 0.0f);
    CHECK_FALSE(r.ok());
    CHECK(r.error().find("out of range") != std::string::npos);

    tin_ns::FlowGraph g2 = makeGraph(nodes, {{0, 1, FlowEdgeKind::Surface}}, false);
    g2.edges[0].from = 42u;
    auto r2 = river::extractRiverNetwork(g2, 0.0f);
    CHECK_FALSE(r2.ok());

    // Non-empty edges with zero nodes also fail endpoint validation.
    tin_ns::FlowGraph g3;
    tin_ns::FlowEdge e;
    e.from = 0;
    e.to = 1;
    g3.edges.push_back(e);
    auto r3 = river::extractRiverNetwork(g3, 0.0f);
    CHECK_FALSE(r3.ok());
}

TEST_CASE("river: node id != index and non-finite node fields -> failure") {
    const tin_ns::FlowGraph base = makeYTree();
    {
        tin_ns::FlowGraph g = base;
        g.nodes[3].id = 77u;
        auto r = river::extractRiverNetwork(g, 0.5f);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("id") != std::string::npos);
    }
    {
        tin_ns::FlowGraph g = base;
        g.nodes[1].pos.lon = std::numeric_limits<double>::quiet_NaN();
        auto r = river::extractRiverNetwork(g, 0.5f);
        CHECK_FALSE(r.ok());
    }
    {
        tin_ns::FlowGraph g = base;
        g.nodes[2].accumulation = std::numeric_limits<float>::infinity();
        auto r = river::extractRiverNetwork(g, 0.5f);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("accumulation") != std::string::npos);
    }
    {
        tin_ns::FlowGraph g = base;
        g.nodes[4].pos.lat = std::numeric_limits<double>::infinity();
        auto r = river::extractRiverNetwork(g, 0.5f);
        CHECK_FALSE(r.ok());
    }
}

TEST_CASE("river: seam unwrap - negative continuation across the seam (B6)") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.10, 0.20, 10.0f),  // canonical start
        mkN(6.20, 0.25, 8.0f),   // just before 2*pi -> continues negative
        mkN(0.05, 0.30, 5.0f),
        mkN(0.20, 0.35, 0.0f, NodeKind::Ocean),
    };
    const tin_ns::FlowGraph g = makeGraph(
        nodes, {{0, 1, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
                {2, 3, FlowEdgeKind::Surface}});
    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    REQUIRE(res.value().reaches.size() == 1u);
    const river::RiverReach& r = res.value().reaches[0];
    CHECK(r.upstream == 0u);
    CHECK(r.downstream == 3u);
    REQUIRE(r.polyline.size() == 4u);
    CHECK(isCanonicalLon(r.polyline[0].lon));
    CHECK(r.polyline[0].lon == doctest::Approx(0.10).epsilon(kTol));
    CHECK(r.polyline[1].lon == doctest::Approx(6.20 - core::kTwoPi).epsilon(kTol));
    CHECK(r.polyline[1].lon < 0.0);  // universal cover goes negative
    CHECK(r.polyline[2].lon == doctest::Approx(0.05).epsilon(kTol));
    CHECK(r.polyline[3].lon == doctest::Approx(0.20).epsilon(kTol));
    CHECK(passesB6(r));
    // Wrapped lon matches the original node positions.
    for (std::size_t k = 0; k < r.polyline.size(); ++k) {
        CHECK(core::wrapLon(r.polyline[k].lon) ==
              doctest::Approx(g.nodes[k].pos.lon).epsilon(kTol));
    }
    CHECK(r.polyline[2].lat == doctest::Approx(0.30).epsilon(kTol));
    CHECK(r.polyline[3].lat == doctest::Approx(0.35).epsilon(kTol));
}

TEST_CASE("river: seam unwrap - positive continuation above 2*pi (B6)") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(6.20, 0.00, 10.0f),  // canonical start (near 2*pi)
        mkN(0.05, 0.05, 8.0f),   // continues above 2*pi
        mkN(6.15, 0.10, 5.0f),
        mkN(0.20, 0.15, 0.0f, NodeKind::Ocean),
    };
    const tin_ns::FlowGraph g = makeGraph(
        nodes, {{0, 1, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
                {2, 3, FlowEdgeKind::Surface}});
    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    REQUIRE(res.value().reaches.size() == 1u);
    const river::RiverReach& r = res.value().reaches[0];
    REQUIRE(r.polyline.size() == 4u);
    CHECK(isCanonicalLon(r.polyline[0].lon));
    CHECK(r.polyline[0].lon == doctest::Approx(6.20).epsilon(kTol));
    CHECK(r.polyline[1].lon == doctest::Approx(0.05 + core::kTwoPi).epsilon(kTol));
    CHECK(r.polyline[1].lon > core::kTwoPi);
    CHECK(r.polyline[2].lon == doctest::Approx(6.15).epsilon(kTol));
    CHECK(r.polyline[3].lon == doctest::Approx(0.20 + core::kTwoPi).epsilon(kTol));
    CHECK(passesB6(r));
    CHECK(core::wrapLon(r.polyline[1].lon) == doctest::Approx(0.05).epsilon(kTol));
    CHECK(core::wrapLon(r.polyline[3].lon) == doctest::Approx(0.20).epsilon(kTol));
}

TEST_CASE("river: antipodal segment |dlon| == pi fails B6 instead of guessing") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 10.0f),
        mkN(core::kPi, 0.0, 0.0f, NodeKind::Ocean),
    };
    const tin_ns::FlowGraph g = makeGraph(nodes, {{0, 1, FlowEdgeKind::Surface}});
    auto r = river::extractRiverNetwork(g, 0.5f);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().find("B6") != std::string::npos);
}

TEST_CASE("river: Strahler 2+2 -> 3 at a second-level confluence") {
    // 0->2, 1->2 (order 2), 3->5, 4->5 (order 2), 2->6, 5->6 (order 3), 6->7 Ocean.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.1, 0.3, 12.0f),   // 0
        mkN(0.4, 0.3, 11.0f),   // 1
        mkN(0.25, 0.2, 9.0f),   // 2
        mkN(0.8, 0.3, 12.0f),   // 3
        mkN(1.1, 0.3, 11.0f),   // 4
        mkN(0.95, 0.2, 9.0f),   // 5
        mkN(0.6, 0.1, 6.0f),    // 6
        mkN(0.6, -0.1, 0.0f, NodeKind::Ocean),  // 7
    };
    std::vector<Link> links = {
        {0, 2, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
        {3, 5, FlowEdgeKind::Surface}, {4, 5, FlowEdgeKind::Surface},
        {2, 6, FlowEdgeKind::Surface}, {5, 6, FlowEdgeKind::Surface},
        {6, 7, FlowEdgeKind::Surface},
    };
    const tin_ns::FlowGraph g = makeGraph(std::move(nodes), links);
    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    // Every edge is channel: sources 0,1,3,4 -> order 1; 2 and 5 -> order 2;
    // 6 sees two order-2 branches -> order 3; 6->7 edge has order 3.
    const river::RiverReach* r67 = findReach(res.value(), 6, 7);
    REQUIRE(r67 != nullptr);
    CHECK(r67->strahler == 3);
    CHECK(r67->polyline.size() == 2u);
    const river::RiverReach* r26 = findReach(res.value(), 2, 6);
    REQUIRE(r26 != nullptr);
    CHECK(r26->strahler == 2);
    const river::RiverReach* r56 = findReach(res.value(), 5, 6);
    REQUIRE(r56 != nullptr);
    CHECK(r56->strahler == 2);
    CHECK(findReach(res.value(), 0, 2)->strahler == 1);
    CHECK(findReach(res.value(), 3, 5)->strahler == 1);
    CHECK(res.value().maxStrahler() == 3);
    CHECK(res.value().countOfKind(FlowEdgeKind::Surface) == res.value().reaches.size());
    CHECK(coveredEdgeKeys(res.value(), g) == channelEdgeKeys(g, 0.5f));
}

TEST_CASE("river: Ocean nodes are never channel sources") {
    // Hand-built invalid graph with an outgoing edge from an Ocean node:
    // Ocean has huge accumulation but must be ignored as a reach source.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.1, 0.0, 0.0f, NodeKind::Ocean),
        mkN(0.2, 0.0, -1.0f, NodeKind::Ocean),
    };
    const tin_ns::FlowGraph g =
        makeGraph(nodes, {{0, 1, FlowEdgeKind::Surface}}, false);
    auto r = river::extractRiverNetwork(g, 0.0f);
    REQUIRE(r.ok());
    CHECK(r.value().reaches.empty());
}

TEST_CASE("river: mixed W9 Surface->Ponor->Sub->Spring->Surface->Ocean (aCrit 0.5)") {
    MixedScene s = makeLadderMixed(false);
    const tin_ns::FlowGraph& g = s.flow;
    CHECK(g.nodes[4].kind == NodeKind::Ponor);
    CHECK(g.nodes[6].kind == NodeKind::Spring);
    CHECK(g.nodes[7].kind == NodeKind::Ocean);
    CHECK(g.nodes[4].accumulation == doctest::Approx(3.0f));
    CHECK(g.nodes[6].accumulation == doctest::Approx(5.0f));
    CHECK(g.nodes[7].accumulation == doctest::Approx(8.0f));

    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    const river::RiverNetwork& net = res.value();
    CHECK(net.reaches.size() == 7u);
    CHECK(net.countOfKind(FlowEdgeKind::Surface) == 6u);
    CHECK(net.countOfKind(FlowEdgeKind::Subterranean) == 1u);
    CHECK(coveredEdgeKeys(net, g) == channelEdgeKeys(g, 0.5f));

    // Mixed path Surface 0->Ponor(4) -> Sub 4->6 -> Spring(6) -> Surface 6->7 -> Ocean.
    const river::RiverReach* r04 = findReach(net, 0, 4, FlowEdgeKind::Surface);
    REQUIRE(r04 != nullptr);
    CHECK(r04->strahler == 1);
    const river::RiverReach* r46 = findReach(net, 4, 6, FlowEdgeKind::Subterranean);
    REQUIRE(r46 != nullptr);
    CHECK(r46->strahler == 2);  // order 2 carries through the Ponor into the cave
    CHECK(r46->polyline.size() == 2u);
    const river::RiverReach* r67 = findReach(net, 6, 7, FlowEdgeKind::Surface);
    REQUIRE(r67 != nullptr);
    CHECK(r67->strahler == 2);  // Spring -> Surface continues the order 2
    CHECK(r67->polyline.size() == 2u);
    const river::RiverReach* r16 = findReach(net, 1, 6, FlowEdgeKind::Surface);
    REQUIRE(r16 != nullptr);
    CHECK(r16->strahler == 1);
    CHECK(findReach(net, 2, 7, FlowEdgeKind::Surface)->strahler == 1);
    CHECK(findReach(net, 3, 7, FlowEdgeKind::Surface)->strahler == 1);
    CHECK(findReach(net, 5, 4, FlowEdgeKind::Surface)->strahler == 1);
    CHECK(net.maxStrahler() == 2);
    CHECK(net.totalPolylinePoints() == 14u);  // 7 edges + 7 reaches

    // Every polyline is B6-continuous and starts at a canonical lon.
    for (const river::RiverReach& r : net.reaches) {
        CHECK(passesB6(r));
        CHECK(isCanonicalLon(r.polyline.front().lon));
    }
}

TEST_CASE("river: mixed W9 aCrit 1.5 splits at kind change, Strahler restarts on channel subgraph") {
    MixedScene s = makeLadderMixed(false);
    const tin_ns::FlowGraph& g = s.flow;
    auto res = river::extractRiverNetwork(g, 1.5f);
    REQUIRE(res.ok());
    const river::RiverNetwork& net = res.value();
    // Channel edges: 4->6 (Sub, acc(4)=3) and 6->7 (Surface, acc(6)=5).
    REQUIRE(net.reaches.size() == 2u);
    CHECK(coveredEdgeKeys(net, g) == channelEdgeKeys(g, 1.5f));
    CHECK(net.reaches[0].upstream == 4u);  // topo rank 4 before 6
    CHECK(net.reaches[0].downstream == 6u);
    CHECK(net.reaches[0].kind == FlowEdgeKind::Subterranean);
    CHECK(net.reaches[0].strahler == 1);
    CHECK(net.reaches[1].upstream == 6u);
    CHECK(net.reaches[1].downstream == 7u);
    CHECK(net.reaches[1].kind == FlowEdgeKind::Surface);
    CHECK(net.reaches[1].strahler == 1);
    CHECK(net.reaches[0].polyline.size() == 2u);
    CHECK(net.reaches[1].polyline.size() == 2u);

    // includeSubterranean=false keeps only the surface channel.
    auto surfOnly = river::extractRiverNetwork(g, river::RiverExtractOptions{1.5f, false});
    REQUIRE(surfOnly.ok());
    REQUIRE(surfOnly.value().reaches.size() == 1u);
    CHECK(surfOnly.value().reaches[0].upstream == 6u);
    CHECK(surfOnly.value().reaches[0].downstream == 7u);
    CHECK(surfOnly.value().reaches[0].kind == FlowEdgeKind::Surface);
    CHECK(coveredEdgeKeys(surfOnly.value(), g) == channelEdgeKeys(g, 1.5f, false));
}

TEST_CASE("river: Portal CONNECTS edge is extracted as Subterranean kind") {
    MixedScene s = makeLadderMixed(true);
    const tin_ns::FlowGraph& g = s.flow;
    bool sawPortalEdge = false;
    for (const tin_ns::FlowEdge& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) {
            CHECK(e.medium_type == 2u);
            sawPortalEdge = true;
        }
    }
    CHECK(sawPortalEdge);
    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    const river::RiverReach* r46 =
        findReach(res.value(), 4, 6, FlowEdgeKind::Subterranean);
    REQUIRE(r46 != nullptr);
    CHECK(r46->strahler == 2);
    CHECK(static_cast<std::uint8_t>(r46->kind) == 1u);
    CHECK(res.value().countOfKind(FlowEdgeKind::Subterranean) == 1u);
    CHECK(coveredEdgeKeys(res.value(), g) == channelEdgeKeys(g, 0.5f));
}

TEST_CASE("river: branching out-degree 2 (surface + sub) covers all channel edges once") {
    // 0 -> 1; 1 branches into 1->2 (Surface) and 1->3 (Subterranean);
    // 2 -> 4 Ocean, 3 -> 5 Ocean.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 10.0f),   // 0
        mkN(0.2, 0.0, 8.0f),    // 1 branch node
        mkN(0.4, 0.0, 6.0f),    // 2
        mkN(0.4, 0.2, 5.0f),    // 3
        mkN(0.6, 0.0, 0.0f, NodeKind::Ocean),  // 4
        mkN(0.6, 0.2, 0.0f, NodeKind::Ocean),  // 5
    };
    std::vector<Link> links = {
        {0, 1, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
        {1, 3, FlowEdgeKind::Subterranean}, {2, 4, FlowEdgeKind::Surface},
        {3, 5, FlowEdgeKind::Subterranean},
    };
    const tin_ns::FlowGraph g = makeGraph(std::move(nodes), links);
    // Variant C split: 0->1 gives 1 acc 2; node 1 (out-degree 2) splits 2
    // equally (1 each) into 2 and 3 -> downstream accum is smaller than the
    // old duplication values (old: 2=3, 3=3, 4=4, 5=4).
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(2.0f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(2.0f));
    CHECK(g.nodes[3].accumulation == doctest::Approx(2.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(3.0f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(3.0f));
    CHECK(flow_ns::oceanAccumulationSum(g) == doctest::Approx(6.0).epsilon(1e-5));
    CHECK(flow_ns::massConserved(g));

    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    const river::RiverNetwork& net = res.value();
    // 0->1 ends at branch node 1; two branch reaches start at 1.
    REQUIRE(net.reaches.size() == 3u);
    CHECK(coveredEdgeKeys(net, g) == channelEdgeKeys(g, 0.5f));
    CHECK(net.totalPolylinePoints() == 3u + 3u + 2u);  // [0,1], [1,2,4], [1,3,5]

    const river::RiverReach* r01 = findReach(net, 0, 1, FlowEdgeKind::Surface);
    REQUIRE(r01 != nullptr);
    CHECK(r01->strahler == 1);
    CHECK(r01->polyline.size() == 2u);

    const river::RiverReach* r14 = findReach(net, 1, 4, FlowEdgeKind::Surface);
    REQUIRE(r14 != nullptr);
    CHECK(r14->strahler == 1);
    CHECK(r14->polyline.size() == 3u);

    const river::RiverReach* r15 = findReach(net, 1, 5, FlowEdgeKind::Subterranean);
    REQUIRE(r15 != nullptr);
    CHECK(r15->strahler == 1);
    CHECK(r15->polyline.size() == 3u);
    CHECK(static_cast<std::uint8_t>(r15->kind) == 1u);

    // No duplicate (from,to,kind) key in the covered edge multiset.
    const std::vector<EdgeKey> cov = coveredEdgeKeys(net, g);
    for (std::size_t i = 1; i < cov.size(); ++i) {
        CHECK(cov[i] != cov[i - 1]);
    }

    // With split accumulation the branch nodes have acc 2 (< 2.5), so aCrit
    // 2.5 yields no channel edges (old duplication had 3 and would not).
    auto high = river::extractRiverNetwork(g, 2.5f);
    REQUIRE(high.ok());
    CHECK(high.value().reaches.empty());
}

TEST_CASE("river: W9 ladder branching cave entrance (surface + Subterranean) coverage") {
    // Add a second cave from node 1 to Ocean 7: node 1 now has out-degree 2
    // (surface 1->6 and Subterranean 1->7).
    auto tr = buildLadder();
    REQUIRE(tr.ok());
    tin_ns::Tin tin = std::move(tr.value());
    flow_ns::ConnectGraph conn(tin);
    REQUIRE(conn.addSubterranean(4, 6, 1).ok());
    REQUIRE(conn.addSubterranean(1, 7, 1).ok());
    auto fr = flow_ns::buildFlowGraph(tin, conn, 0.0f);
    REQUIRE(fr.ok());
    tin_ns::FlowGraph g = std::move(fr.value());
    g.accumulate();
    CHECK(g.nodes[1].kind == NodeKind::Regular);
    std::size_t out1 = 0;
    for (const tin_ns::FlowEdge& e : g.edges) {
        if (e.from == 1u) ++out1;
    }
    CHECK(out1 == 2u);

    // Variant C split (node 1 out-degree 2: surface 1->6 + sub 1->7):
    //   0:1, 1:1, 2:1, 3:1, 5:1,
    //   4 = 1 + 1(0) + 1(5) = 3 (Ponor -> sole sub out 4->6),
    //   6 = 1 + 0.5(1) + 3(4) = 4.5,
    //   7(Ocean) = 1 + 1(2) + 1(3) + 0.5(1) + 4.5(6) = 8.0 == |V|.
    CHECK(g.nodes[0].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[1].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[2].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[3].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[4].accumulation == doctest::Approx(3.0f));
    CHECK(g.nodes[5].accumulation == doctest::Approx(1.0f));
    CHECK(g.nodes[6].accumulation == doctest::Approx(4.5f));
    CHECK(g.nodes[7].accumulation == doctest::Approx(8.0f));
    CHECK(flow_ns::oceanAccumulationSum(g) == doctest::Approx(8.0).epsilon(1e-5));
    CHECK(flow_ns::massConserved(g));

    auto res = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(res.ok());
    CHECK(coveredEdgeKeys(res.value(), g) == channelEdgeKeys(g, 0.5f));
    // Both out-edges of node 1 are covered by reaches starting at node 1.
    const river::RiverReach* r16 = findReach(res.value(), 1, 6, FlowEdgeKind::Surface);
    REQUIRE(r16 != nullptr);
    const river::RiverReach* r17 =
        findReach(res.value(), 1, 7, FlowEdgeKind::Subterranean);
    REQUIRE(r17 != nullptr);
    CHECK(r16->strahler == 1);
    CHECK(r17->strahler == 1);
    // No duplicate coverage of the branching edges.
    std::size_t count17 = 0;
    for (const EdgeKey& k : coveredEdgeKeys(res.value(), g)) {
        if (std::get<0>(k) == 1u && std::get<1>(k) == 7u) ++count17;
    }
    CHECK(count17 == 1u);

    // Split makes downstream accum smaller (old duplication gave node 6 = 5):
    // at aCrit 4.6 no non-Ocean node exceeds the threshold -> empty network.
    auto high = river::extractRiverNetwork(g, 4.6f);
    REQUIRE(high.ok());
    CHECK(high.value().reaches.empty());
}

TEST_CASE("river: extraction is deterministic 2x (bitwise identical networks)") {
    MixedScene s = makeLadderMixed(false);
    auto a = river::extractRiverNetwork(s.flow, 0.5f);
    auto b = river::extractRiverNetwork(s.flow, 0.5f);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(sameNetwork(a.value(), b.value()));
    CHECK(a.value().reaches.size() == b.value().reaches.size());

    const tin_ns::FlowGraph y = makeYTree();
    auto ya = river::extractRiverNetwork(y, 0.5f);
    auto yb = river::RiverNetwork::extractFromFlowGraph(y, 0.5f);
    REQUIRE(ya.ok());
    REQUIRE(yb.ok());
    CHECK(sameNetwork(ya.value(), yb.value()));
}

// ===========================================================================
// RiverNetwork -> W11 bake -> W12 runtime integration
// ===========================================================================

// Minimal parse hook for the perlin-only integration plan (C1 YAML adapter
// is out of P0 scope; the hook populates PerlinParams so the evaluator can be
// created by RuntimeChunkGen::create).
core::Result<noise::ParamsPtr> integrationPerlinParse(const noise::NoisePlugin& plugin,
                                                      const noise::ParamValue& raw) {
    using Res = core::Result<noise::ParamsPtr>;
    if (plugin.id() != "perlin") {
        return Res::failure("integration parse hook: only perlin is supported");
    }
    auto p = std::make_unique<noise::PerlinParams>();
    auto num = [&raw](const char* key, double def) {
        const noise::ParamValue* v = raw.find(key);
        return (v != nullptr && v->is_number()) ? v->as_number() : def;
    };
    p->frequency = num("frequency", p->frequency);
    p->octaves = static_cast<int>(num("octaves", p->octaves));
    p->lacunarity = num("lacunarity", p->lacunarity);
    p->gain = num("gain", p->gain);
    return Res::success(std::move(p));
}

noise::MapConfig makeIntegrationPlanConfig(const std::string& mapId) {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = mapId;
    noise::NoiseTypeSpec t;
    t.name = "perlin_base";
    t.plugin = "perlin";
    t.params = noise::ParamValue::map(
        {{"frequency", noise::ParamValue::number(2.0)},
         {"octaves", noise::ParamValue::number(2.0)}});
    cfg.noise_types.push_back(t);
    noise::NoiseLayerSpec layer;
    layer.id = "base_layer";
    layer.type = "perlin_base";
    layer.stage = core::Stage::Bake;
    layer.apply.mode = noise::ApplyMode::Set;
    layer.apply.weight = 1.0;
    cfg.layers.push_back(layer);
    return cfg;
}

TEST_CASE("river: integration - extracted reaches -> AotBake -> bakeToArena -> RuntimeChunkGen") {
    MixedScene s = makeLadderMixed(false);
    tin_ns::FlowGraph g = s.flow;
    auto netRes = river::extractRiverNetwork(g, 0.5f);
    REQUIRE(netRes.ok());
    const river::RiverNetwork& net = netRes.value();
    REQUIRE(net.reaches.size() == 7u);
    CHECK(net.countOfKind(FlowEdgeKind::Subterranean) == 1u);

    // Convert to bake::RiverReachInput (kind u8 code 0 Surface / 1 Subterranean).
    std::vector<bake_ns::RiverReachInput> inputs;
    for (const river::RiverReach& r : net.reaches) {
        bake_ns::RiverReachInput in;
        in.upstream = r.upstream;
        in.downstream = r.downstream;
        in.polyline = r.polyline;
        in.strahler = r.strahler;
        in.kind = static_cast<std::uint8_t>(r.kind);
        inputs.push_back(std::move(in));
    }
    std::size_t kindOne = 0;
    for (const bake_ns::RiverReachInput& in : inputs) {
        CHECK((in.kind == 0u || in.kind == 1u));
        if (in.kind == 1u) ++kindOne;
    }
    CHECK(kindOne == 1u);

    const std::string mapId = "w13_river_integration";
    const std::uint64_t genSeed = 777001ULL;
    noise::CompileOptions compileOpts;
    compileOpts.parse_params = integrationPerlinParse;
    auto planRes = noise::NoiseStackCompiler::compile(
        makeIntegrationPlanConfig(mapId), compileOpts, genSeed);
    REQUIRE(planRes.ok());
    const std::uint64_t yamlHash = planRes.value().yaml_hash;

    bake_ns::AotBake b;
    b.tin = &s.tin;
    b.flow = &g;
    b.rivers = inputs;
    b.noiseHash.yaml_hash = yamlHash;
    b.noiseHash.generator_seed = genSeed;
    b.noiseHash.map_id = mapId;
    b.noiseHash.version = 2;
    b.tinStorage = bake_ns::TinStorage::Full;

    auto arenaRes = bake_ns::bakeToArena(b);
    REQUIRE(arenaRes.ok());
    const bake_ns::VectorArena& arena = arenaRes.value();
    REQUIRE(arena.riverReaches.size() == net.reaches.size());
    for (std::size_t i = 0; i < arena.riverReaches.size(); ++i) {
        CHECK(arena.riverReaches[i].upstream == net.reaches[i].upstream);
        CHECK(arena.riverReaches[i].downstream == net.reaches[i].downstream);
        CHECK(arena.riverReaches[i].strahler == net.reaches[i].strahler);
        CHECK(arena.riverReaches[i].kind ==
              static_cast<std::uint8_t>(net.reaches[i].kind));
        CHECK(arena.riverReaches[i].polylineLen ==
              static_cast<std::uint32_t>(net.reaches[i].polyline.size()));
    }

    auto created =
        runtime::RuntimeChunkGen::create(arenaRes.value(), std::move(planRes.value()));
    INFO("RuntimeChunkGen::create error: " << created.error());
    REQUIRE(created.ok());
    auto genRes = created.value().generate();
    REQUIRE(genRes.ok());
    const runtime::ChunkResult& chunk = genRes.value();
    REQUIRE(chunk.rivers.size() == net.reaches.size());
    std::size_t runtimeKindOne = 0;
    for (std::size_t i = 0; i < chunk.rivers.size(); ++i) {
        const runtime::RiverPolyline& rp = chunk.rivers[i];
        const river::RiverReach& rr = net.reaches[i];
        CHECK(rp.upstream == rr.upstream);
        CHECK(rp.downstream == rr.downstream);
        CHECK(rp.strahler == rr.strahler);
        CHECK(rp.kind == static_cast<std::uint8_t>(rr.kind));
        if (rp.kind == 1u) ++runtimeKindOne;
        REQUIRE(rp.polyline.size() == rr.polyline.size());
        for (std::size_t k = 0; k < rr.polyline.size(); ++k) {
            CHECK(rp.polyline[k].lon == rr.polyline[k].lon);
            CHECK(rp.polyline[k].lat == rr.polyline[k].lat);
            CHECK(rp.polyline[k].z == 0.0);
        }
        // Runtime preserved B6 continuity of every polyline slice.
        CHECK(passesB6(rr));
    }
    CHECK(runtimeKindOne == 1u);
    CHECK(chunk.rivers.size() == 7u);
}

// ===========================================================================
// Stream Power (§5 Stage 6)
// ===========================================================================

TEST_CASE("stream_power: tilt W8 one iteration matches manual formula, ocean unchanged, tin synced") {
    TiltScene s = makeTiltScene();
    erosion::StreamPowerParams p;
    p.K_surface = 0.02f;
    p.K_subterranean = 0.005f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 0.5f;
    p.n = 1.0f;
    p.iterations = 1;
    p.dt = 0.5f;

    const std::vector<float> expected = manualStreamPowerStep(s.flow, p);
    const std::vector<float> initialElev = [&s] {
        std::vector<float> e;
        for (const tin_ns::FlowNode& n : s.flow.nodes) e.push_back(n.elevation);
        return e;
    }();
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());

    std::size_t nonOcean = 0;
    for (std::size_t i = 0; i < s.flow.nodes.size(); ++i) {
        CHECK(s.flow.nodes[i].elevation ==
              doctest::Approx(expected[i]).epsilon(1e-5).scale(1.0));
        CHECK(s.tin.vertices[i].baseElevation == s.flow.nodes[i].elevation);
        if (s.flow.nodes[i].kind == NodeKind::Ocean) {
            CHECK(s.flow.nodes[i].elevation == initialElev[i]);
            CHECK(s.tin.vertices[i].baseElevation == initialElev[i]);
        } else {
            ++nonOcean;
            CHECK(s.flow.nodes[i].elevation <= initialElev[i]);
        }
    }
    CHECK(nonOcean == 13u);  // 12 land grid + high south pole [W24/F9]
    CHECK(s.flow.nodes.size() == 26u);  // 4x6 grid + 2 poles [W24/F9]
    bool anyStrictDrop = false;
    for (std::size_t i = 0; i < s.flow.nodes.size(); ++i) {
        if (s.flow.nodes[i].elevation < initialElev[i]) anyStrictDrop = true;
    }
    CHECK(anyStrictDrop);
}

TEST_CASE("stream_power: N iterations monotone non-increasing with U=0") {
    TiltScene s1 = makeTiltScene();
    TiltScene sN = makeTiltScene();
    erosion::StreamPowerParams p;
    p.K_surface = 0.02f;
    p.K_subterranean = 0.0f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 0.5f;
    p.n = 1.0f;
    p.dt = 0.25f;

    const std::vector<float> initial = [&s1] {
        std::vector<float> e;
        for (const tin_ns::FlowNode& n : s1.flow.nodes) e.push_back(n.elevation);
        return e;
    }();
    p.iterations = 1;
    REQUIRE(erosion::streamPowerIterate(s1.flow, s1.tin, p).ok());
    p.iterations = 4;
    REQUIRE(erosion::streamPowerIterate(sN.flow, sN.tin, p).ok());

    for (std::size_t i = 0; i < sN.flow.nodes.size(); ++i) {
        CHECK(sN.flow.nodes[i].elevation <=
              s1.flow.nodes[i].elevation + 1e-6f);
        CHECK(s1.flow.nodes[i].elevation <= initial[i] + 1e-6f);
        CHECK(sN.tin.vertices[i].baseElevation == sN.flow.nodes[i].elevation);
    }
    // Ocean nodes untouched by every iteration.
    for (std::size_t i = 0; i < sN.flow.nodes.size(); ++i) {
        if (sN.flow.nodes[i].kind == NodeKind::Ocean) {
            CHECK(sN.flow.nodes[i].elevation == initial[i]);
        }
    }
}

TEST_CASE("stream_power: higher accumulation erodes more on equal slopes") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 10.0f),  // 0 acc 1
        mkN(0.0, 0.2, 8.0f),   // 1 acc 2
        mkN(0.0, 0.4, 6.0f),   // 2 acc 3
        mkN(0.0, 0.6, 4.0f),   // 3 acc 4
        mkN(0.0, 0.8, 2.0f, NodeKind::Ocean),  // 4
    };
    std::vector<Link> links = {
        {0, 1, FlowEdgeKind::Surface}, {1, 2, FlowEdgeKind::Surface},
        {2, 3, FlowEdgeKind::Surface}, {3, 4, FlowEdgeKind::Surface},
    };
    StreamScene s = makeStreamScene(std::move(nodes), links);
    erosion::StreamPowerParams p;
    p.K_surface = 1.0f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.iterations = 1;
    p.dt = 1.0f;
    const std::vector<float> expected = manualStreamPowerStep(s.flow, p);

    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());
    // Slope = (Δelev)/(Δlat=0.2) = 10 for all links; erosion = acc * 10 = 10,20,30,40.
    const float drops[4] = {10.0f, 20.0f, 30.0f, 40.0f};
    for (std::size_t i = 0; i < 4u; ++i) {
        CHECK(s.flow.nodes[i].elevation ==
              doctest::Approx(expected[i]).epsilon(1e-5).scale(1.0));
        const float drop = (i == 0 ? 10.0f : (i == 1 ? 8.0f : (i == 2 ? 6.0f : 4.0f))) -
                           s.flow.nodes[i].elevation;
        CHECK(drop == doctest::Approx(drops[i]).epsilon(1e-4).scale(1.0));
    }
    const float drop0 = 10.0f - s.flow.nodes[0].elevation;
    const float drop3 = 4.0f - s.flow.nodes[3].elevation;
    CHECK(drop3 > drop0);
    CHECK(s.flow.nodes[4].elevation == doctest::Approx(2.0f));  // Ocean skipped
}

TEST_CASE("stream_power: K/U selection per NodeKind (Regular/Ponor/Spring/Confluence)") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 5.0f, NodeKind::Regular),     // 0
        mkN(0.0, 0.0, 5.0f, NodeKind::Ponor),       // 1
        mkN(0.0, 0.0, 5.0f, NodeKind::Spring),      // 2
        mkN(0.0, 0.0, 5.0f, NodeKind::Confluence),  // 3
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),       // 4
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),       // 5
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),       // 6
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),       // 7
    };
    std::vector<Link> links = {
        {0, 4, FlowEdgeKind::Surface}, {1, 5, FlowEdgeKind::Surface},
        {2, 6, FlowEdgeKind::Surface}, {3, 7, FlowEdgeKind::Surface},
    };
    StreamScene s = makeStreamScene(std::move(nodes), links);
    erosion::StreamPowerParams p;
    p.K_surface = 0.02f;
    p.K_subterranean = 0.005f;
    p.U_surface = 0.3f;
    p.U_subterranean = 0.02f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.iterations = 1;
    p.dt = 1.0f;
    // Each source has acc = 1 and slope = (5 - 0) / 1 = 5.
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());
    // Regular: K_surf, U_surf -> 5 + (0.3 - 0.02*5) = 5.2
    CHECK(s.flow.nodes[0].elevation == doctest::Approx(5.2f).epsilon(1e-5));
    // Ponor: K_sub, U_sub -> 5 + (0.02 - 0.005*5) = 4.995
    CHECK(s.flow.nodes[1].elevation == doctest::Approx(4.995f).epsilon(1e-5));
    // Spring: K_surf, U_sub -> 5 + (0.02 - 0.02*5) = 4.92
    CHECK(s.flow.nodes[2].elevation == doctest::Approx(4.92f).epsilon(1e-5));
    // Confluence: K_sub, U_sub -> 4.995
    CHECK(s.flow.nodes[3].elevation == doctest::Approx(4.995f).epsilon(1e-5));
    // K_sub << K_surf is visible: Ponor (K_sub, U_sub) erodes less than
    // Spring (K_surf, U_sub) at identical slope/accum/U.
    CHECK(s.flow.nodes[1].elevation > s.flow.nodes[2].elevation);
    // U_surface > U_sub is visible: Regular (U_surf) ends above Spring (U_sub).
    CHECK(s.flow.nodes[0].elevation > s.flow.nodes[2].elevation);
    for (std::size_t i = 4; i < 8; ++i) {
        CHECK(s.flow.nodes[i].elevation == 0.0f);
        CHECK(s.tin.vertices[i].baseElevation == 0.0f);
    }
    for (std::size_t i = 0; i < s.flow.nodes.size(); ++i) {
        CHECK(s.tin.vertices[i].baseElevation == s.flow.nodes[i].elevation);
    }
}

TEST_CASE("stream_power: U term - Regular uses U_surface, non-Regular uses U_subterranean") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 5.0f, NodeKind::Regular),
        mkN(0.0, 0.0, 5.0f, NodeKind::Ponor),
        mkN(0.0, 0.0, 5.0f, NodeKind::Spring),
        mkN(0.0, 0.0, 5.0f, NodeKind::Confluence),
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),
        mkN(0.0, 1.0, 0.0f, NodeKind::Ocean),
    };
    std::vector<Link> links = {
        {0, 4, FlowEdgeKind::Surface}, {1, 5, FlowEdgeKind::Surface},
        {2, 6, FlowEdgeKind::Surface}, {3, 7, FlowEdgeKind::Surface},
    };
    StreamScene s = makeStreamScene(std::move(nodes), links);
    erosion::StreamPowerParams p;
    p.K_surface = 0.0f;
    p.K_subterranean = 0.0f;
    p.U_surface = 0.2f;
    p.U_subterranean = 0.05f;
    p.iterations = 1;
    p.dt = 2.0f;
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());
    CHECK(s.flow.nodes[0].elevation == doctest::Approx(5.4f).epsilon(1e-5));
    CHECK(s.flow.nodes[1].elevation == doctest::Approx(5.1f).epsilon(1e-5));
    CHECK(s.flow.nodes[2].elevation == doctest::Approx(5.1f).epsilon(1e-5));
    CHECK(s.flow.nodes[3].elevation == doctest::Approx(5.1f).epsilon(1e-5));
    CHECK(s.flow.nodes[0].elevation > s.flow.nodes[2].elevation);
    for (std::size_t i = 4; i < 8; ++i) CHECK(s.flow.nodes[i].elevation == 0.0f);
}

TEST_CASE("stream_power: zero iterations and dt=0 leave graph untouched") {
    TiltScene s = makeTiltScene();
    const std::vector<float> initial = [&s] {
        std::vector<float> e;
        for (const tin_ns::FlowNode& n : s.flow.nodes) e.push_back(n.elevation);
        return e;
    }();
    erosion::StreamPowerParams p;
    p.K_surface = 0.5f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.dt = 1.0f;
    p.iterations = 0;
    auto r0 = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r0.ok());
    for (std::size_t i = 0; i < s.flow.nodes.size(); ++i) {
        CHECK(s.flow.nodes[i].elevation == initial[i]);
        CHECK(s.tin.vertices[i].baseElevation == initial[i]);
    }
    p.iterations = 3;
    p.dt = 0.0f;
    auto r1 = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r1.ok());
    for (std::size_t i = 0; i < s.flow.nodes.size(); ++i) {
        CHECK(s.flow.nodes[i].elevation == initial[i]);
        CHECK(s.tin.vertices[i].baseElevation == initial[i]);
    }
}

TEST_CASE("stream_power: invalid params -> failure (NaN/Inf, negative K/m/n/dt/iterations)") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    auto expectFail = [](const erosion::StreamPowerParams& p) {
        TiltScene copy = makeTiltScene();
        auto r = erosion::streamPowerIterate(copy.flow, copy.tin, p);
        CHECK_FALSE(r.ok());
    };
    erosion::StreamPowerParams base;
    base.K_surface = 0.01f;
    base.m = 0.5f;
    base.n = 1.0f;
    base.dt = 0.1f;
    base.iterations = 1;

    { auto p = base; p.K_surface = nan; expectFail(p); }
    { auto p = base; p.K_surface = inf; expectFail(p); }
    { auto p = base; p.K_surface = -0.01f; expectFail(p); }
    { auto p = base; p.K_subterranean = nan; expectFail(p); }
    { auto p = base; p.K_subterranean = -1.0f; expectFail(p); }
    { auto p = base; p.U_surface = nan; expectFail(p); }
    { auto p = base; p.U_subterranean = inf; expectFail(p); }
    { auto p = base; p.m = nan; expectFail(p); }
    { auto p = base; p.m = -0.5f; expectFail(p); }
    { auto p = base; p.n = inf; expectFail(p); }
    { auto p = base; p.n = -1.0f; expectFail(p); }
    { auto p = base; p.dt = nan; expectFail(p); }
    { auto p = base; p.dt = -0.1f; expectFail(p); }
    { auto p = base; p.iterations = -1; expectFail(p); }

    // Boundary-valid params succeed (K=0, m=0, n=0, dt=0, U signed negative).
    {
        TiltScene copy = makeTiltScene();
        erosion::StreamPowerParams p;
        p.K_surface = 0.0f;
        p.K_subterranean = 0.0f;
        p.U_surface = -1.0f;
        p.U_subterranean = -2.0f;
        p.m = 0.0f;
        p.n = 0.0f;
        p.iterations = 1;
        p.dt = 0.0f;
        auto r = erosion::streamPowerIterate(copy.flow, copy.tin, p);
        CHECK(r.ok());
    }
}

TEST_CASE("stream_power: graph/tin size mismatch and id != index -> failure") {
    StreamScene base = makeStreamScene(
        {mkN(0.0, 0.0, 10.0f), mkN(0.0, 1.0, 0.0f, NodeKind::Ocean)},
        {{0, 1, FlowEdgeKind::Surface}});
    erosion::StreamPowerParams p;
    p.K_surface = 0.01f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.dt = 0.1f;
    p.iterations = 1;

    {
        StreamScene s = base;
        s.tin.vertices.pop_back();  // tin 1 vertex vs graph 2 nodes
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("mismatch") != std::string::npos);
    }
    {
        StreamScene s = base;
        s.flow.nodes[1].id = 9u;
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("id") != std::string::npos);
    }
    {
        StreamScene s = base;
        s.tin.vertices[0].id = 9u;
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        CHECK_FALSE(r.ok());
        CHECK(r.error().find("id") != std::string::npos);
    }
    {
        StreamScene s = base;
        s.flow.nodes[0].elevation = std::numeric_limits<float>::quiet_NaN();
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        CHECK_FALSE(r.ok());
    }
    {
        StreamScene s = base;
        s.tin.vertices[0].baseElevation = std::numeric_limits<float>::infinity();
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        CHECK_FALSE(r.ok());
    }
}

TEST_CASE("stream_power: cyclic graph -> failure and no mutation") {
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 10.0f), mkN(0.0, 0.2, 5.0f),
    };
    std::vector<Link> links = {
        {0, 1, FlowEdgeKind::Surface}, {1, 0, FlowEdgeKind::Surface},
    };
    StreamScene s = makeStreamScene(std::move(nodes), links);
    erosion::StreamPowerParams p;
    p.K_surface = 0.1f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.dt = 1.0f;
    p.iterations = 2;
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().find("cycle") != std::string::npos);
    // topoSort fails before any node update.
    CHECK(s.flow.nodes[0].elevation == 10.0f);
    CHECK(s.flow.nodes[1].elevation == 5.0f);
    CHECK(s.tin.vertices[0].baseElevation == 10.0f);
    CHECK(s.tin.vertices[1].baseElevation == 5.0f);
}

TEST_CASE("stream_power: finite guards fail before committing the offending node") {
    StreamScene base = makeStreamScene(
        {mkN(0.0, 0.0, 100.0f), mkN(0.0, 1.0, 0.0f, NodeKind::Ocean)},
        {{0, 1, FlowEdgeKind::Surface}});
    {
        // delta = dt * U = 2 * 3e38 overflows to +inf.
        StreamScene s = base;
        erosion::StreamPowerParams p;
        p.K_surface = 0.0f;
        p.U_surface = 3.0e38f;
        p.dt = 2.0f;
        p.iterations = 1;
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        REQUIRE_FALSE(r.ok());
        CHECK(s.flow.nodes[0].elevation == 100.0f);
        CHECK(s.tin.vertices[0].baseElevation == 100.0f);
        CHECK(s.flow.nodes[1].elevation == 0.0f);
    }
    {
        // erosionTerm = K * A^m * S^n = 3e38 * 1 * 100 overflows to +inf.
        StreamScene s = base;
        erosion::StreamPowerParams p;
        p.K_surface = 3.0e38f;
        p.m = 1.0f;
        p.n = 1.0f;
        p.dt = 1.0f;
        p.iterations = 1;
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        REQUIRE_FALSE(r.ok());
        CHECK(s.flow.nodes[0].elevation == 100.0f);
        CHECK(s.tin.vertices[0].baseElevation == 100.0f);
    }
    {
        // delta finite (3e38) but new elevation overflows (3e38 + 3e38).
        StreamScene s = makeStreamScene(
            {mkN(0.0, 0.0, 3.0e38f), mkN(0.0, 1.0, 0.0f, NodeKind::Ocean)},
            {{0, 1, FlowEdgeKind::Surface}});
        erosion::StreamPowerParams p;
        p.K_surface = 0.0f;
        p.U_surface = 1.0f;
        p.dt = 3.0e38f;
        p.iterations = 1;
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
        REQUIRE_FALSE(r.ok());
        CHECK(s.flow.nodes[0].elevation == 3.0e38f);
        CHECK(s.tin.vertices[0].baseElevation == 3.0e38f);
    }
}

TEST_CASE("stream_power: slope weights - Surface 1.0, Subterranean 0.5, signed average") {
    // Node 0: Surface edge to 1 (elev 4 -> 2, slope +2); Subterranean edge to
    // 2 (elev 4 -> 5, slope -1). S_avg = (2*1.0 + (-1)*0.5) / (1.0 + 0.5) = 1.0.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 4.0f),
        mkN(0.0, 1.0, 2.0f, NodeKind::Ocean),
        mkN(0.0, -1.0, 5.0f, NodeKind::Ocean),
    };
    std::vector<Link> links = {
        {0, 1, FlowEdgeKind::Surface},
        {0, 2, FlowEdgeKind::Subterranean},
    };
    StreamScene s = makeStreamScene(std::move(nodes), links);
    erosion::StreamPowerParams p;
    p.K_surface = 0.3f;
    p.K_subterranean = 0.0f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.iterations = 1;
    p.dt = 1.0f;
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());
    // erosion = 0.3 * 1^1 * 1.0^1 = 0.3 -> elevation 4 - 0.3 = 3.7.
    CHECK(s.flow.nodes[0].elevation == doctest::Approx(3.7f).epsilon(1e-5));
    CHECK(s.flow.nodes[1].elevation == 2.0f);
    CHECK(s.flow.nodes[2].elevation == 5.0f);
}

TEST_CASE("stream_power: S_avg clamped >= 0 - breached negative slope never uplifts") {
    // Edge 0 -> 1 climbs (elev 1 -> 5, slope -4): a virtual breached channel.
    std::vector<tin_ns::FlowNode> nodes = {
        mkN(0.0, 0.0, 1.0f),
        mkN(0.0, 1.0, 5.0f, NodeKind::Ocean),
    };
    StreamScene s = makeStreamScene(std::move(nodes), {{0, 1, FlowEdgeKind::Surface}});
    erosion::StreamPowerParams p;
    p.K_surface = 0.5f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 1.0f;
    p.n = 1.0f;
    p.iterations = 1;
    p.dt = 1.0f;
    // Sanity: the raw slope is negative (breached uphill).
    s.flow.rebuildSlopes();
    REQUIRE(s.flow.edges.size() == 1u);
    CHECK(s.flow.edges[0].slope < 0.0f);

    auto r = erosion::streamPowerIterate(s.flow, s.tin, p);
    REQUIRE(r.ok());
    // Clamped S_avg = 0 -> erosion 0 -> elevation unchanged (no uplift).
    CHECK(s.flow.nodes[0].elevation == 1.0f);
    CHECK(s.tin.vertices[0].baseElevation == 1.0f);
    CHECK(s.flow.nodes[1].elevation == 5.0f);
}

TEST_CASE("stream_power: reroute cadence - called after every 100 completed iterations") {
    {
        TiltScene s = makeTiltScene();
        const float initialElev = s.flow.nodes[1].elevation;
        int calls = 0;
        bool firstCallAfterWork = false;
        erosion::StreamPowerParams p;
        p.K_surface = 0.01f;
        p.m = 0.5f;
        p.n = 1.0f;
        p.dt = 0.1f;
        p.iterations = 250;
        auto cb = [&](tin_ns::FlowGraph& g, tin_ns::Tin& tin) {
            ++calls;
            CHECK(g.nodes.size() == tin.vertices.size());
            if (calls == 1 && g.nodes[1].elevation < initialElev) firstCallAfterWork = true;
            return core::Result<void>::success();
        };
        auto r = erosion::streamPowerIterate(s.flow, s.tin, p, cb);
        REQUIRE(r.ok());
        CHECK(calls == 2);  // after iterations 100 and 200
        CHECK(firstCallAfterWork);
    }
    {
        TiltScene s = makeTiltScene();
        int calls = 0;
        erosion::StreamPowerParams p;
        p.K_surface = 0.01f;
        p.m = 0.5f;
        p.n = 1.0f;
        p.dt = 0.1f;
        p.iterations = 100;
        auto cb = [&](tin_ns::FlowGraph&, tin_ns::Tin&) {
            ++calls;
            return core::Result<void>::success();
        };
        REQUIRE(erosion::streamPowerIterate(s.flow, s.tin, p, cb).ok());
        CHECK(calls == 1);
    }
    {
        TiltScene s = makeTiltScene();
        int calls = 0;
        erosion::StreamPowerParams p;
        p.K_surface = 0.01f;
        p.m = 0.5f;
        p.n = 1.0f;
        p.dt = 0.1f;
        p.iterations = 99;
        auto cb = [&](tin_ns::FlowGraph&, tin_ns::Tin&) {
            ++calls;
            return core::Result<void>::success();
        };
        REQUIRE(erosion::streamPowerIterate(s.flow, s.tin, p, cb).ok());
        CHECK(calls == 0);
    }
    {
        TiltScene s = makeTiltScene();
        int calls = 0;
        erosion::StreamPowerParams p;
        p.iterations = 0;
        auto cb = [&](tin_ns::FlowGraph&, tin_ns::Tin&) {
            ++calls;
            return core::Result<void>::success();
        };
        REQUIRE(erosion::streamPowerIterate(s.flow, s.tin, p, cb).ok());
        CHECK(calls == 0);
    }
}

TEST_CASE("stream_power: reroute callback failure propagates immediately") {
    TiltScene s = makeTiltScene();
    int calls = 0;
    erosion::StreamPowerParams p;
    p.K_surface = 0.01f;
    p.m = 0.5f;
    p.n = 1.0f;
    p.dt = 0.1f;
    p.iterations = 250;
    auto cb = [&](tin_ns::FlowGraph&, tin_ns::Tin&) {
        ++calls;
        return core::Result<void>::failure("forced reroute failure");
    };
    auto r = erosion::streamPowerIterate(s.flow, s.tin, p, cb);
    REQUIRE_FALSE(r.ok());
    CHECK(calls == 1);
    CHECK(r.error().find("stream_power.reroute") != std::string::npos);
    CHECK(r.error().find("forced reroute failure") != std::string::npos);
}

TEST_CASE("stream_power: determinism 2x and exact tin<->graph elevation sync") {
    TiltScene a = makeTiltScene();
    TiltScene b = makeTiltScene();
    erosion::StreamPowerParams p;
    p.K_surface = 0.015f;
    p.K_subterranean = 0.001f;
    p.U_surface = 0.0f;
    p.U_subterranean = 0.0f;
    p.m = 0.5f;
    p.n = 1.0f;
    p.iterations = 5;
    p.dt = 0.2f;
    REQUIRE(erosion::streamPowerIterate(a.flow, a.tin, p).ok());
    REQUIRE(erosion::streamPowerIterate(b.flow, b.tin, p).ok());
    for (std::size_t i = 0; i < a.flow.nodes.size(); ++i) {
        CHECK(a.flow.nodes[i].elevation == b.flow.nodes[i].elevation);
        CHECK(a.tin.vertices[i].baseElevation == b.tin.vertices[i].baseElevation);
        CHECK(a.flow.nodes[i].elevation == a.tin.vertices[i].baseElevation);
    }
    // Same params but through the reroute-free overload equal the callback
    // overload with an empty callback.
    TiltScene c = makeTiltScene();
    REQUIRE(erosion::streamPowerIterate(c.flow, c.tin, p,
                                        erosion::RerouteCallback{})
                .ok());
    for (std::size_t i = 0; i < a.flow.nodes.size(); ++i) {
        CHECK(a.flow.nodes[i].elevation == c.flow.nodes[i].elevation);
    }
}

}  // namespace
