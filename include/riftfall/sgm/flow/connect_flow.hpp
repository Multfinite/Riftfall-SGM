#pragma once

// Unified flow graph (spec v2.0 Stage 3-4, §4.2, invariants B1-B5; W9 M4-prep):
// surface steepest descent + CONNECTS Subterranean/Portal edges + Ponor/Spring
// outcomes + breaching + slopes + DAG verification.
//
// HEADER-ONLY. Includes flecs through flow/connect_graph.hpp; tin/flow_graph.hpp
// stays std-only (surface overload buildFlowGraph(Tin, seaLevel) is untouched
// and remains surface-only).
//
// buildFlowGraph(tin, conn, seaLevel) is the CONNECTS-aware overload in
// namespace riftfall::sgm::flow. It does not shadow or change the W8 overload
// in namespace riftfall::sgm::tin.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; the spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Nodes = TIN vertices (FlowNode.id == index, pos/elevation copied,
//    accumulation = 1.0, base kind = TinVertex.kind). Any node with
//    elevation <= seaLevel becomes NodeKind::Ocean (overrides the TIN kind);
//    a node whose TIN kind is already Ocean is ALSO terminal Ocean (even if
//    its elevation > seaLevel). Ocean nodes NEVER get outgoing edges (neither
//    surface nor subterranean). Input validation mirrors W8: non-finite
//    seaLevel/elevation, empty TIN, TIN with no Ocean node (neither
//    elevation <= seaLevel nor TIN kind Ocean) -> failure.
//
// 2. Surface edges (unchanged W8 rule, spec Stage 3 step 2): for EVERY
//    non-Ocean vertex v with u = Tin::steepestDescent(v), u != v: surface edge
//    v -> u, length = CylCoord::distanceTo (wrap-aware), medium_type = 0,
//    connect_id = 0, breached = (steepestDescent(v) != final next). Surface
//    edges are emitted even for a vertex that also has Subterranean
//    out-edges (spec Stage 3 code does not suppress them).
//
// 3. Subterranean edges from CONNECTS flow kinds (Subterranean / Portal;
//    intermediate/other kinds Land/WaterSurface/Road never create FlowEdges):
//    iterated in ascending flecs entity id (connect_graph.hpp [G] 7).
//    Direction = conn.flowDirection(e): explicit/pinned, else derived
//    higher -> lower (equal heights: smaller vertex id directs) AND PINNED on
//    the entity on first resolve (Q3). from -> to;
//    kind = FlowEdgeKind::Subterranean; length = conn.length(e) (wrap-aware,
//    the endpoints need not be TIN-adjacent); slope = 0 until rebuildSlopes();
//    connect_id = static_cast<uint64_t>(e.id()) (Q2; flecs entity id, non-zero;
//    stability caveats and SHM/W11 notes in connect_graph.hpp [G] 9);
//    medium_type = 1 for Subterranean, 2 for Portal; breached =
//    false. A Subterranean/Portal CONNECTS entity is the only source of
//    FlowEdgeKind::Subterranean edges.
//    Failure cases (no invented sinks / no silent drops):
//      - connect graph attached to a different Tin than the one passed in;
//      - any CONNECTS entity with unknown kind / out-of-range endpoints /
//        a == b (revalidated at build even though addEdge checked);
//      - a flow entity with unresolved direction (0) or from == to;
//      - a flow entity whose resolved FROM vertex is Ocean ([G] 6);
//      - a non-finite edge length.
//
// 4. Duplicate CONNECTS flow entities that resolve to the SAME DIRECTED pair
//    (from, to) are COLLAPSED into one FlowEdge: the entity with the smallest
//    flecs id (first in iteration order) supplies connect_id and medium_type;
//    the duplicates stay in flecs untouched. Rationale: one CONNECTS pair is
//    one physical route; parallel FlowEdges would also count as extra
//    outgoing edges at the same node and distort the equal-split share under
//    FlowGraph::accumulate (see [G] 8).
//    Flow entities with DIFFERENT directed pairs are all kept, including
//    several out-edges from one vertex (branching, see [G] 8) and opposite
//    directions (which form a cycle -> failure, [G] 7).
//
// 5. Node classification, priority [G]:
//      a) Ocean - already set, overrides everything;
//      b) Ponor - vertex has NO surface out-edge (it is a surface sink,
//         steepestDescent(v) == v) AND >= 1 Subterranean out-edge;
//      c) Spring - otherwise, vertex has >= 1 Subterranean in-edge (a cave
//         outlet; a Ponor that also has cave inflow is Ponor by b);
//      d) otherwise the TIN vertex kind is preserved (Regular, Confluence,
//         Spring, Ponor, ...).
//    A TIN-kind Ponor with NO Subterranean/Portal outlet is therefore kept
//    as a declared dry sink: it is not breached, it has no out-edge, and the
//    final B2 check (allReachOcean) fails the build honestly. A TIN-kind
//    Ponor that does have a surface out-edge keeps its kind and routes
//    normally. Classification is computed BEFORE breaching (surface out-edge
//    here means a steepest-descent surface edge).
//
// 6. Ocean-outgoing policy [G]: a flow CONNECTS entity whose resolved FROM
//    vertex is Ocean is a BUILD FAILURE ("... leaves Ocean vertex ...").
//    Ocean never has outgoing edges; a cave draining out of an ocean vertex
//    is physically impossible for water flow and is rejected instead of
//    silently skipped or reoriented. Cave edges ENDING at an Ocean vertex are
//    allowed (terminal water).
//
// 7. Breaching (virtual, relief untouched) [G]: for every dead-end sink -
//    a node with no surface out-edge, no Subterranean out-edge and kind not in
//    {Ocean, Ponor} - processed in ascending vertex id: find the minimax path
//    over TIN adjacency to the nearest Ocean vertex (bottleneck = max vertex
//    elevation on the path; priority queue ordered by (bottleneck, id),
//    strict relaxation; reuses tin::detail::minimaxPathToOcean from W8).
//    Ponor nodes are never an intermediate or target of the search and are
//    never reoriented. Path vertices are reoriented toward Ocean
//    (surface next pointer replaced; Tin elevations never touched; breached
//    marker = next differs from steepestDescent). Nodes with Subterranean
//    out-edges (Ponor or a branching cave entrance) are not dead ends and are
//    never breached from their sink; a component drained through
//    Ponor -> Subterranean -> Spring -> surface -> Ocean needs no surface
//    breach. Unreachable Ocean (disconnected component without CONNECTS
//    drain) -> failure. Then rebuildSlopes() and topoSort(): ANY cycle
//    (e.g. explicit flow_direction loop of Subterranean edges, or a
//    Subterranean + surface loop) -> build failure containing "cycle".
//    Final checks: oceanHasNoOutgoing(), allNonOceanRouted(),
//    allSubterraneanHaveConnect(), allReachOcean() (B2) - failure otherwise.
//
// 8. B4 / accumulate: SPLIT ACCUMULATION, variant C (RESOLVED). FlowGraph::
//    accumulate (tin/flow_graph.hpp [G] 10) resets accumulation to 1.0 and
//    propagates downstream in topo order with EQUAL SPLIT across out-edges:
//      - out-degree k == 0: no propagation;
//      - k == 1: acc[to] += acc[v] (Stage 4 literal; functional routing);
//      - k > 1: each outgoing edge receives share = acc[v] / k (parallel or
//        duplicate edges count as separate shares).
//    This is the owner-approved resolution of the Stage 4 literal vs Appendix
//    B4 conflict: no upstream mass is duplicated. B4 (sum of Ocean
//    accumulations == |V|) therefore holds for EVERY acyclic graph in which
//    every node reaches Ocean (allReachOcean), independent of branching
//    (the two ladder branching layouts that previously observed 9/8 and 11/8
//    now observe 8/8). The old Stage 4 literal "full acc along every out-edge"
//    behaviour is superseded by variant C.
//    massConserved() is the B4 check (allReachOcean + Ocean sum within
//    relTol); allNonOceanSingleOut() and branchingNodes() remain DIAGNOSTIC
//    helpers only (functional-routing indicator / list of nodes with
//    out-degree > 1 for W11/W12 diagnostics) and are NOT B4 preconditions.
//    All helpers count g.edges directly and do not depend on the adjacency
//    cache (g.outEdges).
//
// 9. Edge emission order (deterministic): surface edges ascending by from id,
//    then Subterranean edges ascending by connect entity id. TIN elevations
//    are never modified.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::flow {

