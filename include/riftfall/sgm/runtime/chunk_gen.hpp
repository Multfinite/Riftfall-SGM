#pragma once

// Runtime chunk generation (spec v2.0 §7 "Рантайм: генерация чанка",
// lines 751-784; §4.3 SHM; Appendix B5/B6/B7/B8/B12/B17/B18; W12 M10-prep).
//
// HEADER-ONLY / std-only (N03): no flecs, no OS mmap, no yaml, no .cpp. The
// W9 CONNECTS builder (flow/connect_flow.hpp) is NOT included here; it is used
// by tests/callers to produce the arena. All definitions are inline so the
// offline GLOB build can compile this header in a TU without the flecs include
// path.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec §7 is a sequence diagram + one formula)
// ---------------------------------------------------------------------------
//
// 1. Inputs & lifetime. RuntimeChunkGen::create() takes:
//      - const bake::VectorArena& arena — non-owning, MUST outlive the
//        generator; it is only read (const) and never mutated;
//      - noise::CompiledPlan plan (by value; consumed by the evaluator);
//      - noise::EvaluatorOptions evaluatorOptions — same non-owning provider
//        rule as W6 (seed_ctx / orientation / masks / warp params must outlive
//        the generator);
//      - RbfOptions rbfOptions — see runtime/rbf.hpp;
//      - TinRebuildPolicy tinPolicy — see [G] 4;
//      - const plate::PlateTectonics* tectonics = nullptr — OPTIONAL tectonic
//        base [G] 10 (W18 open [Г10] closure). Non-owning; MUST outlive the
//        generator. nullptr => noise-only behavior exactly as W12 (backward
//        compatible: existing 5-arg callers compile and behave unchanged);
//        non-null => h_bake includes h_tect(p) (see [G] 5 and [G] 10).
//    Lifetime / caching contract [G] (cache): create() verifies the gates and
//    CACHES the metadata used by generate() — yaml_hash, generator_seed,
//    map_id and tin_storage — inside the generator. generate() never
//    dereferences arena.noiseHash again, so resetting or mutating
//    NOISE_STACK_HASH after create() cannot cause UB and the cached metadata
//    is still reported. The arena must still stay alive and unchanged for
//    the geometry sections read by generate(): riverReaches, flowEdges and
//    the shared polylinePoints (POLYLINE_POINT slices). Mutating/clearing
//    those sections after create() violates this lifetime contract.
//
// 2. NOISE_STACK_HASH gate (B8/B18, spec §7 line 764). BEFORE any evaluation:
//      a) bake::validateArenaInvariants(arena) must pass (B3/B5/B6/B7/B8/B18 +
//         structural consistency);
//      b) bake::verifyNoiseHash(arena, plan.yaml_hash, plan.generator_seed)
//         must pass: missing NOISE_STACK_HASH, version != 2, yaml_hash
//         mismatch or generator_seed mismatch is a failure with the expected
//         and actual values in the message;
//      c) map_id [G]: arena NOISE_STACK_HASH.map_id (NUL-terminated text) must
//         equal plan.map_id, otherwise failure. §7 only names yaml_hash +
//         generator_seed; map_id is an additional identity check because the
//         compiled plan and the arena must describe the same map.
//    Any gate failure returns a failure Result — no partial ChunkResult, no
//    evaluator construction, no TIN work. generate() sets hash_verified = true
//    only for a generator produced by a successful create().
//
// 3. Evaluator. noise::NoiseStackEvaluator::create(plan, evaluatorOptions) is
//    strict (params populated, plugin validate, stages, post, warps); any
//    error fails create().
//
// 4. TIN reconstruction (Q4):
//      - Full (tin_storage == 1): the arena carries ALL TIN_VERTEX + TIN_FACE
//        records; Tin is rebuilt from them verbatim (positions, baseElevation
//        = record.elevation, kind, faces; id == index per validator). No
//        callback is required; a provided callback is ignored.
//      - Sparse (tin_storage == 0): the arena carries ONLY exception vertices
//        (TIN_FACE empty). The base TIN is rebuilt deterministically through
//        the injected TinRebuilder callback
//            std::function<Result<tin::Tin>(const noise::NoiseStackEvaluator&, std::uint64_t)>
//        called once as rebuilder(evaluator, generator_seed). [G] A missing
//        callback or tin_vertex_total == 0 is a failure (no invented base
//        triangulation). The callback result must have exactly
//        tin_vertex_total vertices (count checked first), otherwise failure;
//        then it is re-validated/normalized through tin::Tin::build (finite
//        vertex lon/lat/baseElevation, B5 wrap, face index bounds, no
//        duplicate face vertices, < pi face lon span, non-degenerate area,
//        finite edge lengths, adjacency rebuilt) — any failure fails create().
//        Tin::build normalizes vertices[i].id = i [G]: sparse exception ids
//        address rebuilt vertex POSITIONS (id == index after validation); a
//        callback returning non-canonical ids still works as long as the
//        vertices are in position order (positions are preserved, ids are
//        rewritten), and the overlay below stays correct.
//        Then each Sparse TIN_VERTEX exception record is overlaid on the
//        rebuilt TIN by id [G]:
//          * id must be within the rebuilt TIN (validator bounds it by
//            tin_vertex_total; the vertex-count check makes this exact);
//          * record lon/lat must match the rebuilt vertex position (angular
//            delta <= kTinOverlayPosTol, B5 seam-aware). For the elevation two
//            storage conventions are accepted [G] (W18 integration fix):
//              - delta-only convention: record.elevation stores the analytic
//                base height, so |rec.elevation - rebuilt.baseElevation| <=
//                tol (record.erosionDelta carries the exact correction); OR
//              - eroded-Tin convention: the bake TIN was mutated in place
//                (W13/W14/W15 erosion: final height = base1 + delta), so
//                record.elevation = base + exact delta and
//                |rec.elevation - (rebuilt.baseElevation + rec.erosionDelta)|
//                <= tol.
//            In BOTH conventions the exact correction record.erosionDelta is
//            added ONCE after stack.post in generate() (header [G] 5); it is
//            never applied twice and the rebuilt baseElevation is kept as the
//            vertex base (diagnostic). A record matching neither convention
//            fails the create() ("elevation does not match"); the exception
//            is still required to be a modification of the SAME bake-time
//            vertex, so a coordinate/elevation mismatch is a failure
//            ("elevation/kind согласованы");
//          * vertex.kind := NodeKind(record.kind); the parallel per-vertex
//            exact correction delta[id] := record.erosionDelta.
//        Real adaptive curvature triangulation is M2/M3 remainder; in tests
//        the rebuilder is W8 buildSyntheticCylinderTin(heightFn =
//        evaluator.evaluate_bake).
//
// 5. Height composition (spec §7 line 778) [G] for every TIN vertex:
//        h_bake   = evaluator.evaluate_bake(p)      (Bake-stage layers only;
//                    EXACTLY this when tectonics == nullptr)
//                 = finite_float(hTect(p) + evaluator.evaluate_bake(p))
//                    when tectonics != nullptr [G] 10 (same double-precision
//                    sum as pipeline::H1Field::evaluateBake / sampleBake)
//        h_rbf    = SparseRBF::evaluate(p)          (EROSION_POINT[] field)
//        h_detail = evaluator.evaluate_runtime(p)   (Runtime contribution)
//        h_pre    = h_bake + h_rbf + h_detail       (float, left-to-right as
//                                                    written in §7)
//        h_post   = evaluator.apply_stack_post(h_pre)  (stack.post ONCE)
//        h        = h_post + sparseExceptionDelta(id)
//    The last term is the "sparse per-vertex exact erosion correction on top
//    of the RBF field" [G]: Sparse TIN_VERTEX.erosionDelta (Full: every
//    vertex's stored erosionDelta, most 0) is added ONCE after stack.post for
//    the matching vertex id, otherwise 0. EROSION_POINT[] feeds the continuous
//    RBF field; TIN_VERTEX exceptions carry the exact per-vertex values. Both
//    are stored independently by W11 AotBake; when a test sets both they add
//    as documented here (no hidden re-weighting, no drop of erosionDelta).
//    Non-finite anywhere (h_bake/h_rbf/h_detail/h_pre/h_post/h) fails
//    generate() with the vertex id.
//
// 6. B17 (runtime layers do not affect bake/flow/erosion): h_bake comes only
//    from Bake-stage layers, kind/erosionDelta come from the TIN/arena
//    exceptions, rivers/caves come from the arena records; h_detail is the
//    only runtime-layer input. The arena is read-only so flow/river/cave data
//    cannot change during generate(); a bake+runtime plan swap changes only
//    h_detail (and therefore h).
//
// 7. Output ChunkResult [G] (spec §7 lines 774-782):
//      - vertices: one per TIN vertex in id order with {id, lon, lat, height,
//        kind, erosionDelta} plus the decomposition {h_bake, h_rbf, h_detail}
//        and the TIN baseElevation (kept for diagnostics);
//      - faces: full TIN faces (rebuilt for Sparse, restored for Full);
//      - rivers: RIVER_REACH records + their POLYLINE_POINT slices verbatim
//        (universal cover, lon may be outside [0, 2*pi) so seam-crossing
//        polylines stay continuous, B6);
//      - caves: only FLOW_EDGE records with kind == Subterranean (medium_type
//        1 = Subterranean cave, 2 = Portal; connect_id != 0, B3). Surface
//        edges are NOT included; the client renders subterranean geometry
//        separately (§7 line 782). A FLOW_EDGE polyline slice (future
//        geometry) is carried when non-empty;
//      - hash_verified = true, yaml_hash / generator_seed / map_id and
//        tin_storage echoed from the values verified and cached at create()
//        (generate() does not re-read arena.noiseHash; see [G] 1);
//      - has_tectonic_base [G] 10: true iff the generator was created with a
//        non-null tectonics pointer (echo of the composition mode; false for
//        the backward-compatible noise-only path).
//
// 8. Chunk coordinates / partitioning are NOT defined by spec §7, so no
//    chunkCoord/grid is invented [G]: generate() returns the full macro
//    result (the entire TIN). Chunk streaming / spatial partitioning is M10
//    transport remainder.
//
// 9. Determinism: create() performs only deterministic work; generate() is
//    const and returns identical results (field-for-field, bitwise floats) on
//    repeated calls. No flecs, no randomness, no clocks.
//
// 10. Optional tectonic base (W18 open [Г10] closure) [G]: W12's formula was
//    noise-only because W12 predates W16 h1 = h_tect + noise. W16
//    pipeline::H1Field defines evaluateBake = hTect + eval.evaluate_bake and
//    evaluateRuntime = eval.evaluate_runtime, so the runtime composition for
//    the M10 chunk must use the SAME split. create() therefore accepts an
//    optional non-owning `const plate::PlateTectonics* tectonics`:
//      - tectonics != nullptr:
//          h = apply_stack_post(hTect + evaluate_bake
//                               + RBF(EROSION_POINT)
//                               + evaluate_runtime) + sparseDelta
//        i.e. h_bake = finite_float(hTect(p) + evaluator.evaluate_bake(p))
//        (double-precision sum, same rounding as H1Field.evaluateBake) and
//        h_detail = evaluator.evaluate_runtime(p). sparseDelta is still added
//        ONCE after stack.post. A non-finite h_bake (or any other composition
//        term) fails generate() naming the TIN vertex id.
//      - tectonics == nullptr:
//          h = apply_stack_post(evaluate_bake + RBF(EROSION_POINT)
//                               + evaluate_runtime) + sparseDelta
//        noise-only, BIT-IDENTICAL to the pre-Fix-R15 W12 behavior
//        (backward compatible default parameter).
//    The tectonic module (plate/plate_tectonics.hpp) is std-only, so the
//    header stays std-only (N03: no flecs / yaml / SHM / .cpp). The pointer
//    is NOT owned: the caller guarantees `tectonics` outlives the generator.
//
// 11. Plan validation (W19 F13) [G]: create() runs noise::validate_plan(plan)
//    with a default ValidationContext BEFORE the SparseRBF build, the evaluator
//    create and any TIN rebuild work (after the arena invariants and hash/
//    map_id gates, so a tampered arena still reports the arena/gate failure
//    first). This catches structural plan defects early — rule 2 (non-empty
//    layers, first apply.mode Set, Set only first), rule 3 (Bake before
//    Runtime), rule 4-plan (type_name non-empty / plugin resolved), rule 6
//    (ChunkCoord => !Bake), rule 7 (Field => non-empty name; field_exists is
//    empty in the default context, so existence is not verifiable here), rule
//    8 (plugin non-null and allowed at stage), rule 11 (unique non-empty layer
//    ids) — plus plugin.validate aggregation for parsed params. Rule 9
//    (domain_warp contains_warp) is skipped by validate_plan when
//    ctx.warp_plugin is empty and remains enforced by
//    NoiseStackEvaluator::create() right after. Failure text is prefixed
//    "noise_evaluator/validate_plan" (and carries the validator's
//    "rule <N>:" tag).
//
// 12. Sparse + tectonics TinRebuilder contract (W19 F13) [G]: the
//    TinRebuilder callback signature is fixed at
//        Result<tin::Tin>(const NoiseStackEvaluator& bakeEval, uint64 seed)
//    — it receives ONLY the evaluator and the generator seed. When create()
//    is given a non-null `tectonics` pointer ([G] 10), the baked Sparse
//    TIN_VERTEX records were produced from h1_bake = hTect(p) +
//    evaluate_bake(p), so the callback MUST close over the SAME tectonic
//    instance (same PlateTectonics warp/config/seed) and rebuild with the
//    same h_tect + evaluator.evaluate_bake height function, e.g.
//        [&tect, &ap](const NoiseStackEvaluator& ev, uint64_t) {
//            return buildAdaptiveTin(ap, [&](const CylCoord& q) {
//                return double(tect.hTect(q)) + double(ev.evaluate_bake(q)); });
//        }
//    (tests/test_full_pipeline.cpp makeSparsePolicy does exactly this). A
//    rebuilder that ignores h_tect produces vertices whose positions/elevations
//    do not match the baked sparse records, and create() then fails with the
//    sparse overlay consistency error (position/elevation mismatch) — this is
//    checked in tests/test_runtime.cpp (W19).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/noise_validator.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/runtime/rbf.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::runtime {

