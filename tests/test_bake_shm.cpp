#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W11: SHM bake §4.3 (SGM_Vector_Arena), B3/B5/B6/B7/B8/B18 invariants,
// canonical LE encode/decode, NOISE_STACK_HASH gate.
//
// The direct "flecs.h" include below is REQUIRED: the offline CMake path
// detects flecs suites by scanning the suite source for a flecs include. The
// bake headers themselves (bake/shm_layout.hpp, bake/bake.hpp) are std-only
// and are also checked by the standalone no-flecs compile in the W11 report;
// flecs is used only here to build a real W9 CONNECTS graph.
#include "flecs.h"

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/flow/connect_flow.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace bake = riftfall::sgm::bake;
namespace tin_ns = riftfall::sgm::tin;
namespace flow_ns = riftfall::sgm::flow;
namespace plate_ns = riftfall::sgm::plate;
namespace noise = riftfall::sgm::noise;

using namespace riftfall::sgm::bake;
using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

constexpr std::uint32_t kLatBands = 8;
constexpr std::uint32_t kLonBands = 12;
constexpr std::uint32_t kVertexCount = kLatBands * kLonBands + 2;  // 96 side + 2 polar caps [W24/F9]
constexpr std::uint32_t kFaceCount = 2u * kLatBands * kLonBands;  // 168 side + 24 polar cap fans [W24/F9]
constexpr float kSeaLevel = -0.35f;
constexpr std::uint32_t kSubFrom = 75;     // row 6, high elevation
constexpr std::uint32_t kSubTo = 24;       // row 2, low but not Ocean
constexpr std::uint32_t kPortalFrom = 68;  // row 5
constexpr std::uint32_t kPortalTo = 37;    // row 3
constexpr std::uint64_t kGenSeed = 123456789ULL;

// Build a real W4/W6 compile (minimal one-layer perlin bake stack) so the
// yaml_hash/generator_seed/map_id in tests come from the real compiler, not
// from hard-coded constants. Including plugins/perlin.hpp registers "perlin".
noise::MapConfig makeNoiseConfig(const std::string& mapId, double frequency) {
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = mapId;

    noise::NoiseTypeSpec t;
    t.name = "perlin_base";
    t.plugin = "perlin";
    t.params = noise::ParamValue::map(
        {{"frequency", noise::ParamValue::number(frequency)},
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

struct CompiledHash {
    std::uint64_t yamlHash = 0;
    std::uint64_t genSeed = 0;
    std::string mapId;
};

CompiledHash compileHash(const std::string& mapId, double frequency) {
    const auto plan =
        noise::NoiseStackCompiler::compile(makeNoiseConfig(mapId, frequency), kGenSeed);
    REQUIRE(plan.ok());
    CompiledHash h;
    h.yamlHash = plan.value().yaml_hash;
    h.genSeed = plan.value().generator_seed;
    h.mapId = plan.value().map_id;
    return h;
}

// Synthetic end-to-end scene: W10 plates + W8 TIN + W9 mixed flow graph
// (surface + Subterranean + Portal) + sparse erosion deltas + real noise hash.
struct Scene {
    plate_ns::PlateMap plateMap;
    tin_ns::Tin tin;
    tin_ns::FlowGraph flow;
    std::vector<float> delta;
    std::uint64_t subConnectId = 0;
    std::uint64_t portalConnectId = 0;
    CompiledHash hash;
};

Scene makeScene(const std::string& mapId = "base", double frequency = 2.0) {
    Scene s;

    auto tinRes = tin_ns::buildSyntheticCylinderTin(
        kLatBands, kLonBands, [](const CylCoord& p) {
            return 0.5 * std::sin(p.lat) + 0.1 * std::cos(p.lon);
        });
    REQUIRE(tinRes.ok());
    s.tin = std::move(tinRes.value());
    REQUIRE(s.tin.vertices.size() == kVertexCount);
    REQUIRE(s.tin.faces.size() == kFaceCount);

    // Two kind != Regular exceptions that do not disturb flow routing.
    s.tin.vertices[10].kind = NodeKind::Confluence;
    s.tin.vertices[20].kind = NodeKind::Confluence;

    {
        flow_ns::ConnectGraph conn(s.tin);
        auto sub = conn.addSubterranean(kSubFrom, kSubTo);
        REQUIRE(sub.ok());
        s.subConnectId = static_cast<std::uint64_t>(sub.value().id());
        auto portal = conn.addPortal(kPortalFrom, kPortalTo);
        REQUIRE(portal.ok());
        s.portalConnectId = static_cast<std::uint64_t>(portal.value().id());
        auto flowRes = flow_ns::buildFlowGraph(s.tin, conn, kSeaLevel);
        REQUIRE(flowRes.ok());
        s.flow = std::move(flowRes.value());
    }
    REQUIRE(s.subConnectId != 0);
    REQUIRE(s.portalConnectId != 0);
    REQUIRE(s.subConnectId != s.portalConnectId);

    // Sparse erosion deltas: 2 of 96 vertices (< 10%).
    s.delta.assign(s.tin.vertices.size(), 0.0f);
    s.delta[5] = 0.25f;
    s.delta[51] = -0.125f;

    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = 42;
    pc.boundarySamples = 9;
    auto ptRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(ptRes.ok());
    s.plateMap = ptRes.value().map();
    REQUIRE(s.plateMap.plates.size() == 6);

    s.hash = compileHash(mapId, frequency);
    return s;
}

AotBake makeBakeInput(const Scene& s, TinStorage mode = TinStorage::Sparse) {
    AotBake b;
    b.plateMap = s.plateMap;
    b.tin = &s.tin;
    b.flow = &s.flow;
    b.erosionDeltaByVertex = s.delta;
    b.noiseHash.yaml_hash = s.hash.yamlHash;
    b.noiseHash.generator_seed = s.hash.genSeed;
    b.noiseHash.map_id = s.hash.mapId;
    b.noiseHash.version = 2;
    b.tinStorage = mode;

    RiverReachInput r0;
    r0.upstream = kSubFrom;
    r0.downstream = kSubTo;
    r0.strahler = 3;
    r0.kind = 0;
    // Seam-crossing polyline: later points exceed 2*pi (universal cover).
    r0.polyline = {CylCoord{6.20, 0.10, 0.0}, CylCoord{6.45, 0.15, 0.0},
                   CylCoord{6.70, 0.20, 0.0}};
    RiverReachInput r1;
    r1.upstream = kPortalTo;
    r1.downstream = kSubTo;
    r1.strahler = 2;
    r1.kind = 1;
    // Seam-crossing the other way: later points go negative.
    r1.polyline = {CylCoord{0.10, -0.20, 0.0}, CylCoord{-0.15, -0.25, 0.0},
                   CylCoord{-0.40, -0.30, 0.0}};
    b.rivers = {r0, r1};
    b.erosionPoints.push_back(ErosionPoint{CylCoord{0.5, 0.2, 0.0}, 0.3f});
    b.erosionPoints.push_back(ErosionPoint{CylCoord{5.9, -0.1, 0.0}, -0.2f});
    return b;
}

VectorArena mustBake(const AotBake& in) {
    auto r = bakeToArena(in);
    REQUIRE(r.ok());
    return std::move(r.value());
}

// Little-endian byte readers for wire-layout assertions.
std::uint32_t rdU32(const std::vector<std::uint8_t>& b, std::size_t off) {
    return static_cast<std::uint32_t>(b[off]) |
           (static_cast<std::uint32_t>(b[off + 1]) << 8) |
           (static_cast<std::uint32_t>(b[off + 2]) << 16) |
           (static_cast<std::uint32_t>(b[off + 3]) << 24);
}

std::uint64_t rdU64(const std::vector<std::uint8_t>& b, std::size_t off) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(b[off + static_cast<std::size_t>(i)])
             << (i * 8);
    }
    return v;
}

std::uint64_t sectionOffset(const std::vector<std::uint8_t>& b, std::size_t section) {
    return rdU64(b, kArenaHeaderBytes + section * kArenaSectionDescBytes);
}

std::uint64_t sectionLength(const std::vector<std::uint8_t>& b, std::size_t section) {
    return rdU64(b, kArenaHeaderBytes + section * kArenaSectionDescBytes + 8);
}

std::uint64_t sectionCountOf(const std::vector<std::uint8_t>& b, std::size_t section) {
    return rdU64(b, kArenaHeaderBytes + section * kArenaSectionDescBytes + 16);
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

// ---------------------------------------------------------------------------
// Fixture / integration sanity
// ---------------------------------------------------------------------------

TEST_CASE("fixture: synthetic scene builds with plates, TIN, mixed flow, noise hash") {
    const Scene s = makeScene();
    CHECK(s.plateMap.plates.size() == 6);
    CHECK(s.plateMap.boundaries.size() >= 1);
    CHECK(s.tin.vertices.size() == kVertexCount);
    CHECK(s.tin.faces.size() == kFaceCount);
    CHECK(s.flow.nodes.size() == kVertexCount);
    std::size_t subCount = 0;
    std::size_t portalCount = 0;
    for (const auto& e : s.flow.edges) {
        if (e.kind == FlowEdgeKind::Subterranean && e.medium_type == 1) ++subCount;
        if (e.kind == FlowEdgeKind::Subterranean && e.medium_type == 2) ++portalCount;
    }
    CHECK(subCount == 1);
    CHECK(portalCount == 1);
    CHECK(s.hash.yamlHash != 0);
    CHECK(s.hash.genSeed == kGenSeed);
    CHECK(s.hash.mapId == "base");
}

TEST_CASE("bake sparse: section counts, storage code and total vertex count") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s, TinStorage::Sparse));
    CHECK(a.tin_storage == kTinStorageSparse);
    CHECK(a.tinVertexTotal == kVertexCount);
    CHECK(a.plates.size() == s.plateMap.plates.size());
    CHECK(a.plateBoundaries.size() == s.plateMap.boundaries.size());
    // 2 erosionDelta exceptions + 2 kind!=Regular exceptions = 4.
    CHECK(a.tinVertices.size() == 4u);
    CHECK(a.tinFaces.empty());
    CHECK(a.flowNodes.size() == s.flow.nodes.size());
    CHECK(a.flowEdges.size() == s.flow.edges.size());
    CHECK(a.riverReaches.size() == 2u);
    CHECK(a.erosionPoints.size() == 2u);
    CHECK(a.noiseHash.has_value());
    // Shared POLYLINE_POINT section: boundary points + two 3-point rivers.
    std::size_t boundaryPoints = 0;
    for (const auto& b : s.plateMap.boundaries) boundaryPoints += b.polyline.size();
    CHECK(a.polylinePoints.size() == boundaryPoints + 6u);
}

