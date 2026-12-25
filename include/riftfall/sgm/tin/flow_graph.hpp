#pragma once

// Surface flow graph over a TIN (spec v2.0 Stage 3-4, §3 lines 275-345,
// §4.1-4.2, invariants B1/B2/B4/B5).
//
// HEADER-ONLY / std-only (W8 M2-prep, surface-only): no flecs, no connect
// graph, no SHM, no raster/D8/priority-flood. Routing is pure graph work over
// TIN edges: steepest descent + saddle breaching by minimax search.
// W9 will add CONNECTS/subterranean edges and Ponor/Spring outcomes; W10/W11
// add plates and SHM. The surface overload buildFlowGraph(Tin, seaLevel) is
// kept intact for those waves.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented, spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Node set = TIN vertices (FlowNode.id == index; pos/elevation copied;
//    kind copied from TinVertex.kind). Ocean classification: any node with
//    elevation <= seaLevel becomes NodeKind::Ocean (even if its TIN kind was
//    something else). Ocean nodes never get outgoing flow edges.
//
// 2. Surface routing. For every non-Ocean node v: u = Tin::steepestDescent(v)
//    (strictly lower neighbor, smaller-id tie-break). If u != v, flow-next is
//    u. A node with flow-next == v (local minimum) and kind not in
//    {Ocean, Ponor} is a depression sink. Exactly one outgoing surface edge
//    per routed node (out-degree <= 1); edges are emitted in ascending from id
//    for determinism. Edge length = CylCoord::distanceTo (wrap-aware).
//
// 3. Breaching (virtual, no relief change). Saddle height between a vertex s
//    and the ocean = min over TIN-edge paths s -> Ocean of max vertex
//    elevation on the path (vertices only; edges carry no height). We find
//    the minimax path by Dijkstra over TIN adjacency with bottleneck key
//    max(elevation on path), priority queue ordered by (bottleneck, vertex
//    id), target = first popped Ocean node. Ties are resolved deterministically
//    by (bottleneck, id) pop order and strict relaxation; neighbour lists are
//    sorted ascending. Path vertices are reoriented along the path toward the
//    Ocean (p_i -> p_{i+1}), replacing any previous flow-next of those
//    vertices; the TIN elevations are never touched (no filling/flooding).
//    An edge is marked FlowEdge::breached = true iff it differs from the pure
//    Tin::steepestDescent(from) result (added or reoriented by breaching).
//    Sinks are processed in ascending id until none remain. Every node on a
//    breach path reaches Ocean, so replacing its flow-next cannot create a
//    cycle; the built graph is additionally checked with topoSort().
//    PONOR EXCLUSION (Stage 3 "Ponor is not breaching"): breaching never
//    touches a Ponor node - it is never an intermediate or target of the
//    minimax sea path (skipped during relaxation) and reorient never assigns
//    a flow-next to it. This is NOT a claim that a TIN-kind Ponor can have no
//    outgoing surface edge: step 1 (steepest descent) still assigns `next`
//    to every non-Ocean vertex, so a TIN-kind Ponor with a strictly lower TIN
//    neighbour gets an ordinary surface edge (breached = false). Only a
//    Ponor that is also a surface sink (steepestDescent(v) == v) stays
//    without an outgoing edge. Rationale: a Ponor is a sink transition (W9
//    subterranean outlet); in the W8 surface-only graph a Ponor sink has no
//    route to Ocean, so breaching through it would both invent a surface
//    breached edge out of the Ponor and route a sink into a dead end. A
//    depression whose only TIN-adjacency route to Ocean passes through a
//    Ponor has no valid sea path and fails honestly under [G]4 (unreachable
//    Ocean); an alternate TIN path that avoids the Ponor is still found. W9
//    subterranean edges give Ponor its outlet; the W9 mixed builder
//    (flow/connect_flow.hpp [G] 5) classifies a Ponor only when it is a
//    surface sink with >= 1 Subterranean out-edge and otherwise keeps the
//    TIN kind.
//
// 4. No ocean / unreachable ocean. If seaLevel or any elevation is non-finite
//    -> failure. If no vertex has elevation <= seaLevel ("seaLevel below all
//    elevations"), or a depression cannot reach any Ocean vertex through TIN
//    adjacency (disconnected component), buildFlowGraph returns a failure
//    Result (no arbitrary kind rewrites / no invented sinks).
//
// 5. rebuildSlopes(). slope = (elev[from] - elev[to]) / length for
//    length > 1e-9, else 0 (zero-length guard; also non-finite -> 0). The
//    slope is HONEST SIGNED: plain downhill edges (including TIN steepest
//    descent) are >= 0; a breached edge that climbs from a depression toward
//    its saddle is < 0 (virtual channel). Consumers that need a downhill-only
//    slope for stream power take max(0, slope). length is unaffected.
//
// 6. topoSort(). Kahn's algorithm, upstream -> downstream (edge from -> to
//    means from appears earlier than to). Ready set = min-heap by vertex id
//    ascending (deterministic tie-break). Covers all nodes; any cycle or
//    out-of-range edge endpoint -> failure Result. accumulate() resets all
//    accumulations to 1.0, then propagates in topo order with split
//    accumulation across out-edges (owner decision variant C, see [G] 10); on
//    a cyclic graph topoSort fails and accumulation is left at the reset
//    value (idempotent).
//
// 7. B1 tension (spec Appendix B.1 vs Stage 3 breaching). Literal B1 says
//    "kind == Regular => steepestDescent(v) != v OR kind in {Ponor, Ocean}"
//    on Tin. TIN breaching must NOT change the relief and Tin::steepestDescent
//    is a pure function of baseElevation, so a terrain depression keeps
//    steepestDescent(v) == v on Tin. B1 is therefore enforced at the ROUTE
//    level on FlowGraph: every node with kind not in {Ocean, Ponor} has an
//    outgoing flow edge (allNonOceanRouted()) and every node reaches Ocean
//    (allReachOcean(), B2). Tin::steepestDescent stays unchanged.
//
// 8. connect_id reserved for W9 subterranean edges (CONNECTS entity id); it
//    is 0 for every surface edge in W8. FlowEdge::breached is a W8 marker.
//    FlowEdge::medium_type (additive W9 field, SHM FLOW_EDGE.medium_type):
//    0 = surface (W8 surface edges keep the default 0), 1 = subterranean
//    (CONNECTS SUBTERRANEAN), 2 = portal (CONNECTS PORTAL). W8 surface-only
//    builder never sets it explicitly (default 0); the W9 mixed builder in
//    flow/connect_flow.hpp fills it. This header stays std-only (no flecs).
//
// 9. B2 / B4 helpers: reachableToOcean(), allReachOcean(),
//    allNonOceanRouted(), oceanHasNoOutgoing(). Accumulation is computed in a
//    double working buffer and stored as float ([G] 10); B4 (sum of Ocean
//    accumulations == |V|) holds for every acyclic graph in which every node
//    reaches Ocean (allReachOcean) and is checked in tests with a small
//    tolerance.
//
// 10. Split accumulation across out-edges (owner decision "variant C",
//     RESOLVED B4/Stage 4 conflict). For each node v in topo order, with
//     k = out-degree(v) counting EVERY edge in g.edges whose from == v
//     (parallel/duplicate edges count as separate shares):
//       - k == 0: no propagation;
//       - k == 1: acc[to] += acc[v] (Stage 4 literal; functional routing is
//         unchanged, including exact integer accumulation values);
//       - k > 1: EQUAL SPLIT - share = acc[v] / k, added to every outgoing
//         edge's target.
//     Outgoing edges come from the rebuilt adjacency (outEdges[v] is filled in
//     g.edges order by rebuildAdjacency), so the result is deterministic and
//     independent of any stale caller cache. The working buffer is double
//     (mass-conservation precision), converted to float when written back to
//     nodes[i].accumulation. Consequence: B4 now holds for ANY acyclic graph
//     with allReachOcean, independently of branching; the old "full acc along
//     every out-edge" duplication caveat is removed. allNonOceanSingleOut() /
//     branchingNodes() in flow/connect_flow.hpp stay diagnostic helpers only
//     (not a B4 precondition).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::tin {