// Tolerance for the Sparse exception overlay consistency checks [G] 4.
inline constexpr double kTinOverlayPosTol = 1.0e-9;    // radians (seam-aware)
inline constexpr float kTinOverlayElevTol = 1.0e-4f;   // height units

// [G] 4: injected base TIN rebuild policy for Sparse storage.
struct TinRebuildPolicy {
    // Rebuild a deterministic base TIN from the bake evaluator and the
    // generator seed (Sparse mode only). Empty = Sparse unsupported (failure).
    using TinRebuilder = std::function<core::Result<tin::Tin>(
        const noise::NoiseStackEvaluator& bakeEval, std::uint64_t generatorSeed)>;
    TinRebuilder rebuilder;
};

// One generated TIN vertex. height is the final §7 composition (+ the exact
// sparse per-vertex erosion correction). See header [G] 5.
struct ChunkVertex {
    std::uint32_t id = 0;
    double lon = 0.0;            // canonical [0, 2*pi) (B5)
    double lat = 0.0;            // canonical [-pi/2, pi/2] (B5)
    float height = 0.0f;         // apply_stack_post(h_bake + h_rbf + h_detail) + erosionDelta
    float baseElevation = 0.0f;  // TIN base elevation (rebuilt/restored)
    float h_bake = 0.0f;         // evaluate_bake(p), or hTect(p) + evaluate_bake(p)
                                 // when the generator has a tectonic base [G] 10
    float h_rbf = 0.0f;          // SparseRBF(p)
    float h_detail = 0.0f;       // evaluate_runtime(p)
    float erosionDelta = 0.0f;   // exact per-vertex correction added after post
    core::NodeKind kind = core::NodeKind::Regular;
    bool operator==(const ChunkVertex&) const = default;
};