TEST_CASE("bake sparse: TIN_VERTEX holds exactly erosionDelta!=0 or kind!=Regular") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s, TinStorage::Sparse));
    REQUIRE(a.tinVertices.size() == 4u);
    const std::vector<std::uint32_t> expectedIds = {5u, 10u, 20u, 51u};
    for (std::size_t i = 0; i < expectedIds.size(); ++i) {
        const TinVertexRecord& rec = a.tinVertices[i];
        const tin_ns::TinVertex& v = s.tin.vertices[expectedIds[i]];
        CHECK(rec.id == expectedIds[i]);
        CHECK(rec.lon == v.pos.lon);
        CHECK(rec.lat == v.pos.lat);
        CHECK(rec.elevation == v.baseElevation);
        CHECK(rec.erosionDelta == s.delta[expectedIds[i]]);
        CHECK(rec.kind == static_cast<std::uint8_t>(v.kind));
    }
    // Record 10/20 are kind exceptions with zero delta; 5/51 carry deltas.
    CHECK(a.tinVertices[0].erosionDelta == doctest::Approx(0.25f));
    CHECK(a.tinVertices[0].kind == static_cast<std::uint8_t>(NodeKind::Regular));
    CHECK(a.tinVertices[1].erosionDelta == 0.0f);
    CHECK(a.tinVertices[1].kind == static_cast<std::uint8_t>(NodeKind::Confluence));
    CHECK(a.tinVertices[3].erosionDelta == doctest::Approx(-0.125f));
    for (const auto& rec : a.tinVertices) {
        CHECK((rec.erosionDelta != 0.0f ||
               rec.kind != static_cast<std::uint8_t>(NodeKind::Regular)));
    }
}

TEST_CASE("bake full: all TIN_VERTEX and TIN_FACE records, tin_storage == Full") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s, TinStorage::Full));
    CHECK(a.tin_storage == kTinStorageFull);
    CHECK(a.tinVertexTotal == kVertexCount);
    REQUIRE(a.tinVertices.size() == kVertexCount);
    REQUIRE(a.tinFaces.size() == kFaceCount);
    for (std::size_t i = 0; i < kVertexCount; ++i) {
        CHECK(a.tinVertices[i].id == i);
        CHECK(a.tinVertices[i].lon == s.tin.vertices[i].pos.lon);
        CHECK(a.tinVertices[i].lat == s.tin.vertices[i].pos.lat);
        CHECK(a.tinVertices[i].elevation == s.tin.vertices[i].baseElevation);
        CHECK(a.tinVertices[i].erosionDelta == s.delta[i]);
    }
    for (std::size_t fi = 0; fi < kFaceCount; ++fi) {
        CHECK(a.tinFaces[fi].v0 == s.tin.faces[fi].v0);
        CHECK(a.tinFaces[fi].v1 == s.tin.faces[fi].v1);
        CHECK(a.tinFaces[fi].v2 == s.tin.faces[fi].v2);
        CHECK(a.tinFaces[fi].v0 < a.tinVertices.size());
        CHECK(a.tinFaces[fi].v1 < a.tinVertices.size());
        CHECK(a.tinFaces[fi].v2 < a.tinVertices.size());
    }
}

// ---------------------------------------------------------------------------
// B7 density (strict < 10%)
// ---------------------------------------------------------------------------

TEST_CASE("B7 strict: 9/98 nonzero deltas accepted, 10/98 rejected by bake") {
    const Scene s = makeScene();
    AotBake in = makeBakeInput(s, TinStorage::Sparse);

    AotBake nine = in;
    nine.erosionDeltaByVertex.assign(kVertexCount, 0.0f);
    for (std::uint32_t i = 0; i < 9; ++i) nine.erosionDeltaByVertex[i] = 0.01f;
    auto okRes = bakeToArena(nine);
    CHECK(okRes.ok());
    if (okRes.ok()) {
        CHECK(countNonzeroErosionDelta(okRes.value()) == 9u);
        CHECK(b7DensityOk(okRes.value()));
    }

    AotBake ten = in;
    ten.erosionDeltaByVertex.assign(kVertexCount, 0.0f);
    for (std::uint32_t i = 0; i < 10; ++i) ten.erosionDeltaByVertex[i] = 0.01f;
    auto badRes = bakeToArena(ten);
    CHECK_FALSE(badRes.ok());
    CHECK(contains(badRes.error(), "B7"));
    CHECK(contains(badRes.error(), "10"));
    CHECK(contains(badRes.error(), "98"));  // total TIN vertices incl. 2 cap poles [W24/F9]

    // Full mode has the same strict rule (no exemption).
    AotBake tenFull = ten;
    tenFull.tinStorage = TinStorage::Full;
    auto badFull = bakeToArena(tenFull);
    CHECK_FALSE(badFull.ok());
    CHECK(contains(badFull.error(), "B7"));
}

TEST_CASE("B7 helper: countNonzeroErosionDelta and b7DensityOk on sparse arena") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s, TinStorage::Sparse));
    CHECK(countNonzeroErosionDelta(a) == 2u);
    CHECK(b7DensityOk(a));

    VectorArena dense = a;
    dense.tinVertexTotal = 20;
    // 2 * 10 == 20 -> not strictly less than 0.1 * 20.
    CHECK_FALSE(b7DensityOk(dense));
    dense.tinVertexTotal = 21;
    CHECK(b7DensityOk(dense));
}

TEST_CASE("B7 validate: >= 10% density fails validateArenaInvariants") {
    // Same tinVertexTotal := 10 and a single nonzero record (density 0.1).
    VectorArena a;
    a.tin_storage = kTinStorageSparse;
    a.tinVertexTotal = 10;
    TinVertexRecord rec;
    rec.id = 0;
    rec.lon = 0.0;
    rec.lat = 0.0;
    rec.elevation = 0.0f;
    rec.erosionDelta = 0.5f;
    rec.kind = 0;
    a.tinVertices.push_back(rec);
    a.noiseHash = NoiseStackHashRecord{1, 2, 2, {'b', 'a', 's', 'e', '\0'}};

    auto bad = validateArenaInvariants(a);
    CHECK_FALSE(bad.ok());
    CHECK(contains(bad.error(), "B7"));

    a.tinVertexTotal = 11;
    auto ok = validateArenaInvariants(a);
    CHECK(ok.ok());
    if (!ok.ok()) INFO(ok.error());
}

