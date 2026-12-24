#pragma once

// SGM_Vector_Arena (vector-first SHM, spec v2.0 §4.3 "Схема SHM",
// Stage 11 "Bake -> SGM_Vector_Arena", W11).
//
// HEADER-ONLY / std-only: no flecs, no OS mmap, no yaml, no .cpp. Everything
// is inline so the offline GLOB build can compile this header in a TU without
// the flecs include path (N03). The pre-existing Stage 1
// include/riftfall/sgm/shm_vector_writer.hpp is the OLD continent arena and is
// deliberately NOT touched or reused; this is a separate vector-first module
// under include/riftfall/sgm/bake/.
//
// ---------------------------------------------------------------------------
// Decisions [G] (documented; spec uses prose/erDiagram wording)
// ---------------------------------------------------------------------------
//
// 1. In-memory records vs wire format. The structs below are in-memory SoA
//    rows (fixed-width fields, spec §4.3 + owner Q2). Serialization is an
//    EXPLICIT little-endian, field-by-field encoder — never a raw memcpy of a
//    struct (padding/endianness/ABI are not portable or canonical). Float
//    (f32) and double (f64) are written as IEEE-754 bit patterns in LE.
//
// 2. Wire layout: packed sequential, no alignment/padding. All integers are
//    little-endian (LE).
//
//    Header (24 bytes):
//      offset 0  : char magic[8] = "RFVSGMA2"
//      offset 8  : uint32 version = 2
//      offset 12 : uint8 tin_storage (0 = Sparse, 1 = Full)
//      offset 13 : uint8 flags (bit 0 = has_noise_hash; bits 1..7 must be 0)
//      offset 14 : uint16 reserved (must be 0)
//      offset 16 : uint32 section_count = 10
//      offset 20 : uint32 tin_vertex_total (B7 density denominator; see [G] 6)
//
//    Section table: 10 descriptors x 24 bytes (240 bytes), fixed canonical
//    section order below, each descriptor { uint64 offset; uint64 byteLength;
//    uint64 count; }. Offsets are byte offsets from the start of the buffer.
//    Header + table = 264 bytes (kArenaTableEnd).
//
//    Section order (index / name / record size in bytes):
//      0  PLATE            32
//      1  PLATE_BOUNDARY   17
//      2  TIN_VERTEX       29
//      3  TIN_FACE         12
//      4  FLOW_NODE        29
//      5  FLOW_EDGE        34
//      6  RIVER_REACH      21
//      7  POLYLINE_POINT   16
//      8  EROSION_POINT    20
//      9  NOISE_STACK_HASH 52 (count 0 or 1; optional in wire, mandatory in
//                               validateArenaInvariants / verifyNoiseHash)
//
//    Section payloads follow the table immediately and contiguously in the
//    fixed order above (section i starts where section i-1 ends; no padding,
//    no gaps). The buffer ends exactly after NOISE_STACK_HASH. count must
//    equal byteLength / recordSize. decode() rejects any non-canonical layout
//    (bad magic/version/flags/reserved/section_count, truncated buffer,
//    out-of-range offsets/lengths/counts, non-contiguous sections, trailing
//    bytes).
//
// 3. Record wire field order (all LE, packed):
//      PLATE:            id u32, seedLon f64, seedLat f64, motionX f32,
//                        motionY f32, baseElev f32
//      PLATE_BOUNDARY:   plateA u32, plateB u32, polylineOffset u32,
//                        polylineLen u32, convergence u8
//      TIN_VERTEX:       id u32, lon f64, lat f64, elevation f32,
//                        erosionDelta f32, kind u8
//      TIN_FACE:         v0 u32, v1 u32, v2 u32
//      FLOW_NODE:        id u32, lon f64, lat f64, elevation f32,
//                        accumulation f32, kind u8
//      FLOW_EDGE:        from u32, to u32, kind u8, length f32, slope f32,
//                        connect_id u64, medium_type u8, polylineOffset u32,
//                        polylineLen u32
//      RIVER_REACH:      upstream u32, downstream u32, polylineOffset u32,
//                        polylineLen u32, strahler i32, kind u8
//      POLYLINE_POINT:   lon f64, lat f64
//      EROSION_POINT:    lon f64, lat f64, deltaZ f32
//      NOISE_STACK_HASH: yaml_hash u64, generator_seed u64, version u32,
//                        map_id char[32]
//
// 4. Owned Q2 schema adjustments vs spec §4.3 erDiagram:
//      - FLOW_EDGE has NO flecs entity field. It carries connect_id u64
//        (flecs CONNECTS entity id, owner Q2) + medium_type u8 (0 surface,
//        1 subterranean, 2 portal) + polylineOffset/polylineLen (shared
//        POLYLINE_POINT section; 0/0 when there is no geometry).
//      - PLATE_BOUNDARY keeps every component from PlateMap.boundaries (size
//        may exceed unique plate pairs: a near-antipodal pair owns two arcs).
//        plateA < plateB; convergence is the W10 uint8 code
//        (0 Divergent, 1 Convergent, 2 Transform).
//      - TIN_VERTEX carries erosionDelta because W8 TinVertex has no such
//        field; AotBake passes a parallel erosionDeltaByVertex vector.
//      - NOISE_STACK_HASH.version == 2 (mandatory).
//
// 5. NOISE_STACK_HASH / map_id [G]: map_id is a non-empty byte string of at
//    most 31 bytes, NUL-terminated and zero-padded to 32 bytes. The wire
//    section always stores all 32 bytes verbatim. validateArenaInvariants
//    requires: present, version == 2, map_id[0] != '\0', a NUL within the 32
//    bytes, and all bytes after the first NUL equal to 0 (canonical padding).
//
// 6. B7 density and tin_vertex_total [G]. Appendix B7 says
//    count(erosionDelta != 0) < 0.1 * |TIN_VERTEX|. In Sparse mode the arena
//    stores only exception vertices, so the total source vertex count would
//    be lost; the header therefore carries tin_vertex_total (source TIN
//    vertex count). Full mode stores all vertices and requires
//    tinVertexTotal == tinVertices.size(). The density rule is enforced
//    STRICTLY for BOTH storage modes: nonzero erosionDelta count * 10 <
//    tin_vertex_total (integer form of count < 0.1 * total), checked by
//    bakeToArena and validateArenaInvariants. A TIN with >= 10% damaged
//    vertices fails bake instead of silently producing a dense sparse arena.
//
// 7. POLYLINE_POINT shared section [G]: append-only buffer shared by
//    PLATE_BOUNDARY, RIVER_REACH and (optional, future) FLOW_EDGE polylines.
//    offsets are element indices (not bytes) into polylinePoints; len is the
//    point count. Slices need not be non-overlapping (only bounds/len>=2/
//    continuity are checked); bakeToArena appends boundary slices first, then
//    river slices, in input order. Points are stored verbatim on the universal
//    cover: lon may be outside [0, 2*pi) (seam-crossing lifts), lat must be in
//    [-pi/2, pi/2]. B6: consecutive |dlon| < pi. Point 0 is not required by
//    the validator to be canonical (W10 boundaries already emit point 0 in
//    [0, 2*pi)).
//
// 8. Coordinates (B5). bakeToArena / validateArenaInvariants require
//    canonical lon in [0, 2*pi) and lat in [-pi/2, pi/2] for PLATE seeds,
//    TIN_VERTEX, FLOW_NODE and EROSION_POINT. bakeToArena never silently
//    wraps: out-of-range input is a failure. Polyline points are exempt from
//    the lon range (universal cover) but lat/range/finiteness still apply.
//
// 9. Kinds: TIN_VERTEX.kind and FLOW_NODE.kind are core::NodeKind codes
//    0..4 (Regular, Ponor, Spring, Confluence, Ocean); FLOW_EDGE.kind is
//    core::FlowEdgeKind (0 Surface, 1 Subterranean); RIVER_REACH.kind uses
//    FlowEdgeKind codes 0/1 [G]; PLATE_BOUNDARY.convergence uses W10
//    Convergence codes 0..2.
//
// 10. decode() is STRUCTURAL only: it validates the canonical wire layout
//    above and returns Result<VectorArena>. Domain invariants (B3/B5/B6/B7/
//    B8/B18, referential integrity, map_id padding) are checked by
//    validateArenaInvariants() in bake.hpp. decode(encode(a)) == a for any
//    structurally encodable arena.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/core/result.hpp"