// River reach attached to the chunk: RIVER_REACH + its POLYLINE_POINT slice
// verbatim (universal cover; seam-crossing lon may exceed 2*pi or go < 0).
struct RiverPolyline {
    std::uint32_t upstream = 0;
    std::uint32_t downstream = 0;
    std::int32_t strahler = 0;
    std::uint8_t kind = 0;  // core::FlowEdgeKind code (0 Surface, 1 Subterranean)
    std::vector<core::CylCoord> polyline;
};

// Subterranean FLOW_EDGE (cave/portal) attached to the chunk. Surface edges
// are excluded; the client renders subterranean geometry separately (§7).
struct SubterraneanEdge {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    std::uint64_t connect_id = 0;  // flecs CONNECTS id (non-zero, B3)
    std::uint8_t medium_type = 0;  // 1 = Subterranean cave, 2 = Portal
    float length = 0.0f;
    float slope = 0.0f;
    std::vector<core::CylCoord> polyline;  // FLOW_EDGE slice; empty when none
};

inline bool operator==(const RiverPolyline& a, const RiverPolyline& b) {
    if (a.upstream != b.upstream || a.downstream != b.downstream ||
        a.strahler != b.strahler || a.kind != b.kind) {
        return false;
    }
    if (a.polyline.size() != b.polyline.size()) return false;
    for (std::size_t i = 0; i < a.polyline.size(); ++i) {
        if (a.polyline[i].lon != b.polyline[i].lon ||
            a.polyline[i].lat != b.polyline[i].lat ||
            a.polyline[i].z != b.polyline[i].z) {
            return false;
        }
    }
    return true;
}