// ---------------------------------------------------------------------------
// PLATE / PLATE_BOUNDARY
// ---------------------------------------------------------------------------

TEST_CASE("PLATE: all plates preserved with W10 fields, sorted by id") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.plates.size() == s.plateMap.plates.size());
    for (std::size_t i = 0; i < a.plates.size(); ++i) {
        const PlateRecord& r = a.plates[i];
        const plate_ns::Plate& p = s.plateMap.plates[i];
        CHECK(r.id == p.id);
        CHECK(r.seedLon == p.seedLon);
        CHECK(r.seedLat == p.seedLat);
        CHECK(r.motionX == p.motionX);
        CHECK(r.motionY == p.motionY);
        CHECK(r.baseElev == p.baseElev);
        CHECK(r.seedLon >= 0.0);
        CHECK(r.seedLon < core::kTwoPi);
        CHECK(r.seedLat >= -core::kHalfPi);
        CHECK(r.seedLat <= core::kHalfPi);
        if (i > 0) CHECK(r.id > a.plates[i - 1].id);
    }
}

TEST_CASE("PLATE_BOUNDARY: all components preserved including two arcs for one pair") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    CHECK(a.plateBoundaries.size() == s.plateMap.boundaries.size());
    for (std::size_t i = 0; i < a.plateBoundaries.size(); ++i) {
        const PlateBoundaryRecord& r = a.plateBoundaries[i];
        const plate_ns::PlateBoundary& b = s.plateMap.boundaries[i];
        CHECK(r.plateA == b.plateA);
        CHECK(r.plateB == b.plateB);
        CHECK(r.plateA < r.plateB);
        CHECK(r.convergence == static_cast<std::uint8_t>(b.convergence));
        CHECK(r.polylineLen == static_cast<std::uint32_t>(b.polyline.size()));
        REQUIRE(r.polylineOffset + r.polylineLen <= a.polylinePoints.size());
        for (std::size_t k = 0; k < b.polyline.size(); ++k) {
            const PolylinePointRecord& pt = a.polylinePoints[r.polylineOffset + k];
            CHECK(pt.lon == b.polyline[k].lon);
            CHECK(pt.lat == b.polyline[k].lat);
            CHECK(pt.lat >= -core::kHalfPi);
            CHECK(pt.lat <= core::kHalfPi);
            if (k > 0) {
                CHECK(std::abs(pt.lon - b.polyline[k - 1].lon) < core::kPi);
            }
        }
    }

    // Artificial PlateMap with TWO components for the same pair (0, 1).
    plate_ns::PlateMap artificial;
    plate_ns::Plate p0;
    p0.id = 0;
    p0.seedLon = 0.5;
    p0.seedLat = 0.1;
    p0.motionX = 0.5f;
    p0.baseElev = 0.2f;
    plate_ns::Plate p1;
    p1.id = 1;
    p1.seedLon = 3.0;
    p1.seedLat = -0.2;
    p1.motionX = -0.5f;
    p1.baseElev = -0.1f;
    artificial.plates = {p0, p1};

    plate_ns::PlateBoundary c0;
    c0.plateA = 0;
    c0.plateB = 1;
    c0.convergence = plate_ns::Convergence::Convergent;
    c0.polyline = {CylCoord{0.4, 0.0, 0.0}, CylCoord{0.5, 0.1, 0.0},
                   CylCoord{0.6, 0.2, 0.0}};
    plate_ns::PlateBoundary c1;
    c1.plateA = 0;
    c1.plateB = 1;
    c1.convergence = plate_ns::Convergence::Divergent;
    c1.polyline = {CylCoord{3.0, -0.2, 0.0}, CylCoord{3.1, -0.1, 0.0},
                   CylCoord{3.2, 0.0, 0.0}};
    artificial.boundaries = {c0, c1};

    AotBake in = makeBakeInput(s);
    in.plateMap = artificial;
    const VectorArena a2 = mustBake(in);
    REQUIRE(a2.plateBoundaries.size() == 2u);
    CHECK(a2.plateBoundaries[0].plateA == 0);
    CHECK(a2.plateBoundaries[0].plateB == 1);
    CHECK(a2.plateBoundaries[0].convergence == 1);
    CHECK(a2.plateBoundaries[1].plateA == 0);
    CHECK(a2.plateBoundaries[1].plateB == 1);
    CHECK(a2.plateBoundaries[1].convergence == 0);
    CHECK(a2.plateBoundaries[0].polylineOffset != a2.plateBoundaries[1].polylineOffset);
    CHECK(a2.plateBoundaries[0].polylineLen == 3u);
    CHECK(a2.plateBoundaries[1].polylineLen == 3u);
    CHECK(a2.plateBoundaries[0].polylineOffset + a2.plateBoundaries[0].polylineLen ==
          a2.plateBoundaries[1].polylineOffset);
}

TEST_CASE("PLATE_BOUNDARY: seam polyline with lon outside [0,2pi) is accepted and continuous") {
    const Scene s = makeScene();
    plate_ns::PlateMap artificial;
    plate_ns::Plate p0;
    p0.id = 0;
    p0.seedLon = 6.0;
    p0.seedLat = 0.0;
    plate_ns::Plate p1;
    p1.id = 1;
    p1.seedLon = 3.0;
    p1.seedLat = 0.0;
    artificial.plates = {p0, p1};
    plate_ns::PlateBoundary b;
    b.plateA = 0;
    b.plateB = 1;
    b.convergence = plate_ns::Convergence::Transform;
    // Starts canonical near 2*pi and crosses the seam above 2*pi.
    b.polyline = {CylCoord{6.20, 0.1, 0.0}, CylCoord{6.40, 0.15, 0.0},
                  CylCoord{6.60, 0.2, 0.0}, CylCoord{6.80, 0.25, 0.0}};
    artificial.boundaries = {b};
    AotBake in = makeBakeInput(s);
    in.plateMap = artificial;
    const VectorArena a = mustBake(in);
    REQUIRE(a.plateBoundaries.size() == 1u);
    REQUIRE(a.polylinePoints.size() >= 4u);
    CHECK(a.polylinePoints[1].lon == 6.40);
    CHECK(a.polylinePoints[1].lon > core::kTwoPi);
    CHECK(a.polylinePoints[3].lon == 6.80);
    CHECK(a.plateBoundaries[0].convergence == 2);
    // Validator accepts universal-cover lons.
    CHECK(validateArenaInvariants(a).ok());
}

TEST_CASE("FLOW_NODE: every node preserved with id/pos/elevation/accumulation/kind") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.flowNodes.size() == s.flow.nodes.size());
    for (std::size_t i = 0; i < a.flowNodes.size(); ++i) {
        const FlowNodeRecord& r = a.flowNodes[i];
        const tin_ns::FlowNode& n = s.flow.nodes[i];
        CHECK(r.id == n.id);
        CHECK(r.id == static_cast<std::uint32_t>(i));
        CHECK(r.lon == n.pos.lon);
        CHECK(r.lat == n.pos.lat);
        CHECK(r.elevation == n.elevation);
        CHECK(r.accumulation == n.accumulation);
        CHECK(r.kind == static_cast<std::uint8_t>(n.kind));
    }
    // W9 classification produced Spring nodes from CONNECTS in-edges.
    bool hasSpring = false;
    bool hasOcean = false;
    for (const auto& n : a.flowNodes) {
        if (n.kind == static_cast<std::uint8_t>(NodeKind::Spring)) hasSpring = true;
        if (n.kind == static_cast<std::uint8_t>(NodeKind::Ocean)) hasOcean = true;
    }
    CHECK(hasSpring);
    CHECK(hasOcean);
}

