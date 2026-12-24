#pragma once

// River network extraction from a FlowGraph (spec v2.0 Stage 5, §5 lines
// 346-356; §4.1 RiverReach/RiverNetwork lines 144-156; §4.3 SHM RIVER_REACH;
// invariant B6; milestones M3/M4; W13).
//
// HEADER-ONLY / std-only: no flecs, no .cpp, no SHM/noise/plate includes.
// Depends only on core (CylCoord/Result/FlowEdgeKind/NodeKind) and the W8
// surface FlowGraph header (tin/flow_graph.hpp). A FlowGraph built by the W9
// mixed builder (flow/connect_flow.hpp) is accepted through the same
// tin::FlowGraph type - this header never includes flecs.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Channel edge rule [G]. An edge e = (from -> to) is a river channel iff:
//      - (includeSubterranean || e.kind != Subterranean), AND
//      - nodes[from].kind != Ocean, AND
//      - nodes[from].accumulation > aCrit   (STRICT greater-than).
//    "from" accumulation is used (the flow leaving `from` exceeds the
//    threshold); the `to` accumulation is not consulted. Ocean nodes are never
//    channel sources even if a hand-built graph gives them an outgoing edge
//    (W8/W9 never emit outgoing Ocean edges anyway). Subterranean edges
//    (CONNECTS Subterranean/Portal, medium_type 1/2) participate in the
//    channel subgraph exactly like Surface edges, so mixed rivers
//    Surface -> Ponor -> Subterranean -> Spring -> Surface -> Ocean are
//    extracted as one continuous network (different reaches per kind segment).
//    The input FlowGraph is NOT mutated and accumulation is NOT recomputed
//    here: Stage 5 input is "FlowGraph with accumulation" - the caller runs
//    g.accumulate() (W8) first. A fresh graph with accumulation == 1.0 on
//    every node yields no channels for aCrit >= 1.0.
//
// 2. Strahler order on the channel subgraph [G]. Computed in the graph's
//    topological order (FlowGraph::topoSort()): for node v, look at the orders
//    of all channel edges entering v (an incoming edge carries the order of
//    its `from` node):
//      - no incoming channel edge: order(v) = 1 if v has at least one outgoing
//        channel edge, else 0 (node outside the channel subgraph);
//      - otherwise max order m over incoming edges; if at least TWO incoming
//        edges have order m -> order(v) = m + 1, else m (n into n+1 -> n+1).
//    The order of a channel edge e = (u -> v) is order(u). This makes a
//    confluence edge carry the newly merged order and a source edge carry 1.
//    Subterranean edges are ordinary channel edges for Strahler (mixed river
//    order continues through Ponor/Subterranean/Spring without reset).
//
// 3. Segmentation into RiverReach [G]. Channel edges are partitioned into
//    maximal simple chains. Edge e = (u -> v) and the unique channel edge
//    f = (v -> w) continue the SAME reach iff at v:
//      - v has exactly ONE incoming channel edge and ONE outgoing channel
//        edge, AND
//      - kind(e) == kind(f), AND
//      - order(e) == order(f).
//    Consequently a new reach starts at:
//      - a channel source (no incoming channel edge);
//      - a kind change (Surface <-> Subterranean, e.g. Ponor/Spring/cave/
//        portal transitions);
//      - a Strahler change;
//      - ANY confluence (in-degree > 1), even when the merged order equals the
//        largest incoming order (e.g. 1 flowing into a 2): the downstream edge
//        begins a new reach carrying the merged order;
//      - ANY branching (out-degree > 1): the edge entering the branch node
//        ends there and EACH outgoing channel edge starts its own new reach
//        (conservative branch split, keyed by (kind, strahler, branch)).
//    A reach ends at an Ocean node (downstream == the Ocean node id, the
//    Ocean point is the last polyline point), at a branching/confluence node
//    (next edge starts a new reach), or at a channel dead end (node with no
//    outgoing channel edge).
//    Partition invariant: every channel edge belongs to EXACTLY ONE reach
//    (no losses, no duplicates); this is verified inside the extractor and an
//    internal violation returns a failure Result.
//
// 4. Polyline geometry and seam unwrap (B6) [G]. The polyline of a reach is
//    the sequence of FlowNode.pos of its node chain upstream -> downstream
//    (k edges -> k+1 points, so polyline.size() >= 2). Latitude and z are
//    copied from the node position. Longitude is unwrapped across the
//    cylinder seam:
//      - FIRST point is CANONICAL: lon = wrapLon(nodes[upstream].pos.lon) in
//        [0, 2*pi);
//      - every next point: d = wrapSigned(nodes[id].pos.lon - prevLon) in
//        [-pi, pi]; nextLon = prevLon + d. Later points may therefore be
//        negative or >= 2*pi (universal cover), keeping the polyline
//        continuous across the seam.
//      - B6 requires |dlon| < pi between consecutive points. If the shortest
//        arc is exactly pi (antipodal nodes) the wrap direction is ambiguous;
//        the extractor returns a failure Result instead of wrapping silently.
//    upstream = node id of the first polyline point, downstream = node id of
//    the last polyline point.
//
// 5. Deterministic reach order [G]. Reaches are emitted sorted by:
//      (topoSort rank of upstream, downstream id, kind code, strahler,
//       start edge index)
//    where the final start-edge index (index in g.edges) is a total
//    tie-break. Two extractions on the same graph are bitwise identical
//    (no unordered containers, no pointer-order dependence).
//
// 6. Validation and adjacency [G]. Failure cases (Result::failure):
//      - aCrit non-finite or < 0;
//      - nodes[i].id != i (FlowNode.id == index contract of W8/W9);
//      - non-finite node pos.lon/pos.lat or node accumulation;
//      - edge endpoint from/to >= nodes.size();
//      - topoSort failure (ANY cycle, including a self-loop);
//      - antipodal polyline segment (|dlon| == pi, see [G] 4);
//      - internal partition violation (defensive).
//    The cached g.outEdges/inEdges adjacency is NOT trusted: local channel
//    adjacency is derived directly from g.edges in edge-index order, so a
//    stale cache on a hand-built graph cannot corrupt the result. An empty
//    graph (no nodes, no edges) yields a success with an empty network.
//
// 7. Compatibility with W11/W12. RiverReach fields map 1:1 to
//    bake::RiverReachInput {upstream, downstream, polyline, strahler, kind};
//    kind code is core::FlowEdgeKind's uint8 value (Surface = 0,
//    Subterranean = 1). This header deliberately does not include bake/ so
//    river stays independent of SHM; tests convert explicitly.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"