inline bool operator==(const SubterraneanEdge& a, const SubterraneanEdge& b) {
    if (a.from != b.from || a.to != b.to || a.connect_id != b.connect_id ||
        a.medium_type != b.medium_type || a.length != b.length ||
        a.slope != b.slope) {
        return false;
    }
    if (a.polyline.size() != b.polyline.size()) return false;
    for (std::size_t i = 0; i < a.polyline.size(); ++i) {
        if (a.polyline[i].lon != b.polyline[i].lon ||
            a.polyline[i].lat != b.polyline[i].lat ||
            a.polyline[i].z != b.polyline[i].z) {
            return false;
        }
    }
    return true;
}

// Full macro result of one generate() call (spec §7 lines 774-782).
struct ChunkResult {
    bool hash_verified = false;
    std::uint64_t yaml_hash = 0;
    std::uint64_t generator_seed = 0;
    std::string map_id;
    std::uint8_t tin_storage = 0;
    bool has_tectonic_base = false;  // true iff create() got non-null tectonics [G] 10
    std::vector<ChunkVertex> vertices;
    std::vector<tin::TinFace> faces;
    std::vector<RiverPolyline> rivers;
    std::vector<SubterraneanEdge> caves;
};

inline bool operator==(const ChunkResult& a, const ChunkResult& b) {
    if (a.hash_verified != b.hash_verified || a.yaml_hash != b.yaml_hash ||
        a.generator_seed != b.generator_seed || a.map_id != b.map_id ||
        a.tin_storage != b.tin_storage ||
        a.has_tectonic_base != b.has_tectonic_base) {
        return false;
    }
    if (a.vertices != b.vertices) return false;
    if (a.faces.size() != b.faces.size()) return false;
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        if (a.faces[i].v0 != b.faces[i].v0 || a.faces[i].v1 != b.faces[i].v1 ||
            a.faces[i].v2 != b.faces[i].v2) {
            return false;
        }
    }
    if (a.rivers != b.rivers) return false;
    if (a.caves != b.caves) return false;
    return true;
}