// B3 helper: every Subterranean FlowEdge carries a non-zero connect_id and a
// valid flow medium code (1 = Subterranean, 2 = Portal). Surface edges are
// not inspected here (see allSurfaceEdgesArePlain).
inline bool allSubterraneanHaveConnect(const tin::FlowGraph& g) {
    for (const tin::FlowEdge& e : g.edges) {
        if (e.kind != core::FlowEdgeKind::Subterranean) continue;
        if (e.connect_id == 0) return false;
        if (e.medium_type != 1 && e.medium_type != 2) return false;
    }
    return true;
}

// Companion helper: surface FlowEdges never carry a connect id or a
// non-surface medium code.
inline bool allSurfaceEdgesArePlain(const tin::FlowGraph& g) {
    for (const tin::FlowEdge& e : g.edges) {
        if (e.kind != core::FlowEdgeKind::Surface) continue;
        if (e.connect_id != 0) return false;
        if (e.medium_type != 0) return false;
    }
    return true;
}

// [G] 8 diagnostic: nodes with out-degree > 1 (branching), ascending node id.
// Counts g.edges directly so it does not depend on the g.outEdges cache.
// Diagnostic only: not a B4 precondition after split accumulation (variant C).
inline std::vector<std::uint32_t> branchingNodes(const tin::FlowGraph& g) {
    const std::size_t n = g.nodes.size();
    std::vector<std::uint8_t> outCount(n, 0);
    for (const tin::FlowEdge& e : g.edges) {
        if (e.from >= n || e.to >= n) continue;
        if (outCount[e.from] < 2) ++outCount[e.from];
    }
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < n; ++i) {
        if (outCount[i] > 1) out.push_back(static_cast<std::uint32_t>(i));
    }
    return out;
}