namespace riftfall::sgm::river {

// One river reach (spec §4.1 / §4.3 RIVER_REACH with materialized polyline).
//
// W15/M8 additive metadata (trailing fields with defaults, §Stage 9):
//   channelWidth      W ~ A^0.5 (radians, lon/lat metric)
//   floodplainWidth   ~2-3 W (radians; spec "плоская область шириной ~2-3 W")
//   meanderAmplitude  meander amplitude ~ A^(-1/2) (radians)
// They are filled by river/streamlines.hpp (streamlinesRefine) and default to
// 0 for a network produced by the W13 extractor before refinement. Appending
// defaulted members keeps existing 5-field aggregate initialization and all
// W13/W11 comparisons source-compatible.
struct RiverReach {
    std::uint32_t upstream = 0;
    std::uint32_t downstream = 0;
    std::vector<core::CylCoord> polyline;
    std::int32_t strahler = 0;
    core::FlowEdgeKind kind = core::FlowEdgeKind::Surface;
    float channelWidth = 0.0f;      // W15/M8: W ~ A^0.5 (rad)
    float floodplainWidth = 0.0f;   // W15/M8: floodplainFactor * W (rad)
    float meanderAmplitude = 0.0f;  // W15/M8: meanderBaseAmplitude * A^-0.5 (rad)
};

// Extraction options. aCrit default 32.0 is the middle of the spec Stage 5
// empirical band (~10-100) [G]. includeSubterranean = false restricts the
// channel subgraph to Surface edges (no cave/portal reaches).
struct RiverExtractOptions {
    float aCrit = 32.0f;
    bool includeSubterranean = true;
};

struct RiverNetwork {
    std::vector<RiverReach> reaches;

