#pragma once

// Stage 11 bake: AotBake -> SGM_Vector_Arena (vector-first SHM) + invariant
// validation + NOISE_STACK_HASH gate (spec v2.0 §4.3, Stage 11, §7, Appendix
// B3/B5/B6/B7/B8/B18; W11).
//
// HEADER-ONLY / std-only: no flecs (N03), no OS mmap, no yaml, no .cpp. The
// W8/W9 FlowGraph is plain data (tin/flow_graph.hpp, std-only); the W9
// CONNECTS builder (flow/connect_flow.hpp) is used by tests/callers to
// produce it and is NOT included here. All definitions are inline.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec leaves room or uses prose)
// ---------------------------------------------------------------------------
//
// 1. Inputs. AotBake carries:
//      - plateMap: W10 plate::PlateMap (plates + per-component boundaries);
//      - tin: non-owning W8 tin::Tin*; flow: non-owning W8/W9
//        tin::FlowGraph*;
//      - erosionDeltaByVertex: parallel vector to tin->vertices, indexed by
//        vertex id (W8 TinVertex has no erosionDelta field). Empty means all
//        zeros; a non-empty vector must have exactly vertices.size() entries;
//        every entry must be finite;
//      - rivers: RiverReachInput list (from W13 extractRiverNetwork or
//        synthetic; upstream/downstream FLOW_NODE ids, polyline on the
//        universal cover, strahler, kind code);
//      - erosionPoints: ErosionPoint {CylCoord pos, float deltaZ};
//      - noiseHash: {yaml_hash, generator_seed, map_id, version = 2};
//      - tinStorage: Sparse (default, Q4) or Full (Q4 fallback).
//
// 2. TIN storage (Q4):
//      - Sparse: TIN_VERTEX contains ONLY exception vertices where
//        erosionDelta != 0 OR kind != Regular; TIN_FACE is empty;
//        tin_storage = 0. Runtime deterministically rebuilds the TIN from the
//        seed + params + exceptions.
//      - Full: TIN_VERTEX contains ALL vertices, TIN_FACE contains ALL faces;
//        tin_storage = 1.
//    Both modes set arena.tinVertexTotal = source TIN vertex count (needed
//    for the B7 density rule in Sparse mode; see shm_layout.hpp [G] 6).
//
// 3. B7 density (strict) [G]: count(erosionDelta != 0) < 0.1 * total TIN
//    vertices, evaluated over ALL source vertices for BOTH storage modes and
//    checked in integer form (nonzero * 10 < tinVertexTotal). bakeToArena and
//    validateArenaInvariants FAIL when the density reaches 10% (no silent
//    dense sparse arena, no full-mode exemption). b7DensityOk() /
//    countNonzeroErosionDelta() expose the helper.
//
// 4. PLATE: every input plate, validated finite and canonical (seedLon in
//    [0,2*pi), seedLat in [-pi/2, pi/2]), sorted by id ascending; duplicate
//    ids fail.
//
// 5. PLATE_BOUNDARY: every boundary component from plateMap.boundaries is
//    emitted in input order (size may exceed unique plate pairs when a
//    near-antipodal pair owns two arcs). plateA < plateB and both must
//    reference an existing PLATE id; convergence is the W10 uint8 code
//    (0/1/2, unknown code fails). Each polyline is appended to the shared
//    POLYLINE_POINT section. Points are stored verbatim (universal cover: lon
//    may be outside [0, 2*pi)); finite, lat in [-pi/2, pi/2], size >= 2,
//    consecutive |dlon| < pi (B6).
//
// 6. FLOW_NODE / FLOW_EDGE: nodes are emitted in index order and must carry
//    normalized ids (id == index, W8/W9 contract). FLOW_EDGE records preserve
//    flow.edges order (W9 deterministic: surface ascending from, then
//    Subterranean ascending connect entity id). Q2 fields are copied:
//    connect_id u64 + medium_type u8. Surface edges MUST have connect_id == 0
//    and medium_type == 0; Subterranean edges MUST have connect_id != 0 and
//    medium_type in {1, 2} (B3). from/to must be < node count and from != to.
//    bakeToArena writes polylineOffset = polylineLen = 0 for every edge [G]
//    (FlowEdge has no geometry); validateArenaInvariants accepts a non-zero
//    edge polyline slice (len >= 2, B6) for future geometry.
//    FLOW_NODE <-> TIN alignment (Fix-R14 [G]): bakeToArena requires
//    flow.nodes.size() == tin.vertices.size() and, for every index i,
//    nodes[i].id == i (checked in the FLOW_NODE loop), nodes[i].pos equal to
//    tin.vertices[i].pos within kFlowNodePosTol = 1e-9 rad (seam-aware
//    CylCoord::distanceTo, so a +-2*pi wrap at the 0/2pi seam is NOT a
//    mismatch), and |nodes[i].elevation - tin.vertices[i].baseElevation| <=
//    kFlowNodeElevTol = 1e-4 (f32 rounding tolerance; buildFlowGraph copies
//    the value verbatim, so a real mismatch is 0). Any mismatch fails with
//    the node index and the offending field. This closes the gap where a
//    misaligned flow graph (different order/positions/heights than the TIN)
//    would bake silently; callers must pass the FlowGraph built from the same
//    TIN.
//
// 7. RIVER_REACH: input order; upstream/downstream must be < FLOW_NODE count;
//    kind uses core::FlowEdgeKind codes 0 (Surface) / 1 (Subterranean) [G];
//    polyline is appended to the shared POLYLINE_POINT section (boundaries
//    first, then rivers) with len >= 2 and B6 continuity.
//
// 8. EROSION_POINT: input order; finite lon/lat/deltaZ with canonical lon in
//    [0, 2*pi) and lat in [-pi/2, pi/2] (B5). No silent wrapping anywhere in
//    bake: out-of-range inputs are failures (callers canonicalize with
//    CylCoord::wrap() first).
//    Latitude tolerance [G]: canonicalLat() accepts latitude in
//    [-pi/2 - kLatEps, +pi/2 + kLatEps] with kLatEps = 1e-12. The narrow
//    tolerance absorbs floating-point conversion at the poles (e.g. a
//    canonical +pi/2 that rounds one ulp past the bound); inputs beyond
//    +-(pi/2 + 1e-12) are rejected. This is a numeric tolerance, not silent
//    wrapping: literal B5 [-pi/2, pi/2] applies modulo kLatEps for PLATE
//    seeds, TIN_VERTEX, FLOW_NODE, EROSION_POINT and polyline latitude.
//
// 9. NOISE_STACK_HASH: mandatory on bake/validate/gate. version MUST be 2;
//    map_id must be non-empty, at most 31 bytes, contain no embedded NUL, and
//    is stored NUL-terminated + zero-padded to 32 bytes. Absent section,
//    version mismatch, empty/too-long map_id or bad padding fail.
//
// 10. Canonical order / determinism [G]: sections in fixed wire order (see
//    shm_layout.hpp); PLATE sorted by id; TIN_VERTEX ascending id; FLOW_NODE
//    index order; FLOW_EDGE, PLATE_BOUNDARY, RIVER_REACH, EROSION_POINT and
//    points in input order. Two bakes over identical inputs are byte-identical
//    after encode(), and encode(decode(encode(a))) == encode(a).
//
// 11. validateArenaInvariants() checks B3 (Subterranean connect_id/medium),
//    B5 (canonical lon/lat for PLATE/TIN_VERTEX/FLOW_NODE/EROSION_POINT and
//    lat for polyline points), B6 (polyline refs in bounds, len >= 2,
//    |dlon| < pi consecutive), B7 (sparse/full structural consistency +
//    density), B8/B18 (NOISE_STACK_HASH present, version 2, map_id NUL-padded),
//    referential integrity, ids, kinds, finite values, offsets/counts.
//
// 12. verifyNoiseHash() is the §7 gate (B8/B18): missing hash, version != 2,
//    yaml_hash mismatch or generator_seed mismatch fails with expected/actual
//    values in the message; match succeeds. Runtime ChunkGen (W12) calls it
//    before generation. decode() itself stays structural (shm_layout.hpp [G]
//    10); this header owns the domain invariants.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"