struct FlowNode {
    std::uint32_t id = 0;
    core::CylCoord pos;
    float elevation = 0.0f;
    float accumulation = 1.0f;
    core::NodeKind kind = core::NodeKind::Regular;
};

struct FlowEdge {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    core::FlowEdgeKind kind = core::FlowEdgeKind::Surface;
    float length = 0.0f;
    float slope = 0.0f;
    std::uint64_t connect_id = 0;  // W9 (Subterranean/CONNECTS); 0 in W8
    bool breached = false;         // W8: edge added/reoriented by breaching
    std::uint8_t medium_type = 0;  // W9 (SHM FLOW_EDGE): 0=surface, 1=subterranean, 2=portal
};

class FlowGraph {
public:
    std::vector<FlowNode> nodes;
    std::vector<FlowEdge> edges;
    std::vector<std::vector<std::uint32_t>> outEdges;  // edge indices by from
    std::vector<std::vector<std::uint32_t>> inEdges;   // edge indices by to

    const std::vector<std::uint32_t>& outEdgesOf(std::uint32_t v) const noexcept {
        static const std::vector<std::uint32_t> kEmpty;
        if (v >= outEdges.size()) return kEmpty;
        return outEdges[v];
    }

    const std::vector<std::uint32_t>& inEdgesOf(std::uint32_t v) const noexcept {
        static const std::vector<std::uint32_t> kEmpty;
        if (v >= inEdges.size()) return kEmpty;
        return inEdges[v];
    }

