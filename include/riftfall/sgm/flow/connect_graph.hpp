#pragma once

// CONNECTS graph over flecs v4.0.4 (spec v2.0 §2 "flecs v4: CONNECTS-рёбра —
// сущности/компоненты flecs", §4.1, §5 Stage 0/3; W9 M4-prep).
//
// HEADER-ONLY. In the vector-first generator scope (sgm/tin, noise, plate,
// flow) flecs is included only in flow/connect_graph.hpp (and
// tests/test_flow_connects.cpp); noise/** and tin/** stay std-only (N03).
// The pre-existing stage1 include/riftfall/sgm/topology.hpp:5 also includes
// <flecs.h> (not part of the vector-first generator scope).
//
// Model: every CONNECTS edge is a flecs entity carrying two components:
//   ConnectEdge { kind, a, b }   - kind + TIN vertex endpoints (a, b are TIN
//                                  vertex ids; Tin::build normalizes id == index)
//   ConnectFlow { direction }    - +1: a -> b, -1: b -> a, 0: unset
// The entity's flecs id (uint64, non-zero) is the connect_id written into
// FlowEdge::connect_id by connect_flow.hpp (owner override Q2: FlowEdge has
// NO flecs::entity field, only connect_id u64 + medium_type u8).
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; the spec leaves room or is ambiguous)
// ---------------------------------------------------------------------------
//
// 1. ConnectKind values are fixed uint8 codes stored inside ConnectEdge.kind
//    (no enum-as-flecs-component registration / reflection is required):
//      Land=0, WaterSurface=1, Road=2, Subterranean=3, Portal=4
//    (token order of spec §3 "LAND / WATER_SURFACE / ROAD / SUBTERRANEAN /
//    PORTAL"). EVERY CONNECTS entity gets both components; ConnectFlow is set
//    at creation (explicit direction, or 0 = unset).
//
// 2. Flow-relevant kinds are Subterranean and Portal. subterraneanEdges()
//    returns both (sorted ascending by flecs entity id); Land / WaterSurface /
//    Road are stored in flecs only and never produce FlowEdges (see
//    connect_flow.hpp).
//
// 3. Direction resolution + pin (spec §11 Q1, owner override Q3):
//    flowDirection(e):
//      - if ConnectFlow.direction is +1 or -1 (explicit or already pinned),
//        return it unchanged;
//      - otherwise derive from the TIN heights: flow goes higher -> lower;
//        on EQUAL elevations the smaller vertex id directs (from = a iff
//        elev(a) > elev(b) OR (elev(a) == elev(b) AND a < b), else from = b);
//      - the derived value is PINNED by writing ConnectFlow.direction on the
//        entity (Q3). Subsequent flowDirection()/buildFlowGraph() calls return
//        the pinned value even if the Tin elevations are edited later. The pin
//        is removed only by setFlowDirection(e, 0) (next call re-derives from
//        the then-current heights).
//    failure/neutral cases: non-live entity, entity without ConnectEdge/
//    ConnectFlow, non-finite elevation, endpoints out of range -> 0 (unset);
//    buildFlowGraph() treats 0 as a hard failure.
//
// 4. addEdge() validation: kind must be a known enumerator; a and b must be
//    < tin.vertices.size(); a != b (no self-loops); explicit_direction, when
//    present, must be -1, 0 or +1 (0 = unset). Violations return
//    Result::failure with a message naming the offending values; NO entity is
//    created on failure.
//
// 5. Duplicate CONNECTS entities for the same endpoints/kind are allowed here
//    (each addEdge creates a new entity with its own flecs id). How the flow
//    builder collapses duplicate directed pairs is documented in
//    connect_flow.hpp [G].
//
// 6. flecs::world ownership/semantics (flecs v4.0.4, verified against the
//    amalgamation): ConnectGraph owns a flecs::world by value. In v4.0.4
//    flecs::world is copyable as a ref-counted handle: copying a world (or a
//    ConnectGraph) SHARES the same underlying C world - entities created
//    through either copy are visible in both. Copy assignment of a live graph
//    therefore shares the world; self-copy-assignment is guarded as a no-op
//    (flecs::world::operator= releases before claiming, so c = c would
//    otherwise destroy/re-claim the world and abort). Move transfers the
//    handle to the target; self-move-assignment is guarded as a no-op (raw
//    flecs::world self-move-assignment would destroy the world). A MOVED-FROM
//    ConnectGraph has a null world handle and stays DESTRUCTIBLE and
//    "valid-but-empty": entityCount() == 0, allEdges()/subterraneanEdges()
//    == {}, kind() == nullopt, endpoints() == {0, 0}, length() == 0,
//    flowDirection() == 0, setFlowDirection() fails, addEdge() fails with a
//    "moved-from" message; copying a moved-from graph yields another empty
//    (null-world) graph with the same non-owning Tin pointer. The Tin pointer
//    is non-owning: the Tin must outlive the ConnectGraph.
//
// 7. Determinism: allEdges()/subterraneanEdges() sort entities ascending by
//    flecs entity id, so iteration order does not depend on flecs storage
//    order.
//
// 8. length(e) = CylCoord::distanceTo (wrap-aware cylindrical metric) between
//    the two endpoint positions; it is NOT restricted to TIN edges. Returns
//    0.0f for a non-edge/out-of-range entity.
//
// 9. connect_id (= the flecs entity id of the CONNECTS entity, uint64,
//    non-zero; generation bits live in the upper 32 bits, low 32 bits are the
//    entity index) stability. The value is deterministic ONLY for an identical
//    sequence of entity/component creation and API calls on the SAME flecs
//    version. It is NOT guaranteed stable across different call orders or
//    flecs versions: in flecs v4.0.4 calling allEdges()/entityCount()/
//    world().entity() before the first addEdge() auto-registers the
//    ConnectEdge/ConnectFlow components and shifts later entity ids (probe on
//    v4.0.4: addEdge-first id=557 vs early-query id=560). entity.id() != 0
//    always holds for live entities. SHM/W11 note [G]: spec SHM
//    FLOW_EDGE.connectEdgeId is u32 while owner override Q2 keeps connect_id
//    u64 in FlowEdge. RESOLVED in W11: SHM FLOW_EDGE stores connect_id u64
//    verbatim (per Q2; generation bits are valid entity identity), see
//    bake.hpp [G] 6 / shm_layout.hpp. No compact ordinal is introduced (not
//    in W9, not in W11).
//
// 10. Entity arguments (kind/endpoints/length/flowDirection/setFlowDirection)
//    are expected to be flecs entities belonging to THIS ConnectGraph's world
//    (or stale entities created in it). flecs entity accessors operate
//    through the entity's own world pointer, so passing an entity from a
//    foreign flecs::world is UB / not checked here.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "flecs.h"

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::flow {

// CONNECTS relation kinds (spec §3 diagram: LAND / WATER_SURFACE / ROAD /
// SUBTERRANEAN / PORTAL). See header [G] 1.
enum class ConnectKind : std::uint8_t {
    Land = 0,
    WaterSurface = 1,
    Road = 2,
    Subterranean = 3,
    Portal = 4
};

constexpr std::string_view to_string(ConnectKind kind) noexcept {
    switch (kind) {
        case ConnectKind::Land:
            return "Land";
        case ConnectKind::WaterSurface:
            return "WaterSurface";
        case ConnectKind::Road:
            return "Road";
        case ConnectKind::Subterranean:
            return "Subterranean";
        case ConnectKind::Portal:
            return "Portal";
    }
    return "Unknown";
}

constexpr std::optional<ConnectKind> parse_connect_kind(std::string_view name) noexcept {
    if (name == "Land") return ConnectKind::Land;
    if (name == "WaterSurface") return ConnectKind::WaterSurface;
    if (name == "Road") return ConnectKind::Road;
    if (name == "Subterranean") return ConnectKind::Subterranean;
    if (name == "Portal") return ConnectKind::Portal;
    return std::nullopt;
}

constexpr bool is_known_connect_kind(ConnectKind kind) noexcept {
    switch (kind) {
        case ConnectKind::Land:
        case ConnectKind::WaterSurface:
        case ConnectKind::Road:
        case ConnectKind::Subterranean:
        case ConnectKind::Portal:
            return true;
    }
    return false;
}

// Flow-relevant CONNECTS kinds (spec §4.2 comment: FlowEdgeKind::Subterranean
// is fed by CONNECTS SUBTERRANEAN/PORTAL). See header [G] 2.
constexpr bool is_flow_connect_kind(ConnectKind kind) noexcept {
    return kind == ConnectKind::Subterranean || kind == ConnectKind::Portal;
}

// flecs component: CONNECTS edge kind + TIN vertex endpoints (ids == indices).
struct ConnectEdge {
    std::uint8_t kind = 0;  // ConnectKind raw code (see [G] 1)
    std::uint32_t a = 0;    // TIN vertex id
    std::uint32_t b = 0;    // TIN vertex id
};

// flecs component: pinned/explicit flow direction (+1 a->b, -1 b->a, 0 unset).
struct ConnectFlow {
    std::int8_t direction = 0;
};

class ConnectGraph {
public:
    // Non-owning reference to the TIN the endpoints refer to; must outlive
    // this graph. See header [G] 6.
    explicit ConnectGraph(const tin::Tin& tin) : tin_(&tin) {}

    // Copy shares the underlying flecs world; copying a moved-from graph
    // yields another empty (null-world) graph. See header [G] 6.
    ConnectGraph(const ConnectGraph& other)
        : tin_(other.tin_), world_(other.world_.c_ptr()) {}
    ConnectGraph& operator=(const ConnectGraph& other) {
        if (this == &other) return *this;  // self-copy-assignment no-op
        tin_ = other.tin_;
        if (other.world_.c_ptr() == nullptr) {
            world_.release();  // become empty (null handle), [G] 6
        } else {
            world_ = other.world_;  // release old, share ref-counted world
        }
        return *this;
    }
    ConnectGraph(ConnectGraph&& other) noexcept
        : tin_(other.tin_), world_(std::move(other.world_)) {}
    ConnectGraph& operator=(ConnectGraph&& other) noexcept {
        if (this == &other) return *this;  // self-move-assignment no-op
        tin_ = other.tin_;
        world_ = std::move(other.world_);  // releases old, takes handle, nulls other
        return *this;
    }

    // Create a CONNECTS edge entity. See header [G] 4.
    core::Result<flecs::entity> addEdge(
        ConnectKind kind, std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        if (!hasWorld()) {
            return core::Result<flecs::entity>::failure(
                "connect_graph.addEdge: moved-from graph (no world)");
        }
        if (tin_ == nullptr) {
            return core::Result<flecs::entity>::failure(
                "connect_graph.addEdge: no tin attached");
        }
        if (!is_known_connect_kind(kind)) {
            return core::Result<flecs::entity>::failure(
                "connect_graph.addEdge: unknown connect kind " +
                std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(kind))));
        }
        const std::size_t n = tin_->vertices.size();
        if (static_cast<std::size_t>(a) >= n || static_cast<std::size_t>(b) >= n) {
            return core::Result<flecs::entity>::failure(
                "connect_graph.addEdge: endpoint out of range (a=" + std::to_string(a) +
                ", b=" + std::to_string(b) + ", vertices=" + std::to_string(n) + ")");
        }
        if (a == b) {
            return core::Result<flecs::entity>::failure(
                "connect_graph.addEdge: self-loop on vertex " + std::to_string(a));
        }
        std::int8_t dir = 0;
        if (explicit_direction.has_value()) {
            dir = explicit_direction.value();
            if (dir != -1 && dir != 0 && dir != 1) {
                return core::Result<flecs::entity>::failure(
                    "connect_graph.addEdge: explicit direction must be -1, 0 or +1");
            }
        }
        const flecs::entity e = world_.entity();
        ConnectEdge ce;
        ce.kind = static_cast<std::uint8_t>(kind);
        ce.a = a;
        ce.b = b;
        e.set<ConnectEdge>(ce);
        ConnectFlow cf;
        cf.direction = dir;
        e.set<ConnectFlow>(cf);
        return core::Result<flecs::entity>::success(e);
    }

    // Convenience adders (same validation as addEdge).
    core::Result<flecs::entity> addLand(
        std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        return addEdge(ConnectKind::Land, a, b, explicit_direction);
    }
    core::Result<flecs::entity> addWaterSurface(
        std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        return addEdge(ConnectKind::WaterSurface, a, b, explicit_direction);
    }
    core::Result<flecs::entity> addRoad(
        std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        return addEdge(ConnectKind::Road, a, b, explicit_direction);
    }
    core::Result<flecs::entity> addSubterranean(
        std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        return addEdge(ConnectKind::Subterranean, a, b, explicit_direction);
    }
    core::Result<flecs::entity> addPortal(
        std::uint32_t a, std::uint32_t b,
        std::optional<std::int8_t> explicit_direction = std::nullopt) {
        return addEdge(ConnectKind::Portal, a, b, explicit_direction);
    }

    // Every CONNECTS entity, sorted ascending by flecs entity id. See [G] 7.
    std::vector<flecs::entity> allEdges() const {
        std::vector<flecs::entity> out;
        if (!hasWorld()) return out;  // moved-from: valid-but-empty [G] 6
        out.reserve(entityCount());
        world_.each<ConnectEdge>([&out](flecs::entity e, const ConnectEdge&) {
            out.push_back(e);
        });
        std::sort(out.begin(), out.end(), [](const flecs::entity& x, const flecs::entity& y) {
            return x.id() < y.id();
        });
        return out;
    }

    // Subterranean + Portal entities only (flow-relevant kinds), ascending id.
    std::vector<flecs::entity> subterraneanEdges() const {
        std::vector<flecs::entity> out;
        const std::vector<flecs::entity> all = allEdges();
        out.reserve(all.size());
        for (const flecs::entity& e : all) {
            const ConnectEdge* ce = e.get<ConnectEdge>();
            if (ce == nullptr) continue;
            if (ce->kind == static_cast<std::uint8_t>(ConnectKind::Subterranean) ||
                ce->kind == static_cast<std::uint8_t>(ConnectKind::Portal)) {
                out.push_back(e);
            }
        }
        return out;
    }

    // Kind of a CONNECTS entity; nullopt for a non-edge/stale entity.
    std::optional<ConnectKind> kind(flecs::entity e) const {
        if (!hasWorld() || !isEdgeEntity(e)) return std::nullopt;
        const ConnectEdge* ce = e.get<ConnectEdge>();
        if (ce == nullptr) return std::nullopt;
        const ConnectKind k = static_cast<ConnectKind>(ce->kind);
        if (!is_known_connect_kind(k)) return std::nullopt;
        return k;
    }

    // (a, b) TIN vertex endpoints; {0, 0} for a non-edge/stale entity.
    std::pair<std::uint32_t, std::uint32_t> endpoints(flecs::entity e) const {
        if (!hasWorld() || !isEdgeEntity(e)) return {0u, 0u};
        const ConnectEdge* ce = e.get<ConnectEdge>();
        if (ce == nullptr) return {0u, 0u};
        return {ce->a, ce->b};
    }

    // Wrap-aware cylindrical distance between endpoint positions. See [G] 8.
    float length(flecs::entity e) const {
        if (!hasWorld() || tin_ == nullptr || !isEdgeEntity(e)) return 0.0f;
        const ConnectEdge* ce = e.get<ConnectEdge>();
        if (ce == nullptr) return 0.0f;
        if (static_cast<std::size_t>(ce->a) >= tin_->vertices.size() ||
            static_cast<std::size_t>(ce->b) >= tin_->vertices.size()) {
            return 0.0f;
        }
        return static_cast<float>(
            tin_->vertices[ce->a].pos.distanceTo(tin_->vertices[ce->b].pos));
    }

    // Resolve the flow direction (+1 a->b, -1 b->a, 0 invalid). Derives from
    // heights and PINS the result into ConnectFlow on first resolve. See [G] 3.
    // Logically mutating: pins the derived direction on the entity (Q3).
    std::int8_t flowDirection(flecs::entity e) {
        if (!hasWorld() || !e.is_alive() || !e.has<ConnectEdge>() || !e.has<ConnectFlow>()) {
            return 0;
        }
        ConnectFlow* cf = e.get_mut<ConnectFlow>();
        const ConnectEdge* ce = e.get<ConnectEdge>();
        if (cf == nullptr || ce == nullptr || tin_ == nullptr) return 0;
        if (cf->direction == 1 || cf->direction == -1) return cf->direction;
        if (static_cast<std::size_t>(ce->a) >= tin_->vertices.size() ||
            static_cast<std::size_t>(ce->b) >= tin_->vertices.size()) {
            return 0;
        }
        const float ea = tin_->vertices[ce->a].baseElevation;
        const float eb = tin_->vertices[ce->b].baseElevation;
        if (!std::isfinite(ea) || !std::isfinite(eb)) return 0;
        // Higher -> lower; equal heights: smaller vertex id directs.
        std::int8_t dir = -1;
        if (ea > eb || (ea == eb && ce->a < ce->b)) dir = 1;
        cf->direction = dir;  // Q3 pin
        return dir;
    }

    // Explicitly set (+1 / -1) or clear (0) the direction pin. See [G] 3.
    core::Result<void> setFlowDirection(flecs::entity e, std::int8_t direction) {
        if (direction != -1 && direction != 0 && direction != 1) {
            return core::Result<void>::failure(
                "connect_graph.setFlowDirection: direction must be -1, 0 or +1");
        }
        if (!hasWorld()) {
            return core::Result<void>::failure(
                "connect_graph.setFlowDirection: moved-from graph (no world)");
        }
        if (!e.is_alive() || !e.has<ConnectEdge>() || !e.has<ConnectFlow>()) {
            return core::Result<void>::failure(
                "connect_graph.setFlowDirection: not a live CONNECTS edge entity");
        }
        ConnectFlow* cf = e.get_mut<ConnectFlow>();
        if (cf == nullptr) {
            return core::Result<void>::failure(
                "connect_graph.setFlowDirection: missing ConnectFlow component");
        }
        cf->direction = direction;
        return core::Result<void>::success();
    }

    // Number of CONNECTS entities (entities carrying ConnectEdge).
    std::size_t entityCount() const {
        if (!hasWorld()) return 0;  // moved-from [G] 6
        return static_cast<std::size_t>(world_.count<ConnectEdge>());
    }

    const tin::Tin& tin() const noexcept { return *tin_; }
    flecs::world& world() noexcept { return world_; }
    const flecs::world& world() const noexcept { return world_; }

private:
    bool hasWorld() const noexcept { return world_.c_ptr() != nullptr; }

    bool isEdgeEntity(flecs::entity e) const {
        return hasWorld() && e.is_alive() && e.has<ConnectEdge>();
    }

    const tin::Tin* tin_ = nullptr;  // non-owning, must outlive the graph ([G] 6)
    flecs::world world_;
};

} // namespace riftfall::sgm::flow