namespace riftfall::sgm::bake {

// ---------------------------------------------------------------------------
// Bake inputs
// ---------------------------------------------------------------------------

struct NoiseHashInput {
    std::uint64_t yaml_hash = 0;
    std::uint64_t generator_seed = 0;
    std::string map_id;
    std::uint32_t version = kNoiseHashVersion;  // must be 2
};

struct RiverReachInput {
    std::uint32_t upstream = 0;
    std::uint32_t downstream = 0;
    std::vector<core::CylCoord> polyline;
    std::int32_t strahler = 0;
    std::uint8_t kind = 0;  // FlowEdgeKind code (0 Surface, 1 Subterranean)
};

struct ErosionPoint {
    core::CylCoord pos;
    float deltaZ = 0.0f;
};

struct AotBake {
    plate::PlateMap plateMap;
    const tin::Tin* tin = nullptr;
    const tin::FlowGraph* flow = nullptr;
    // Parallel to tin->vertices, index = vertex id. Empty means all zeros.
    std::vector<float> erosionDeltaByVertex;
    std::vector<RiverReachInput> rivers;
    std::vector<ErosionPoint> erosionPoints;
    NoiseHashInput noiseHash;
    TinStorage tinStorage = TinStorage::Sparse;
};

struct BakeOptions {
    // Run validateArenaInvariants() on the produced arena before returning.
    bool validateResult = true;
};

// ---------------------------------------------------------------------------
// Domain helpers (B3 / B7 / constants)
// ---------------------------------------------------------------------------

namespace detail {

inline constexpr double kLatEps = 1e-12;

// FLOW_NODE <-> TIN alignment tolerances [G] (header [G] 6, Fix-R14):
// position in radians (seam-aware cylindrical distance), elevation in the
// TIN's float units (absorbs f32 rounding; buildFlowGraph copies verbatim).
inline constexpr double kFlowNodePosTol = 1e-9;
inline constexpr float kFlowNodeElevTol = 1e-4f;

inline bool canonicalLon(double lon) {
    return std::isfinite(lon) && lon >= 0.0 && lon < core::kTwoPi;
}

// Canonical latitude: [-pi/2 - kLatEps, +pi/2 + kLatEps] (see header [G] 8:
// kLatEps absorbs fp conversion at the poles; anything beyond is rejected).
inline bool canonicalLat(double lat) {
    return std::isfinite(lat) && lat >= -core::kHalfPi - kLatEps &&
           lat <= core::kHalfPi + kLatEps;
}

inline bool validNodeKindCode(std::uint8_t code) {
    return code <= static_cast<std::uint8_t>(core::NodeKind::Ocean);
}

inline bool validFlowEdgeKindCode(std::uint8_t code) {
    return code <= static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean);
}

inline bool validConvergenceCode(std::uint8_t code) {
    return code <= static_cast<std::uint8_t>(plate::Convergence::Transform);
}

// Validate + append one polyline slice to arena.polylinePoints.
// Rules: >= 2 points, finite lon/lat, lat in [-pi/2, pi/2] (lon may be outside
// [0, 2*pi) on the universal cover), consecutive |dlon| < pi (B6).
// Returns {offset, length} in POLYLINE_POINT elements.
inline core::Result<std::pair<std::uint32_t, std::uint32_t>> appendPolyline(
    VectorArena& arena, const std::vector<core::CylCoord>& pts, const std::string& what) {
    using Res = core::Result<std::pair<std::uint32_t, std::uint32_t>>;
    if (pts.size() < 2) {
        return Res::failure(what + ": polyline must have >= 2 points, got " +
                            std::to_string(pts.size()));
    }
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const core::CylCoord& p = pts[i];
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) {
            return Res::failure(what + ": polyline point " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!canonicalLat(p.lat)) {
            return Res::failure(what + ": polyline point " + std::to_string(i) +
                                " lat out of [-pi/2, pi/2]");
        }
        if (i > 0) {
            const double dlon = std::abs(p.lon - pts[i - 1].lon);
            if (!(dlon < core::kPi)) {
                return Res::failure(what + ": polyline point " + std::to_string(i) +
                                    " breaks B6 continuity (|dlon| >= pi between points " +
                                    std::to_string(i - 1) + " and " + std::to_string(i) + ")");
            }
        }
    }
    const std::size_t cur = arena.polylinePoints.size();
    const std::size_t add = pts.size();
    const std::size_t kMaxU32 = static_cast<std::size_t>(
        std::numeric_limits<std::uint32_t>::max());
    if (cur > kMaxU32 || add > kMaxU32 || add > kMaxU32 - cur) {
        return Res::failure(what + ": POLYLINE_POINT section exceeds u32 offset range");
    }
    const std::uint32_t offset = static_cast<std::uint32_t>(cur);
    const std::uint32_t len = static_cast<std::uint32_t>(add);
    arena.polylinePoints.reserve(cur + add);
    for (const core::CylCoord& p : pts) {
        PolylinePointRecord rec;
        rec.lon = p.lon;
        rec.lat = p.lat;
        arena.polylinePoints.push_back(rec);
    }
    return Res::success(std::make_pair(offset, len));
}