TEST_CASE("FLOW_EDGE: surface plain, Subterranean/Portal carry u64 connect_id + medium_type (B3)") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.flowEdges.size() == s.flow.edges.size());
    bool foundSub = false;
    bool foundPortal = false;
    for (std::size_t i = 0; i < a.flowEdges.size(); ++i) {
        const FlowEdgeRecord& r = a.flowEdges[i];
        const tin_ns::FlowEdge& e = s.flow.edges[i];
        CHECK(r.from == e.from);
        CHECK(r.to == e.to);
        CHECK(r.kind == static_cast<std::uint8_t>(e.kind));
        CHECK(r.length == e.length);
        CHECK(r.slope == e.slope);
        CHECK(r.connect_id == e.connect_id);
        CHECK(r.medium_type == e.medium_type);
        CHECK(r.polylineOffset == 0u);
        CHECK(r.polylineLen == 0u);
        if (r.kind == static_cast<std::uint8_t>(FlowEdgeKind::Surface)) {
            CHECK(r.connect_id == 0u);
            CHECK(r.medium_type == 0u);
        } else {
            CHECK(r.kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean));
            CHECK(r.connect_id != 0u);
            CHECK((r.medium_type == 1u || r.medium_type == 2u));
            if (r.medium_type == 1u) {
                foundSub = true;
                CHECK(r.connect_id == s.subConnectId);
                CHECK(r.from == kSubFrom);
                CHECK(r.to == kSubTo);
            }
            if (r.medium_type == 2u) {
                foundPortal = true;
                CHECK(r.connect_id == s.portalConnectId);
                CHECK(r.from == kPortalFrom);
                CHECK(r.to == kPortalTo);
            }
        }
    }
    CHECK(foundSub);
    CHECK(foundPortal);
    CHECK(b3SubterraneanHaveConnect(a));
    CHECK(b3SurfaceEdgesPlain(a));
}

TEST_CASE("RIVER_REACH: offsets/strahler/kind, shared section is append-only after boundaries") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.riverReaches.size() == 2u);
    std::size_t boundaryPoints = 0;
    for (const auto& b : s.plateMap.boundaries) boundaryPoints += b.polyline.size();
    REQUIRE(boundaryPoints > 0u);

    const RiverReachRecord& r0 = a.riverReaches[0];
    CHECK(r0.upstream == kSubFrom);
    CHECK(r0.downstream == kSubTo);
    CHECK(r0.strahler == 3);
    CHECK(r0.kind == 0);
    CHECK(r0.polylineOffset == boundaryPoints);
    CHECK(r0.polylineLen == 3u);

    const RiverReachRecord& r1 = a.riverReaches[1];
    CHECK(r1.upstream == kPortalTo);
    CHECK(r1.downstream == kSubTo);
    CHECK(r1.strahler == 2);
    CHECK(r1.kind == 1);
    CHECK(r1.polylineOffset == boundaryPoints + 3u);
    CHECK(r1.polylineLen == 3u);
    CHECK(a.polylinePoints.size() == boundaryPoints + 6u);

    // Shared section points for both reaches, including seam-crossing lons.
    CHECK(a.polylinePoints[r0.polylineOffset].lon == 6.20);
    CHECK(a.polylinePoints[r0.polylineOffset + 2].lon == 6.70);
    CHECK(a.polylinePoints[r0.polylineOffset + 2].lon > core::kTwoPi);
    CHECK(a.polylinePoints[r1.polylineOffset].lon == 0.10);
    CHECK(a.polylinePoints[r1.polylineOffset + 2].lon == -0.40);
    CHECK(a.polylinePoints[r1.polylineOffset + 2].lon < 0.0);
    for (const auto& r : a.riverReaches) {
        for (std::size_t k = 1; k < r.polylineLen; ++k) {
            const double d =
                std::abs(a.polylinePoints[r.polylineOffset + k].lon -
                         a.polylinePoints[r.polylineOffset + k - 1].lon);
            CHECK(d < core::kPi);
        }
    }
}

TEST_CASE("EROSION_POINT: records preserved with canonical lon/lat and finite deltaZ") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.erosionPoints.size() == 2u);
    CHECK(a.erosionPoints[0].lon == 0.5);
    CHECK(a.erosionPoints[0].lat == 0.2);
    CHECK(a.erosionPoints[0].deltaZ == doctest::Approx(0.3f));
    CHECK(a.erosionPoints[1].lon == 5.9);
    CHECK(a.erosionPoints[1].lat == -0.1);
    CHECK(a.erosionPoints[1].deltaZ == doctest::Approx(-0.2f));
    for (const auto& p : a.erosionPoints) {
        CHECK(p.lon >= 0.0);
        CHECK(p.lon < core::kTwoPi);
        CHECK(p.lat >= -core::kHalfPi);
        CHECK(p.lat <= core::kHalfPi);
    }
}

TEST_CASE("EROSION_POINT: latitude tolerance is +-1e-12 at the poles (B5 note)") {
    // bake.hpp [G] 8: canonicalLat accepts lat in [-pi/2 - kLatEps,
    // +pi/2 + kLatEps] with kLatEps = 1e-12 (fp conversion at the poles);
    // anything beyond +-(pi/2 + 1e-12) is rejected.
    const Scene s = makeScene();
    const double pole = core::kHalfPi;

    {
        AotBake in = makeBakeInput(s);
        in.erosionPoints[0].pos.lat = pole + 5e-13;  // > pi/2, within kLatEps
        auto r = bakeToArena(in);
        CHECK(r.ok());
        if (r.ok()) {
            REQUIRE(r.value().erosionPoints.size() == 2u);
            CHECK(r.value().erosionPoints[0].lat == pole + 5e-13);
        }
    }
    {
        AotBake in = makeBakeInput(s);
        in.erosionPoints[0].pos.lat = -pole - 5e-13;  // symmetric negative side
        auto r = bakeToArena(in);
        CHECK(r.ok());
    }
    {
        AotBake in = makeBakeInput(s);
        in.erosionPoints[0].pos.lat = pole + 1e-6;  // far beyond kLatEps
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        if (!r.ok()) {
            CHECK(contains(r.error(), "EROSION_POINT 0"));
            CHECK(contains(r.error(), "lat"));
            CHECK(contains(r.error(), "out of [-pi/2, pi/2]"));
        }
    }
    {
        AotBake in = makeBakeInput(s);
        in.erosionPoints[0].pos.lat = -pole - 1e-6;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        if (!r.ok()) CHECK(contains(r.error(), "lat"));
    }
}

// ---------------------------------------------------------------------------
// NOISE_STACK_HASH + gate
// ---------------------------------------------------------------------------

TEST_CASE("NOISE_STACK_HASH: real compiled plan values, version 2, map_id NUL-padded") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    REQUIRE(a.noiseHash.has_value());
    const NoiseStackHashRecord& h = a.noiseHash.value();
    CHECK(h.yaml_hash == s.hash.yamlHash);
    CHECK(h.generator_seed == s.hash.genSeed);
    CHECK(h.version == 2u);
    CHECK(std::string(h.map_id) == "base");
    CHECK(h.map_id[4] == '\0');
    for (std::size_t i = 5; i < kNoiseMapIdCap; ++i) CHECK(h.map_id[i] == '\0');
    CHECK(noiseMapIdString(h) == "base");
    CHECK(noiseMapIdString(h) == s.hash.mapId);
}

TEST_CASE("NOISE_STACK_HASH: 31-byte map_id accepted; empty, 32-byte, embedded NUL, version!=2 rejected") {
    const Scene s = makeScene();
    AotBake in = makeBakeInput(s);

    in.noiseHash.map_id = std::string(31, 'a');
    auto ok31 = bakeToArena(in);
    CHECK(ok31.ok());
    if (ok31.ok()) {
        REQUIRE(ok31.value().noiseHash.has_value());
        CHECK(ok31.value().noiseHash->map_id[30] == 'a');
        CHECK(ok31.value().noiseHash->map_id[31] == '\0');
        CHECK(noiseMapIdString(ok31.value().noiseHash.value()) == std::string(31, 'a'));
    }

    AotBake emptyId = in;
    emptyId.noiseHash.map_id.clear();
    auto rEmpty = bakeToArena(emptyId);
    CHECK_FALSE(rEmpty.ok());
    CHECK(contains(rEmpty.error(), "map_id"));

    AotBake longId = in;
    longId.noiseHash.map_id = std::string(32, 'b');
    auto rLong = bakeToArena(longId);
    CHECK_FALSE(rLong.ok());
    CHECK(contains(rLong.error(), "map_id"));

    AotBake embedded = in;
    embedded.noiseHash.map_id = std::string("ab\0cd", 5);
    auto rEmbedded = bakeToArena(embedded);
    CHECK_FALSE(rEmbedded.ok());
    CHECK(contains(rEmbedded.error(), "NUL"));

    AotBake badVer = in;
    badVer.noiseHash.version = 1;
    auto rVer = bakeToArena(badVer);
    CHECK_FALSE(rVer.ok());
    CHECK(contains(rVer.error(), "version"));
}