    // Number of reaches with the given flow-edge kind.
    std::size_t countOfKind(core::FlowEdgeKind kind) const noexcept {
        std::size_t c = 0;
        for (const RiverReach& r : reaches) {
            if (r.kind == kind) ++c;
        }
        return c;
    }

    // Total number of polyline points across all reaches.
    std::size_t totalPolylinePoints() const noexcept {
        std::size_t c = 0;
        for (const RiverReach& r : reaches) c += r.polyline.size();
        return c;
    }

    // Maximum Strahler order over all reaches (0 when empty).
    std::int32_t maxStrahler() const noexcept {
        std::int32_t best = 0;
        for (const RiverReach& r : reaches) {
            if (r.strahler > best) best = r.strahler;
        }
        return best;
    }

    // Spec §4.1 convenience entry points; definitions below.
    static core::Result<RiverNetwork> extractFromFlowGraph(const tin::FlowGraph& g,
                                                           float aCrit);
    static core::Result<RiverNetwork> extractFromFlowGraph(
        const tin::FlowGraph& g, const RiverExtractOptions& options);
};

// Extract a RiverNetwork from a FlowGraph with valid accumulation. See header
// [G] 1-6 for the exact rules.
inline core::Result<RiverNetwork> extractRiverNetwork(const tin::FlowGraph& g,
                                                      const RiverExtractOptions& options) {
    using Res = core::Result<RiverNetwork>;
    using tin::FlowEdge;
    using tin::FlowNode;

    if (!std::isfinite(options.aCrit) || !(options.aCrit >= 0.0f)) {
        return Res::failure("river.extract: aCrit must be finite and >= 0");
    }

    const std::size_t n = g.nodes.size();
    const std::size_t m = g.edges.size();

    // [G] 6: node validation.
    for (std::size_t i = 0; i < n; ++i) {
        const FlowNode& nd = g.nodes[i];
        if (nd.id != static_cast<std::uint32_t>(i)) {
            return Res::failure("river.extract: node " + std::to_string(i) +
                                " has id " + std::to_string(nd.id) +
                                " (id must equal index)");
        }
        if (!std::isfinite(nd.pos.lon) || !std::isfinite(nd.pos.lat)) {
            return Res::failure("river.extract: node " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!std::isfinite(nd.accumulation)) {
            return Res::failure("river.extract: node " + std::to_string(i) +
                                " has non-finite accumulation");
        }
    }

    // [G] 6: edge endpoint validation (before the empty-graph shortcut so an
    // edgeless-free graph with invalid edges fails).
    for (std::size_t ei = 0; ei < m; ++ei) {
        const FlowEdge& e = g.edges[ei];
        if (e.from >= n || e.to >= n) {
            return Res::failure("river.extract: edge " + std::to_string(ei) +
                                " endpoint out of range (from=" + std::to_string(e.from) +
                                ", to=" + std::to_string(e.to) + ", nodes=" +
                                std::to_string(n) + ")");
        }
    }

    if (n == 0) {
        return Res::success(RiverNetwork{});
    }

    // [G] 6: topological order (cycle -> failure) + deterministic rank.
    const auto topoRes = g.topoSort();
    if (!topoRes.ok()) {
        return Res::failure("river.extract: " + topoRes.error());
    }
    const std::vector<std::uint32_t>& topo = topoRes.value();
    std::vector<std::uint32_t> topoRank(n, 0);
    for (std::size_t k = 0; k < topo.size(); ++k) {
        topoRank[static_cast<std::size_t>(topo[k])] = static_cast<std::uint32_t>(k);
    }

    // [G] 1: channel edge classification + local adjacency (edge-index order).
    std::vector<char> isChannel(m, 0);
    std::vector<std::vector<std::uint32_t>> chOut(n);
    std::vector<std::vector<std::uint32_t>> chIn(n);
    for (std::size_t ei = 0; ei < m; ++ei) {
        const FlowEdge& e = g.edges[ei];
        if (!options.includeSubterranean && e.kind == core::FlowEdgeKind::Subterranean) {
            continue;
        }
        const FlowNode& from = g.nodes[e.from];
        if (from.kind == core::NodeKind::Ocean) continue;
        if (!(from.accumulation > options.aCrit)) continue;  // strict >
        isChannel[ei] = 1;
        chOut[e.from].push_back(static_cast<std::uint32_t>(ei));
        chIn[e.to].push_back(static_cast<std::uint32_t>(ei));
    }

    // [G] 2: Strahler node orders in topological order.
    std::vector<std::int32_t> nodeOrder(n, 0);
    for (std::uint32_t v : topo) {
        std::int32_t maxOrd = 0;
        int cntMax = 0;
        for (std::uint32_t ei : chIn[v]) {
            const std::int32_t ord = nodeOrder[g.edges[ei].from];
            if (ord > maxOrd) {
                maxOrd = ord;
                cntMax = 1;
            } else if (ord == maxOrd && ord > 0) {
                ++cntMax;
            }
        }
        if (maxOrd == 0) {
            nodeOrder[v] = chOut[v].empty() ? 0 : 1;
        } else {
            nodeOrder[v] = (cntMax >= 2) ? (maxOrd + 1) : maxOrd;
        }
    }

    // Edge order = order of the edge's `from` node [G] 2.
    std::vector<std::int32_t> edgeOrder(m, 0);
    for (std::size_t ei = 0; ei < m; ++ei) {
        if (isChannel[ei]) edgeOrder[ei] = nodeOrder[g.edges[ei].from];
    }

    // [G] 3: a channel edge starts a new reach unless exactly one incoming
    // channel edge with the same kind/order can continue into it.
    auto isStartEdge = [&](std::uint32_t ei) -> bool {
        const FlowEdge& e = g.edges[ei];
        const std::uint32_t u = e.from;
        if (chIn[u].size() != 1 || chOut[u].size() != 1) return true;
        const std::uint32_t p = chIn[u][0];
        if (g.edges[p].kind != e.kind) return true;
        if (edgeOrder[p] != edgeOrder[ei]) return true;
        return false;
    };

    struct Entry {
        RiverReach reach;
        std::uint32_t startEdge = 0;
    };
    std::vector<Entry> entries;
    std::vector<std::uint32_t> covered(m, 0);  // per-edge coverage counter

    auto unwrapPoint = [&](const FlowNode& nd, double prevLon,
                           double& outLon) -> bool {
        double d = nd.pos.lon - prevLon;
        d = std::fmod(d, core::kTwoPi);
        if (d > core::kPi) {
            d -= core::kTwoPi;
        } else if (d < -core::kPi) {
            d += core::kTwoPi;
        }
        if (!(std::abs(d) < core::kPi)) return false;  // antipodal -> B6 failure
        outLon = prevLon + d;
        return std::isfinite(outLon);
    };

    for (std::size_t si = 0; si < m; ++si) {
        if (!isChannel[si]) continue;
        if (!isStartEdge(static_cast<std::uint32_t>(si))) continue;

        const std::uint32_t start = static_cast<std::uint32_t>(si);
        const core::FlowEdgeKind reachKind = g.edges[start].kind;
        const std::int32_t reachOrder = edgeOrder[start];

        std::vector<std::uint32_t> chainNodes;
        chainNodes.push_back(g.edges[start].from);
        std::uint32_t cur = start;
        for (;;) {
            covered[cur] += 1;
            if (covered[cur] > 1) {
                return Res::failure("river.extract: internal partition error - edge " +
                                    std::to_string(cur) + " covered twice");
            }
            const FlowEdge& ce = g.edges[cur];
            chainNodes.push_back(ce.to);
            if (ce.kind != reachKind || edgeOrder[cur] != reachOrder) {
                return Res::failure("river.extract: internal partition error - kind/order drift");
            }
            const std::uint32_t v = ce.to;
            if (chOut[v].size() != 1 || chIn[v].size() != 1) break;
            const std::uint32_t nxt = chOut[v][0];
            const FlowEdge& ne = g.edges[nxt];
            if (ne.kind != ce.kind) break;
            if (edgeOrder[nxt] != edgeOrder[cur]) break;
            cur = nxt;
        }
        if (chainNodes.size() < 2) {
            return Res::failure("river.extract: internal reach with < 2 nodes");
        }

        // [G] 4: polyline with seam unwrap (first point canonical).
        RiverReach reach;
        reach.upstream = chainNodes.front();
        reach.downstream = chainNodes.back();
        reach.strahler = reachOrder;
        reach.kind = reachKind;
        reach.polyline.reserve(chainNodes.size());
        for (std::size_t k = 0; k < chainNodes.size(); ++k) {
            const FlowNode& nd = g.nodes[chainNodes[k]];
            core::CylCoord p = nd.pos;
            if (k == 0) {
                p.lon = core::wrapLon(nd.pos.lon);
                if (!std::isfinite(p.lon)) {
                    return Res::failure("river.extract: non-finite canonical lon at node " +
                                        std::to_string(nd.id));
                }
            } else {
                const double prevLon = reach.polyline.back().lon;
                double nextLon = 0.0;
                if (!unwrapPoint(nd, prevLon, nextLon)) {
                    return Res::failure(
                        "river.extract: reach from node " + std::to_string(reach.upstream) +
                        " breaks B6 continuity at node " + std::to_string(nd.id) +
                        " (|dlon| >= pi)");
                }
                p.lon = nextLon;
            }
            reach.polyline.push_back(p);
        }

        Entry entry;
        entry.reach = std::move(reach);
        entry.startEdge = start;
        entries.push_back(std::move(entry));
    }

    // [G] 3: defensive partition check - every channel edge covered once.
    for (std::size_t ei = 0; ei < m; ++ei) {
        if (isChannel[ei]) {
            if (covered[ei] != 1) {
                return Res::failure("river.extract: internal partition error - channel edge " +
                                    std::to_string(ei) + " covered " +
                                    std::to_string(covered[ei]) + " times");
            }
        } else if (covered[ei] != 0) {
            return Res::failure("river.extract: internal partition error - non-channel edge " +
                                std::to_string(ei) + " covered");
        }
    }

    // [G] 5: deterministic order.
    std::sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) {
        const std::uint32_t ra = topoRank[a.reach.upstream];
        const std::uint32_t rb = topoRank[b.reach.upstream];
        if (ra != rb) return ra < rb;
        if (a.reach.downstream != b.reach.downstream) {
            return a.reach.downstream < b.reach.downstream;
        }
        const std::uint8_t ka = static_cast<std::uint8_t>(a.reach.kind);
        const std::uint8_t kb = static_cast<std::uint8_t>(b.reach.kind);
        if (ka != kb) return ka < kb;
        if (a.reach.strahler != b.reach.strahler) {
            return a.reach.strahler < b.reach.strahler;
        }
        return a.startEdge < b.startEdge;
    });

    RiverNetwork network;
    network.reaches.reserve(entries.size());
    for (Entry& e : entries) network.reaches.push_back(std::move(e.reach));
    return Res::success(std::move(network));
}

// aCrit overload (default options: includeSubterranean = true).
inline core::Result<RiverNetwork> extractRiverNetwork(const tin::FlowGraph& g, float aCrit) {
    RiverExtractOptions options;
    options.aCrit = aCrit;
    return extractRiverNetwork(g, options);
}

inline core::Result<RiverNetwork> RiverNetwork::extractFromFlowGraph(
    const tin::FlowGraph& g, float aCrit) {
    return extractRiverNetwork(g, aCrit);
}

inline core::Result<RiverNetwork> RiverNetwork::extractFromFlowGraph(
    const tin::FlowGraph& g, const RiverExtractOptions& options) {
    return extractRiverNetwork(g, options);
}

}  // namespace riftfall::sgm::river