inline core::Result<void> validatePolylineSlice(const VectorArena& arena,
                                                std::uint32_t offset, std::uint32_t len,
                                                const std::string& what) {
    using Res = core::Result<void>;
    if (len < 2) {
        return Res::failure("validateArenaInvariants: " + what +
                            " polyline length " + std::to_string(len) + " < 2");
    }
    const std::size_t total = arena.polylinePoints.size();
    if (static_cast<std::size_t>(offset) > total ||
        static_cast<std::size_t>(len) > total - static_cast<std::size_t>(offset)) {
        return Res::failure("validateArenaInvariants: " + what + " polyline slice [" +
                            std::to_string(offset) + ", +" + std::to_string(len) +
                            ") is out of POLYLINE_POINT range (size " +
                            std::to_string(total) + ")");
    }
    for (std::size_t i = 0; i < static_cast<std::size_t>(len); ++i) {
        const PolylinePointRecord& p =
            arena.polylinePoints[static_cast<std::size_t>(offset) + i];
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " polyline point " + std::to_string(i) +
                                " has non-finite coordinates");
        }
        if (!canonicalLat(p.lat)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " polyline point " + std::to_string(i) +
                                " lat out of [-pi/2, pi/2]");
        }
        if (i > 0) {
            const PolylinePointRecord& prev =
                arena.polylinePoints[static_cast<std::size_t>(offset) + i - 1];
            if (!(std::abs(p.lon - prev.lon) < core::kPi)) {
                return Res::failure("validateArenaInvariants: " + what +
                                    " polyline breaks B6 continuity at point " +
                                    std::to_string(i) + " (|dlon| >= pi)");
            }
        }
    }
    return Res::success();
}

}  // namespace detail

// B3 helper: every Subterranean FLOW_EDGE has a non-zero connect_id and
// medium_type in {1,2}.
inline bool b3SubterraneanHaveConnect(const VectorArena& arena) {
    for (const FlowEdgeRecord& e : arena.flowEdges) {
        if (e.kind != static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean)) continue;
        if (e.connect_id == 0) return false;
        if (e.medium_type != 1 && e.medium_type != 2) return false;
    }
    return true;
}

// B3 companion: surface FLOW_EDGEs carry no connect_id and medium_type 0.
inline bool b3SurfaceEdgesPlain(const VectorArena& arena) {
    for (const FlowEdgeRecord& e : arena.flowEdges) {
        if (e.kind != static_cast<std::uint8_t>(core::FlowEdgeKind::Surface)) continue;
        if (e.connect_id != 0) return false;
        if (e.medium_type != 0) return false;
    }
    return true;
}

// Number of TIN_VERTEX records with erosionDelta != 0 (B7 helper).
inline std::size_t countNonzeroErosionDelta(const VectorArena& arena) {
    std::size_t n = 0;
    for (const TinVertexRecord& v : arena.tinVertices) {
        if (v.erosionDelta != 0.0f) ++n;
    }
    return n;
}

// B7 helper: count(erosionDelta != 0) < 0.1 * tinVertexTotal.
// Strict: nonzero * 10 < tinVertexTotal (integer form; a 0-vertex arena is
// OK only with zero nonzero deltas). Applies to both storage modes.
inline bool b7DensityOk(const VectorArena& arena) {
    const std::uint64_t nonzero =
        static_cast<std::uint64_t>(countNonzeroErosionDelta(arena));
    if (arena.tinVertexTotal == 0) return nonzero == 0;
    return nonzero * 10u < static_cast<std::uint64_t>(arena.tinVertexTotal);
}

// ---------------------------------------------------------------------------
// Invariant validation (B3/B5/B6/B7/B8/B18 + structural)
// ---------------------------------------------------------------------------

