#pragma once

// Stream Power iterative erosion (spec v2.0 Stage 6, §5 lines 357-395;
// Appendix A StreamPower/StreamPowerParams; milestone M5; W13).
//
// HEADER-ONLY / std-only: no flecs, no .cpp. Depends only on core types and
// the std-only W8/W9 FlowGraph + Tin headers (tin/flow_graph.hpp,
// tin/tin.hpp).
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. Params and defaults [G]. StreamPowerParams mirrors the spec fields
//    (K_surface, K_subterranean, U_surface, U_subterranean, m, n, iterations,
//    dt). Defaults are valid and conservative:
//      K_surface = 1.0, K_subterranean = 0.1   (K_sub << K_surf)
//      U_surface = 0.0, U_subterranean = 0.0   (no uplift)
//      m = 0.5, n = 1.0, iterations = 0, dt = 0.0
//    (iterations = 0 / dt = 0 are no-ops).
//
// 2. Validation [G]. Result::failure when:
//      - any of K_surface, K_subterranean, U_surface, U_subterranean, m, n,
//        dt is non-finite;
//      - K_surface < 0 or K_subterranean < 0;
//      - m < 0 or n < 0;
//      - dt < 0;
//      - iterations < 0;
//      - g.nodes.size() != tin.vertices.size() (graph/TIN mismatch);
//      - g.nodes[i].id != i or tin.vertices[i].id != i (id == index);
//      - any initial g.nodes[i].elevation or tin.vertices[i].baseElevation is
//        non-finite.
//    U_surface / U_subterranean are allowed to be any finite SIGNED value
//    (positive = uplift, negative = subsidence/deposition) - only finiteness
//    is required. K, m, n, dt are non-negative (0 valid).
//
// 3. Iteration (spec lines 364-389) with [G] refinements. For each
//    it in [0, iterations):
//      a) g.rebuildSlopes();                        (signed slope, W8 [G] 5)
//      b) order = g.topoSort(); !ok -> failure (cycle / bad endpoint);
//      c) g.accumulate();                           (resets A = 1, propagates)
//      d) for every node in ascending index order:
//           if kind == Ocean -> skip (elevation and TIN untouched);
//           S_avg = sum over out-edges e of e.slope * w(e)
//                   / max(sum w(e), 1e-6)
//             with w(Surface) = 1.0, w(Subterranean) = 0.5 [G];
//           S_avg = max(0.0f, S_avg) [G: a breached uphill edge (negative
//             slope, W8 [G]5) never produces uplift; the clamped average is
//             used in pow];
//           K = (kind == Regular || kind == Spring) ? K_surface
//                                                   : K_subterranean;
//           U = (kind == Regular) ? U_surface : U_subterranean;
//             (Ponor / Confluence / non-Regular use K_sub/U_sub; Spring uses
//              K_surface + U_sub [G], spec lines 378-380 verbatim)
//           A = max(0.0f, node.accumulation) [G clamp; accumulate already
//             yields >= 1];
//           erosionTerm = K * pow(A, m) * pow(S_avg, n);
//           delta = dt * (U - erosionTerm);
//           newElevation = node.elevation + delta;
//           node.elevation = newElevation;
//           tin.vertices[node.id].baseElevation = newElevation;
//         Finite guards [G]: erosionTerm, delta and newElevation must be
//         finite; otherwise failure. The guard runs BEFORE committing the
//         node, so the offending node keeps its old elevation; however nodes
//         already updated in this iteration and earlier completed iterations
//         REMAIN mutated on failure (no rollback - documented failure
//         semantics; callers that need atomicity work on copies).
//         A node with no outgoing edges (e.g. a hand-built dead end) has
//         wsum == 0 -> S_avg == 0 (erosionTerm == 0 unless n == 0).
//      e) reroute cadence [G]: the optional reroute callback is invoked AFTER
//         every 100 COMPLETED iterations: at it == 99, 199, 299, ... i.e.
//         ((it + 1) % 100 == 0). It is NOT called at it == 0. Therefore
//         iterations = 250 -> 2 calls (after 100 and 200), iterations = 100
//         -> 1 call, iterations = 99 -> 0 calls. If the callback is empty it
//         is not called. A callback failure propagates immediately as a
//         failure Result (message prefixed "stream_power.reroute: "). After a
//         successful callback the node count/id==index contract is rechecked
//         (a callback must keep the TIN node set; it normally rebuilds edges
//         only) - violation returns failure.
//
// 4. Slope weights [G]: out-edge weighted average with Surface weight 1.0 and
//    Subterranean weight 0.5; denominator clamped by max(wsum, 1e-6f) (spec
//    line 376).
//
// 5. Determinism [G]: nodes are updated in ascending index order; slopes and
//    accumulation are frozen for the whole node loop of one iteration; no
//    randomness. Two identical runs produce bitwise identical elevations and
//    tin.vertices[].baseElevation == g.nodes[].elevation after every
//    successful run.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::erosion {