TEST_CASE("verifyNoiseHash gate: matching hash and seed pass") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    auto ok = verifyNoiseHash(a, s.hash.yamlHash, s.hash.genSeed);
    CHECK(ok.ok());
    if (!ok.ok()) INFO(ok.error());
}

TEST_CASE("verifyNoiseHash gate: hash/seed mismatch fails with expected and actual values") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));

    const std::uint64_t wrongHash = s.hash.yamlHash ^ 0x1ULL;
    auto rHash = verifyNoiseHash(a, wrongHash, s.hash.genSeed);
    CHECK_FALSE(rHash.ok());
    CHECK(contains(rHash.error(), "yaml_hash mismatch"));
    CHECK(contains(rHash.error(), formatHex64(wrongHash)));
    CHECK(contains(rHash.error(), formatHex64(s.hash.yamlHash)));
    CHECK(contains(rHash.error(), std::to_string(wrongHash)));
    CHECK(contains(rHash.error(), std::to_string(s.hash.yamlHash)));

    const std::uint64_t wrongSeed = s.hash.genSeed + 7ULL;
    auto rSeed = verifyNoiseHash(a, s.hash.yamlHash, wrongSeed);
    CHECK_FALSE(rSeed.ok());
    CHECK(contains(rSeed.error(), "generator_seed mismatch"));
    CHECK(contains(rSeed.error(), std::to_string(wrongSeed)));
    CHECK(contains(rSeed.error(), std::to_string(s.hash.genSeed)));

    // A real second compile with a different config yields a different hash
    // and must be rejected when checked against the arena.
    const CompiledHash other = compileHash("base", 3.5);
    CHECK(other.yamlHash != s.hash.yamlHash);
    auto rOther = verifyNoiseHash(a, other.yamlHash, other.genSeed);
    CHECK_FALSE(rOther.ok());
    CHECK(contains(rOther.error(), "yaml_hash mismatch"));
}

TEST_CASE("verifyNoiseHash gate: missing hash and version != 2 fail") {
    const Scene s = makeScene();
    VectorArena a = mustBake(makeBakeInput(s));

    VectorArena noHash = a;
    noHash.noiseHash.reset();
    auto rMissing = verifyNoiseHash(noHash, s.hash.yamlHash, s.hash.genSeed);
    CHECK_FALSE(rMissing.ok());
    CHECK(contains(rMissing.error(), "missing"));

    VectorArena badVer = a;
    badVer.noiseHash->version = 3;
    auto rVer = verifyNoiseHash(badVer, s.hash.yamlHash, s.hash.genSeed);
    CHECK_FALSE(rVer.ok());
    CHECK(contains(rVer.error(), "version"));
    CHECK(contains(rVer.error(), "expected 2"));
}

// ---------------------------------------------------------------------------
// Canonical serialization
// ---------------------------------------------------------------------------

TEST_CASE("encode/decode: roundtrip equality for sparse and full arenas") {
    const Scene s = makeScene();
    for (TinStorage mode : {TinStorage::Sparse, TinStorage::Full}) {
        const VectorArena a = mustBake(makeBakeInput(s, mode));
        const std::vector<std::uint8_t> bytes = encode(a);
        CHECK(bytes.size() >= kArenaTableEnd);
        CHECK(bytes.size() == kArenaTableEnd +
                                 sectionLength(bytes, 0) + sectionLength(bytes, 1) +
                                 sectionLength(bytes, 2) + sectionLength(bytes, 3) +
                                 sectionLength(bytes, 4) + sectionLength(bytes, 5) +
                                 sectionLength(bytes, 6) + sectionLength(bytes, 7) +
                                 sectionLength(bytes, 8) + sectionLength(bytes, 9));
        auto dec = decode(bytes);
        REQUIRE(dec.ok());
        CHECK(dec.value() == a);
        CHECK(dec.value().tin_storage == a.tin_storage);
        CHECK(dec.value().tinVertexTotal == a.tinVertexTotal);
        CHECK(dec.value().noiseHash.has_value());
        if (dec.value().noiseHash.has_value()) {
            CHECK(dec.value().noiseHash->yaml_hash == a.noiseHash->yaml_hash);
            CHECK(dec.value().noiseHash->generator_seed == a.noiseHash->generator_seed);
            CHECK(dec.value().noiseHash->version == 2u);
            CHECK(std::string(dec.value().noiseHash->map_id) == "base");
        }
        CHECK(validateArenaInvariants(dec.value()).ok());
    }
}

TEST_CASE("encode/decode: u64 connect_id and double precision survive the wire") {
    const Scene s = makeScene();
    VectorArena a = mustBake(makeBakeInput(s));
    bool patched = false;
    for (auto& e : a.flowEdges) {
        if (e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean)) {
            e.connect_id = 0x1122334455667788ULL;
            patched = true;
            break;
        }
    }
    REQUIRE(patched);
    a.plates[0].seedLon = 3.141592653589793;  // full binary64 bit pattern
    a.plates[0].seedLat = 0.123456789012345;

    const std::vector<std::uint8_t> bytes = encode(a);
    auto dec = decode(bytes);
    REQUIRE(dec.ok());
    CHECK(dec.value() == a);
    bool checked = false;
    for (const auto& e : dec.value().flowEdges) {
        if (e.connect_id == 0x1122334455667788ULL) checked = true;
    }
    CHECK(checked);
    CHECK(dec.value().plates[0].seedLon == 3.141592653589793);
    CHECK(dec.value().plates[0].seedLat == 0.123456789012345);
    CHECK(validateArenaInvariants(dec.value()).ok());
}

TEST_CASE("determinism: encode is byte-identical and two bakes are byte-identical") {
    const Scene s = makeScene();
    const VectorArena a1 = mustBake(makeBakeInput(s));
    const VectorArena a2 = mustBake(makeBakeInput(s));
    CHECK(a1 == a2);
    const std::vector<std::uint8_t> b1 = encode(a1);
    const std::vector<std::uint8_t> b2 = encode(a1);
    const std::vector<std::uint8_t> b3 = encode(a2);
    CHECK(b1 == b2);
    CHECK(b1 == b3);
    // Full mode determinism as well.
    const VectorArena f1 = mustBake(makeBakeInput(s, TinStorage::Full));
    const VectorArena f2 = mustBake(makeBakeInput(s, TinStorage::Full));
    CHECK(encode(f1) == encode(f2));
}