inline core::Result<void> validateArenaInvariants(const VectorArena& arena) {
    using Res = core::Result<void>;

    if (arena.tin_storage != kTinStorageSparse &&
        arena.tin_storage != kTinStorageFull) {
        return Res::failure(
            "validateArenaInvariants: invalid tin_storage code " +
            std::to_string(static_cast<unsigned>(arena.tin_storage)) +
            " (expected 0 Sparse or 1 Full)");
    }

    // --- B5 / value checks for shared POLYLINE_POINT section -------------
    for (std::size_t i = 0; i < arena.polylinePoints.size(); ++i) {
        const PolylinePointRecord& p = arena.polylinePoints[i];
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat)) {
            return Res::failure("validateArenaInvariants: POLYLINE_POINT " +
                                std::to_string(i) + " has non-finite coordinates");
        }
        if (!detail::canonicalLat(p.lat)) {
            return Res::failure("validateArenaInvariants: POLYLINE_POINT " +
                                std::to_string(i) + " lat out of [-pi/2, pi/2]");
        }
    }

    // --- TIN_VERTEX values + TIN storage invariants (Q4/B5/B7) -----------
    const std::uint64_t totalTin =
        static_cast<std::uint64_t>(arena.tinVertexTotal);
    for (std::size_t i = 0; i < arena.tinVertices.size(); ++i) {
        const TinVertexRecord& v = arena.tinVertices[i];
        if (!std::isfinite(v.lon) || !std::isfinite(v.lat) ||
            !std::isfinite(v.elevation) || !std::isfinite(v.erosionDelta)) {
            return Res::failure("validateArenaInvariants: TIN_VERTEX record " +
                                std::to_string(i) + " has non-finite fields");
        }
        if (!detail::canonicalLon(v.lon)) {
            return Res::failure("validateArenaInvariants: TIN_VERTEX record " +
                                std::to_string(i) + " lon " + std::to_string(v.lon) +
                                " out of [0, 2*pi) (B5)");
        }
        if (!detail::canonicalLat(v.lat)) {
            return Res::failure("validateArenaInvariants: TIN_VERTEX record " +
                                std::to_string(i) + " lat " + std::to_string(v.lat) +
                                " out of [-pi/2, pi/2] (B5)");
        }
        if (!detail::validNodeKindCode(v.kind)) {
            return Res::failure("validateArenaInvariants: TIN_VERTEX record " +
                                std::to_string(i) + " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(v.kind)));
        }
    }

    if (arena.tin_storage == kTinStorageSparse) {
        if (!arena.tinFaces.empty()) {
            return Res::failure(
                "validateArenaInvariants: sparse tin_storage must have empty TIN_FACE (got " +
                std::to_string(arena.tinFaces.size()) + " faces)");
        }
        if (static_cast<std::uint64_t>(arena.tinVertices.size()) > totalTin) {
            return Res::failure(
                "validateArenaInvariants: sparse TIN_VERTEX count " +
                std::to_string(arena.tinVertices.size()) +
                " exceeds tin_vertex_total " + std::to_string(totalTin));
        }
        std::uint32_t prevId = 0;
        for (std::size_t i = 0; i < arena.tinVertices.size(); ++i) {
            const TinVertexRecord& v = arena.tinVertices[i];
            if (v.erosionDelta == 0.0f &&
                v.kind == static_cast<std::uint8_t>(core::NodeKind::Regular)) {
                return Res::failure(
                    "validateArenaInvariants: sparse TIN_VERTEX record " +
                    std::to_string(i) +
                    " is not an exception (erosionDelta == 0 and kind == Regular)");
            }
            if (i > 0 && v.id <= prevId) {
                return Res::failure(
                    "validateArenaInvariants: sparse TIN_VERTEX ids must be strictly "
                    "ascending (id " +
                    std::to_string(v.id) + " after " + std::to_string(prevId) + ")");
            }
            if (static_cast<std::uint64_t>(v.id) >= totalTin) {
                return Res::failure(
                    "validateArenaInvariants: sparse TIN_VERTEX id " +
                    std::to_string(v.id) + " out of tin_vertex_total range " +
                    std::to_string(totalTin));
            }
            prevId = v.id;
        }
    } else {
        if (static_cast<std::uint64_t>(arena.tinVertices.size()) != totalTin) {
            return Res::failure(
                "validateArenaInvariants: full tin_storage requires TIN_VERTEX count " +
                std::to_string(arena.tinVertices.size()) +
                " == tin_vertex_total " + std::to_string(totalTin));
        }
        for (std::size_t i = 0; i < arena.tinVertices.size(); ++i) {
            if (arena.tinVertices[i].id != static_cast<std::uint32_t>(i)) {
                return Res::failure(
                    "validateArenaInvariants: full TIN_VERTEX record " +
                    std::to_string(i) + " has id " +
                    std::to_string(arena.tinVertices[i].id) +
                    " (expected id == index)");
            }
        }
        for (std::size_t i = 0; i < arena.tinFaces.size(); ++i) {
            const TinFaceRecord& f = arena.tinFaces[i];
            const std::uint64_t n =
                static_cast<std::uint64_t>(arena.tinVertices.size());
            if (static_cast<std::uint64_t>(f.v0) >= n ||
                static_cast<std::uint64_t>(f.v1) >= n ||
                static_cast<std::uint64_t>(f.v2) >= n) {
                return Res::failure(
                    "validateArenaInvariants: TIN_FACE " + std::to_string(i) +
                    " index out of range (" + std::to_string(f.v0) + "," +
                    std::to_string(f.v1) + "," + std::to_string(f.v2) + "; vertices=" +
                    std::to_string(n) + ")");
            }
            if (f.v0 == f.v1 || f.v1 == f.v2 || f.v0 == f.v2) {
                return Res::failure(
                    "validateArenaInvariants: TIN_FACE " + std::to_string(i) +
                    " has duplicate vertex indices");
            }
        }
    }

    // --- B7 density (strict, both modes) ---------------------------------
    {
        const std::uint64_t nonzero =
            static_cast<std::uint64_t>(countNonzeroErosionDelta(arena));
        if (totalTin == 0) {
            if (nonzero != 0) {
                return Res::failure(
                    "validateArenaInvariants: B7 violation: nonzero erosionDelta with "
                    "tin_vertex_total == 0");
            }
        } else if (nonzero * 10u >= totalTin) {
            return Res::failure(
                "validateArenaInvariants: B7 density violation: " +
                std::to_string(nonzero) + " nonzero erosionDelta vertices is not < 0.1 * " +
                std::to_string(totalTin) + " total tin vertices");
        }
    }

    // --- PLATE (B5) -------------------------------------------------------
    for (std::size_t i = 0; i < arena.plates.size(); ++i) {
        const PlateRecord& p = arena.plates[i];
        if (!std::isfinite(p.seedLon) || !std::isfinite(p.seedLat) ||
            !std::isfinite(p.motionX) || !std::isfinite(p.motionY) ||
            !std::isfinite(p.baseElev)) {
            return Res::failure("validateArenaInvariants: PLATE record " +
                                std::to_string(i) + " has non-finite fields");
        }
        if (!detail::canonicalLon(p.seedLon)) {
            return Res::failure("validateArenaInvariants: PLATE record " +
                                std::to_string(i) + " seedLon out of [0, 2*pi) (B5)");
        }
        if (!detail::canonicalLat(p.seedLat)) {
            return Res::failure("validateArenaInvariants: PLATE record " +
                                std::to_string(i) + " seedLat out of [-pi/2, pi/2] (B5)");
        }
        if (i > 0 && p.id <= arena.plates[i - 1].id) {
            return Res::failure(
                "validateArenaInvariants: PLATE ids must be strictly ascending unique "
                "(sorted by id)");
        }
    }

    auto hasPlateId = [&](std::uint32_t id) {
        for (const PlateRecord& p : arena.plates) {
            if (p.id == id) return true;
        }
        return false;
    };

    // --- PLATE_BOUNDARY (B5/B6 + per-component) ---------------------------
    for (std::size_t i = 0; i < arena.plateBoundaries.size(); ++i) {
        const PlateBoundaryRecord& b = arena.plateBoundaries[i];
        const std::string what = "PLATE_BOUNDARY " + std::to_string(i);
        if (!(b.plateA < b.plateB)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " must satisfy plateA < plateB (got " +
                                std::to_string(b.plateA) + ", " +
                                std::to_string(b.plateB) + ")");
        }
        if (!hasPlateId(b.plateA) || !hasPlateId(b.plateB)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " references a plate id not present in PLATE (plateA=" +
                                std::to_string(b.plateA) + ", plateB=" +
                                std::to_string(b.plateB) + ")");
        }
        if (!detail::validConvergenceCode(b.convergence)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " has unknown convergence code " +
                                std::to_string(static_cast<unsigned>(b.convergence)));
        }
        core::Result<void> pr = detail::validatePolylineSlice(
            arena, b.polylineOffset, b.polylineLen, what);
        if (!pr.ok()) return pr;
    }

    // --- FLOW_NODE (B5) ---------------------------------------------------
    const std::size_t nodeCount = arena.flowNodes.size();
    for (std::size_t i = 0; i < nodeCount; ++i) {
        const FlowNodeRecord& n = arena.flowNodes[i];
        if (!std::isfinite(n.lon) || !std::isfinite(n.lat) ||
            !std::isfinite(n.elevation) || !std::isfinite(n.accumulation)) {
            return Res::failure("validateArenaInvariants: FLOW_NODE " +
                                std::to_string(i) + " has non-finite fields");
        }
        if (!detail::canonicalLon(n.lon)) {
            return Res::failure("validateArenaInvariants: FLOW_NODE " +
                                std::to_string(i) + " lon " + std::to_string(n.lon) +
                                " out of [0, 2*pi) (B5)");
        }
        if (!detail::canonicalLat(n.lat)) {
            return Res::failure("validateArenaInvariants: FLOW_NODE " +
                                std::to_string(i) + " lat " + std::to_string(n.lat) +
                                " out of [-pi/2, pi/2] (B5)");
        }
        if (!detail::validNodeKindCode(n.kind)) {
            return Res::failure("validateArenaInvariants: FLOW_NODE " +
                                std::to_string(i) + " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(n.kind)));
        }
        if (n.id != static_cast<std::uint32_t>(i)) {
            return Res::failure("validateArenaInvariants: FLOW_NODE " +
                                std::to_string(i) + " has id " + std::to_string(n.id) +
                                " (expected id == index)");
        }
    }

    // --- FLOW_EDGE (B3/B6) ------------------------------------------------
    const std::uint8_t kSurfaceCode =
        static_cast<std::uint8_t>(core::FlowEdgeKind::Surface);
    const std::uint8_t kSubCode =
        static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean);
    for (std::size_t i = 0; i < arena.flowEdges.size(); ++i) {
        const FlowEdgeRecord& e = arena.flowEdges[i];
        const std::string what = "FLOW_EDGE " + std::to_string(i);
        if (static_cast<std::size_t>(e.from) >= nodeCount ||
            static_cast<std::size_t>(e.to) >= nodeCount) {
            return Res::failure("validateArenaInvariants: " + what +
                                " endpoint out of range (from=" + std::to_string(e.from) +
                                ", to=" + std::to_string(e.to) + ", nodes=" +
                                std::to_string(nodeCount) + ")");
        }
        if (e.from == e.to) {
            return Res::failure("validateArenaInvariants: " + what +
                                " is a self-loop on node " + std::to_string(e.from));
        }
        if (!std::isfinite(e.length) || !std::isfinite(e.slope)) {
            return Res::failure("validateArenaInvariants: " + what +
                                " has non-finite length/slope");
        }
        if (e.kind == kSurfaceCode) {
            if (e.connect_id != 0 || e.medium_type != 0) {
                return Res::failure(
                    "validateArenaInvariants: " + what +
                    " surface edge must have connect_id 0 and medium_type 0 (got "
                    "connect_id=" +
                    std::to_string(e.connect_id) + ", medium_type=" +
                    std::to_string(static_cast<unsigned>(e.medium_type)) + ")");
            }
        } else if (e.kind == kSubCode) {
            if (e.connect_id == 0) {
                return Res::failure("validateArenaInvariants: " + what +
                                    " Subterranean edge has connect_id 0 (B3)");
            }
            if (e.medium_type != 1 && e.medium_type != 2) {
                return Res::failure("validateArenaInvariants: " + what +
                                    " Subterranean edge has invalid medium_type " +
                                    std::to_string(static_cast<unsigned>(e.medium_type)) +
                                    " (expected 1 or 2; B3)");
            }
        } else {
            return Res::failure("validateArenaInvariants: " + what +
                                " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(e.kind)));
        }
        if (e.polylineLen == 0) {
            if (e.polylineOffset != 0) {
                return Res::failure("validateArenaInvariants: " + what +
                                    " has polylineLen 0 but polylineOffset " +
                                    std::to_string(e.polylineOffset) + " != 0");
            }
        } else {
            core::Result<void> pr = detail::validatePolylineSlice(
                arena, e.polylineOffset, e.polylineLen, what);
            if (!pr.ok()) return pr;
        }
    }

    // --- RIVER_REACH (B6) -------------------------------------------------
    for (std::size_t i = 0; i < arena.riverReaches.size(); ++i) {
        const RiverReachRecord& r = arena.riverReaches[i];
        const std::string what = "RIVER_REACH " + std::to_string(i);
        if (static_cast<std::size_t>(r.upstream) >= nodeCount ||
            static_cast<std::size_t>(r.downstream) >= nodeCount) {
            return Res::failure("validateArenaInvariants: " + what +
                                " endpoint out of range (upstream=" +
                                std::to_string(r.upstream) + ", downstream=" +
                                std::to_string(r.downstream) + ", nodes=" +
                                std::to_string(nodeCount) + ")");
        }
        if (r.kind != kSurfaceCode && r.kind != kSubCode) {
            return Res::failure("validateArenaInvariants: " + what +
                                " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(r.kind)));
        }
        core::Result<void> pr = detail::validatePolylineSlice(
            arena, r.polylineOffset, r.polylineLen, what);
        if (!pr.ok()) return pr;
    }

    // --- EROSION_POINT (B5) -----------------------------------------------
    for (std::size_t i = 0; i < arena.erosionPoints.size(); ++i) {
        const ErosionPointRecord& p = arena.erosionPoints[i];
        if (!std::isfinite(p.lon) || !std::isfinite(p.lat) ||
            !std::isfinite(p.deltaZ)) {
            return Res::failure("validateArenaInvariants: EROSION_POINT " +
                                std::to_string(i) + " has non-finite fields");
        }
        if (!detail::canonicalLon(p.lon)) {
            return Res::failure("validateArenaInvariants: EROSION_POINT " +
                                std::to_string(i) + " lon " + std::to_string(p.lon) +
                                " out of [0, 2*pi) (B5)");
        }
        if (!detail::canonicalLat(p.lat)) {
            return Res::failure("validateArenaInvariants: EROSION_POINT " +
                                std::to_string(i) + " lat " + std::to_string(p.lat) +
                                " out of [-pi/2, pi/2] (B5)");
        }
    }

    // --- NOISE_STACK_HASH (B8/B18) ----------------------------------------
    if (!arena.noiseHash.has_value()) {
        return Res::failure(
            "validateArenaInvariants: NOISE_STACK_HASH missing (B8/B18: mandatory)");
    }
    {
        const NoiseStackHashRecord& h = arena.noiseHash.value();
        if (h.version != kNoiseHashVersion) {
            return Res::failure(
                "validateArenaInvariants: NOISE_STACK_HASH version mismatch: expected 2, got " +
                std::to_string(h.version));
        }
        if (h.map_id[0] == '\0') {
            return Res::failure(
                "validateArenaInvariants: NOISE_STACK_HASH map_id is empty");
        }
        std::size_t nulPos = kNoiseMapIdCap;
        for (std::size_t i = 0; i < kNoiseMapIdCap; ++i) {
            if (h.map_id[i] == '\0') {
                nulPos = i;
                break;
            }
        }
        if (nulPos == kNoiseMapIdCap) {
            return Res::failure(
                "validateArenaInvariants: NOISE_STACK_HASH map_id is not NUL-terminated "
                "within 32 bytes");
        }
        for (std::size_t i = nulPos + 1; i < kNoiseMapIdCap; ++i) {
            if (h.map_id[i] != '\0') {
                return Res::failure(
                    "validateArenaInvariants: NOISE_STACK_HASH map_id has non-zero byte "
                    "after NUL at index " +
                    std::to_string(i) + " (map_id must be NUL-padded to 32 bytes)");
            }
        }
    }

    return Res::success();
}

// ---------------------------------------------------------------------------
// NOISE_STACK_HASH gate (spec §7; B8/B18)
// ---------------------------------------------------------------------------

inline std::string formatHex64(std::uint64_t v) {
    static const char kHex[] = "0123456789abcdef";
    std::string out(18, '0');
    out[0] = '0';
    out[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        out[2 + static_cast<std::size_t>(i)] =
            kHex[(v >> ((15 - i) * 4)) & 0xFu];
    }
    return out;
}

// Runtime gate: the arena's NOISE_STACK_HASH must carry version 2 and match
// the expected yaml_hash + generator_seed. Missing hash, wrong version or any
// mismatch is a failure with expected/actual values in the message.
inline core::Result<void> verifyNoiseHash(const VectorArena& arena,
                                          std::uint64_t expectedYamlHash,
                                          std::uint64_t expectedGeneratorSeed) {
    using Res = core::Result<void>;
    if (!arena.noiseHash.has_value()) {
        return Res::failure(
            "verifyNoiseHash: NOISE_STACK_HASH missing in arena (B8/B18: ChunkGen "
            "refuses generation)");
    }
    const NoiseStackHashRecord& h = arena.noiseHash.value();
    if (h.version != kNoiseHashVersion) {
        return Res::failure(
            "verifyNoiseHash: NOISE_STACK_HASH version mismatch: expected " +
            std::to_string(kNoiseHashVersion) + ", got " + std::to_string(h.version));
    }
    if (h.yaml_hash != expectedYamlHash) {
        return Res::failure(
            "verifyNoiseHash: yaml_hash mismatch (B18): expected " +
            formatHex64(expectedYamlHash) + " (" + std::to_string(expectedYamlHash) +
            "), got " + formatHex64(h.yaml_hash) + " (" + std::to_string(h.yaml_hash) +
            ")");
    }
    if (h.generator_seed != expectedGeneratorSeed) {
        return Res::failure(
            "verifyNoiseHash: generator_seed mismatch (B8): expected " +
            formatHex64(expectedGeneratorSeed) + " (" +
            std::to_string(expectedGeneratorSeed) + "), got " +
            formatHex64(h.generator_seed) + " (" + std::to_string(h.generator_seed) + ")");
    }
    return Res::success();
}

// ---------------------------------------------------------------------------
// bakeToArena: AotBake -> VectorArena
// ---------------------------------------------------------------------------

inline core::Result<VectorArena> bakeToArena(const AotBake& in,
                                             const BakeOptions& opts = {}) {
    using Res = core::Result<VectorArena>;
    if (in.tin == nullptr) {
        return Res::failure("bakeToArena: tin is null");
    }
    if (in.flow == nullptr) {
        return Res::failure("bakeToArena: flow is null");
    }
    const tin::Tin& tin = *in.tin;
    const tin::FlowGraph& flow = *in.flow;

    const std::size_t nVerts = tin.vertices.size();
    if (nVerts == 0) {
        return Res::failure("bakeToArena: tin has no vertices");
    }
    if (nVerts > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        return Res::failure("bakeToArena: too many tin vertices");
    }
    if (flow.nodes.size() >
        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        return Res::failure("bakeToArena: too many flow nodes");
    }
    // FLOW_NODE <-> TIN alignment (header [G] 6, Fix-R14): the flow graph must
    // be built from this exact TIN (one node per vertex, index-aligned).
    if (flow.nodes.size() != nVerts) {
        return Res::failure(
            "bakeToArena: FLOW_NODE/TIN alignment: flow node count " +
            std::to_string(flow.nodes.size()) + " != tin vertex count " +
            std::to_string(nVerts));
    }
    if (in.tinStorage != TinStorage::Sparse && in.tinStorage != TinStorage::Full) {
        return Res::failure("bakeToArena: invalid tinStorage enum value");
    }

    // erosionDeltaByVertex (parallel to tin.vertices; index = vertex id).
    if (!in.erosionDeltaByVertex.empty() &&
        in.erosionDeltaByVertex.size() != nVerts) {
        return Res::failure(
            "bakeToArena: erosionDeltaByVertex size " +
            std::to_string(in.erosionDeltaByVertex.size()) +
            " != tin vertices " + std::to_string(nVerts));
    }
    for (std::size_t i = 0; i < in.erosionDeltaByVertex.size(); ++i) {
        if (!std::isfinite(in.erosionDeltaByVertex[i])) {
            return Res::failure("bakeToArena: non-finite erosionDelta at vertex " +
                                std::to_string(i));
        }
    }
    auto deltaAt = [&](std::size_t i) -> float {
        return in.erosionDeltaByVertex.empty() ? 0.0f : in.erosionDeltaByVertex[i];
    };

    VectorArena arena;
    arena.tin_storage = static_cast<std::uint8_t>(in.tinStorage);

    // --- PLATE ------------------------------------------------------------
    {
        std::vector<PlateRecord> plates;
        plates.reserve(in.plateMap.plates.size());
        for (std::size_t i = 0; i < in.plateMap.plates.size(); ++i) {
            const plate::Plate& p = in.plateMap.plates[i];
            if (!std::isfinite(p.seedLon) || !std::isfinite(p.seedLat) ||
                !std::isfinite(p.motionX) || !std::isfinite(p.motionY) ||
                !std::isfinite(p.baseElev)) {
                return Res::failure("bakeToArena: PLATE " + std::to_string(i) +
                                    " has non-finite fields");
            }
            if (!detail::canonicalLon(p.seedLon)) {
                return Res::failure("bakeToArena: PLATE " + std::to_string(i) +
                                    " seedLon " + std::to_string(p.seedLon) +
                                    " is not in canonical [0, 2*pi)");
            }
            if (!detail::canonicalLat(p.seedLat)) {
                return Res::failure("bakeToArena: PLATE " + std::to_string(i) +
                                    " seedLat " + std::to_string(p.seedLat) +
                                    " is out of [-pi/2, pi/2]");
            }
            PlateRecord rec;
            rec.id = p.id;
            rec.seedLon = p.seedLon;
            rec.seedLat = p.seedLat;
            rec.motionX = p.motionX;
            rec.motionY = p.motionY;
            rec.baseElev = p.baseElev;
            plates.push_back(rec);
        }
        std::sort(plates.begin(), plates.end(),
                  [](const PlateRecord& a, const PlateRecord& b) { return a.id < b.id; });
        for (std::size_t i = 1; i < plates.size(); ++i) {
            if (plates[i].id == plates[i - 1].id) {
                return Res::failure("bakeToArena: duplicate PLATE id " +
                                    std::to_string(plates[i].id));
            }
        }
        arena.plates = std::move(plates);
    }
    auto hasPlateId = [&](std::uint32_t id) {
        for (const PlateRecord& p : arena.plates) {
            if (p.id == id) return true;
        }
        return false;
    };

    // --- PLATE_BOUNDARY (every component, input order) ---------------------
    for (std::size_t i = 0; i < in.plateMap.boundaries.size(); ++i) {
        const plate::PlateBoundary& b = in.plateMap.boundaries[i];
        const std::string what = "PLATE_BOUNDARY " + std::to_string(i);
        const std::uint8_t code = static_cast<std::uint8_t>(b.convergence);
        if (!detail::validConvergenceCode(code)) {
            return Res::failure("bakeToArena: " + what +
                                " has unknown convergence code " +
                                std::to_string(static_cast<unsigned>(code)));
        }
        if (!(b.plateA < b.plateB)) {
            return Res::failure("bakeToArena: " + what +
                                " must satisfy plateA < plateB (got " +
                                std::to_string(b.plateA) + ", " +
                                std::to_string(b.plateB) + ")");
        }
        if (!hasPlateId(b.plateA) || !hasPlateId(b.plateB)) {
            return Res::failure("bakeToArena: " + what +
                                " references a plate id not present in PLATE (plateA=" +
                                std::to_string(b.plateA) + ", plateB=" +
                                std::to_string(b.plateB) + ")");
        }
        auto appended = detail::appendPolyline(arena, b.polyline, what);
        if (!appended.ok()) return Res::failure("bakeToArena: " + appended.error());
        PlateBoundaryRecord rec;
        rec.plateA = b.plateA;
        rec.plateB = b.plateB;
        rec.polylineOffset = appended.value().first;
        rec.polylineLen = appended.value().second;
        rec.convergence = code;
        arena.plateBoundaries.push_back(rec);
    }

    // --- TIN_VERTEX / TIN_FACE (Sparse default, Full fallback) ------------
    arena.tinVertexTotal = static_cast<std::uint32_t>(nVerts);
    const bool full = in.tinStorage == TinStorage::Full;
    std::uint64_t nonzeroDeltas = 0;
    for (std::size_t i = 0; i < nVerts; ++i) {
        const tin::TinVertex& v = tin.vertices[i];
        if (v.id != static_cast<std::uint32_t>(i)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " has id " + std::to_string(v.id) +
                                " (expected id == index)");
        }
        if (!std::isfinite(v.pos.lon) || !std::isfinite(v.pos.lat) ||
            !std::isfinite(v.baseElevation)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " has non-finite fields");
        }
        if (!detail::canonicalLon(v.pos.lon)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " lon " + std::to_string(v.pos.lon) +
                                " out of canonical [0, 2*pi)");
        }
        if (!detail::canonicalLat(v.pos.lat)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " lat " + std::to_string(v.pos.lat) +
                                " out of [-pi/2, pi/2]");
        }
        const std::uint8_t kind = static_cast<std::uint8_t>(v.kind);
        if (!detail::validNodeKindCode(kind)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(kind)));
        }
        const float delta = deltaAt(i);
        if (!std::isfinite(delta)) {
            return Res::failure("bakeToArena: tin vertex " + std::to_string(i) +
                                " has non-finite erosionDelta");
        }
        if (delta != 0.0f) ++nonzeroDeltas;
        const bool exception =
            (delta != 0.0f) || (kind != static_cast<std::uint8_t>(core::NodeKind::Regular));
        if (full || exception) {
            TinVertexRecord rec;
            rec.id = v.id;
            rec.lon = v.pos.lon;
            rec.lat = v.pos.lat;
            rec.elevation = v.baseElevation;
            rec.erosionDelta = delta;
            rec.kind = kind;
            arena.tinVertices.push_back(rec);
        }
    }
    if (full) {
        arena.tinFaces.reserve(tin.faces.size());
        for (std::size_t fi = 0; fi < tin.faces.size(); ++fi) {
            const tin::TinFace& f = tin.faces[fi];
            if (f.v0 >= nVerts || f.v1 >= nVerts || f.v2 >= nVerts) {
                return Res::failure("bakeToArena: TIN_FACE " + std::to_string(fi) +
                                    " index out of range");
            }
            if (f.v0 == f.v1 || f.v1 == f.v2 || f.v0 == f.v2) {
                return Res::failure("bakeToArena: TIN_FACE " + std::to_string(fi) +
                                    " has duplicate vertex indices");
            }
            TinFaceRecord rec;
            rec.v0 = f.v0;
            rec.v1 = f.v1;
            rec.v2 = f.v2;
            arena.tinFaces.push_back(rec);
        }
    }
    // B7 density: strict (< 10%) for both storage modes.
    if (nonzeroDeltas * 10u >= static_cast<std::uint64_t>(nVerts)) {
        return Res::failure(
            "bakeToArena: B7 density violation: " + std::to_string(nonzeroDeltas) +
            " of " + std::to_string(nVerts) +
            " tin vertices have nonzero erosionDelta (must be < 10%)");
    }

    // --- FLOW_NODE --------------------------------------------------------
    for (std::size_t i = 0; i < flow.nodes.size(); ++i) {
        const tin::FlowNode& n = flow.nodes[i];
        if (n.id != static_cast<std::uint32_t>(i)) {
            return Res::failure("bakeToArena: FLOW_NODE " + std::to_string(i) +
                                " has id " + std::to_string(n.id) +
                                " (expected id == index)");
        }
        if (!std::isfinite(n.pos.lon) || !std::isfinite(n.pos.lat) ||
            !std::isfinite(n.elevation) || !std::isfinite(n.accumulation)) {
            return Res::failure("bakeToArena: FLOW_NODE " + std::to_string(i) +
                                " has non-finite fields");
        }
        if (!detail::canonicalLon(n.pos.lon)) {
            return Res::failure("bakeToArena: FLOW_NODE " + std::to_string(i) +
                                " lon " + std::to_string(n.pos.lon) +
                                " out of canonical [0, 2*pi)");
        }
        if (!detail::canonicalLat(n.pos.lat)) {
            return Res::failure("bakeToArena: FLOW_NODE " + std::to_string(i) +
                                " lat " + std::to_string(n.pos.lat) +
                                " out of [-pi/2, pi/2]");
        }
        const std::uint8_t kind = static_cast<std::uint8_t>(n.kind);
        if (!detail::validNodeKindCode(kind)) {
            return Res::failure("bakeToArena: FLOW_NODE " + std::to_string(i) +
                                " has unknown kind code " +
                                std::to_string(static_cast<unsigned>(kind)));
        }
        // FLOW_NODE <-> TIN alignment (header [G] 6, Fix-R14): same index,
        // seam-aware position match, elevation within f32 rounding tolerance.
        const tin::TinVertex& tv = tin.vertices[i];
        const double posDist = n.pos.distanceTo(tv.pos);
        if (!(posDist <= detail::kFlowNodePosTol)) {
            return Res::failure(
                "bakeToArena: FLOW_NODE " + std::to_string(i) +
                " pos mismatch vs TIN vertex " + std::to_string(i) +
                ": seam-aware distance " + std::to_string(posDist) + " > " +
                std::to_string(detail::kFlowNodePosTol));
        }
        const double elevDiff = std::abs(static_cast<double>(n.elevation) -
                                         static_cast<double>(tv.baseElevation));
        if (!(elevDiff <= static_cast<double>(detail::kFlowNodeElevTol))) {
            return Res::failure(
                "bakeToArena: FLOW_NODE " + std::to_string(i) +
                " elevation mismatch vs TIN vertex " + std::to_string(i) +
                ": |diff| " + std::to_string(elevDiff) + " > " +
                std::to_string(static_cast<double>(detail::kFlowNodeElevTol)));
        }
        FlowNodeRecord rec;
        rec.id = n.id;
        rec.lon = n.pos.lon;
        rec.lat = n.pos.lat;
        rec.elevation = n.elevation;
        rec.accumulation = n.accumulation;
        rec.kind = kind;
        arena.flowNodes.push_back(rec);
    }

    // --- FLOW_EDGE (Q2 connect_id/medium_type, B3) -------------------------
    {
        const std::size_t nodeCount = arena.flowNodes.size();
        for (std::size_t i = 0; i < flow.edges.size(); ++i) {
            const tin::FlowEdge& e = flow.edges[i];
            const std::string what = "FLOW_EDGE " + std::to_string(i);
            if (static_cast<std::size_t>(e.from) >= nodeCount ||
                static_cast<std::size_t>(e.to) >= nodeCount) {
                return Res::failure("bakeToArena: " + what +
                                    " endpoint out of range (from=" +
                                    std::to_string(e.from) + ", to=" +
                                    std::to_string(e.to) + ", nodes=" +
                                    std::to_string(nodeCount) + ")");
            }
            if (e.from == e.to) {
                return Res::failure("bakeToArena: " + what + " is a self-loop on node " +
                                    std::to_string(e.from));
            }
            if (!std::isfinite(e.length) || !std::isfinite(e.slope)) {
                return Res::failure("bakeToArena: " + what +
                                    " has non-finite length/slope");
            }
            const std::uint8_t kind = static_cast<std::uint8_t>(e.kind);
            if (kind == static_cast<std::uint8_t>(core::FlowEdgeKind::Surface)) {
                if (e.connect_id != 0 || e.medium_type != 0) {
                    return Res::failure(
                        "bakeToArena: " + what +
                        " surface edge must have connect_id 0 and medium_type 0 (got "
                        "connect_id=" +
                        std::to_string(e.connect_id) + ", medium_type=" +
                        std::to_string(static_cast<unsigned>(e.medium_type)) + ")");
                }
            } else if (kind ==
                       static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean)) {
                if (e.connect_id == 0) {
                    return Res::failure("bakeToArena: " + what +
                                        " Subterranean edge has connect_id 0 (B3)");
                }
                if (e.medium_type != 1 && e.medium_type != 2) {
                    return Res::failure(
                        "bakeToArena: " + what + " Subterranean edge has invalid "
                        "medium_type " +
                        std::to_string(static_cast<unsigned>(e.medium_type)) +
                        " (expected 1 or 2; B3)");
                }
            } else {
                return Res::failure("bakeToArena: " + what +
                                    " has unknown kind code " +
                                    std::to_string(static_cast<unsigned>(kind)));
            }
            FlowEdgeRecord rec;
            rec.from = e.from;
            rec.to = e.to;
            rec.kind = kind;
            rec.length = e.length;
            rec.slope = e.slope;
            rec.connect_id = e.connect_id;  // Q2: u64 flecs CONNECTS entity id
            rec.medium_type = e.medium_type;
            rec.polylineOffset = 0;  // [G] FlowEdge carries no geometry in W11
            rec.polylineLen = 0;
            arena.flowEdges.push_back(rec);
        }
    }

    // --- RIVER_REACH + shared POLYLINE_POINT ------------------------------
    {
        const std::size_t nodeCount = arena.flowNodes.size();
        for (std::size_t i = 0; i < in.rivers.size(); ++i) {
            const RiverReachInput& r = in.rivers[i];
            const std::string what = "RIVER_REACH " + std::to_string(i);
            if (static_cast<std::size_t>(r.upstream) >= nodeCount ||
                static_cast<std::size_t>(r.downstream) >= nodeCount) {
                return Res::failure("bakeToArena: " + what +
                                    " endpoint out of range (upstream=" +
                                    std::to_string(r.upstream) + ", downstream=" +
                                    std::to_string(r.downstream) + ", nodes=" +
                                    std::to_string(nodeCount) + ")");
            }
            if (r.kind != static_cast<std::uint8_t>(core::FlowEdgeKind::Surface) &&
                r.kind != static_cast<std::uint8_t>(core::FlowEdgeKind::Subterranean)) {
                return Res::failure("bakeToArena: " + what + " has unknown kind code " +
                                    std::to_string(static_cast<unsigned>(r.kind)));
            }
            auto appended = detail::appendPolyline(arena, r.polyline, what);
            if (!appended.ok()) return Res::failure("bakeToArena: " + appended.error());
            RiverReachRecord rec;
            rec.upstream = r.upstream;
            rec.downstream = r.downstream;
            rec.polylineOffset = appended.value().first;
            rec.polylineLen = appended.value().second;
            rec.strahler = r.strahler;
            rec.kind = r.kind;
            arena.riverReaches.push_back(rec);
        }
    }

    // --- EROSION_POINT ----------------------------------------------------
    for (std::size_t i = 0; i < in.erosionPoints.size(); ++i) {
        const ErosionPoint& p = in.erosionPoints[i];
        if (!std::isfinite(p.pos.lon) || !std::isfinite(p.pos.lat) ||
            !std::isfinite(p.deltaZ)) {
            return Res::failure("bakeToArena: EROSION_POINT " + std::to_string(i) +
                                " has non-finite fields");
        }
        if (!detail::canonicalLon(p.pos.lon)) {
            return Res::failure("bakeToArena: EROSION_POINT " + std::to_string(i) +
                                " lon " + std::to_string(p.pos.lon) +
                                " is not in canonical [0, 2*pi)");
        }
        if (!detail::canonicalLat(p.pos.lat)) {
            return Res::failure("bakeToArena: EROSION_POINT " + std::to_string(i) +
                                " lat " + std::to_string(p.pos.lat) +
                                " is out of [-pi/2, pi/2]");
        }
        ErosionPointRecord rec;
        rec.lon = p.pos.lon;
        rec.lat = p.pos.lat;
        rec.deltaZ = p.deltaZ;
        arena.erosionPoints.push_back(rec);
    }

    // --- NOISE_STACK_HASH (mandatory; version 2; map_id <= 31 + NUL) ------
    {
        const NoiseHashInput& nh = in.noiseHash;
        if (nh.version != kNoiseHashVersion) {
            return Res::failure(
                "bakeToArena: NOISE_STACK_HASH version must be " +
                std::to_string(kNoiseHashVersion) + ", got " +
                std::to_string(nh.version));
        }
        if (nh.map_id.empty()) {
            return Res::failure("bakeToArena: NOISE_STACK_HASH map_id is empty");
        }
        if (nh.map_id.size() > kNoiseMapIdCap - 1) {
            return Res::failure(
                "bakeToArena: NOISE_STACK_HASH map_id length " +
                std::to_string(nh.map_id.size()) + " exceeds 31 bytes");
        }
        if (nh.map_id.find('\0') != std::string::npos) {
            return Res::failure(
                "bakeToArena: NOISE_STACK_HASH map_id contains an embedded NUL");
        }
        NoiseStackHashRecord rec;
        rec.yaml_hash = nh.yaml_hash;
        rec.generator_seed = nh.generator_seed;
        rec.version = nh.version;
        std::memcpy(rec.map_id, nh.map_id.data(), nh.map_id.size());
        rec.map_id[nh.map_id.size()] = '\0';
        arena.noiseHash = rec;
    }

    if (opts.validateResult) {
        core::Result<void> vr = validateArenaInvariants(arena);
        if (!vr.ok()) return Res::failure("bakeToArena: " + vr.error());
    }

    return Res::success(std::move(arena));
}

}  // namespace riftfall::sgm::bake