namespace detail {

// Copy a POLYLINE_POINT slice into CylCoord points verbatim (universal cover:
// lon is NOT wrapped so seam-crossing polylines stay continuous, B6).
inline core::Result<std::vector<core::CylCoord>> readPolylineSlice(
    const bake::VectorArena& arena, std::uint32_t offset, std::uint32_t len,
    const std::string& what) {
    using Res = core::Result<std::vector<core::CylCoord>>;
    if (len < 2) {
        return Res::failure(what + ": polyline length " + std::to_string(len) + " < 2");
    }
    const std::size_t total = arena.polylinePoints.size();
    if (static_cast<std::size_t>(offset) > total ||
        static_cast<std::size_t>(len) > total - static_cast<std::size_t>(offset)) {
        return Res::failure(what + ": polyline slice [" + std::to_string(offset) + ", +" +
                            std::to_string(len) + ") out of POLYLINE_POINT range (size " +
                            std::to_string(total) + ")");
    }
    std::vector<core::CylCoord> pts;
    pts.reserve(static_cast<std::size_t>(len));
    double prevLon = 0.0;
    for (std::size_t i = 0; i < static_cast<std::size_t>(len); ++i) {
        const bake::PolylinePointRecord& p =
            arena.polylinePoints[static_cast<std::size_t>(offset) + i];
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) {
            return Res::failure(what + ": polyline point " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (i > 0 && !(std::abs(p.lon - prevLon) < core::kPi)) {
            return Res::failure(what + ": polyline breaks B6 continuity at point " +
                                std::to_string(i) + " (|dlon| >= pi)");
        }
        core::CylCoord c;
        c.lon = p.lon;
        c.lat = p.lat;
        c.z = 0.0;
        pts.push_back(c);
        prevLon = p.lon;
    }
    return Res::success(std::move(pts));
}

}  // namespace detail

// Runtime generator: verified arena -> §7 composition + rivers/caves (§7).
class RuntimeChunkGen {
public:
    using CreateResult = core::Result<RuntimeChunkGen>;