TEST_CASE("wire layout: header, table and little-endian field bytes are explicit") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    const std::vector<std::uint8_t> b = encode(a);

    // Header.
    CHECK(std::memcmp(b.data(), "RFVSGMA2", 8) == 0);
    CHECK(rdU32(b, 8) == 2u);
    CHECK(b[8] == 2);
    CHECK(b[9] == 0);
    CHECK(b[10] == 0);
    CHECK(b[11] == 0);
    CHECK(b[12] == kTinStorageSparse);
    CHECK(b[13] == kFlagHasNoiseHash);
    CHECK(b[14] == 0);
    CHECK(b[15] == 0);
    CHECK(rdU32(b, 16) == 10u);
    CHECK(rdU32(b, 20) == kVertexCount);

    // Canonical section table: contiguous, starting after header+table.
    std::uint64_t expectedOff = kArenaTableEnd;
    for (std::size_t si = 0; si < kSectionCount; ++si) {
        CHECK(sectionOffset(b, si) == expectedOff);
        CHECK(sectionLength(b, si) ==
              sectionCountOf(b, si) * kSectionRecordBytes[si]);
        expectedOff += sectionLength(b, si);
    }
    CHECK(expectedOff == b.size());
    CHECK(sectionCountOf(b, 9) == 1u);
    CHECK(sectionLength(b, 9) == kNoiseStackHashRecordBytes);

    // PLATE record 0: id u32 then seedLon u64 then seedLat u64 then floats.
    const std::size_t pOff = static_cast<std::size_t>(sectionOffset(b, 0));
    CHECK(rdU32(b, pOff) == a.plates[0].id);
    const std::uint64_t seedLonBitsExpected = [](double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, 8);
        return bits;
    }(a.plates[0].seedLon);
    CHECK(rdU64(b, pOff + 4) == seedLonBitsExpected);
    const std::uint32_t motionXBitsExpected = [](float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        return bits;
    }(a.plates[0].motionX);
    CHECK(rdU32(b, pOff + 20) == motionXBitsExpected);

    // FLOW_EDGE connect_id is at record offset +17 (after from,to,kind,
    // length,slope) and is stored little-endian.
    const std::size_t eOff = static_cast<std::size_t>(sectionOffset(b, 5));
    for (std::size_t i = 0; i < a.flowEdges.size(); ++i) {
        const std::size_t off = eOff + i * kFlowEdgeRecordBytes;
        CHECK(rdU64(b, off + 17) == a.flowEdges[i].connect_id);
    }

    // Known-value manual arena: exact LE bytes.
    VectorArena m;
    m.tin_storage = kTinStorageSparse;
    m.tinVertexTotal = 0;
    PlateRecord pr;
    pr.id = 0x01020304u;
    pr.seedLon = 1.5;
    pr.seedLat = -2.25;
    pr.motionX = 1.0f;
    pr.motionY = 0.5f;
    pr.baseElev = 3.0f;
    m.plates.push_back(pr);
    FlowEdgeRecord fe;
    fe.from = 0;
    fe.to = 1;
    fe.kind = 0;
    fe.length = 1.0f;
    fe.slope = 0.0f;
    fe.connect_id = 0x0102030405060708ULL;
    fe.medium_type = 0;
    m.flowEdges.push_back(fe);
    const std::vector<std::uint8_t> mb = encode(m);
    CHECK(mb.size() >= kArenaTableEnd);
    const std::size_t mp = static_cast<std::size_t>(sectionOffset(mb, 0));
    CHECK(mb[mp + 0] == 0x04);
    CHECK(mb[mp + 1] == 0x03);
    CHECK(mb[mp + 2] == 0x02);
    CHECK(mb[mp + 3] == 0x01);
    // 1.5 = 0x3FF8000000000000 -> LE bytes 00 00 00 00 00 00 F8 3F.
    CHECK(mb[mp + 4] == 0x00);
    CHECK(mb[mp + 11] == 0x3F);
    CHECK(mb[mp + 10] == 0xF8);
    // 1.0f = 0x3F800000 -> LE 00 00 80 3F at plate+20.
    CHECK(mb[mp + 20] == 0x00);
    CHECK(mb[mp + 21] == 0x00);
    CHECK(mb[mp + 22] == 0x80);
    CHECK(mb[mp + 23] == 0x3F);
    const std::size_t me = static_cast<std::size_t>(sectionOffset(mb, 5));
    for (int i = 0; i < 8; ++i) {
        CHECK(mb[me + 17 + static_cast<std::size_t>(i)] ==
              static_cast<std::uint8_t>((0x0102030405060708ULL >> (i * 8)) & 0xFFu));
    }
}

TEST_CASE("encode/decode: absent noise hash roundtrips structurally but fails validate/gate") {
    const Scene s = makeScene();
    VectorArena a = mustBake(makeBakeInput(s));
    a.noiseHash.reset();
    CHECK_FALSE(validateArenaInvariants(a).ok());
    const std::vector<std::uint8_t> b = encode(a);
    CHECK(b[13] == 0);
    CHECK(sectionCountOf(b, 9) == 0u);
    auto dec = decode(b);
    REQUIRE(dec.ok());
    CHECK_FALSE(dec.value().noiseHash.has_value());
    CHECK(dec.value() == a);
    CHECK_FALSE(validateArenaInvariants(dec.value()).ok());
    auto gate = verifyNoiseHash(dec.value(), s.hash.yamlHash, s.hash.genSeed);
    CHECK_FALSE(gate.ok());
    CHECK(contains(gate.error(), "missing"));
}

TEST_CASE("decode rejects bad magic, version, storage, flags, reserved, section count") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    const std::vector<std::uint8_t> good = encode(a);

    auto corrupt = [&](std::size_t pos, std::uint8_t val) {
        std::vector<std::uint8_t> b = good;
        b[pos] = val;
        return decode(b);
    };

    auto badMagic = corrupt(0, 'X');
    CHECK_FALSE(badMagic.ok());
    CHECK(contains(badMagic.error(), "magic"));

    auto badVer = corrupt(8, 3);
    CHECK_FALSE(badVer.ok());
    CHECK(contains(badVer.error(), "version"));

    auto badStorage = corrupt(12, 2);
    CHECK_FALSE(badStorage.ok());
    CHECK(contains(badStorage.error(), "tin_storage"));

    auto badFlags = corrupt(13, 0x02);
    CHECK_FALSE(badFlags.ok());
    CHECK(contains(badFlags.error(), "flags"));

    auto badReserved = corrupt(14, 1);
    CHECK_FALSE(badReserved.ok());
    CHECK(contains(badReserved.error(), "reserved"));

    auto badSectionCount = corrupt(16, 9);
    CHECK_FALSE(badSectionCount.ok());
    CHECK(contains(badSectionCount.error(), "section count"));

    auto badTinTotalOk = corrupt(20, 0);  // only corrupting tin total is structural OK
    CHECK(badTinTotalOk.ok());
}

TEST_CASE("decode rejects truncated, trailing and out-of-bounds sections/counts") {
    const Scene s = makeScene();
    const VectorArena a = mustBake(makeBakeInput(s));
    const std::vector<std::uint8_t> good = encode(a);

    // Truncated below header+table.
    std::vector<std::uint8_t> tiny = good;
    tiny.resize(100);
    auto rTiny = decode(tiny);
    CHECK_FALSE(rTiny.ok());
    CHECK(contains(rTiny.error(), "truncated"));

    // Truncated payload by one byte.
    std::vector<std::uint8_t> cut = good;
    cut.pop_back();
    auto rCut = decode(cut);
    CHECK_FALSE(rCut.ok());
    const bool cutMsg = contains(rCut.error(), "exceeds") ||
                        contains(rCut.error(), "trailing") ||
                        contains(rCut.error(), "truncated");
    CHECK(cutMsg);

    // Trailing byte.
    std::vector<std::uint8_t> extra = good;
    extra.push_back(0xAB);
    auto rExtra = decode(extra);
    CHECK_FALSE(rExtra.ok());
    CHECK(contains(rExtra.error(), "trailing"));

    // Count descriptor mismatch (OOB counts).
    {
        std::vector<std::uint8_t> b = good;
        std::uint64_t bogus = 9999;
        for (int i = 0; i < 8; ++i) {
            b[kArenaHeaderBytes + 0 * kArenaSectionDescBytes + 16 +
              static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>((bogus >> (i * 8)) & 0xFFu);
        }
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "count"));
    }

    // Byte length not a multiple of the record size.
    {
        std::vector<std::uint8_t> b = good;
        b[kArenaHeaderBytes + 8] = 1u;  // section 0 byteLength := 1
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "multiple"));
    }

    // Non-canonical section offset (gap).
    {
        std::vector<std::uint8_t> b = good;
        std::uint64_t off = kArenaTableEnd + 1;
        for (int i = 0; i < 8; ++i) {
            b[kArenaHeaderBytes + 0 * kArenaSectionDescBytes + static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>((off >> (i * 8)) & 0xFFu);
        }
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "not canonical"));
    }

    // Offset beyond buffer size.
    {
        std::vector<std::uint8_t> b = good;
        std::uint64_t off = 0xFFFFFFFFFFFFFFFFULL;
        for (int i = 0; i < 8; ++i) {
            b[kArenaHeaderBytes + static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>((off >> (i * 8)) & 0xFFu);
        }
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "beyond buffer"));
    }

    // NOISE_STACK_HASH flag/count consistency.
    {
        std::vector<std::uint8_t> b = good;
        b[13] = 0;  // flag clear while section present
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "NOISE_STACK_HASH"));
    }
    {
        VectorArena noHash = a;
        noHash.noiseHash.reset();
        std::vector<std::uint8_t> b = encode(noHash);
        b[13] = kFlagHasNoiseHash;  // flag set while section empty
        auto r = decode(b);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "NOISE_STACK_HASH"));
    }
}

// ---------------------------------------------------------------------------
// validateArenaInvariants: corruption matrix
// ---------------------------------------------------------------------------

TEST_CASE("validate: valid sparse and full arenas pass") {
    const Scene s = makeScene();
    auto sparseOk = validateArenaInvariants(mustBake(makeBakeInput(s, TinStorage::Sparse)));
    CHECK(sparseOk.ok());
    if (!sparseOk.ok()) INFO(sparseOk.error());
    auto fullOk = validateArenaInvariants(mustBake(makeBakeInput(s, TinStorage::Full)));
    CHECK(fullOk.ok());
    if (!fullOk.ok()) INFO(fullOk.error());
}