// Functional-routing diagnostic [G] 8: every non-Ocean node has at most one
// outgoing edge. Reads g.edges directly (via branchingNodes), not the
// adjacency cache, so hand-built graphs do not need rebuildAdjacency() first.
// Diagnostic only: B4 (massConserved) does not require single-out after split
// accumulation (variant C).
inline bool allNonOceanSingleOut(const tin::FlowGraph& g) {
    for (std::uint32_t v : branchingNodes(g)) {
        if (g.nodes[v].kind != core::NodeKind::Ocean) return false;
    }
    return true;
}

// Sum of accumulations over Ocean nodes (B4).
inline double oceanAccumulationSum(const tin::FlowGraph& g) {
    double sum = 0.0;
    for (const tin::FlowNode& n : g.nodes) {
        if (n.kind == core::NodeKind::Ocean) sum += static_cast<double>(n.accumulation);
    }
    return sum;
}

// B4: every node reaches Ocean AND sum of Ocean accumulations == |V|
// (relative tolerance relTol, absolute floor 1 node). Holds for any DAG with
// allReachOcean after split accumulation (variant C; [G] 8).
inline bool massConserved(const tin::FlowGraph& g, float relTol = 1e-5f) {
    if (!g.allReachOcean()) return false;
    const double n = static_cast<double>(g.nodes.size());
    const double sum = oceanAccumulationSum(g);
    const double tol = static_cast<double>(relTol) * std::max(1.0, n);
    return std::abs(sum - n) <= tol;
}