    // Rebuild outEdges/inEdges from nodes/edges (call after manual edits).
    void rebuildAdjacency() {
        const std::size_t n = nodes.size();
        outEdges.assign(n, {});
        inEdges.assign(n, {});
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const FlowEdge& e = edges[i];
            if (e.from < n && e.to < n) {
                outEdges[e.from].push_back(static_cast<std::uint32_t>(i));
                inEdges[e.to].push_back(static_cast<std::uint32_t>(i));
            }
        }
    }

    // See header [G] 5.
    void rebuildSlopes() {
        constexpr float kZeroLengthEps = 1e-9f;
        for (FlowEdge& e : edges) {
            if (e.from >= nodes.size() || e.to >= nodes.size()) {
                e.slope = 0.0f;
                continue;
            }
            if (!std::isfinite(e.length) || e.length <= kZeroLengthEps) {
                e.slope = 0.0f;
                continue;
            }
            const float s = (nodes[e.from].elevation - nodes[e.to].elevation) / e.length;
            e.slope = std::isfinite(s) ? s : 0.0f;
        }
    }

    // Kahn, upstream -> downstream, min-heap by id. See header [G] 6.
    core::Result<std::vector<std::uint32_t>> topoSort() const {
        const std::size_t n = nodes.size();
        std::vector<std::vector<std::uint32_t>> out(n);
        std::vector<std::uint32_t> indeg(n, 0);
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const FlowEdge& e = edges[ei];
            if (e.from >= n || e.to >= n) {
                return core::Result<std::vector<std::uint32_t>>::failure(
                    "flow_graph.topoSort: edge " + std::to_string(ei) + " endpoint out of range");
            }
            out[e.from].push_back(e.to);
            ++indeg[e.to];
        }
        std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<std::uint32_t>>
            ready;
        for (std::size_t i = 0; i < n; ++i) {
            if (indeg[i] == 0) ready.push(static_cast<std::uint32_t>(i));
        }
        std::vector<std::uint32_t> order;
        order.reserve(n);
        while (!ready.empty()) {
            const std::uint32_t v = ready.top();
            ready.pop();
            order.push_back(v);
            for (std::uint32_t to : out[v]) {
                if (indeg[to] > 0) {
                    --indeg[to];
                    if (indeg[to] == 0) ready.push(to);
                }
            }
        }
        if (order.size() != n) {
            return core::Result<std::vector<std::uint32_t>>::failure(
                "flow_graph.topoSort: cycle detected");
        }
        return core::Result<std::vector<std::uint32_t>>::success(std::move(order));
    }

    // Reset accumulation to 1.0 and propagate downstream in topo order using
    // EQUAL SPLIT across out-edges for branching nodes (out-degree > 1);
    // out-degree <= 1 keeps the Stage 4 literal behaviour. Owner decision
    // "variant C"; see header [G] 6 and [G] 10. Idempotent; no-op propagation
    // on a cyclic graph leaves accumulation at the reset value.
    void accumulate() {
        for (FlowNode& n : nodes) n.accumulation = 1.0f;
        const auto order = topoSort();
        if (!order.ok()) return;
        rebuildAdjacency();  // deterministic: outEdges[v] in g.edges order
        const std::size_t n = nodes.size();
        std::vector<double> acc(n, 1.0);
        for (std::uint32_t v : order.value()) {
            const std::vector<std::uint32_t>& out = outEdges[v];
            const std::size_t k = out.size();
            if (k == 0) continue;
            if (k == 1) {
                // Stage 4 literal for functional routing (unchanged).
                acc[edges[out[0]].to] += acc[v];
                continue;
            }
            // Variant C: equal split; every outgoing edge (including parallel
            // or duplicate edges) receives its own share.
            const double share = acc[v] / static_cast<double>(k);
            for (std::uint32_t ei : out) {
                acc[edges[ei].to] += share;
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            nodes[i].accumulation = static_cast<float>(acc[i]);
        }
    }

    // B2 helper: nodes that can reach an Ocean node following out-edges.
    std::vector<char> reachableToOcean() const {
        const std::size_t n = nodes.size();
        std::vector<char> reach(n, 0);
        std::vector<std::vector<std::uint32_t>> rev(n);
        for (const FlowEdge& e : edges) {
            if (e.from < n && e.to < n) rev[e.to].push_back(e.from);
        }
        std::vector<std::uint32_t> stack;
        for (std::size_t i = 0; i < n; ++i) {
            if (nodes[i].kind == core::NodeKind::Ocean) {
                reach[i] = 1;
                stack.push_back(static_cast<std::uint32_t>(i));
            }
        }
        while (!stack.empty()) {
            const std::uint32_t cur = stack.back();
            stack.pop_back();
            for (std::uint32_t up : rev[cur]) {
                if (!reach[up]) {
                    reach[up] = 1;
                    stack.push_back(up);
                }
            }
        }
        return reach;
    }

    bool allReachOcean() const {
        const std::vector<char> reach = reachableToOcean();
        for (char r : reach) {
            if (!r) return false;
        }
        return true;
    }

    // Route-level B1: every node is Ocean/Ponor or has at least one out-edge.
    bool allNonOceanRouted() const {
        std::vector<char> hasOut(nodes.size(), 0);
        for (const FlowEdge& e : edges) {
            if (e.from < nodes.size()) hasOut[e.from] = 1;
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].kind == core::NodeKind::Ocean ||
                nodes[i].kind == core::NodeKind::Ponor) {
                continue;
            }
            if (!hasOut[i]) return false;
        }
        return true;
    }

    bool oceanHasNoOutgoing() const {
        for (const FlowEdge& e : edges) {
            if (e.from < nodes.size() && nodes[e.from].kind == core::NodeKind::Ocean) {
                return false;
            }
        }
        return true;
    }
};