namespace riftfall::sgm::bake {

// ---------------------------------------------------------------------------
// Enums / constants
// ---------------------------------------------------------------------------

enum class TinStorage : std::uint8_t {
    Sparse = 0,  // Q4 default: TIN_VERTEX = exceptions only, TIN_FACE empty
    Full = 1     // Q4 fallback: all TIN_VERTEX + all TIN_FACE
};

inline constexpr std::uint8_t kTinStorageSparse = 0;
inline constexpr std::uint8_t kTinStorageFull = 1;

inline constexpr char kArenaMagic[8] = {'R', 'F', 'V', 'S', 'G', 'M', 'A', '2'};
inline constexpr std::size_t kArenaMagicBytes = 8;
inline constexpr std::uint32_t kArenaVersion = 2;
inline constexpr std::size_t kSectionCount = 10;

inline constexpr std::size_t kArenaHeaderBytes = 24;
inline constexpr std::size_t kArenaSectionDescBytes = 24;
inline constexpr std::size_t kArenaTableEnd =
    kArenaHeaderBytes + kSectionCount * kArenaSectionDescBytes;  // 264

inline constexpr std::uint8_t kFlagHasNoiseHash = 0x01;
inline constexpr std::size_t kNoiseMapIdCap = 32;

inline constexpr std::uint32_t kNoiseHashVersion = 2;

// Section indices in canonical wire order.
enum class SectionIndex : std::uint32_t {
    Plate = 0,
    PlateBoundary = 1,
    TinVertex = 2,
    TinFace = 3,
    FlowNode = 4,
    FlowEdge = 5,
    RiverReach = 6,
    PolylinePoint = 7,
    ErosionPoint = 8,
    NoiseStackHash = 9
};

inline constexpr std::size_t kPlateRecordBytes = 32;
inline constexpr std::size_t kPlateBoundaryRecordBytes = 17;
inline constexpr std::size_t kTinVertexRecordBytes = 29;
inline constexpr std::size_t kTinFaceRecordBytes = 12;
inline constexpr std::size_t kFlowNodeRecordBytes = 29;
inline constexpr std::size_t kFlowEdgeRecordBytes = 34;
inline constexpr std::size_t kRiverReachRecordBytes = 21;
inline constexpr std::size_t kPolylinePointRecordBytes = 16;
inline constexpr std::size_t kErosionPointRecordBytes = 20;
inline constexpr std::size_t kNoiseStackHashRecordBytes = 52;

// Record size by SectionIndex value.
inline constexpr std::size_t kSectionRecordBytes[kSectionCount] = {
    kPlateRecordBytes,        kPlateBoundaryRecordBytes, kTinVertexRecordBytes,
    kTinFaceRecordBytes,      kFlowNodeRecordBytes,      kFlowEdgeRecordBytes,
    kRiverReachRecordBytes,   kPolylinePointRecordBytes, kErosionPointRecordBytes,
    kNoiseStackHashRecordBytes};

inline constexpr const char* kSectionNames[kSectionCount] = {
    "PLATE",       "PLATE_BOUNDARY", "TIN_VERTEX",    "TIN_FACE",    "FLOW_NODE",
    "FLOW_EDGE",   "RIVER_REACH",    "POLYLINE_POINT", "EROSION_POINT", "NOISE_STACK_HASH"};

// ---------------------------------------------------------------------------
// In-memory SoA records (spec §4.3 + Q2/Q4)
// ---------------------------------------------------------------------------

// SHM PLATE.
struct PlateRecord {
    std::uint32_t id = 0;
    double seedLon = 0.0;
    double seedLat = 0.0;
    float motionX = 0.0f;
    float motionY = 0.0f;
    float baseElev = 0.0f;
    bool operator==(const PlateRecord&) const = default;
};

// SHM PLATE_BOUNDARY. polylineOffset/polylineLen are indices into the shared
// POLYLINE_POINT section (per boundary component).
struct PlateBoundaryRecord {
    std::uint32_t plateA = 0;
    std::uint32_t plateB = 0;
    std::uint32_t polylineOffset = 0;
    std::uint32_t polylineLen = 0;
    std::uint8_t convergence = 0;
    bool operator==(const PlateBoundaryRecord&) const = default;
};

// SHM TIN_VERTEX (Sparse: exception vertices only; Full: all vertices).
struct TinVertexRecord {
    std::uint32_t id = 0;
    double lon = 0.0;
    double lat = 0.0;
    float elevation = 0.0f;
    float erosionDelta = 0.0f;
    std::uint8_t kind = 0;
    bool operator==(const TinVertexRecord&) const = default;
};

// SHM TIN_FACE (Full mode only; Q4).
struct TinFaceRecord {
    std::uint32_t v0 = 0;
    std::uint32_t v1 = 0;
    std::uint32_t v2 = 0;
    bool operator==(const TinFaceRecord&) const = default;
};

// SHM FLOW_NODE.
struct FlowNodeRecord {
    std::uint32_t id = 0;
    double lon = 0.0;
    double lat = 0.0;
    float elevation = 0.0f;
    float accumulation = 0.0f;
    std::uint8_t kind = 0;
    bool operator==(const FlowNodeRecord&) const = default;
};

// SHM FLOW_EDGE (Q2: no flecs entity; connect_id u64 + medium_type u8;
// polyline ref into the shared POLYLINE_POINT section, 0/0 when absent).
struct FlowEdgeRecord {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    std::uint8_t kind = 0;
    float length = 0.0f;
    float slope = 0.0f;
    std::uint64_t connect_id = 0;
    std::uint8_t medium_type = 0;
    std::uint32_t polylineOffset = 0;
    std::uint32_t polylineLen = 0;
    bool operator==(const FlowEdgeRecord&) const = default;
};

// SHM RIVER_REACH.
struct RiverReachRecord {
    std::uint32_t upstream = 0;
    std::uint32_t downstream = 0;
    std::uint32_t polylineOffset = 0;
    std::uint32_t polylineLen = 0;
    std::int32_t strahler = 0;
    std::uint8_t kind = 0;
    bool operator==(const RiverReachRecord&) const = default;
};

// SHM POLYLINE_POINT (shared section).
struct PolylinePointRecord {
    double lon = 0.0;
    double lat = 0.0;
    bool operator==(const PolylinePointRecord&) const = default;
};

// SHM EROSION_POINT.
struct ErosionPointRecord {
    double lon = 0.0;
    double lat = 0.0;
    float deltaZ = 0.0f;
    bool operator==(const ErosionPointRecord&) const = default;
};

// SHM NOISE_STACK_HASH (mandatory semantically; version == 2).
struct NoiseStackHashRecord {
    std::uint64_t yaml_hash = 0;
    std::uint64_t generator_seed = 0;
    std::uint32_t version = 0;
    char map_id[32] = {};
    bool operator==(const NoiseStackHashRecord&) const = default;
};

// All arena sections in canonical SoA form.
struct VectorArena {
    std::uint8_t tin_storage = kTinStorageSparse;  // TinStorage raw code
    std::uint32_t tinVertexTotal = 0;              // source TIN vertex count (B7)
    std::vector<PlateRecord> plates;
    std::vector<PlateBoundaryRecord> plateBoundaries;
    std::vector<TinVertexRecord> tinVertices;
    std::vector<TinFaceRecord> tinFaces;
    std::vector<FlowNodeRecord> flowNodes;
    std::vector<FlowEdgeRecord> flowEdges;
    std::vector<RiverReachRecord> riverReaches;
    std::vector<PolylinePointRecord> polylinePoints;
    std::vector<ErosionPointRecord> erosionPoints;
    std::optional<NoiseStackHashRecord> noiseHash;
    bool operator==(const VectorArena&) const = default;
};

// Extract the NUL-terminated map_id text (up to and excluding the first NUL,
// bounded by 32 bytes). For malformed records without a NUL it returns all 32
// bytes.
inline std::string noiseMapIdString(const NoiseStackHashRecord& rec) {
    std::size_t n = 0;
    while (n < kNoiseMapIdCap && rec.map_id[n] != '\0') ++n;
    return std::string(rec.map_id, n);
}

// ---------------------------------------------------------------------------
// Little-endian wire primitives
// ---------------------------------------------------------------------------

namespace detail {

inline void putU8(std::vector<std::uint8_t>& out, std::uint8_t v) {
    out.push_back(v);
}

inline void putU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

inline void putU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
}

inline void putU64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFu));
    }
}