struct StreamPowerParams {
    float K_surface = 1.0f;
    float K_subterranean = 0.1f;
    float U_surface = 0.0f;
    float U_subterranean = 0.0f;
    float m = 0.5f;
    float n = 1.0f;
    int iterations = 0;
    float dt = 0.0f;
};

// Optional re-route callback: rebuilds flow routing (steepest descent +
// breaching + Ponor/Spring, or any caller-supplied reroute) between chunks of
// 100 completed iterations. Must keep the TIN node set (count and id==index).
using RerouteCallback = std::function<core::Result<void>(tin::FlowGraph&, tin::Tin&)>;

namespace detail {

inline bool spFinite(float v) noexcept { return std::isfinite(v); }

inline core::Result<void> validateStreamPowerInput(const tin::FlowGraph& g,
                                                   const tin::Tin& tin,
                                                   const StreamPowerParams& p) {
    using Res = core::Result<void>;
    if (!spFinite(p.K_surface) || p.K_surface < 0.0f) {
        return Res::failure("stream_power: K_surface must be finite and >= 0");
    }
    if (!spFinite(p.K_subterranean) || p.K_subterranean < 0.0f) {
        return Res::failure("stream_power: K_subterranean must be finite and >= 0");
    }
    if (!spFinite(p.U_surface)) {
        return Res::failure("stream_power: U_surface must be finite");
    }
    if (!spFinite(p.U_subterranean)) {
        return Res::failure("stream_power: U_subterranean must be finite");
    }
    if (!spFinite(p.m) || p.m < 0.0f) {
        return Res::failure("stream_power: m must be finite and >= 0");
    }
    if (!spFinite(p.n) || p.n < 0.0f) {
        return Res::failure("stream_power: n must be finite and >= 0");
    }
    if (!spFinite(p.dt) || p.dt < 0.0f) {
        return Res::failure("stream_power: dt must be finite and >= 0");
    }
    if (p.iterations < 0) {
        return Res::failure("stream_power: iterations must be >= 0");
    }
    if (g.nodes.size() != tin.vertices.size()) {
        return Res::failure("stream_power: graph/tin node count mismatch (graph=" +
                            std::to_string(g.nodes.size()) + ", tin=" +
                            std::to_string(tin.vertices.size()) + ")");
    }
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        if (g.nodes[i].id != static_cast<std::uint32_t>(i)) {
            return Res::failure("stream_power: graph node " + std::to_string(i) +
                                " has id " + std::to_string(g.nodes[i].id) +
                                " (id must equal index)");
        }
        if (tin.vertices[i].id != static_cast<std::uint32_t>(i)) {
            return Res::failure("stream_power: tin vertex " + std::to_string(i) +
                                " has id " + std::to_string(tin.vertices[i].id) +
                                " (id must equal index)");
        }
        if (!std::isfinite(g.nodes[i].elevation)) {
            return Res::failure("stream_power: non-finite initial node elevation at node " +
                                std::to_string(i));
        }
        if (!std::isfinite(tin.vertices[i].baseElevation)) {
            return Res::failure("stream_power: non-finite initial tin elevation at vertex " +
                                std::to_string(i));
        }
    }
    return Res::success();
}

}  // namespace detail