TEST_CASE("validate: corrupt polyline offsets/len/continuity fail") {
    const Scene s = makeScene();
    const VectorArena base = mustBake(makeBakeInput(s));
    REQUIRE(!base.plateBoundaries.empty());

    {
        VectorArena a = base;
        a.plateBoundaries[0].polylineOffset =
            static_cast<std::uint32_t>(a.polylinePoints.size());
        a.plateBoundaries[0].polylineLen = 2;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "POLYLINE_POINT range"));
    }
    {
        VectorArena a = base;
        a.plateBoundaries[0].polylineLen = 1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "< 2"));
    }
    {
        VectorArena a = base;
        const std::uint32_t off = a.plateBoundaries[0].polylineOffset;
        a.polylinePoints[off + 1].lon += 4.0;  // |dlon| >= pi
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B6"));
    }
    {
        VectorArena a = base;
        const std::uint32_t off = a.plateBoundaries[0].polylineOffset;
        a.polylinePoints[off].lat = 2.0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "lat"));
    }
    {
        VectorArena a = base;
        REQUIRE(!a.flowEdges.empty());
        a.flowEdges[0].polylineOffset = 0;
        a.flowEdges[0].polylineLen = 2;  // valid shared slice (if >=2 points)
        REQUIRE(a.polylinePoints.size() >= 2u);
        CHECK(validateArenaInvariants(a).ok());
        a.flowEdges[0].polylineLen = 1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "< 2"));
    }
    {
        VectorArena a = base;
        a.riverReaches[0].polylineOffset = 0;
        a.riverReaches[0].polylineLen = 999999;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "POLYLINE_POINT range"));
    }
}

TEST_CASE("validate: B5 coordinate corruption fails for PLATE/TIN/FLOW/EROSION") {
    const Scene s = makeScene();
    const VectorArena base = mustBake(makeBakeInput(s));

    {
        VectorArena a = base;
        a.plates[0].seedLon = -0.1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "seedLon"));
    }
    {
        VectorArena a = base;
        a.plates[0].seedLon = core::kTwoPi;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B5"));
    }
    {
        VectorArena a = base;
        a.plates[0].seedLat = 2.0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "seedLat"));
    }
    {
        VectorArena a = base;
        a.tinVertices[0].lon = core::kTwoPi + 1e-9;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "TIN_VERTEX"));
    }
    {
        VectorArena a = base;
        a.tinVertices[0].lat = -2.0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "TIN_VERTEX"));
    }
    {
        VectorArena a = base;
        a.flowNodes[0].lon = -0.1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE"));
    }
    {
        VectorArena a = base;
        a.flowNodes[0].lat = 2.0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE"));
    }
    {
        VectorArena a = base;
        a.erosionPoints[0].lon = -0.1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "EROSION_POINT"));
    }
    {
        VectorArena a = base;
        a.erosionPoints[0].lon = core::kTwoPi + 0.01;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "EROSION_POINT"));
    }
    {
        VectorArena a = base;
        a.erosionPoints[0].lat = 2.0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "EROSION_POINT"));
    }
    {
        VectorArena a = base;
        a.erosionPoints[0].deltaZ = std::numeric_limits<float>::quiet_NaN();
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite"));
    }
}

TEST_CASE("validate: B3 connect_id/medium_type corruption fails") {
    const Scene s = makeScene();
    const VectorArena base = mustBake(makeBakeInput(s));

    std::size_t subIdx = base.flowEdges.size();
    std::size_t surfIdx = base.flowEdges.size();
    for (std::size_t i = 0; i < base.flowEdges.size(); ++i) {
        if (base.flowEdges[i].kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean) &&
            subIdx == base.flowEdges.size()) {
            subIdx = i;
        }
        if (base.flowEdges[i].kind == static_cast<std::uint8_t>(FlowEdgeKind::Surface) &&
            surfIdx == base.flowEdges.size()) {
            surfIdx = i;
        }
    }
    REQUIRE(subIdx < base.flowEdges.size());
    REQUIRE(surfIdx < base.flowEdges.size());

    {
        VectorArena a = base;
        a.flowEdges[subIdx].connect_id = 0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B3"));
    }
    {
        VectorArena a = base;
        a.flowEdges[subIdx].medium_type = 0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B3"));
    }
    {
        VectorArena a = base;
        a.flowEdges[subIdx].medium_type = 3;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B3"));
    }
    {
        VectorArena a = base;
        a.flowEdges[surfIdx].connect_id = 7;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "surface edge"));
    }
    {
        VectorArena a = base;
        a.flowEdges[surfIdx].medium_type = 2;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "surface edge"));
    }
    {
        VectorArena a = base;
        a.flowEdges[0].kind = 9;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "kind"));
    }
    {
        VectorArena a = base;
        a.flowEdges[0].from = static_cast<std::uint32_t>(a.flowNodes.size());
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "out of range"));
    }
    {
        VectorArena a = base;
        a.flowEdges[0].to = a.flowEdges[0].from;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "self-loop"));
    }
}

TEST_CASE("validate: sparse/full TIN structural corruption fails") {
    const Scene s = makeScene();
    const VectorArena sparse = mustBake(makeBakeInput(s, TinStorage::Sparse));
    const VectorArena full = mustBake(makeBakeInput(s, TinStorage::Full));

    {
        VectorArena a = sparse;
        a.tinFaces.push_back(TinFaceRecord{0, 1, 2});
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "TIN_FACE"));
    }
    {
        VectorArena a = sparse;
        a.tinVertices.clear();
        TinVertexRecord rec;
        rec.id = 0;
        rec.lon = 0;
        rec.lat = 0;
        rec.elevation = 0;
        rec.erosionDelta = 0.0f;
        rec.kind = static_cast<std::uint8_t>(NodeKind::Regular);
        a.tinVertices.push_back(rec);
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "not an exception"));
    }
    {
        VectorArena a = sparse;
        a.tin_storage = kTinStorageFull;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tin_vertex_total"));
    }
    {
        VectorArena a = full;
        a.tinVertices.pop_back();
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tin_vertex_total"));
    }
    {
        VectorArena a = full;
        a.tinFaces[0].v0 = static_cast<std::uint32_t>(a.tinVertices.size());
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "TIN_FACE"));
    }
    {
        VectorArena a = full;
        a.tinFaces[0].v1 = a.tinFaces[0].v0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "duplicate"));
    }
    {
        VectorArena a = sparse;
        a.tin_storage = 5;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tin_storage"));
    }
    {
        VectorArena a = sparse;
        a.tinVertices[0].erosionDelta = 0.0f;
        a.tinVertices[0].kind = static_cast<std::uint8_t>(NodeKind::Regular);
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "not an exception"));
    }
    {
        VectorArena a = sparse;
        a.tinVertices[1].kind = 9;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "kind"));
    }
}

TEST_CASE("validate: NOISE_STACK_HASH missing/version/map_id padding failures") {
    const Scene s = makeScene();
    const VectorArena base = mustBake(makeBakeInput(s));

    {
        VectorArena a = base;
        a.noiseHash.reset();
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "NOISE_STACK_HASH missing"));
    }
    {
        VectorArena a = base;
        a.noiseHash->version = 1;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "version"));
    }
    {
        VectorArena a = base;
        a.noiseHash->map_id[0] = '\0';
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "empty"));
    }
    {
        VectorArena a = base;
        for (std::size_t i = 0; i < kNoiseMapIdCap; ++i) a.noiseHash->map_id[i] = 'x';
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "NUL-terminated"));
    }
    {
        VectorArena a = base;
        a.noiseHash->map_id[6] = 'z';  // after first NUL (index 4)
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "NUL-padded"));
    }
    {
        VectorArena a = base;
        a.plateBoundaries[0].convergence = 9;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "convergence"));
    }
    {
        VectorArena a = base;
        a.plateBoundaries[0].plateA = 1;
        a.plateBoundaries[0].plateB = 0;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "plateA < plateB"));
    }
    {
        VectorArena a = base;
        a.riverReaches[0].kind = 7;
        auto r = validateArenaInvariants(a);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "kind"));
    }
}

// ---------------------------------------------------------------------------
// bakeToArena input rejection
// ---------------------------------------------------------------------------