inline void putF32(std::vector<std::uint8_t>& out, float v) {
    static_assert(sizeof(float) == 4, "IEEE-754 binary32 required");
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    putU32(out, bits);
}

inline void putF64(std::vector<std::uint8_t>& out, double v) {
    static_assert(sizeof(double) == 8, "IEEE-754 binary64 required");
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, 8);
    putU64(out, bits);
}

inline void putBytes(std::vector<std::uint8_t>& out, const char* src, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(static_cast<std::uint8_t>(src[i]));
    }
}

inline void setU16(std::vector<std::uint8_t>& out, std::size_t pos, std::uint16_t v) {
    out[pos] = static_cast<std::uint8_t>(v & 0xFFu);
    out[pos + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

inline void setU32(std::vector<std::uint8_t>& out, std::size_t pos, std::uint32_t v) {
    out[pos] = static_cast<std::uint8_t>(v & 0xFFu);
    out[pos + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    out[pos + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    out[pos + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void setU64(std::vector<std::uint8_t>& out, std::size_t pos, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out[pos + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
    }
}

// Record encoders (explicit field order, see header [G] 3).
inline void encodePlate(std::vector<std::uint8_t>& out, const PlateRecord& r) {
    putU32(out, r.id);
    putF64(out, r.seedLon);
    putF64(out, r.seedLat);
    putF32(out, r.motionX);
    putF32(out, r.motionY);
    putF32(out, r.baseElev);
}

inline void encodePlateBoundary(std::vector<std::uint8_t>& out,
                                const PlateBoundaryRecord& r) {
    putU32(out, r.plateA);
    putU32(out, r.plateB);
    putU32(out, r.polylineOffset);
    putU32(out, r.polylineLen);
    putU8(out, r.convergence);
}

inline void encodeTinVertex(std::vector<std::uint8_t>& out, const TinVertexRecord& r) {
    putU32(out, r.id);
    putF64(out, r.lon);
    putF64(out, r.lat);
    putF32(out, r.elevation);
    putF32(out, r.erosionDelta);
    putU8(out, r.kind);
}

inline void encodeTinFace(std::vector<std::uint8_t>& out, const TinFaceRecord& r) {
    putU32(out, r.v0);
    putU32(out, r.v1);
    putU32(out, r.v2);
}

inline void encodeFlowNode(std::vector<std::uint8_t>& out, const FlowNodeRecord& r) {
    putU32(out, r.id);
    putF64(out, r.lon);
    putF64(out, r.lat);
    putF32(out, r.elevation);
    putF32(out, r.accumulation);
    putU8(out, r.kind);
}

inline void encodeFlowEdge(std::vector<std::uint8_t>& out, const FlowEdgeRecord& r) {
    putU32(out, r.from);
    putU32(out, r.to);
    putU8(out, r.kind);
    putF32(out, r.length);
    putF32(out, r.slope);
    putU64(out, r.connect_id);
    putU8(out, r.medium_type);
    putU32(out, r.polylineOffset);
    putU32(out, r.polylineLen);
}

inline void encodeRiverReach(std::vector<std::uint8_t>& out, const RiverReachRecord& r) {
    putU32(out, r.upstream);
    putU32(out, r.downstream);
    putU32(out, r.polylineOffset);
    putU32(out, r.polylineLen);
    putU32(out, static_cast<std::uint32_t>(r.strahler));
    putU8(out, r.kind);
}

inline void encodePolylinePoint(std::vector<std::uint8_t>& out,
                                const PolylinePointRecord& r) {
    putF64(out, r.lon);
    putF64(out, r.lat);
}

inline void encodeErosionPoint(std::vector<std::uint8_t>& out,
                               const ErosionPointRecord& r) {
    putF64(out, r.lon);
    putF64(out, r.lat);
    putF32(out, r.deltaZ);
}

inline void encodeNoiseHash(std::vector<std::uint8_t>& out,
                            const NoiseStackHashRecord& r) {
    putU64(out, r.yaml_hash);
    putU64(out, r.generator_seed);
    putU32(out, r.version);
    putBytes(out, r.map_id, kNoiseMapIdCap);
}

// Bounds-checked little-endian reader.
struct Reader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;

    bool u8(std::uint8_t& out) {
        if (pos + 1 > size) return false;
        out = data[pos++];
        return true;
    }

    bool u16(std::uint16_t& out) {
        if (pos + 2 > size) return false;
        out = static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[pos]) |
                                         (static_cast<std::uint16_t>(data[pos + 1]) << 8));
        pos += 2;
        return true;
    }

    bool u32(std::uint32_t& out) {
        if (pos + 4 > size) return false;
        out = static_cast<std::uint32_t>(data[pos]) |
              (static_cast<std::uint32_t>(data[pos + 1]) << 8) |
              (static_cast<std::uint32_t>(data[pos + 2]) << 16) |
              (static_cast<std::uint32_t>(data[pos + 3]) << 24);
        pos += 4;
        return true;
    }

    bool u64(std::uint64_t& out) {
        if (pos + 8 > size) return false;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<std::uint64_t>(data[pos + static_cast<std::size_t>(i)])
                 << (i * 8);
        }
        pos += 8;
        out = v;
        return true;
    }

    bool f32(float& out) {
        std::uint32_t bits = 0;
        if (!u32(bits)) return false;
        std::memcpy(&out, &bits, 4);
        return true;
    }

    bool f64(double& out) {
        std::uint64_t bits = 0;
        if (!u64(bits)) return false;
        std::memcpy(&out, &bits, 8);
        return true;
    }

    bool bytes(char* dst, std::size_t n) {
        if (n > size - pos) return false;
        std::memcpy(dst, data + pos, n);
        pos += n;
        return true;
    }
};

inline bool decodePlate(Reader& r, PlateRecord& out) {
    return r.u32(out.id) && r.f64(out.seedLon) && r.f64(out.seedLat) &&
           r.f32(out.motionX) && r.f32(out.motionY) && r.f32(out.baseElev);
}

inline bool decodePlateBoundary(Reader& r, PlateBoundaryRecord& out) {
    return r.u32(out.plateA) && r.u32(out.plateB) && r.u32(out.polylineOffset) &&
           r.u32(out.polylineLen) && r.u8(out.convergence);
}

inline bool decodeTinVertex(Reader& r, TinVertexRecord& out) {
    return r.u32(out.id) && r.f64(out.lon) && r.f64(out.lat) && r.f32(out.elevation) &&
           r.f32(out.erosionDelta) && r.u8(out.kind);
}

inline bool decodeTinFace(Reader& r, TinFaceRecord& out) {
    return r.u32(out.v0) && r.u32(out.v1) && r.u32(out.v2);
}

inline bool decodeFlowNode(Reader& r, FlowNodeRecord& out) {
    return r.u32(out.id) && r.f64(out.lon) && r.f64(out.lat) && r.f32(out.elevation) &&
           r.f32(out.accumulation) && r.u8(out.kind);
}

inline bool decodeFlowEdge(Reader& r, FlowEdgeRecord& out) {
    return r.u32(out.from) && r.u32(out.to) && r.u8(out.kind) && r.f32(out.length) &&
           r.f32(out.slope) && r.u64(out.connect_id) && r.u8(out.medium_type) &&
           r.u32(out.polylineOffset) && r.u32(out.polylineLen);
}

inline bool decodeRiverReach(Reader& r, RiverReachRecord& out) {
    std::uint32_t rawStrahler = 0;
    if (!(r.u32(out.upstream) && r.u32(out.downstream) && r.u32(out.polylineOffset) &&
          r.u32(out.polylineLen) && r.u32(rawStrahler) && r.u8(out.kind))) {
        return false;
    }
    out.strahler = static_cast<std::int32_t>(rawStrahler);
    return true;
}

inline bool decodePolylinePoint(Reader& r, PolylinePointRecord& out) {
    return r.f64(out.lon) && r.f64(out.lat);
}

inline bool decodeErosionPoint(Reader& r, ErosionPointRecord& out) {
    return r.f64(out.lon) && r.f64(out.lat) && r.f32(out.deltaZ);
}

inline bool decodeNoiseHash(Reader& r, NoiseStackHashRecord& out) {
    return r.u64(out.yaml_hash) && r.u64(out.generator_seed) && r.u32(out.version) &&
           r.bytes(out.map_id, kNoiseMapIdCap);
}

}  // namespace detail

// ---------------------------------------------------------------------------
// Canonical little-endian encode
// ---------------------------------------------------------------------------

// Encode an arena into the canonical wire format documented in [G] 1-3.
// Deterministic: encode(a) is byte-identical for equal arenas; sections are
// emitted in the fixed canonical order with explicit LE fields.
inline std::vector<std::uint8_t> encode(const VectorArena& arena) {
    using namespace detail;
    const std::uint64_t counts[kSectionCount] = {
        static_cast<std::uint64_t>(arena.plates.size()),
        static_cast<std::uint64_t>(arena.plateBoundaries.size()),
        static_cast<std::uint64_t>(arena.tinVertices.size()),
        static_cast<std::uint64_t>(arena.tinFaces.size()),
        static_cast<std::uint64_t>(arena.flowNodes.size()),
        static_cast<std::uint64_t>(arena.flowEdges.size()),
        static_cast<std::uint64_t>(arena.riverReaches.size()),
        static_cast<std::uint64_t>(arena.polylinePoints.size()),
        static_cast<std::uint64_t>(arena.erosionPoints.size()),
        static_cast<std::uint64_t>(arena.noiseHash.has_value() ? 1u : 0u)};

    std::uint64_t offsets[kSectionCount] = {};
    std::uint64_t lengths[kSectionCount] = {};
    for (std::size_t i = 0; i < kSectionCount; ++i) {
        lengths[i] = counts[i] * static_cast<std::uint64_t>(kSectionRecordBytes[i]);
    }

    std::vector<std::uint8_t> out;
    out.reserve(kArenaTableEnd);
    out.resize(kArenaTableEnd, 0u);

    auto beginSection = [&](std::size_t i) {
        offsets[i] = static_cast<std::uint64_t>(out.size());
    };

    beginSection(static_cast<std::size_t>(SectionIndex::Plate));
    for (const PlateRecord& r : arena.plates) encodePlate(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::PlateBoundary));
    for (const PlateBoundaryRecord& r : arena.plateBoundaries) encodePlateBoundary(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::TinVertex));
    for (const TinVertexRecord& r : arena.tinVertices) encodeTinVertex(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::TinFace));
    for (const TinFaceRecord& r : arena.tinFaces) encodeTinFace(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::FlowNode));
    for (const FlowNodeRecord& r : arena.flowNodes) encodeFlowNode(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::FlowEdge));
    for (const FlowEdgeRecord& r : arena.flowEdges) encodeFlowEdge(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::RiverReach));
    for (const RiverReachRecord& r : arena.riverReaches) encodeRiverReach(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::PolylinePoint));
    for (const PolylinePointRecord& r : arena.polylinePoints) encodePolylinePoint(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::ErosionPoint));
    for (const ErosionPointRecord& r : arena.erosionPoints) encodeErosionPoint(out, r);

    beginSection(static_cast<std::size_t>(SectionIndex::NoiseStackHash));
    if (arena.noiseHash.has_value()) encodeNoiseHash(out, arena.noiseHash.value());

    // Patch header.
    for (std::size_t i = 0; i < kArenaMagicBytes; ++i) {
        out[i] = static_cast<std::uint8_t>(kArenaMagic[i]);
    }
    setU32(out, 8, kArenaVersion);
    out[12] = arena.tin_storage;
    out[13] = arena.noiseHash.has_value() ? kFlagHasNoiseHash : 0u;
    setU16(out, 14, 0u);
    setU32(out, 16, static_cast<std::uint32_t>(kSectionCount));
    setU32(out, 20, arena.tinVertexTotal);

    // Patch section table.
    for (std::size_t i = 0; i < kSectionCount; ++i) {
        const std::size_t base = kArenaHeaderBytes + i * kArenaSectionDescBytes;
        setU64(out, base, offsets[i]);
        setU64(out, base + 8, lengths[i]);
        setU64(out, base + 16, counts[i]);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Structural decode (canonical wire layout validation)
// ---------------------------------------------------------------------------

// Decode a canonical wire buffer. See [G] 2 and 10 for what is checked here
// (magic/version/flags/reserved/section_count, buffer bounds, truncation,
// section contiguity, record-size divisibility, count consistency, trailing
// bytes, NOISE_STACK_HASH flag/count consistency).
inline core::Result<VectorArena> decode(const std::vector<std::uint8_t>& bytes) {
    using namespace detail;
    if (bytes.size() < kArenaTableEnd) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: truncated header/table: need at least " +
            std::to_string(kArenaTableEnd) + " bytes, got " +
            std::to_string(bytes.size()));
    }

    Reader r{bytes.data(), bytes.size(), 0};
    char magic[kArenaMagicBytes] = {};
    if (!r.bytes(magic, kArenaMagicBytes)) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: truncated magic");
    }
    if (std::memcmp(magic, kArenaMagic, kArenaMagicBytes) != 0) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: bad magic: expected 'RFVSGMA2'");
    }

    std::uint32_t version = 0;
    std::uint8_t tinStorage = 0;
    std::uint8_t flags = 0;
    std::uint16_t reserved = 0;
    std::uint32_t sectionCount = 0;
    std::uint32_t tinVertexTotal = 0;
    if (!(r.u32(version) && r.u8(tinStorage) && r.u8(flags) && r.u16(reserved) &&
          r.u32(sectionCount) && r.u32(tinVertexTotal))) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: truncated header");
    }
    if (version != kArenaVersion) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: unsupported version: expected " +
            std::to_string(kArenaVersion) + ", got " + std::to_string(version));
    }
    if (tinStorage != kTinStorageSparse && tinStorage != kTinStorageFull) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: invalid tin_storage code " +
            std::to_string(static_cast<unsigned>(tinStorage)) + " (expected 0 or 1)");
    }
    if ((flags & static_cast<std::uint8_t>(~kFlagHasNoiseHash)) != 0u) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: unknown flags 0x" +
            std::to_string(static_cast<unsigned>(flags)) +
            " (only bit 0 has_noise_hash is defined)");
    }
    if (reserved != 0) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: reserved header field must be 0, got " +
            std::to_string(reserved));
    }
    if (sectionCount != static_cast<std::uint32_t>(kSectionCount)) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: section count mismatch: expected " +
            std::to_string(kSectionCount) + ", got " + std::to_string(sectionCount));
    }

    std::uint64_t offsets[kSectionCount] = {};
    std::uint64_t lengths[kSectionCount] = {};
    std::uint64_t counts[kSectionCount] = {};
    std::uint64_t expectedOffset = static_cast<std::uint64_t>(kArenaTableEnd);
    const std::uint64_t totalSize = static_cast<std::uint64_t>(bytes.size());
    const bool hasHashFlag = (flags & kFlagHasNoiseHash) != 0u;

    for (std::size_t i = 0; i < kSectionCount; ++i) {
        const std::string name = kSectionNames[i];
        if (!(r.u64(offsets[i]) && r.u64(lengths[i]) && r.u64(counts[i]))) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: truncated section table at section " + name);
        }
        if (offsets[i] > totalSize) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: section " + name + " offset " +
                std::to_string(offsets[i]) + " is beyond buffer size " +
                std::to_string(totalSize));
        }
        if (lengths[i] > totalSize - offsets[i]) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: section " + name + " byte length " +
                std::to_string(lengths[i]) + " at offset " +
                std::to_string(offsets[i]) + " exceeds buffer size " +
                std::to_string(totalSize));
        }
        if (offsets[i] != expectedOffset) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: section " + name + " offset " +
                std::to_string(offsets[i]) + " is not canonical (expected " +
                std::to_string(expectedOffset) +
                "; sections must be contiguous in fixed order)");
        }
        const std::uint64_t recSize =
            static_cast<std::uint64_t>(kSectionRecordBytes[i]);
        if (lengths[i] % recSize != 0) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: section " + name + " byte length " +
                std::to_string(lengths[i]) + " is not a multiple of record size " +
                std::to_string(recSize));
        }
        const std::uint64_t expectedCount = lengths[i] / recSize;
        if (counts[i] != expectedCount) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: section " + name + " count " +
                std::to_string(counts[i]) + " does not match byte length / record size (expected " +
                std::to_string(expectedCount) + ")");
        }
        if (i == static_cast<std::size_t>(SectionIndex::NoiseStackHash)) {
            if (hasHashFlag) {
                if (counts[i] != 1 || lengths[i] != kNoiseStackHashRecordBytes) {
                    return core::Result<VectorArena>::failure(
                        "shm_layout.decode: NOISE_STACK_HASH present flag is set but section "
                        "count/byte length is invalid (count=" +
                        std::to_string(counts[i]) + ", bytes=" +
                        std::to_string(lengths[i]) + ", expected count=1, bytes=52)");
                }
            } else {
                if (counts[i] != 0 || lengths[i] != 0) {
                    return core::Result<VectorArena>::failure(
                        "shm_layout.decode: NOISE_STACK_HASH present flag is clear but section is "
                        "not empty (count=" +
                        std::to_string(counts[i]) + ", bytes=" +
                        std::to_string(lengths[i]) + ")");
                }
            }
        }
        expectedOffset += lengths[i];
    }
    if (expectedOffset != totalSize) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: trailing bytes: canonical sections end at " +
            std::to_string(expectedOffset) + ", buffer has " +
            std::to_string(totalSize) + " bytes");
    }

    VectorArena arena;
    arena.tin_storage = tinStorage;
    arena.tinVertexTotal = tinVertexTotal;

    auto decodeRecords = [&](std::size_t si, auto&& fn) -> bool {
        Reader sr{bytes.data() + static_cast<std::size_t>(offsets[si]),
                  static_cast<std::size_t>(lengths[si]), 0};
        for (std::uint64_t k = 0; k < counts[si]; ++k) {
            fn(sr);
            if (sr.pos > sr.size) break;  // decoder signalled failure
        }
        return sr.pos == sr.size;
    };

    arena.plates.resize(static_cast<std::size_t>(counts[0]));
    if (!decodeRecords(0, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kPlateRecordBytes;
            if (!decodePlate(sr, arena.plates[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed PLATE section payload");
    }

    arena.plateBoundaries.resize(static_cast<std::size_t>(counts[1]));
    if (!decodeRecords(1, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kPlateBoundaryRecordBytes;
            if (!decodePlateBoundary(sr, arena.plateBoundaries[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed PLATE_BOUNDARY section payload");
    }

    arena.tinVertices.resize(static_cast<std::size_t>(counts[2]));
    if (!decodeRecords(2, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kTinVertexRecordBytes;
            if (!decodeTinVertex(sr, arena.tinVertices[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed TIN_VERTEX section payload");
    }

    arena.tinFaces.resize(static_cast<std::size_t>(counts[3]));
    if (!decodeRecords(3, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kTinFaceRecordBytes;
            if (!decodeTinFace(sr, arena.tinFaces[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed TIN_FACE section payload");
    }

    arena.flowNodes.resize(static_cast<std::size_t>(counts[4]));
    if (!decodeRecords(4, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kFlowNodeRecordBytes;
            if (!decodeFlowNode(sr, arena.flowNodes[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed FLOW_NODE section payload");
    }

    arena.flowEdges.resize(static_cast<std::size_t>(counts[5]));
    if (!decodeRecords(5, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kFlowEdgeRecordBytes;
            if (!decodeFlowEdge(sr, arena.flowEdges[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed FLOW_EDGE section payload");
    }

    arena.riverReaches.resize(static_cast<std::size_t>(counts[6]));
    if (!decodeRecords(6, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kRiverReachRecordBytes;
            if (!decodeRiverReach(sr, arena.riverReaches[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed RIVER_REACH section payload");
    }

    arena.polylinePoints.resize(static_cast<std::size_t>(counts[7]));
    if (!decodeRecords(7, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kPolylinePointRecordBytes;
            if (!decodePolylinePoint(sr, arena.polylinePoints[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed POLYLINE_POINT section payload");
    }

    arena.erosionPoints.resize(static_cast<std::size_t>(counts[8]));
    if (!decodeRecords(8, [&](Reader& sr) {
            const std::size_t idx = sr.pos / kErosionPointRecordBytes;
            if (!decodeErosionPoint(sr, arena.erosionPoints[idx])) sr.pos = sr.size + 1;
        })) {
        return core::Result<VectorArena>::failure(
            "shm_layout.decode: malformed EROSION_POINT section payload");
    }

    if (hasHashFlag) {
        NoiseStackHashRecord rec;
        Reader sr{bytes.data() + static_cast<std::size_t>(offsets[9]),
                  static_cast<std::size_t>(lengths[9]), 0};
        if (!decodeNoiseHash(sr, rec) || sr.pos != sr.size) {
            return core::Result<VectorArena>::failure(
                "shm_layout.decode: malformed NOISE_STACK_HASH section payload");
        }
        arena.noiseHash = rec;
    }

    return core::Result<VectorArena>::success(std::move(arena));
}

}  // namespace riftfall::sgm::bake