// Iterative stream power with optional reroute callback. See header [G] 1-5.
inline core::Result<void> streamPowerIterate(tin::FlowGraph& g, tin::Tin& tin,
                                             const StreamPowerParams& p,
                                             const RerouteCallback& reroute) {
    using Res = core::Result<void>;
    using tin::FlowEdge;
    using tin::FlowNode;

    {
        Res vr = detail::validateStreamPowerInput(g, tin, p);
        if (!vr.ok()) return vr;
    }

    const std::size_t n = g.nodes.size();
    for (int it = 0; it < p.iterations; ++it) {
        g.rebuildSlopes();

        // [G] 3b: topological order; any cycle or bad endpoint -> failure
        // before mutating anything in this iteration.
        const auto topo = g.topoSort();
        if (!topo.ok()) {
            return Res::failure("stream_power: " + topo.error());
        }

        // [G] 3c: accumulation (resets to 1, propagates in topo order, also
        // refreshes g.outEdges/inEdges for the node loop below).
        g.accumulate();

        for (std::size_t i = 0; i < n; ++i) {
            FlowNode& node = g.nodes[i];
            if (node.kind == core::NodeKind::Ocean) continue;

            float sSum = 0.0f;
            float wSum = 0.0f;
            for (std::uint32_t ei : g.outEdgesOf(static_cast<std::uint32_t>(node.id))) {
                const FlowEdge& e = g.edges[ei];
                const float w = (e.kind == core::FlowEdgeKind::Surface) ? 1.0f : 0.5f;
                sSum += e.slope * w;
                wSum += w;
            }
            float sAvg = sSum / std::max(wSum, 1e-6f);
            if (!std::isfinite(sAvg)) {
                return Res::failure("stream_power: non-finite average slope at node " +
                                    std::to_string(node.id));
            }
            sAvg = std::max(0.0f, sAvg);  // [G] 3d: breached uphill never uplifts

            const float K = (node.kind == core::NodeKind::Regular ||
                             node.kind == core::NodeKind::Spring)
                                ? p.K_surface
                                : p.K_subterranean;
            const float U = (node.kind == core::NodeKind::Regular) ? p.U_surface
                                                                   : p.U_subterranean;

            const float A = std::max(0.0f, node.accumulation);
            const float erosionTerm = K * std::pow(A, p.m) * std::pow(sAvg, p.n);
            if (!std::isfinite(erosionTerm)) {
                return Res::failure("stream_power: non-finite erosion term at node " +
                                    std::to_string(node.id));
            }
            const float delta = p.dt * (U - erosionTerm);
            if (!std::isfinite(delta)) {
                return Res::failure("stream_power: non-finite elevation delta at node " +
                                    std::to_string(node.id));
            }
            const float newElevation = node.elevation + delta;
            if (!std::isfinite(newElevation)) {
                return Res::failure("stream_power: non-finite new elevation at node " +
                                    std::to_string(node.id));
            }
            node.elevation = newElevation;
            tin.vertices[node.id].baseElevation = newElevation;
        }

        // [G] 3e: reroute after every 100 completed iterations (it = 99, 199,
        // ...), never at it == 0.
        if (reroute && ((it + 1) % 100 == 0)) {
            Res rr = reroute(g, tin);
            if (!rr.ok()) {
                return Res::failure("stream_power.reroute: " + rr.error());
            }
            // Recheck the TIN node-set contract after reroute.
            if (g.nodes.size() != tin.vertices.size()) {
                return Res::failure(
                    "stream_power.reroute: graph/tin node count mismatch after reroute");
            }
            for (std::size_t i = 0; i < g.nodes.size(); ++i) {
                if (g.nodes[i].id != static_cast<std::uint32_t>(i) ||
                    tin.vertices[i].id != static_cast<std::uint32_t>(i)) {
                    return Res::failure(
                        "stream_power.reroute: node id != index after reroute");
                }
            }
        }
    }

    return Res::success();
}

// No-callback overload (spec §5 Stage 6 / Appendix A entry point).
inline core::Result<void> streamPowerIterate(tin::FlowGraph& g, tin::Tin& tin,
                                             const StreamPowerParams& p) {
    return streamPowerIterate(g, tin, p, RerouteCallback{});
}

}  // namespace riftfall::sgm::erosion