TEST_CASE("bake rejects null inputs, bad erosionDelta vector and bad storage") {
    const Scene s = makeScene();
    AotBake base = makeBakeInput(s);

    {
        AotBake in = base;
        in.tin = nullptr;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tin is null"));
    }
    {
        AotBake in = base;
        in.flow = nullptr;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "flow is null"));
    }
    {
        AotBake in = base;
        in.erosionDeltaByVertex.push_back(0.0f);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "erosionDeltaByVertex size"));
    }
    {
        AotBake in = base;
        in.erosionDeltaByVertex[0] = std::numeric_limits<float>::quiet_NaN();
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite erosionDelta"));
    }
    {
        AotBake in = base;
        in.erosionDeltaByVertex[5] = std::numeric_limits<float>::infinity();
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite erosionDelta"));
    }
    {
        AotBake in = base;
        in.tinStorage = static_cast<TinStorage>(7);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tinStorage"));
    }
    {
        // Empty erosionDelta vector means all zeros (valid).
        AotBake in = base;
        in.erosionDeltaByVertex.clear();
        // Remove kind-exception vertices so the sparse arena may be empty too.
        auto ok = bakeToArena(in);
        CHECK(ok.ok());
    }
}

TEST_CASE("bake rejects invalid plates and boundaries") {
    const Scene s = makeScene();
    AotBake base = makeBakeInput(s);

    {
        AotBake in = base;
        in.plateMap.plates[0].seedLon = -0.1;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "seedLon"));
    }
    {
        AotBake in = base;
        in.plateMap.plates[0].seedLat = 2.0;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "seedLat"));
    }
    {
        AotBake in = base;
        in.plateMap.plates[0].motionX = std::numeric_limits<float>::quiet_NaN();
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite"));
    }
    {
        AotBake in = base;
        in.plateMap.plates[1].id = in.plateMap.plates[0].id;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "duplicate PLATE id"));
    }
    {
        AotBake in = base;
        REQUIRE(!in.plateMap.boundaries.empty());
        in.plateMap.boundaries[0].plateA = in.plateMap.boundaries[0].plateB;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "plateA < plateB"));
    }
    {
        AotBake in = base;
        in.plateMap.boundaries[0].convergence =
            static_cast<plate_ns::Convergence>(9);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "convergence"));
    }
    {
        AotBake in = base;
        in.plateMap.boundaries[0].polyline.resize(1);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), ">= 2"));
    }
    {
        AotBake in = base;
        in.plateMap.boundaries[0].polyline[1].lon += 4.0;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B6"));
    }
    {
        AotBake in = base;
        in.plateMap.boundaries[0].polyline[0].lat = 2.0;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "lat"));
    }
    {
        AotBake in = base;
        in.plateMap = plate_ns::PlateMap{};
        plate_ns::Plate p;
        p.id = 0;
        in.plateMap.plates.push_back(p);
        plate_ns::PlateBoundary b;
        b.plateA = 0;
        b.plateB = 1;
        b.polyline = {CylCoord{0, 0, 0}, CylCoord{0.1, 0, 0}};
        in.plateMap.boundaries.push_back(b);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "plate id not present"));
    }
}

TEST_CASE("bake rejects invalid flow graph fields and B3 violations") {
    const Scene s = makeScene();
    AotBake base = makeBakeInput(s);

    std::size_t surfaceIdx = s.flow.edges.size();
    std::size_t subIdx = s.flow.edges.size();
    for (std::size_t i = 0; i < s.flow.edges.size(); ++i) {
        if (s.flow.edges[i].kind == FlowEdgeKind::Surface &&
            surfaceIdx == s.flow.edges.size()) {
            surfaceIdx = i;
        }
        if (s.flow.edges[i].kind == FlowEdgeKind::Subterranean &&
            subIdx == s.flow.edges.size()) {
            subIdx = i;
        }
    }
    REQUIRE(surfaceIdx < s.flow.edges.size());
    REQUIRE(subIdx < s.flow.edges.size());

    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[0].pos.lon = 7.0;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[0].id = 5;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "id == index"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[surfaceIdx].connect_id = 5;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "surface edge"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[surfaceIdx].medium_type = 1;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "surface edge"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[subIdx].connect_id = 0;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B3"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[subIdx].medium_type = 3;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B3"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[0].from = 9999;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "out of range"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[0].kind = static_cast<FlowEdgeKind>(5);
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "kind"));
    }
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.edges[0].length = std::numeric_limits<float>::quiet_NaN();
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite"));
    }
}

TEST_CASE("FLOW_NODE/TIN alignment: size/id/pos/elevation mismatch fail, aligned and seam-wrap ok") {
    const Scene s = makeScene();
    AotBake base = makeBakeInput(s);

    // Aligned flow graph (built from this TIN) bakes and validates cleanly.
    {
        auto r = bakeToArena(base);
        REQUIRE(r.ok());
        CHECK(validateArenaInvariants(r.value()).ok());
    }
    // Node count mismatch: one node missing.
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes.pop_back();
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE/TIN alignment"));
        CHECK(contains(r.error(), "flow node count"));
    }
    // Node count mismatch: one extra node.
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes.push_back(flow.nodes.back());
        flow.nodes.back().id = static_cast<std::uint32_t>(flow.nodes.size() - 1);
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE/TIN alignment"));
    }
    // id mismatch (id != index).
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[3].id = 5;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE 3"));
        CHECK(contains(r.error(), "id == index"));
    }
    // Position mismatch: canonical lon but shifted by 0.5 rad.
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[5].pos.lon = core::wrapLon(flow.nodes[5].pos.lon + 0.5);
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE 5"));
        CHECK(contains(r.error(), "pos mismatch"));
    }
    // Elevation mismatch beyond the 1e-4f tolerance.
    {
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[7].elevation += 1e-2f;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "FLOW_NODE 7"));
        CHECK(contains(r.error(), "elevation mismatch"));
    }
    // Seam-aware tolerance: vertex 0 sits at lon 0; a node at lon 2*pi - 1e-10
    // is only 1e-10 away across the wrap (<= 1e-9) and elevation within 1e-4f
    // is accepted.
    {
        REQUIRE(s.tin.vertices[0].pos.lon == 0.0);
        AotBake in = base;
        tin_ns::FlowGraph flow = s.flow;
        flow.nodes[0].pos.lon = core::kTwoPi - 1e-10;
        flow.nodes[0].elevation = s.tin.vertices[0].baseElevation + 5e-5f;
        in.flow = &flow;
        auto r = bakeToArena(in);
        CHECK(r.ok());
    }
}

TEST_CASE("bake rejects invalid TIN, rivers and erosion points") {
    const Scene s = makeScene();
    AotBake base = makeBakeInput(s);

    {
        AotBake in = base;
        tin_ns::Tin tin = s.tin;
        tin.vertices[0].pos.lon = -0.1;
        in.tin = &tin;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "tin vertex 0"));
    }
    {
        AotBake in = base;
        tin_ns::Tin tin = s.tin;
        tin.vertices[3].id = 42;
        in.tin = &tin;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "expected id == index"));
    }
    {
        AotBake in = base;
        in.rivers[0].upstream = 999;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "out of range"));
    }
    {
        AotBake in = base;
        in.rivers[0].kind = 3;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "kind"));
    }
    {
        AotBake in = base;
        in.rivers[0].polyline.resize(1);
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), ">= 2"));
    }
    {
        AotBake in = base;
        in.rivers[0].polyline[2].lon += 5.0;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "B6"));
    }
    {
        AotBake in = base;
        in.erosionPoints[0].pos.lon = -0.2;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "EROSION_POINT 0"));
    }
    {
        AotBake in = base;
        in.erosionPoints[0].pos.lat = 2.0;
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "EROSION_POINT 0"));
    }
    {
        AotBake in = base;
        in.erosionPoints[0].deltaZ = std::numeric_limits<float>::quiet_NaN();
        auto r = bakeToArena(in);
        CHECK_FALSE(r.ok());
        CHECK(contains(r.error(), "non-finite"));
    }
}

TEST_CASE("bake with BakeOptions validateResult=false skips post-validation only") {
    const Scene s = makeScene();
    AotBake in = makeBakeInput(s);
    BakeOptions opts;
    opts.validateResult = false;
    auto r = bakeToArena(in, opts);
    CHECK(r.ok());
    if (r.ok()) {
        CHECK(validateArenaInvariants(r.value()).ok());
    }
    // B7 density is enforced during construction regardless of the option.
    AotBake dense = in;
    dense.erosionDeltaByVertex.assign(kVertexCount, 0.0f);
    for (std::uint32_t i = 0; i < 10; ++i) dense.erosionDeltaByVertex[i] = 0.1f;
    auto rDense = bakeToArena(dense, opts);
    CHECK_FALSE(rDense.ok());
    CHECK(contains(rDense.error(), "B7"));
}