    // Build a generator. See header [G] 1-4, 9 for the contract. Any gate /
    // validation / evaluator / TIN / RBF failure returns a failure Result
    // (no partial state).
    static CreateResult create(const bake::VectorArena& arena,
                               noise::CompiledPlan plan,
                               noise::EvaluatorOptions evaluatorOptions = {},
                               RbfOptions rbfOptions = {},
                               TinRebuildPolicy tinPolicy = {},
                               const plate::PlateTectonics* tectonics = nullptr) {
        using Res = CreateResult;

        // 2a. Domain invariants (B3/B5/B6/B7/B8/B18 + structural).
        auto invariants = bake::validateArenaInvariants(arena);
        if (!invariants.ok()) {
            return Res::failure("RuntimeChunkGen.create: arena invariants failed: " +
                                invariants.error());
        }

        // 2b. §7 NOISE_STACK_HASH gate (B8/B18).
        const std::uint64_t expectedYamlHash = plan.yaml_hash;
        const std::uint64_t expectedGeneratorSeed = plan.generator_seed;
        auto gate = bake::verifyNoiseHash(arena, expectedYamlHash, expectedGeneratorSeed);
        if (!gate.ok()) {
            return Res::failure("RuntimeChunkGen.create: NOISE_STACK_HASH gate failed "
                                "(B8/B18): " +
                                gate.error());
        }

        // 2c. map_id gate [G].
        const std::string arenaMapId =
            bake::noiseMapIdString(arena.noiseHash.value());
        if (arenaMapId != plan.map_id) {
            return Res::failure(
                "RuntimeChunkGen.create: map_id mismatch: plan.map_id '" + plan.map_id +
                "' != arena NOISE_STACK_HASH.map_id '" + arenaMapId + "'");
        }

        // 2d. Core plan validation [G] 11 (W19 F13): structural rules
        // 2/3/4-plan/6/7/8/11 + plugin.validate aggregation, before any
        // RBF/evaluator/TIN work. Rule 9 stays with the evaluator (default
        // ValidationContext has no warp_plugin resolver).
        auto planValid = noise::validate_plan(plan);
        if (!planValid.ok()) {
            return Res::failure(
                "RuntimeChunkGen.create: noise_evaluator/validate_plan: " +
                planValid.error());
        }

        // Cache metadata at create() [G] 1: generate() must not dereference
        // arena.noiseHash again (arena is non-const for the caller).
        const std::uint64_t cachedYamlHash = arena.noiseHash.value().yaml_hash;
        const std::uint64_t cachedGeneratorSeed =
            arena.noiseHash.value().generator_seed;
        const std::string cachedMapId = arenaMapId;
        const std::uint8_t cachedTinStorage = arena.tin_storage;

        // 3. Sparse erosion RBF from EROSION_POINT[].
        auto rbfResult = SparseRBF::build(arena.erosionPoints, rbfOptions);
        if (!rbfResult.ok()) {
            return Res::failure("RuntimeChunkGen.create: " + rbfResult.error());
        }
        SparseRBF rbf = std::move(rbfResult.value());

        // 4. Evaluator (strict W6 create).
        auto evalResult = noise::NoiseStackEvaluator::create(
            std::move(plan), std::move(evaluatorOptions));
        if (!evalResult.ok()) {
            return Res::failure("RuntimeChunkGen.create: noise evaluator create failed: " +
                                evalResult.error());
        }
        noise::NoiseStackEvaluator evaluator = std::move(evalResult.value());

        // 5. TIN reconstruction (Q4).
        tin::Tin tin;
        std::vector<float> erosionDelta;
        if (arena.tin_storage == bake::kTinStorageFull) {
            std::vector<tin::TinVertex> verts;
            verts.reserve(arena.tinVertices.size());
            erosionDelta.reserve(arena.tinVertices.size());
            for (std::size_t i = 0; i < arena.tinVertices.size(); ++i) {
                const bake::TinVertexRecord& rec = arena.tinVertices[i];
                tin::TinVertex v;
                v.id = rec.id;
                v.pos.lon = rec.lon;
                v.pos.lat = rec.lat;
                v.pos.z = 0.0;
                v.baseElevation = rec.elevation;
                v.kind = static_cast<core::NodeKind>(rec.kind);
                verts.push_back(v);
                erosionDelta.push_back(rec.erosionDelta);
            }
            std::vector<tin::TinFace> faces;
            faces.reserve(arena.tinFaces.size());
            for (const bake::TinFaceRecord& f : arena.tinFaces) {
                faces.push_back(tin::TinFace{f.v0, f.v1, f.v2});
            }
            auto tinResult = tin::Tin::build(std::move(verts), std::move(faces));
            if (!tinResult.ok()) {
                return Res::failure("RuntimeChunkGen.create: full TIN rebuild failed: " +
                                    tinResult.error());
            }
            tin = std::move(tinResult.value());
        } else {
            if (!tinPolicy.rebuilder) {
                return Res::failure(
                    "RuntimeChunkGen.create: sparse tin_storage requires a TinRebuilder "
                    "callback [G] (base TIN cannot be reconstructed without it)");
            }
            if (arena.tinVertexTotal == 0) {
                return Res::failure(
                    "RuntimeChunkGen.create: sparse TIN has tin_vertex_total == 0; "
                    "cannot rebuild base TIN");
            }
            // [G] 12: the rebuilder receives only (evaluator, seed); when a
            // tectonic base is attached ([G] 10) the caller's callback must
            // close over the same tectonic instance and use
            // hTect + evaluate_bake (see header [G] 12).
            auto rebuilt = tinPolicy.rebuilder(evaluator, expectedGeneratorSeed);
            if (!rebuilt.ok()) {
                return Res::failure("RuntimeChunkGen.create: TIN rebuild failed: " +
                                    rebuilt.error());
            }
            tin::Tin rawRebuilt = std::move(rebuilt.value());
            if (rawRebuilt.vertices.size() !=
                static_cast<std::size_t>(arena.tinVertexTotal)) {
                return Res::failure(
                    "RuntimeChunkGen.create: rebuilt TIN vertex count " +
                    std::to_string(rawRebuilt.vertices.size()) +
                    " != arena tin_vertex_total " +
                    std::to_string(arena.tinVertexTotal));
            }
            // F2: do not trust callback Tin fields verbatim — re-validate and
            // normalize through W8 Tin::build (faces bounds/duplicates/span/
            // area, finite vertices, B5 wrap, adjacency). Tin::build sets
            // vertices[i].id = i and preserves vertex positions [G] 4.
            auto validated = tin::Tin::build(std::move(rawRebuilt.vertices),
                                             std::move(rawRebuilt.faces));
            if (!validated.ok()) {
                return Res::failure(
                    "RuntimeChunkGen.create: rebuilt TIN validation failed: " +
                    validated.error());
            }
            tin = std::move(validated.value());
            erosionDelta.assign(tin.vertices.size(), 0.0f);
            for (std::size_t i = 0; i < arena.tinVertices.size(); ++i) {
                const bake::TinVertexRecord& rec = arena.tinVertices[i];
                if (static_cast<std::size_t>(rec.id) >= tin.vertices.size()) {
                    return Res::failure(
                        "RuntimeChunkGen.create: sparse TIN_VERTEX record " +
                        std::to_string(i) + " id " + std::to_string(rec.id) +
                        " out of rebuilt TIN range " +
                        std::to_string(tin.vertices.size()));
                }
                tin::TinVertex& v = tin.vertices[static_cast<std::size_t>(rec.id)];
                // Coordinate consistency (seam-aware) [G] 4.
                const double rawDlon =
                    std::fmod(std::abs(rec.lon - v.pos.lon), core::kTwoPi);
                const double dlon = rawDlon > core::kPi ? core::kTwoPi - rawDlon : rawDlon;
                const double dlat = std::abs(rec.lat - v.pos.lat);
                if (dlon > kTinOverlayPosTol || dlat > kTinOverlayPosTol) {
                    return Res::failure(
                        "RuntimeChunkGen.create: sparse TIN_VERTEX id " +
                        std::to_string(rec.id) +
                        " coordinates do not match the rebuilt TIN vertex (pos mismatch)");
                }
                // Elevation consistency [G] 4: accept BOTH the delta-only
                // convention (record.elevation = rebuilt base) and the
                // eroded-Tin convention (record.elevation = base + exact
                // delta). The exact delta is still added ONCE after
                // stack.post in generate(); it is never applied twice.
                const double baseElev = static_cast<double>(v.baseElevation);
                const double recElev = static_cast<double>(rec.elevation);
                const double recDelta = static_cast<double>(rec.erosionDelta);
                const double deltaOnlyDiff = std::abs(recElev - baseElev);
                const double erodedDiff = std::abs(recElev - (baseElev + recDelta));
                if (deltaOnlyDiff > static_cast<double>(kTinOverlayElevTol) &&
                    erodedDiff > static_cast<double>(kTinOverlayElevTol)) {
                    return Res::failure(
                        "RuntimeChunkGen.create: sparse TIN_VERTEX id " +
                        std::to_string(rec.id) +
                        " elevation does not match the rebuilt TIN vertex (" +
                        std::to_string(rec.elevation) + " vs base " +
                        std::to_string(v.baseElevation) + " + delta " +
                        std::to_string(rec.erosionDelta) +
                        "; |delta-only diff|=" + std::to_string(deltaOnlyDiff) +
                        ", |eroded diff|=" + std::to_string(erodedDiff) + ")");
                }
                v.kind = static_cast<core::NodeKind>(rec.kind);
                erosionDelta[static_cast<std::size_t>(rec.id)] = rec.erosionDelta;
            }
        }

        return Res::success(RuntimeChunkGen(
            arena, std::move(evaluator), std::move(rbf), std::move(tin),
            std::move(erosionDelta), cachedYamlHash, cachedGeneratorSeed,
            cachedMapId, cachedTinStorage, tectonics));
    }