namespace detail {

// Minimax path from start to the nearest Ocean vertex over TIN adjacency.
// Returns the vertex path [start, ..., ocean] or nullopt. See header [G] 3.
inline std::optional<std::vector<std::uint32_t>> minimaxPathToOcean(
    const Tin& tin, const std::vector<FlowNode>& nodes, std::uint32_t start) {
    const std::size_t n = nodes.size();
    const double kInf = std::numeric_limits<double>::infinity();
    const std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    std::vector<double> dist(n, kInf);
    std::vector<std::uint32_t> parent(n, kNone);
    std::vector<char> done(n, 0);
    using QItem = std::pair<double, std::uint32_t>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;

    dist[start] = static_cast<double>(nodes[start].elevation);
    pq.push({dist[start], start});

    while (!pq.empty()) {
        const QItem top = pq.top();
        pq.pop();
        const double d = top.first;
        const std::uint32_t u = top.second;
        if (done[u]) continue;
        if (d != dist[u]) continue;
        done[u] = 1;
        if (nodes[u].kind == core::NodeKind::Ocean) {
            std::vector<std::uint32_t> path;
            std::uint32_t cur = u;
            for (;;) {
                path.push_back(cur);
                if (cur == start) break;
                if (parent[cur] == kNone) return std::nullopt;
                cur = parent[cur];
            }
            std::reverse(path.begin(), path.end());
            return path;
        }
        for (std::uint32_t nb : tin.neighbors(u)) {
            if (done[nb]) continue;
            // [G]3: Ponor is never an intermediate or target of a breach path.
            if (nodes[nb].kind == core::NodeKind::Ponor) continue;
            const double cand = std::max(d, static_cast<double>(nodes[nb].elevation));
            if (cand < dist[nb]) {
                dist[nb] = cand;
                parent[nb] = u;
                pq.push({cand, nb});
            }
        }
    }
    return std::nullopt;
}

} // namespace detail