// Unified CONNECTS-aware flow graph builder. See header [G] 1-9.
// conn is non-const: resolving a Subterranean/Portal direction pins
// ConnectFlow.direction on the CONNECTS entity (Q3).
inline core::Result<tin::FlowGraph> buildFlowGraph(const tin::Tin& tin, ConnectGraph& conn,
                                                   float seaLevel) {
    using tin::FlowEdge;
    using tin::FlowGraph;
    using tin::FlowNode;

    if (!std::isfinite(seaLevel)) {
        return core::Result<FlowGraph>::failure("flow_connect.build: non-finite seaLevel");
    }
    const std::size_t n = tin.vertices.size();
    if (n == 0) {
        return core::Result<FlowGraph>::failure("flow_connect.build: tin has no vertices");
    }
    if (n > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) - 1) {
        return core::Result<FlowGraph>::failure("flow_connect.build: too many vertices");
    }
    if (&conn.tin() != &tin) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: connect graph is attached to a different tin");
    }

    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    // [G] 1: nodes + Ocean override.
    FlowGraph g;
    g.nodes.reserve(n);
    std::size_t oceanCount = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.baseElevation)) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: non-finite elevation at vertex " + std::to_string(i));
        }
        FlowNode node;
        node.id = static_cast<std::uint32_t>(i);
        node.pos = v.pos;
        node.elevation = v.baseElevation;
        node.accumulation = 1.0f;
        node.kind = v.kind;
        if (node.elevation <= seaLevel) {
            node.kind = core::NodeKind::Ocean;
        }
        if (node.kind == core::NodeKind::Ocean) {
            ++oceanCount;  // elevation <= seaLevel OR TIN kind == Ocean ([G] 1)
        }
        g.nodes.push_back(node);
    }
    if (oceanCount == 0) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: no Ocean node (no elevation <= seaLevel and no TIN "
            "Ocean vertex)");
    }

    // [G] 3: revalidate every CONNECTS entity against the TIN.
    for (const flecs::entity& e : conn.allEdges()) {
        const std::optional<ConnectKind> k = conn.kind(e);
        if (!k.has_value()) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: connect entity " + std::to_string(e.id()) +
                " has unknown kind");
        }
        const std::pair<std::uint32_t, std::uint32_t> ab = conn.endpoints(e);
        if (static_cast<std::size_t>(ab.first) >= n ||
            static_cast<std::size_t>(ab.second) >= n) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: connect entity " + std::to_string(e.id()) +
                " endpoint out of range (a=" + std::to_string(ab.first) +
                ", b=" + std::to_string(ab.second) + ", vertices=" + std::to_string(n) + ")");
        }
        if (ab.first == ab.second) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: connect entity " + std::to_string(e.id()) +
                " is a self-loop on vertex " + std::to_string(ab.first));
        }
    }

    // [G] 2: steepest-descent surface next pointers for every non-Ocean node.
    std::vector<std::uint32_t> nextSurf(n, kNone);
    for (std::size_t i = 0; i < n; ++i) {
        if (g.nodes[i].kind == core::NodeKind::Ocean) continue;
        const std::uint32_t u = tin.steepestDescent(static_cast<std::uint32_t>(i));
        if (u != static_cast<std::uint32_t>(i)) {
            if (static_cast<std::size_t>(u) >= n) {
                return core::Result<FlowGraph>::failure(
                    "flow_connect.build: steepestDescent returned out-of-range vertex");
            }
            nextSurf[i] = u;
        }
    }

    // [G] 3-4: Subterranean/Portal edges from CONNECTS (ascending entity id;
    // duplicate directed pairs collapse to the smallest entity id).
    struct SubEdge {
        std::uint32_t from = 0;
        std::uint32_t to = 0;
        float length = 0.0f;
        std::uint64_t connect_id = 0;
        std::uint8_t medium_type = 1;
    };
    std::vector<SubEdge> subEdges;
    std::map<std::uint64_t, std::size_t> seenSub;
    for (const flecs::entity& e : conn.subterraneanEdges()) {
        const std::optional<ConnectKind> k = conn.kind(e);
        if (!k.has_value() || !is_flow_connect_kind(k.value())) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: flow connect entity " + std::to_string(e.id()) +
                " has wrong kind");
        }
        const std::pair<std::uint32_t, std::uint32_t> ab = conn.endpoints(e);
        const std::int8_t dir = conn.flowDirection(e);  // derives + pins (Q3)
        if (dir != 1 && dir != -1) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: flow connect entity " + std::to_string(e.id()) +
                " has unresolved direction");
        }
        const std::uint32_t from = dir == 1 ? ab.first : ab.second;
        const std::uint32_t to = dir == 1 ? ab.second : ab.first;
        if (from == to) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: flow connect entity " + std::to_string(e.id()) +
                " resolves to a self-loop");
        }
        if (g.nodes[from].kind == core::NodeKind::Ocean) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: flow connect entity " + std::to_string(e.id()) +
                " leaves Ocean vertex " + std::to_string(from) +
                " (Ocean has no outgoing edges)");
        }
        const float len = conn.length(e);
        if (!std::isfinite(len)) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: non-finite length on flow connect entity " +
                std::to_string(e.id()));
        }
        const std::uint64_t key = (static_cast<std::uint64_t>(from) << 32) |
                                  static_cast<std::uint64_t>(to);
        if (seenSub.find(key) != seenSub.end()) {
            continue;  // [G] 4: duplicate directed pair; smallest id won already
        }
        SubEdge se;
        se.from = from;
        se.to = to;
        se.length = len;
        se.connect_id = static_cast<std::uint64_t>(e.id());
        se.medium_type = (k.value() == ConnectKind::Portal) ? 2u : 1u;
        seenSub.emplace(key, subEdges.size());
        subEdges.push_back(se);
    }

    std::vector<char> hasSubOut(n, 0);
    std::vector<char> hasSubIn(n, 0);
    for (const SubEdge& se : subEdges) {
        hasSubOut[se.from] = 1;
        hasSubIn[se.to] = 1;
    }

    // [G] 5: Ponor / Spring classification (Ocean already set).
    for (std::size_t i = 0; i < n; ++i) {
        if (g.nodes[i].kind == core::NodeKind::Ocean) continue;
        const bool surfOut = nextSurf[i] != kNone;
        if (!surfOut && hasSubOut[i] != 0) {
            g.nodes[i].kind = core::NodeKind::Ponor;
        } else if (hasSubIn[i] != 0) {
            g.nodes[i].kind = core::NodeKind::Spring;
        }
        // otherwise the TIN vertex kind is preserved ([G] 5d).
    }

    // [G] 7: breach remaining dead-end sinks (ascending id), skipping Ponor.
    for (std::size_t s = 0; s < n; ++s) {
        const core::NodeKind k = g.nodes[s].kind;
        if (k == core::NodeKind::Ocean || k == core::NodeKind::Ponor) continue;
        if (nextSurf[s] != kNone || hasSubOut[s] != 0) continue;
        const auto path = tin::detail::minimaxPathToOcean(
            tin, g.nodes, static_cast<std::uint32_t>(s));
        if (!path.has_value()) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: depression at vertex " + std::to_string(s) +
                " cannot reach Ocean through TIN edges");
        }
        const std::vector<std::uint32_t>& p = path.value();
        for (std::size_t pi = 0; pi + 1 < p.size(); ++pi) {
            const std::uint32_t a = p[pi];
            const std::uint32_t b = p[pi + 1];
            if (a < n && b < n) {
                const core::NodeKind ka = g.nodes[a].kind;
                if (ka != core::NodeKind::Ocean && ka != core::NodeKind::Ponor) {
                    nextSurf[a] = b;
                }
            }
        }
    }

    // [G] 9: emit edges deterministically: surface (ascending from), then
    // Subterranean (ascending connect entity id).
    g.edges.reserve(n + subEdges.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (nextSurf[i] == kNone) continue;
        const std::uint32_t u = nextSurf[i];
        if (static_cast<std::size_t>(u) >= n) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: internal flow-next out of range");
        }
        FlowEdge e;
        e.from = static_cast<std::uint32_t>(i);
        e.to = u;
        e.kind = core::FlowEdgeKind::Surface;
        e.length = static_cast<float>(tin.vertices[i].pos.distanceTo(tin.vertices[u].pos));
        if (!std::isfinite(e.length)) {
            return core::Result<FlowGraph>::failure(
                "flow_connect.build: non-finite edge length at vertex " + std::to_string(i));
        }
        e.slope = 0.0f;
        e.connect_id = 0;
        e.breached = tin.steepestDescent(static_cast<std::uint32_t>(i)) != u;
        e.medium_type = 0;
        g.edges.push_back(e);
    }
    for (const SubEdge& se : subEdges) {
        FlowEdge e;
        e.from = se.from;
        e.to = se.to;
        e.kind = core::FlowEdgeKind::Subterranean;
        e.length = se.length;
        e.slope = 0.0f;
        e.connect_id = se.connect_id;
        e.breached = false;
        e.medium_type = se.medium_type;
        g.edges.push_back(e);
    }
    g.rebuildAdjacency();
    g.rebuildSlopes();

    // [G] 7: DAG verification + final invariants.
    const auto topo = g.topoSort();
    if (!topo.ok()) {
        return core::Result<FlowGraph>::failure("flow_connect.build: " + topo.error());
    }
    if (!g.oceanHasNoOutgoing()) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: internal: Ocean node has an outgoing edge");
    }
    if (!g.allNonOceanRouted()) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: internal: non-Ocean node has no outgoing edge");
    }
    if (!allSubterraneanHaveConnect(g)) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: internal: Subterranean edge without CONNECTS id/medium");
    }
    if (!g.allReachOcean()) {
        return core::Result<FlowGraph>::failure(
            "flow_connect.build: not all nodes reach Ocean (declared Ponor without "
            "Subterranean/Portal outlet?)");
    }
    return core::Result<FlowGraph>::success(std::move(g));
}

} // namespace riftfall::sgm::flow