    // Generate the full macro ChunkResult. Const and deterministic. See
    // header [G] 5-7.
    core::Result<ChunkResult> generate() const {
        using Res = core::Result<ChunkResult>;
        if (arena_ == nullptr) {
            return Res::failure("RuntimeChunkGen.generate: generator not initialized");
        }

        ChunkResult out;
        out.hash_verified = true;
        // Cached at create() [G] 1 — do not re-read arena.noiseHash here.
        out.yaml_hash = yamlHash_;
        out.generator_seed = generatorSeed_;
        out.map_id = mapId_;
        out.tin_storage = tinStorage_;
        out.has_tectonic_base = tectonics_ != nullptr;

        // --- vertices: §7 h composition (+ sparse exact correction) --------
        out.vertices.reserve(tin_.vertices.size());
        for (std::size_t i = 0; i < tin_.vertices.size(); ++i) {
            const tin::TinVertex& v = tin_.vertices[i];
            const core::CylCoord p = v.pos;
            float hBake = evaluator_.evaluate_bake(p);
            if (tectonics_ != nullptr) {
                // [G] 10: h_bake = finite_float(hTect(p) + evaluate_bake(p)),
                // the same double-precision sum as H1Field::evaluateBake.
                const double sum = static_cast<double>(hBake) +
                                   static_cast<double>(tectonics_->hTect(p));
                if (!std::isfinite(sum)) {
                    return Res::failure(
                        "RuntimeChunkGen.generate: non-finite tectonic base height at "
                        "TIN vertex id " +
                        std::to_string(v.id));
                }
                constexpr double kMaxFloat =
                    static_cast<double>(std::numeric_limits<float>::max());
                if (sum > kMaxFloat) {
                    hBake = std::numeric_limits<float>::max();
                } else if (sum < -kMaxFloat) {
                    hBake = -std::numeric_limits<float>::max();
                } else {
                    hBake = static_cast<float>(sum);
                }
            }
            const float hRbf = rbf_.evaluate(p);
            const float hDetail = evaluator_.evaluate_runtime(p);
            const float hPre = hBake + hRbf + hDetail;  // §7 order
            const float hPost = evaluator_.apply_stack_post(hPre);
            const float delta = i < erosionDelta_.size() ? erosionDelta_[i] : 0.0f;
            const float h = hPost + delta;
            if (!std::isfinite(hBake) || !std::isfinite(hRbf) ||
                !std::isfinite(hDetail) || !std::isfinite(hPre) ||
                !std::isfinite(hPost) || !std::isfinite(h)) {
                return Res::failure(
                    "RuntimeChunkGen.generate: non-finite height at TIN vertex id " +
                    std::to_string(v.id));
            }
            ChunkVertex cv;
            cv.id = v.id;
            cv.lon = v.pos.lon;
            cv.lat = v.pos.lat;
            cv.height = h;
            cv.baseElevation = v.baseElevation;
            cv.h_bake = hBake;
            cv.h_rbf = hRbf;
            cv.h_detail = hDetail;
            cv.erosionDelta = delta;
            cv.kind = v.kind;
            out.vertices.push_back(cv);
        }

        out.faces = tin_.faces;

        // --- rivers: RIVER_REACH + POLYLINE_POINT slices (spec §7) ---------
        out.rivers.reserve(arena_->riverReaches.size());
        for (std::size_t i = 0; i < arena_->riverReaches.size(); ++i) {
            const bake::RiverReachRecord& r = arena_->riverReaches[i];
            const std::string what = "RIVER_REACH " + std::to_string(i);
            auto pts = detail::readPolylineSlice(*arena_, r.polylineOffset,
                                                 r.polylineLen, what);
            if (!pts.ok()) {
                return Res::failure("RuntimeChunkGen.generate: " + pts.error());
            }
            RiverPolyline rp;
            rp.upstream = r.upstream;
            rp.downstream = r.downstream;
            rp.strahler = r.strahler;
            rp.kind = r.kind;
            rp.polyline = std::move(pts.value());
            out.rivers.push_back(std::move(rp));
        }

        // --- caves: FLOW_EDGE kind == Subterranean (medium 1/2) ------------
        const std::uint8_t subCode =
            static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean);
        for (std::size_t i = 0; i < arena_->flowEdges.size(); ++i) {
            const bake::FlowEdgeRecord& e = arena_->flowEdges[i];
            if (e.kind != subCode) continue;
            if (e.connect_id == 0 || (e.medium_type != 1 && e.medium_type != 2)) {
                return Res::failure(
                    "RuntimeChunkGen.generate: FLOW_EDGE " + std::to_string(i) +
                    " is Subterranean but lacks a valid connect_id/medium_type (B3)");
            }
            SubterraneanEdge ce;
            ce.from = e.from;
            ce.to = e.to;
            ce.connect_id = e.connect_id;
            ce.medium_type = e.medium_type;
            ce.length = e.length;
            ce.slope = e.slope;
            if (e.polylineLen != 0) {
                const std::string what = "FLOW_EDGE " + std::to_string(i);
                auto pts = detail::readPolylineSlice(*arena_, e.polylineOffset,
                                                     e.polylineLen, what);
                if (!pts.ok()) {
                    return Res::failure("RuntimeChunkGen.generate: " + pts.error());
                }
                ce.polyline = std::move(pts.value());
            }
            out.caves.push_back(std::move(ce));
        }