// Surface-only flow graph builder. See header [G] 1-4, 7-8.
inline core::Result<FlowGraph> buildFlowGraph(const Tin& tin, float seaLevel) {
    if (!std::isfinite(seaLevel)) {
        return core::Result<FlowGraph>::failure("flow_graph.build: non-finite seaLevel");
    }
    const std::size_t n = tin.vertices.size();
    if (n == 0) {
        return core::Result<FlowGraph>::failure("flow_graph.build: tin has no vertices");
    }
    if (n > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) - 1) {
        return core::Result<FlowGraph>::failure("flow_graph.build: too many vertices");
    }

    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    FlowGraph g;
    g.nodes.reserve(n);
    std::size_t oceanCount = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const TinVertex& v = tin.vertices[i];
        if (!std::isfinite(v.baseElevation)) {
            return core::Result<FlowGraph>::failure("flow_graph.build: non-finite elevation at vertex " +
                                                    std::to_string(i));
        }
        FlowNode node;
        node.id = static_cast<std::uint32_t>(i);
        node.pos = v.pos;
        node.elevation = v.baseElevation;
        node.accumulation = 1.0f;
        node.kind = v.kind;
        if (node.elevation <= seaLevel) {
            node.kind = core::NodeKind::Ocean;
            ++oceanCount;
        }
        g.nodes.push_back(node);
    }
    if (oceanCount == 0) {
        return core::Result<FlowGraph>::failure(
            "flow_graph.build: no Ocean node (seaLevel below all elevations)");
    }

    // Step 1: steepest-descent surface next pointers. Every non-Ocean vertex
    // with a strictly lower TIN neighbour is routed here - including a
    // TIN-kind Ponor, which then gets an ordinary surface edge (breached =
    // false). A Ponor with no lower neighbour stays a surface sink
    // (next == kNone) and is excluded from breaching in step 2 (header [G]3).
    std::vector<std::uint32_t> next(n, kNone);
    for (std::size_t i = 0; i < n; ++i) {
        if (g.nodes[i].kind == core::NodeKind::Ocean) continue;
        const std::uint32_t u = tin.steepestDescent(static_cast<std::uint32_t>(i));
        if (u != static_cast<std::uint32_t>(i)) {
            if (u >= n) {
                return core::Result<FlowGraph>::failure(
                    "flow_graph.build: steepestDescent returned out-of-range vertex");
            }
            next[i] = u;
        }
    }

    // Step 2: breach every remaining non-Ocean, non-Ponor sink (ascending id).
    // A Ponor sink is never breached or reoriented; breaching also never
    // replaces a Ponor's step-1 surface edge (it is never on a breach path).
    for (std::size_t s = 0; s < n; ++s) {
        std::size_t idx = s;
        for (;;) {
            // Find the next sink at or after idx.
            while (idx < n) {
                const core::NodeKind k = g.nodes[idx].kind;
                if (k != core::NodeKind::Ocean && k != core::NodeKind::Ponor &&
                    next[idx] == kNone) {
                    break;
                }
                ++idx;
            }
            if (idx >= n) break;
            const std::uint32_t sink = static_cast<std::uint32_t>(idx);
            const auto path =
                detail::minimaxPathToOcean(tin, g.nodes, sink);
            if (!path.has_value()) {
                return core::Result<FlowGraph>::failure(
                    "flow_graph.build: depression at vertex " + std::to_string(sink) +
                    " cannot reach Ocean through TIN edges");
            }
            const std::vector<std::uint32_t>& p = path.value();
            // Orient the path toward Ocean. The last vertex is an Ocean node
            // (never assigned an outgoing edge); Ponor is never reoriented
            // either ([G]3; it is already excluded from the search).
            for (std::size_t pi = 0; pi + 1 < p.size(); ++pi) {
                const std::uint32_t a = p[pi];
                const std::uint32_t b = p[pi + 1];
                if (a < n && b < n) {
                    const core::NodeKind ka = g.nodes[a].kind;
                    if (ka != core::NodeKind::Ocean && ka != core::NodeKind::Ponor) {
                        next[a] = b;
                    }
                }
            }
            ++idx;  // sink itself is now routed
        }
    }

    // Build edges in ascending from id (out-degree <= 1).
    g.edges.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (next[i] == kNone) continue;
        const std::uint32_t u = next[i];
        if (u >= n) {
            return core::Result<FlowGraph>::failure(
                "flow_graph.build: internal flow-next out of range");
        }
        FlowEdge e;
        e.from = static_cast<std::uint32_t>(i);
        e.to = u;
        e.kind = core::FlowEdgeKind::Surface;
        e.length = static_cast<float>(
            tin.vertices[i].pos.distanceTo(tin.vertices[u].pos));
        if (!std::isfinite(e.length)) {
            return core::Result<FlowGraph>::failure(
                "flow_graph.build: non-finite edge length at vertex " + std::to_string(i));
        }
        e.slope = 0.0f;
        e.connect_id = 0;
        e.breached = tin.steepestDescent(static_cast<std::uint32_t>(i)) != u;
        g.edges.push_back(e);
    }
    g.rebuildAdjacency();

    // Guarantee acyclicity (should hold by construction; verify cheaply).
    const auto topo = g.topoSort();
    if (!topo.ok()) {
        return core::Result<FlowGraph>::failure("flow_graph.build: internal cycle: " +
                                                topo.error());
    }
    return core::Result<FlowGraph>::success(std::move(g));
}

} // namespace riftfall::sgm::tin