        return Res::success(std::move(out));
    }

    const bake::VectorArena& arena() const noexcept { return *arena_; }
    const noise::NoiseStackEvaluator& evaluator() const noexcept { return evaluator_; }
    const SparseRBF& rbf() const noexcept { return rbf_; }
    const tin::Tin& tin() const noexcept { return tin_; }
    std::uint8_t tinStorage() const noexcept { return tinStorage_; }
    std::size_t vertexCount() const noexcept { return tin_.vertices.size(); }
    // Optional tectonic base [G] 10: nullptr => noise-only mode.
    const plate::PlateTectonics* tectonics() const noexcept { return tectonics_; }
    bool hasTectonicBase() const noexcept { return tectonics_ != nullptr; }

    RuntimeChunkGen(const RuntimeChunkGen&) = delete;
    RuntimeChunkGen& operator=(const RuntimeChunkGen&) = delete;
    RuntimeChunkGen(RuntimeChunkGen&&) noexcept = default;
    RuntimeChunkGen& operator=(RuntimeChunkGen&&) noexcept = default;

private:
    RuntimeChunkGen(const bake::VectorArena& arena,
                    noise::NoiseStackEvaluator evaluator, SparseRBF rbf,
                    tin::Tin tin, std::vector<float> erosionDelta,
                    std::uint64_t yamlHash, std::uint64_t generatorSeed,
                    std::string mapId, std::uint8_t tinStorage,
                    const plate::PlateTectonics* tectonics)
        : arena_(&arena),
          evaluator_(std::move(evaluator)),
          rbf_(std::move(rbf)),
          tin_(std::move(tin)),
          erosionDelta_(std::move(erosionDelta)),
          yamlHash_(yamlHash),
          generatorSeed_(generatorSeed),
          mapId_(std::move(mapId)),
          tinStorage_(tinStorage),
          tectonics_(tectonics) {}

    const bake::VectorArena* arena_ = nullptr;
    noise::NoiseStackEvaluator evaluator_;
    SparseRBF rbf_;
    tin::Tin tin_;
    std::vector<float> erosionDelta_;
    std::uint64_t yamlHash_ = 0;
    std::uint64_t generatorSeed_ = 0;
    std::string mapId_;
    std::uint8_t tinStorage_ = 0;
    const plate::PlateTectonics* tectonics_ = nullptr;  // non-owning [G] 10
};

}  // namespace riftfall::sgm::runtime
