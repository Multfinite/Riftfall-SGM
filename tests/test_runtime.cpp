#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W12: runtime chunk generation (spec v2.0 §7) + SparseRBF + NOISE_STACK_HASH
// gate (B8/B18) + sparse/full TIN rebuild + §7 h composition + rivers/caves.
//
// The direct "flecs.h" include below is REQUIRED: the offline CMake path
// detects flecs suites by scanning the suite source for a flecs include. The
// runtime headers themselves (runtime/rbf.hpp, runtime/chunk_gen.hpp) are
// std-only and are also checked by a standalone no-flecs compile; flecs is
// used only here to build a real W9 CONNECTS graph.
#include "flecs.h"

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/flow/connect_flow.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/noise/plugins/simplex.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"
#include "riftfall/sgm/runtime/chunk_gen.hpp"
#include "riftfall/sgm/runtime/rbf.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace bake = riftfall::sgm::bake;
namespace tin_ns = riftfall::sgm::tin;
namespace flow_ns = riftfall::sgm::flow;
namespace plate_ns = riftfall::sgm::plate;
namespace noise = riftfall::sgm::noise;
namespace runtime = riftfall::sgm::runtime;

using namespace riftfall::sgm::bake;
using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

constexpr std::uint32_t kLatBands = 8;
constexpr std::uint32_t kLonBands = 12;
constexpr std::uint32_t kVertexCount = kLatBands * kLonBands + 2;      // 96 side + 2 polar caps [W24/F9]
constexpr std::uint32_t kFaceCount = 2u * kLatBands * kLonBands;  // 168 side + 24 polar cap fans [W24/F9]
constexpr std::uint64_t kGenSeed = 424242ULL;
constexpr double kCurlFreq = 1.0;
constexpr double kCurlAmp = 0.05;
constexpr double kRuntimeFreq = 3.0;
constexpr const char* kMapId = "riftfall_w12";

bool approxEq(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// W4/W6 test parse hook (same ParamValue -> plugin Params stand-in as W6/W7)
// ---------------------------------------------------------------------------

double rawNum(const noise::ParamValue& raw, const char* key, double def) {
    const noise::ParamValue* v = raw.find(key);
    return (v != nullptr && v->is_number()) ? v->as_number() : def;
}

core::Result<noise::ParamsPtr> testParseParams(const noise::NoisePlugin& plugin,
                                               const noise::ParamValue& raw) {
    using Res = core::Result<noise::ParamsPtr>;
    const std::string_view id = plugin.id();
    if (id == "gabor") {
        auto p = std::make_unique<noise::GaborParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->anisotropy = rawNum(raw, "anisotropy", p->anisotropy);
        p->sigma = rawNum(raw, "sigma", p->sigma);
        p->phase = rawNum(raw, "phase", p->phase);
        if (const noise::ParamValue* o = raw.find("orientation"); o && o->is_map()) {
            if (const noise::ParamValue* s = o->find("source"); s && s->is_string())
                p->orientation.source = s->as_string();
            if (const noise::ParamValue* f = o->find("fallback"); f && f->is_number())
                p->orientation.fallback = f->as_number();
        }
        return Res::success(std::move(p));
    }
    if (id == "simplex") {
        auto p = std::make_unique<noise::SimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Res::success(std::move(p));
    }
    if (id == "ridged_simplex") {
        auto p = std::make_unique<noise::RidgedSimplexParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Res::success(std::move(p));
    }
    if (id == "perlin") {
        auto p = std::make_unique<noise::PerlinParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->octaves = static_cast<int>(rawNum(raw, "octaves", p->octaves));
        p->lacunarity = rawNum(raw, "lacunarity", p->lacunarity);
        p->gain = rawNum(raw, "gain", p->gain);
        return Res::success(std::move(p));
    }
    if (id == "curl") {
        auto p = std::make_unique<noise::CurlParams>();
        p->frequency = rawNum(raw, "frequency", p->frequency);
        p->amplitude = rawNum(raw, "amplitude", p->amplitude);
        return Res::success(std::move(p));
    }
    return Res::failure("test parse hook: unknown plugin '" + std::string(id) + "'");
}

noise::CompileOptions compileOpts() {
    noise::CompileOptions o;
    o.parse_params = testParseParams;
    return o;
}

noise::CompileOptions compileOptsNoHook() {
    return noise::CompileOptions{};
}

// ---------------------------------------------------------------------------
// Plan config: bake gabor + simplex, runtime perlin + ridged detail, curl
// domain warp, stack.post terrace(min/max) + clamp(min/max).
// ---------------------------------------------------------------------------

noise::MapConfig makePlanConfig(const std::string& mapId,
                                double runtimeFreq = kRuntimeFreq) {
    using PV = noise::ParamValue;
    noise::MapConfig cfg;
    cfg.version = 2;
    cfg.map_id = mapId;

    auto addType = [&](const std::string& name, const std::string& plugin, PV params) {
        noise::NoiseTypeSpec t;
        t.name = name;
        t.plugin = plugin;
        t.params = std::move(params);
        cfg.noise_types.push_back(std::move(t));
    };
    addType("fold_gabor", "gabor",
            PV::map({{"frequency", PV::number(0.8)},
                     {"anisotropy", PV::number(1.5)},
                     {"orientation", PV::map({{"source", PV::string("connects_land")},
                                              {"fallback", PV::number(0.0)}})},
                     {"sigma", PV::number(1.0)},
                     {"phase", PV::number(0.0)}}));
    addType("base_simplex", "simplex",
            PV::map({{"frequency", PV::number(1.0)},
                     {"octaves", PV::number(2.0)},
                     {"lacunarity", PV::number(2.0)},
                     {"gain", PV::number(0.5)}}));
    addType("detail_perlin", "perlin",
            PV::map({{"frequency", PV::number(runtimeFreq)},
                     {"octaves", PV::number(2.0)},
                     {"lacunarity", PV::number(2.0)},
                     {"gain", PV::number(0.5)}}));
    addType("micro_ridged", "ridged_simplex",
            PV::map({{"frequency", PV::number(4.0)},
                     {"octaves", PV::number(2.0)},
                     {"lacunarity", PV::number(2.0)},
                     {"gain", PV::number(0.5)}}));
    addType("curl_warp", "curl",
            PV::map({{"frequency", PV::number(kCurlFreq)},
                     {"amplitude", PV::number(kCurlAmp)}}));

    auto addLayer = [&](const std::string& id, const std::string& type,
                        core::Stage stage, noise::ApplyMode mode, double weight) {
        noise::NoiseLayerSpec l;
        l.id = id;
        l.type = type;
        l.stage = stage;
        l.apply.mode = mode;
        l.apply.weight = weight;
        cfg.layers.push_back(std::move(l));
    };
    addLayer("base_simplex_layer", "base_simplex", core::Stage::Bake,
             noise::ApplyMode::Set, 1.0);
    addLayer("fold_gabor_layer", "fold_gabor", core::Stage::Bake,
             noise::ApplyMode::Add, 0.4);
    addLayer("detail_perlin_layer", "detail_perlin", core::Stage::Runtime,
             noise::ApplyMode::Add, 0.2);
    addLayer("micro_ridged_layer", "micro_ridged", core::Stage::Runtime,
             noise::ApplyMode::Add, 0.1);

    cfg.domain_warp.push_back(noise::DomainWarpSpec{"curl_warp"});

    noise::PostOpSpec terrace;
    terrace.op = "terrace";
    terrace.weight = 0.5;
    terrace.params = PV::map({{"steps", PV::number(4.0)},
                              {"min", PV::number(-4.0)},
                              {"max", PV::number(4.0)}});
    noise::PostOpSpec clamp;
    clamp.op = "clamp";
    clamp.weight = 1.0;
    clamp.params = PV::map({{"min", PV::number(-4.0)},
                            {"max", PV::number(4.0)}});
    cfg.post = {terrace, clamp};
    return cfg;
}

// ---------------------------------------------------------------------------
// Fake providers for W6 evaluation
// ---------------------------------------------------------------------------

struct TestOrientation final : noise::OrientationProvider {
    double theta = 0.35;
    double orientationAt(const CylCoord&, std::string_view) const override {
        return theta;
    }
};

noise::EvaluatorOptions makeEvalOptions(const noise::CurlParams& cp,
                                        const noise::OrientationProvider* orient) {
    noise::EvaluatorOptions eo;
    noise::ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = noise::NoisePluginRegistry::instance().find("curl");
    rw.params = &cp;
    rw.amplitude = cp.amplitude;
    eo.resolved_warps = {rw};
    eo.orientation = orient;
    return eo;
}

noise::CompiledPlan compileOk(const noise::MapConfig& cfg) {
    auto c = noise::NoiseStackCompiler::compile(cfg, compileOpts(), kGenSeed);
    REQUIRE(c.ok());
    return std::move(c.value());
}

// ---------------------------------------------------------------------------
// Synthetic scene: W10 plates + W6-evaluated TIN + W9 mixed CONNECTS flow +
// sparse erosion exceptions + real W4 noise hash.
// ---------------------------------------------------------------------------

struct Scene {
    plate_ns::PlateMap plateMap;
    tin_ns::Tin tin;
    tin_ns::FlowGraph flow;
    std::vector<float> delta;
    std::uint64_t yamlHash = 0;
    std::uint64_t genSeed = kGenSeed;
    std::string mapId = kMapId;
    double runtimeFreq = kRuntimeFreq;
    std::uint64_t subConnectId = 0;
    std::uint64_t portalConnectId = 0;
    std::uint32_t subFrom = 0;
    std::uint32_t subTo = 0;
    std::uint32_t portalFrom = 0;
    std::uint32_t portalTo = 0;
    float seaLevel = 0.0f;
    noise::CurlParams curl;
    TestOrientation orient;
};

Scene makeScene(const std::string& mapId = kMapId,
                double runtimeFreq = kRuntimeFreq) {
    Scene s;
    s.mapId = mapId;
    s.runtimeFreq = runtimeFreq;
    s.curl.frequency = kCurlFreq;
    s.curl.amplitude = kCurlAmp;

    const noise::MapConfig cfg = makePlanConfig(mapId, runtimeFreq);
    auto compiled = noise::NoiseStackCompiler::compile(cfg, compileOpts(), kGenSeed);
    REQUIRE(compiled.ok());
    s.yamlHash = compiled.value().yaml_hash;
    s.genSeed = compiled.value().generator_seed;

    noise::EvaluatorOptions eo = makeEvalOptions(s.curl, &s.orient);
    auto created = noise::NoiseStackEvaluator::create(std::move(compiled.value()), eo);
    REQUIRE(created.ok());
    noise::NoiseStackEvaluator ev = std::move(created.value());

    auto tinRes = tin_ns::buildSyntheticCylinderTin(
        kLatBands, kLonBands, [&](const CylCoord& p) {
            return static_cast<double>(ev.evaluate_bake(p));
        });
    REQUIRE(tinRes.ok());
    s.tin = std::move(tinRes.value());
    REQUIRE(s.tin.vertices.size() == kVertexCount);
    REQUIRE(s.tin.faces.size() == kFaceCount);

    // Two kind != Regular exceptions that do not disturb flow routing.
    s.tin.vertices[10].kind = NodeKind::Confluence;
    s.tin.vertices[20].kind = NodeKind::Confluence;

    // Sparse erosion deltas: 2 of 96 vertices (< 10%).
    s.delta.assign(s.tin.vertices.size(), 0.0f);
    s.delta[5] = 0.25f;
    s.delta[51] = -0.125f;

    // Deterministic endpoints: edges go from high vertices into ocean nodes
    // (the three lowest-elevation vertices), so the mix cannot create a cycle.
    std::vector<std::uint32_t> order(kVertexCount);
    for (std::uint32_t i = 0; i < kVertexCount; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        const float ea = s.tin.vertices[a].baseElevation;
        const float eb = s.tin.vertices[b].baseElevation;
        return ea != eb ? ea < eb : a < b;
    });
    s.subTo = order[0];
    s.portalTo = order[2];
    s.seaLevel = s.tin.vertices[order[2]].baseElevation;
    s.subFrom = order[kVertexCount - 1];
    s.portalFrom = order[kVertexCount - 2];

    {
        flow_ns::ConnectGraph conn(s.tin);
        auto sub = conn.addSubterranean(s.subFrom, s.subTo);
        REQUIRE(sub.ok());
        s.subConnectId = static_cast<std::uint64_t>(sub.value().id());
        auto portal = conn.addPortal(s.portalFrom, s.portalTo);
        REQUIRE(portal.ok());
        s.portalConnectId = static_cast<std::uint64_t>(portal.value().id());
        auto flowRes = flow_ns::buildFlowGraph(s.tin, conn, s.seaLevel);
        REQUIRE(flowRes.ok());
        s.flow = std::move(flowRes.value());
    }
    REQUIRE(s.subConnectId != 0);
    REQUIRE(s.portalConnectId != 0);
    REQUIRE(s.subConnectId != s.portalConnectId);

    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = 42;
    pc.boundarySamples = 9;
    auto ptRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(ptRes.ok());
    s.plateMap = ptRes.value().map();
    REQUIRE(s.plateMap.plates.size() == 6);
    return s;
}

AotBake makeBakeInput(const Scene& s, TinStorage mode,
                      std::uint64_t yamlHashOverride = 0) {
    AotBake b;
    b.plateMap = s.plateMap;
    b.tin = &s.tin;
    b.flow = &s.flow;
    b.erosionDeltaByVertex = s.delta;
    b.noiseHash.yaml_hash = yamlHashOverride != 0 ? yamlHashOverride : s.yamlHash;
    b.noiseHash.generator_seed = s.genSeed;
    b.noiseHash.map_id = s.mapId;
    b.noiseHash.version = 2;
    b.tinStorage = mode;

    RiverReachInput r0;
    r0.upstream = 75;
    r0.downstream = 24;
    r0.strahler = 3;
    r0.kind = 0;
    // Seam-crossing polyline: later points exceed 2*pi (universal cover).
    r0.polyline = {CylCoord{6.20, 0.10, 0.0}, CylCoord{6.45, 0.15, 0.0},
                   CylCoord{6.70, 0.20, 0.0}};
    RiverReachInput r1;
    r1.upstream = 68;
    r1.downstream = 37;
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

VectorArena makeArena(const Scene& s, TinStorage mode,
                      std::uint64_t yamlHashOverride = 0) {
    auto r = bakeToArena(makeBakeInput(s, mode, yamlHashOverride));
    REQUIRE(r.ok());
    return std::move(r.value());
}

// Rebuilder probe: records invocations and can inject failures / bad counts.
struct RebuildProbe {
    int calls = 0;
    std::uint64_t seenSeed = 0;
    bool fail = false;
    bool wrongCount = false;
    bool wrongElevation = false;
};

runtime::TinRebuildPolicy makeRebuildPolicy(RebuildProbe& probe) {
    runtime::TinRebuildPolicy p;
    p.rebuilder = [&probe](const noise::NoiseStackEvaluator& ev,
                           std::uint64_t seed) -> core::Result<tin_ns::Tin> {
        ++probe.calls;
        probe.seenSeed = seed;
        if (probe.fail) {
            return core::Result<tin_ns::Tin>::failure("probe: forced rebuild failure");
        }
        if (probe.wrongCount) {
            return tin_ns::buildSyntheticCylinderTin(2, 3, [&](const CylCoord& q) {
                return static_cast<double>(ev.evaluate_bake(q));
            });
        }
        return tin_ns::buildSyntheticCylinderTin(
            kLatBands, kLonBands, [&](const CylCoord& q) {
                double h = static_cast<double>(ev.evaluate_bake(q));
                if (probe.wrongElevation) h += 1.0;
                return h;
            });
    };
    return p;
}

noise::CompiledPlan compileScenePlan(const Scene& s, double runtimeFreq) {
    return compileOk(makePlanConfig(s.mapId, runtimeFreq));
}

// Expected §7 composition using an independent evaluator + SparseRBF.
float expectedNoDelta(const noise::NoiseStackEvaluator& ev,
                      const runtime::SparseRBF& rbf, const CylCoord& p) {
    const float pre = ev.evaluate_bake(p) + rbf.evaluate(p) + ev.evaluate_runtime(p);
    return ev.apply_stack_post(pre);
}

}  // namespace

// ===========================================================================
// SparseRBF (runtime/rbf.hpp)
// ===========================================================================

TEST_CASE("rbf: zero points -> 0 everywhere, finite, pointCount 0") {
    std::vector<ErosionPointRecord> empty;
    auto built = runtime::SparseRBF::build(empty);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();
    CHECK(rbf.pointCount() == 0);
    CHECK(rbf.empty());
    CHECK(rbf.evaluate(CylCoord{0.0, 0.0, 0.0}) == 0.0f);
    CHECK(rbf.evaluate(CylCoord{1.234, -0.5, 0.0}) == 0.0f);
    CHECK(rbf.evaluate(CylCoord{6.2, 1.4, 0.0}) == 0.0f);
    CHECK(std::isfinite(rbf.evaluate(CylCoord{3.0, 0.3, 0.0})));
}

TEST_CASE("rbf: single point returns its deltaZ (constant field), non-finite -> 0") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{1.0, 0.2, 2.5f});
    auto built = runtime::SparseRBF::build(pts);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();
    CHECK(rbf.pointCount() == 1);
    CHECK(rbf.evaluate(CylCoord{1.0, 0.2, 0.0}) == doctest::Approx(2.5).epsilon(1e-6));
    CHECK(rbf.evaluate(CylCoord{4.0, -1.0, 0.0}) == doctest::Approx(2.5).epsilon(1e-6));
    CHECK(rbf.evaluate(CylCoord{0.0, 1.5, 0.0}) == doctest::Approx(2.5).epsilon(1e-6));
    // NaN / Inf query guard.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(rbf.evaluate(CylCoord{nan, 0.0, 0.0}) == 0.0f);
    CHECK(rbf.evaluate(CylCoord{0.0, nan, 0.0}) == 0.0f);
    CHECK(rbf.evaluate(CylCoord{inf, 0.0, 0.0}) == 0.0f);
    CHECK(rbf.evaluate(CylCoord{0.0, -inf, 0.0}) == 0.0f);
}

TEST_CASE("rbf: two points — midpoint average, monotonic decay, order independence") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{1.0, 0.0, 4.0f});
    pts.push_back(ErosionPointRecord{3.0, 0.0, -4.0f});
    auto built = runtime::SparseRBF::build(pts);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();

    const double fA = rbf.evaluate(CylCoord{1.0, 0.0, 0.0});
    const double fMid = rbf.evaluate(CylCoord{2.0, 0.0, 0.0});
    const double fB = rbf.evaluate(CylCoord{3.0, 0.0, 0.0});
    const double fNearA = rbf.evaluate(CylCoord{1.5, 0.0, 0.0});
    const double fNearB = rbf.evaluate(CylCoord{2.5, 0.0, 0.0});
    CHECK(fA > 3.0);       // strongly pulled toward +4 at sample A
    CHECK(fA < 4.0);       // but not exact (eps smoothing, finite B weight)
    CHECK(fB < -3.0);      // symmetric negative side
    CHECK(approxEq(fMid, 0.0, 1e-12));  // equal distances -> exact cancellation
    CHECK(approxEq(fNearA, -fNearB, 1e-9));  // odd symmetry about the midpoint
    CHECK(std::fabs(fNearA) > std::fabs(fMid));  // decays toward midpoint
    CHECK(std::fabs(fA) > std::fabs(fNearA));    // increases toward sample

    // Permuted input order -> bitwise identical results.
    std::vector<ErosionPointRecord> swapped = {pts[1], pts[0]};
    auto built2 = runtime::SparseRBF::build(swapped);
    REQUIRE(built2.ok());
    const double qs[] = {0.1, 1.0, 1.5, 2.0, 2.5, 3.0, 5.2};
    for (double lon : qs) {
        const CylCoord q{lon, 0.0, 0.0};
        CHECK(built.value().evaluate(q) == built2.value().evaluate(q));
    }
}

TEST_CASE("rbf: seam wrap — sample at lon ~ 2*pi influences query at lon ~ 0.1") {
    // A near the seam on the 2*pi side (+10), B far away at lon = pi (-10).
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{6.283185307179586 - 0.1, 0.0, 10.0f});
    pts.push_back(ErosionPointRecord{core::kPi, 0.0, -10.0f});
    auto built = runtime::SparseRBF::build(pts);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();

    // Query at lon 0.1 is 0.2 rad from A across the seam and ~3.04 rad from B.
    const double fSeam = rbf.evaluate(CylCoord{0.1, 0.0, 0.0});
    CHECK(fSeam > 9.0);  // dominated by A (+10), NOT by B (-10)
    // Query at lon pi is near B.
    const double fFar = rbf.evaluate(CylCoord{core::kPi, 0.0, 0.0});
    CHECK(fFar < -9.0);
    // Shifting the query by +2*pi gives the same value (periodic metric).
    CHECK(rbf.evaluate(CylCoord{0.1 + core::kTwoPi, 0.0, 0.0}) ==
          doctest::Approx(fSeam).epsilon(1e-6));
    // Shifting the query by -2*pi also wraps to the same point.
    CHECK(rbf.evaluate(CylCoord{0.1 - core::kTwoPi, 0.0, 0.0}) ==
          doctest::Approx(fSeam).epsilon(1e-6));
}

TEST_CASE("rbf: many points — deterministic bitwise across permutations, bounded") {
    std::vector<ErosionPointRecord> pts = {
        ErosionPointRecord{0.1, 0.2, 0.5f},
        ErosionPointRecord{1.2, -0.6, -0.25f},
        ErosionPointRecord{2.5, 0.9, 1.5f},
        ErosionPointRecord{4.0, -1.1, -2.0f},
        ErosionPointRecord{5.9, 0.0, 0.75f},
        ErosionPointRecord{6.1, 0.3, 1.0f},
    };
    auto a = runtime::SparseRBF::build(pts);
    REQUIRE(a.ok());
    std::vector<ErosionPointRecord> rev(pts.rbegin(), pts.rend());
    auto b = runtime::SparseRBF::build(rev);
    REQUIRE(b.ok());
    std::vector<ErosionPointRecord> shuffled = {pts[3], pts[0], pts[5], pts[1], pts[4], pts[2]};
    auto c = runtime::SparseRBF::build(shuffled);
    REQUIRE(c.ok());

    const double lons[] = {0.0, 0.3, 1.7, 3.3, 5.0, 6.25};
    const double lats[] = {-1.2, -0.2, 0.4, 1.1};
    for (double lon : lons) {
        for (double lat : lats) {
            const CylCoord q{lon, lat, 0.0};
            const float fa = a.value().evaluate(q);
            CHECK(std::isfinite(fa));
            CHECK(fa >= -2.0001f);
            CHECK(fa <= 1.5001f);
            CHECK(fa == b.value().evaluate(q));
            CHECK(fa == c.value().evaluate(q));
        }
    }
}

TEST_CASE("rbf: options validation and non-finite sample rejection") {
    std::vector<ErosionPointRecord> okPts;
    okPts.push_back(ErosionPointRecord{1.0, 0.0, 1.0f});

    runtime::RbfOptions badEps;
    badEps.epsilon = 0.0;
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badEps).ok());
    badEps.epsilon = -1.0;
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badEps).ok());
    badEps.epsilon = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badEps).ok());
    badEps.epsilon = std::numeric_limits<double>::infinity();
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badEps).ok());

    runtime::RbfOptions badRadius;
    badRadius.supportRadius = -0.1;
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badRadius).ok());
    badRadius.supportRadius = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badRadius).ok());
    badRadius.supportRadius = std::numeric_limits<double>::infinity();
    CHECK_FALSE(runtime::SparseRBF::build(okPts, badRadius).ok());

    std::vector<ErosionPointRecord> bad;
    bad.push_back(ErosionPointRecord{std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0f});
    CHECK_FALSE(runtime::SparseRBF::build(bad).ok());
    bad.clear();
    bad.push_back(ErosionPointRecord{1.0, std::numeric_limits<double>::infinity(), 1.0f});
    CHECK_FALSE(runtime::SparseRBF::build(bad).ok());
    bad.clear();
    bad.push_back(ErosionPointRecord{1.0, 0.0, std::numeric_limits<float>::quiet_NaN()});
    CHECK_FALSE(runtime::SparseRBF::build(bad).ok());
}

TEST_CASE("rbf: epsilon range guard — eps^2/reciprocal finite (F1 fix)") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{1.0, 0.2, 2.5f});

    runtime::RbfOptions opt;
    // Underflow: eps = 1e-200 -> eps^2 == 0 -> must be rejected at build.
    opt.epsilon = 1e-200;
    auto tiny = runtime::SparseRBF::build(pts, opt);
    REQUIRE_FALSE(tiny.ok());
    CHECK(contains(tiny.error(), "epsilon"));
    // Overflow: eps = 1e200 -> eps^2 == inf -> must be rejected at build.
    opt.epsilon = 1e200;
    auto huge = runtime::SparseRBF::build(pts, opt);
    REQUIRE_FALSE(huge.ok());
    CHECK(contains(huge.error(), "epsilon"));

    // Documented [G] range boundaries are accepted and evaluate to deltaZ at
    // the sample point (no weight underflow/overflow).
    CHECK(runtime::kRbfEpsilonMin == 1e-150);
    CHECK(runtime::kRbfEpsilonMax == 1e150);
    opt.epsilon = runtime::kRbfEpsilonMin;
    auto low = runtime::SparseRBF::build(pts, opt);
    REQUIRE(low.ok());
    CHECK(low.value().evaluate(CylCoord{1.0, 0.2, 0.0}) == 2.5f);
    opt.epsilon = runtime::kRbfEpsilonMax;
    auto high = runtime::SparseRBF::build(pts, opt);
    REQUIRE(high.ok());
    CHECK(high.value().evaluate(CylCoord{1.0, 0.2, 0.0}) == 2.5f);

    // Just inside/outside the [1e-150, 1e150] range.
    opt.epsilon = 1e-149;
    CHECK(runtime::SparseRBF::build(pts, opt).ok());
    opt.epsilon = 1e149;
    CHECK(runtime::SparseRBF::build(pts, opt).ok());
    opt.epsilon = 1e-151;
    CHECK_FALSE(runtime::SparseRBF::build(pts, opt).ok());
    opt.epsilon = 1e151;
    CHECK_FALSE(runtime::SparseRBF::build(pts, opt).ok());

    // supportRadius [G]: only finite >= 0 is required; the radius is never
    // squared, so any finite positive value (tiny or huge) is accepted.
    runtime::RbfOptions rad;
    rad.epsilon = 1e-3;
    rad.supportRadius = 1e-300;
    CHECK(runtime::SparseRBF::build(pts, rad).ok());
    rad.supportRadius = 1e300;
    auto hugeRad = runtime::SparseRBF::build(pts, rad);
    REQUIRE(hugeRad.ok());
    CHECK(hugeRad.value().evaluate(CylCoord{1.0, 0.2, 0.0}) == 2.5f);
}

TEST_CASE("rbf: support radius limits influence, empty-neighborhood -> 0") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{1.0, 0.0, 5.0f});
    runtime::RbfOptions opt;
    opt.supportRadius = 0.5;
    opt.epsilon = 1e-3;
    auto built = runtime::SparseRBF::build(pts, opt);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();

    CHECK(rbf.evaluate(CylCoord{1.0, 0.0, 0.0}) == doctest::Approx(5.0).epsilon(1e-6));
    CHECK(rbf.evaluate(CylCoord{1.4, 0.0, 0.0}) == doctest::Approx(5.0).epsilon(1e-6));
    CHECK(rbf.evaluate(CylCoord{1.6, 0.0, 0.0}) == 0.0f);  // d = 0.6 > 0.5
    CHECK(rbf.evaluate(CylCoord{4.0, 0.0, 0.0}) == 0.0f);
}

TEST_CASE("rbf: coincident samples average; epsilon controls sharpness; finite extreme") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{2.0, 0.0, 2.0f});
    pts.push_back(ErosionPointRecord{2.0, 0.0, 4.0f});
    auto built = runtime::SparseRBF::build(pts);
    REQUIRE(built.ok());
    CHECK(built.value().evaluate(CylCoord{2.0, 0.0, 0.0}) ==
          doctest::Approx(3.0).epsilon(1e-6));

    // Larger epsilon smooths more: at the same offset a larger eps pulls the
    // value closer to the plain mean of the two samples.
    std::vector<ErosionPointRecord> two;
    two.push_back(ErosionPointRecord{1.0, 0.0, 4.0f});
    two.push_back(ErosionPointRecord{3.0, 0.0, -4.0f});
    runtime::RbfOptions small;
    small.epsilon = 1e-4;
    runtime::RbfOptions large;
    large.epsilon = 1.0;
    auto s1 = runtime::SparseRBF::build(two, small);
    auto s2 = runtime::SparseRBF::build(two, large);
    REQUIRE(s1.ok());
    REQUIRE(s2.ok());
    const CylCoord q{1.2, 0.0, 0.0};
    CHECK(std::fabs(s1.value().evaluate(q)) > std::fabs(s2.value().evaluate(q)));

    // Extreme finite inputs stay finite.
    std::vector<ErosionPointRecord> big;
    big.push_back(ErosionPointRecord{0.0, 0.0, 1.0e30f});
    auto b = runtime::SparseRBF::build(big);
    REQUIRE(b.ok());
    CHECK(std::isfinite(b.value().evaluate(CylCoord{3.0, 1.0, 0.0})));
    CHECK(std::isfinite(b.value().evaluate(CylCoord{1e300, 1e300, 0.0})));
}

TEST_CASE("rbf: cylindrical metric — lat difference counts, z ignored") {
    std::vector<ErosionPointRecord> pts;
    pts.push_back(ErosionPointRecord{2.0, 0.0, 5.0f});
    auto built = runtime::SparseRBF::build(pts);
    REQUIRE(built.ok());
    const runtime::SparseRBF& rbf = built.value();
    // One sample -> constant 5 regardless of lat/z...
    CHECK(rbf.evaluate(CylCoord{2.0, 1.0, 9.0}) == doctest::Approx(5.0).epsilon(1e-6));
    // ... but with a second sample lat participates in the distance.
    std::vector<ErosionPointRecord> two;
    two.push_back(ErosionPointRecord{2.0, 0.0, 5.0f});
    two.push_back(ErosionPointRecord{2.0, 1.0, -5.0f});
    auto b2 = runtime::SparseRBF::build(two);
    REQUIRE(b2.ok());
    CHECK(b2.value().evaluate(CylCoord{2.0, 0.0, 0.0}) > 4.0);
    CHECK(b2.value().evaluate(CylCoord{2.0, 1.0, 0.0}) < -4.0);
    CHECK(approxEq(b2.value().evaluate(CylCoord{2.0, 0.5, 0.0}), 0.0, 1e-12));
    // z is auxiliary and not part of the metric: same lon/lat, different z.
    CHECK(b2.value().evaluate(CylCoord{2.0, 0.0, 123.0}) ==
          b2.value().evaluate(CylCoord{2.0, 0.0, 0.0}));
}

TEST_CASE("rbf: overflow-safe weights — eps=1e-150 + extreme deltaZ finite/~deltaZ (W19 F12)") {
    runtime::RbfOptions opt;
    opt.epsilon = 1e-150;  // documented lower bound: raw w = 1/(d^2+eps^2) ~ 1e300

    // Single sample: with raw weights w*deltaZ overflows double to +inf for
    // deltaZ >= ~1e8 (inf/inf -> NaN -> old code returned 0.0f instead of
    // deltaZ). The scaled accumulation must return deltaZ (finite, nonzero).
    for (float deltaZ : {1.0e30f, 3.0e38f}) {
        std::vector<ErosionPointRecord> pts;
        pts.push_back(ErosionPointRecord{0.0, 0.0, deltaZ});
        auto built = runtime::SparseRBF::build(pts, opt);
        REQUIRE(built.ok());
        const float atSample = built.value().evaluate(CylCoord{0.0, 0.0, 0.0});
        const float farPoint = built.value().evaluate(CylCoord{3.0, 1.0, 0.0});
        CHECK(std::isfinite(atSample));
        CHECK(std::isfinite(farPoint));
        CHECK(atSample == doctest::Approx(static_cast<double>(deltaZ)).epsilon(1e-5));
        CHECK(farPoint == doctest::Approx(static_cast<double>(deltaZ)).epsilon(1e-5));
    }

    // Two extreme samples: near a sample the result is ~that sample's deltaZ;
    // at the equal-distance midpoint the weights cancel exactly -> 0.
    {
        std::vector<ErosionPointRecord> pts;
        pts.push_back(ErosionPointRecord{0.0, 0.0, 1.0e30f});
        pts.push_back(ErosionPointRecord{0.5, 0.0, -1.0e30f});
        auto built = runtime::SparseRBF::build(pts, opt);
        REQUIRE(built.ok());
        const runtime::SparseRBF& rbf = built.value();
        const float nearA = rbf.evaluate(CylCoord{0.0, 0.0, 0.0});
        const float nearB = rbf.evaluate(CylCoord{0.5, 0.0, 0.0});
        const float mid = rbf.evaluate(CylCoord{0.25, 0.0, 0.0});
        CHECK(std::isfinite(nearA));
        CHECK(std::isfinite(nearB));
        CHECK(std::isfinite(mid));
        CHECK(nearA == doctest::Approx(1.0e30).epsilon(1e-5));
        CHECK(nearB == doctest::Approx(-1.0e30).epsilon(1e-5));
        CHECK(mid == 0.0f);
        // Deterministic across repeated evaluations (canonical order).
        CHECK(rbf.evaluate(CylCoord{0.25, 0.0, 0.0}) == mid);
    }

    // Ordinary epsilon still matches the plain IDW formula (no regression).
    {
        runtime::RbfOptions normal;
        normal.epsilon = 1e-3;
        std::vector<ErosionPointRecord> pts;
        pts.push_back(ErosionPointRecord{1.0, 0.0, 4.0f});
        pts.push_back(ErosionPointRecord{3.0, 0.0, -4.0f});
        auto built = runtime::SparseRBF::build(pts, normal);
        REQUIRE(built.ok());
        const double d0 = 0.5;
        const double d1 = 1.5;
        const double w0 = 1.0 / (d0 * d0 + 1e-6);
        const double w1 = 1.0 / (d1 * d1 + 1e-6);
        const double expected = (w0 * 4.0 + w1 * -4.0) / (w0 + w1);
        const float got = built.value().evaluate(CylCoord{1.5, 0.0, 0.0});
        CHECK(got == doctest::Approx(expected).epsilon(1e-6));
    }
}

// ===========================================================================
// Fixture sanity (W4 compile + W6 eval + W10 plates + W8 TIN + W9 flow + W11)
// ===========================================================================

TEST_CASE("fixture: synthetic W12 scene builds (plates, TIN, mixed flow, sparse/full arena)") {
    const Scene s = makeScene();
    CHECK(s.yamlHash != 0);
    CHECK(s.genSeed == kGenSeed);
    CHECK(s.mapId == kMapId);
    CHECK(s.plateMap.plates.size() == 6);
    CHECK(s.plateMap.boundaries.size() >= 1);
    CHECK(s.tin.vertices.size() == kVertexCount);
    CHECK(s.tin.faces.size() == kFaceCount);
    CHECK(s.flow.nodes.size() == kVertexCount);
    std::size_t subEdges = 0;
    std::size_t surfaceEdges = 0;
    for (const tin_ns::FlowEdge& e : s.flow.edges) {
        if (e.kind == FlowEdgeKind::Subterranean && e.medium_type == 1) ++subEdges;
        if (e.kind == FlowEdgeKind::Subterranean && e.medium_type == 2) ++subEdges;
        if (e.kind == FlowEdgeKind::Surface) ++surfaceEdges;
    }
    CHECK(subEdges == 2);
    CHECK(surfaceEdges > 0);

    const VectorArena sparse = makeArena(s, TinStorage::Sparse);
    const VectorArena full = makeArena(s, TinStorage::Full);
    CHECK(sparse.tin_storage == kTinStorageSparse);
    CHECK(full.tin_storage == kTinStorageFull);
    CHECK(sparse.tinVertices.size() == 4);  // ids 5, 10, 20, 51
    CHECK(sparse.tinFaces.empty());
    CHECK(sparse.tinVertexTotal == kVertexCount);
    CHECK(full.tinVertices.size() == kVertexCount);
    CHECK(full.tinFaces.size() == kFaceCount);
    CHECK(sparse.noiseHash.has_value());
    CHECK(sparse.noiseHash.value().yaml_hash == s.yamlHash);
    CHECK(sparse.noiseHash.value().generator_seed == s.genSeed);
    CHECK(noiseMapIdString(sparse.noiseHash.value()) == kMapId);
    CHECK(sparse.riverReaches.size() == 2);
    CHECK(sparse.erosionPoints.size() == 2);
    CHECK(sparse.polylinePoints.size() >= 6);
}

// ===========================================================================
// RuntimeChunkGen::create — valid path & NOISE_STACK_HASH gate (B8/B18)
// ===========================================================================

TEST_CASE("chunkgen: valid sparse arena + rebuilder -> created, gate verified") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    const runtime::RuntimeChunkGen& gen = created.value();
    CHECK(probe.calls == 1);
    CHECK(probe.seenSeed == s.genSeed);
    CHECK(gen.vertexCount() == kVertexCount);
    CHECK(gen.tinStorage() == kTinStorageSparse);
    CHECK(gen.rbf().pointCount() == 2);
    CHECK(&gen.arena() == &arena);

    auto generated = gen.generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();
    CHECK(r.hash_verified == true);
    CHECK(r.yaml_hash == s.yamlHash);
    CHECK(r.generator_seed == s.genSeed);
    CHECK(r.map_id == kMapId);
    CHECK(r.tin_storage == kTinStorageSparse);
    CHECK(r.vertices.size() == kVertexCount);
    CHECK(r.faces.size() == kFaceCount);
    CHECK(r.rivers.size() == 2);
    CHECK(r.caves.size() == 2);
}

TEST_CASE("chunkgen: metadata cached at create; NOISE_STACK_HASH reset after create is harmless (F3 fix)") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());

    // Mutate the non-const arena after create(): drop NOISE_STACK_HASH.
    // generate() must use the metadata cached at create(), not arena.noiseHash.
    arena.noiseHash.reset();
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();
    CHECK(r.hash_verified == true);
    CHECK(r.yaml_hash == s.yamlHash);
    CHECK(r.generator_seed == s.genSeed);
    CHECK(r.map_id == kMapId);
    CHECK(r.tin_storage == kTinStorageSparse);
    CHECK(r.vertices.size() == kVertexCount);
    CHECK(r.faces.size() == kFaceCount);
    CHECK(r.rivers.size() == 2);
    CHECK(r.caves.size() == 2);
}

TEST_CASE("gate B18: yaml_hash mismatch -> failure, no rebuilder work, no partial result") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    arena.noiseHash->yaml_hash ^= 1ULL;
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE_FALSE(created.ok());
    CHECK(contains(created.error(), "yaml_hash"));
    CHECK(contains(created.error(), "B18"));
    CHECK(probe.calls == 0);
}

TEST_CASE("gate B8: generator_seed mismatch -> failure before any work") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    arena.noiseHash->generator_seed ^= 0x10ULL;
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE_FALSE(created.ok());
    CHECK(contains(created.error(), "generator_seed"));
    CHECK(contains(created.error(), "B8"));
    CHECK(probe.calls == 0);
}

TEST_CASE("gate: NOISE_STACK_HASH version != 2, missing hash, tampered arena -> failure") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);

    // version != 2
    {
        VectorArena arena = base;
        arena.noiseHash->version = 1;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "invariants"));
        CHECK(contains(created.error(), "version"));
        CHECK(probe.calls == 0);
    }
    // missing NOISE_STACK_HASH
    {
        VectorArena arena = base;
        arena.noiseHash.reset();
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "NOISE_STACK_HASH missing"));
        CHECK(probe.calls == 0);
    }
    // tampered arena: EROSION_POINT lon out of canonical range (B5)
    {
        VectorArena arena = base;
        arena.erosionPoints[0].lon = 7.0;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "invariants"));
        CHECK(contains(created.error(), "EROSION_POINT"));
        CHECK(probe.calls == 0);
    }
    // tampered arena: bad tin_storage code
    {
        VectorArena arena = base;
        arena.tin_storage = 7;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, {});
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "tin_storage"));
    }
}

TEST_CASE("gate: map_id mismatch -> failure with both map ids") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    // Valid canonical map_id text: "other_map" NUL-padded to 32 bytes.
    std::memset(arena.noiseHash->map_id, 0, sizeof(arena.noiseHash->map_id));
    std::memcpy(arena.noiseHash->map_id, "other_map", 9);
    REQUIRE(validateArenaInvariants(arena).ok());
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE_FALSE(created.ok());
    CHECK(contains(created.error(), "map_id mismatch"));
    CHECK(contains(created.error(), "riftfall_w12"));
    CHECK(contains(created.error(), "other_map"));
    CHECK(probe.calls == 0);
}

TEST_CASE("gate: B7 density / full tamper / empty sparse total -> failure") {
    const Scene s = makeScene();
    const VectorArena full = makeArena(s, TinStorage::Full);

    // B7 density violation in Full mode (all 96 deltas nonzero).
    {
        VectorArena arena = full;
        for (auto& v : arena.tinVertices) v.erosionDelta = 1.0f;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, {});
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "B7 density"));
    }
    // Sparse arena with tin_vertex_total == 0 and no exceptions.
    {
        const VectorArena sparse = makeArena(s, TinStorage::Sparse);
        VectorArena arena = sparse;
        arena.tinVertices.clear();
        arena.tinVertexTotal = 0;
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "tin_vertex_total == 0"));
        CHECK(probe.calls == 0);
    }
}

TEST_CASE("error: RBF options invalid and evaluator create failure (empty params)") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    // Invalid RBF options fail create before the evaluator.
    {
        runtime::RbfOptions bad;
        bad.epsilon = 0.0;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), bad,
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "epsilon"));
        CHECK(probe.calls == 0);
    }
    // Compiled without the parse hook -> layer params are empty -> W6 create
    // fails; hash is identical (canonical raw config), so the gate passes and
    // the evaluator failure is what rejects create.
    {
        const noise::MapConfig cfg = makePlanConfig(s.mapId, s.runtimeFreq);
        auto noHook = noise::NoiseStackCompiler::compile(cfg, compileOptsNoHook(), kGenSeed);
        REQUIRE(noHook.ok());
        REQUIRE(noHook.value().yaml_hash == s.yamlHash);
        REQUIRE(noHook.value().generator_seed == s.genSeed);
        REQUIRE(noHook.value().layers[0].params.has_value() == false);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(noHook.value()), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "evaluator"));
        CHECK(contains(created.error(), "params"));
        CHECK(probe.calls == 0);
    }
}

// ===========================================================================
// W19 F13: validate_plan in RuntimeChunkGen::create (fail before heavy work)
// ===========================================================================

TEST_CASE("validate_plan: malformed plan fails create before RBF/evaluator/TIN work (W19 F13)") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    // (a) duplicate layer id -> rule 11; arena gates pass (hash/seed/map_id
    // untouched), RBF/evaluator/TIN are never reached, rebuilder calls == 0.
    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        REQUIRE(plan.layers.size() >= 2);
        plan.layers[1].id = plan.layers[0].id;
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "noise_evaluator/validate_plan"));
        CHECK(contains(created.error(), "rule 11"));
        CHECK(contains(created.error(), "duplicate layer id"));
        CHECK(probe.calls == 0);
    }

    // (b) first layer apply.mode != Set -> rule 2; no rebuild.
    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        REQUIRE(!plan.layers.empty());
        plan.layers[0].apply.mode = noise::ApplyMode::Add;
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "noise_evaluator/validate_plan"));
        CHECK(contains(created.error(), "rule 2"));
        CHECK(probe.calls == 0);
    }

    // (c) valid compiled plan still passes create() (no regression).
    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE(created.ok());
        CHECK(probe.calls == 1);
    }
}

// ===========================================================================
// Full vs Sparse TIN rebuild (Q4)
// ===========================================================================

TEST_CASE("full: restores exact vertices, faces, kinds and erosionDelta without rebuilder") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Full);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    // No TinRebuilder: Full does not need one (empty policy).
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();

    REQUIRE(r.vertices.size() == kVertexCount);
    REQUIRE(r.faces.size() == kFaceCount);
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const runtime::ChunkVertex& v = r.vertices[i];
        CHECK(v.id == i);
        CHECK(v.lon == s.tin.vertices[i].pos.lon);
        CHECK(v.lat == s.tin.vertices[i].pos.lat);
        CHECK(v.baseElevation == s.tin.vertices[i].baseElevation);
        CHECK(v.erosionDelta == s.delta[i]);
        if (i == 10 || i == 20) {
            CHECK(v.kind == NodeKind::Confluence);
        } else {
            CHECK(v.kind == NodeKind::Regular);
        }
    }
    for (std::size_t fi = 0; fi < kFaceCount; ++fi) {
        CHECK(r.faces[fi].v0 == s.tin.faces[fi].v0);
        CHECK(r.faces[fi].v1 == s.tin.faces[fi].v1);
        CHECK(r.faces[fi].v2 == s.tin.faces[fi].v2);
    }
    CHECK(r.vertices[5].erosionDelta == 0.25f);
    CHECK(r.vertices[51].erosionDelta == -0.125f);
}

TEST_CASE("sparse: missing rebuilder -> failure; present rebuilder called once with seed") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, {});
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "TinRebuilder"));
    }
    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE(created.ok());
        CHECK(probe.calls == 1);
        CHECK(probe.seenSeed == kGenSeed);
        auto generated = created.value().generate();
        REQUIRE(generated.ok());
        const runtime::ChunkResult& r = generated.value();
        REQUIRE(r.vertices.size() == kVertexCount);
        REQUIRE(r.faces.size() == kFaceCount);
        // Sparse exceptions overlaid by id: kinds + deltas.
        for (std::uint32_t i = 0; i < kVertexCount; ++i) {
            if (i == 10 || i == 20) {
                CHECK(r.vertices[i].kind == NodeKind::Confluence);
            } else {
                CHECK(r.vertices[i].kind == NodeKind::Regular);
            }
            if (i == 5) CHECK(r.vertices[i].erosionDelta == 0.25f);
            else if (i == 51) CHECK(r.vertices[i].erosionDelta == -0.125f);
            else CHECK(r.vertices[i].erosionDelta == 0.0f);
        }
    }
}

TEST_CASE("sparse: no exceptions == base bake + RBF + runtime (+ post)") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    arena.tinVertices.clear();  // no exceptions
    REQUIRE(validateArenaInvariants(arena).ok());

    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();
    REQUIRE(r.vertices.size() == kVertexCount);

    noise::CompiledPlan expectedPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRes = noise::NoiseStackEvaluator::create(
        std::move(expectedPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRes.ok());
    auto rbfRes = runtime::SparseRBF::build(arena.erosionPoints);
    REQUIRE(rbfRes.ok());

    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const runtime::ChunkVertex& v = r.vertices[i];
        CHECK(v.kind == NodeKind::Regular);
        CHECK(v.erosionDelta == 0.0f);
        const CylCoord p{s.tin.vertices[i].pos.lon, s.tin.vertices[i].pos.lat, 0.0};
        const float exp = expectedNoDelta(evRes.value(), rbfRes.value(), p);
        CHECK(approxEq(v.height, exp, 1e-5));
        CHECK(approxEq(v.h_bake, evRes.value().evaluate_bake(p), 0.0));
        CHECK(approxEq(v.h_rbf, rbfRes.value().evaluate(p), 0.0));
        CHECK(approxEq(v.h_detail, evRes.value().evaluate_runtime(p), 0.0));
    }
}

TEST_CASE("sparse: invalid exception id, wrong rebuilt count, coordinate/elevation mismatch") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);

    // (a) exception id out of range -> arena invariant failure.
    {
        VectorArena arena = base;
        arena.tinVertices.back().id = 200;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "invariants"));
        CHECK(probe.calls == 0);
    }
    // (b) exception id within tin_vertex_total but beyond rebuilt TIN count.
    {
        VectorArena arena = base;
        arena.tinVertexTotal = 100;
        arena.tinVertices.back().id = 99;
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "vertex count"));
    }
    // (c) exception coordinates disagree with rebuilt TIN (id 5).
    {
        VectorArena arena = base;
        arena.tinVertices[0].lon = core::wrapLon(arena.tinVertices[0].lon + 0.01);
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "coordinates"));
    }
    // (d) exception elevation disagrees with rebuilt TIN.
    {
        VectorArena arena = base;
        arena.tinVertices[0].elevation += 1.0f;
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "elevation"));
    }
}

TEST_CASE("sparse: rebuild failure and wrong-count rebuild propagate as failures") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        probe.fail = true;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "TIN rebuild failed"));
        CHECK(contains(created.error(), "forced rebuild failure"));
        CHECK(probe.calls == 1);
    }
    {
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        probe.wrongCount = true;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "vertex count"));
    }
    {
        // Rebuilt TIN shapes differ in elevation -> consistency check fails.
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        probe.wrongElevation = true;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "elevation"));
    }
}

TEST_CASE("sparse: rebuild result is re-validated through Tin::build (F2 fix)") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    // (a) rebuilder returns a TIN with an out-of-range face index.
    {
        runtime::TinRebuildPolicy policy;
        policy.rebuilder = [](const noise::NoiseStackEvaluator& ev,
                              std::uint64_t) -> core::Result<tin_ns::Tin> {
            auto r = tin_ns::buildSyntheticCylinderTin(
                kLatBands, kLonBands, [&](const CylCoord& q) {
                    return static_cast<double>(ev.evaluate_bake(q));
                });
            if (!r.ok()) return r;
            tin_ns::Tin t = std::move(r.value());
            t.faces[0].v2 = 9999;  // OOB face index
            return core::Result<tin_ns::Tin>::success(std::move(t));
        };
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, policy);
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "TIN validation failed"));
        CHECK(contains(created.error(), "out of range"));
    }
    // (b) rebuilder returns a TIN with a duplicate-vertex face.
    {
        runtime::TinRebuildPolicy policy;
        policy.rebuilder = [](const noise::NoiseStackEvaluator& ev,
                              std::uint64_t) -> core::Result<tin_ns::Tin> {
            auto r = tin_ns::buildSyntheticCylinderTin(
                kLatBands, kLonBands, [&](const CylCoord& q) {
                    return static_cast<double>(ev.evaluate_bake(q));
                });
            if (!r.ok()) return r;
            tin_ns::Tin t = std::move(r.value());
            t.faces[0].v1 = t.faces[0].v0;  // duplicate vertex
            return core::Result<tin_ns::Tin>::success(std::move(t));
        };
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, policy);
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "TIN validation failed"));
        CHECK(contains(created.error(), "duplicate"));
    }
    // (c) rebuilder returns non-canonical ids (!= index) with vertices in
    // position order: Tin::build normalizes id = index, the overlay by sparse
    // record ids addresses the same positions, and the success path holds.
    {
        runtime::TinRebuildPolicy policy;
        policy.rebuilder = [](const noise::NoiseStackEvaluator& ev,
                              std::uint64_t) -> core::Result<tin_ns::Tin> {
            auto r = tin_ns::buildSyntheticCylinderTin(
                kLatBands, kLonBands, [&](const CylCoord& q) {
                    return static_cast<double>(ev.evaluate_bake(q));
                });
            if (!r.ok()) return r;
            tin_ns::Tin t = std::move(r.value());
            const std::uint32_t n =
                static_cast<std::uint32_t>(t.vertices.size());
            for (std::size_t i = 0; i < t.vertices.size(); ++i) {
                t.vertices[i].id = n - static_cast<std::uint32_t>(i);
            }
            return core::Result<tin_ns::Tin>::success(std::move(t));
        };
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, policy);
        REQUIRE(created.ok());
        auto generated = created.value().generate();
        REQUIRE(generated.ok());
        const runtime::ChunkResult& r = generated.value();
        REQUIRE(r.vertices.size() == kVertexCount);
        REQUIRE(r.faces.size() == kFaceCount);
        for (std::uint32_t i = 0; i < kVertexCount; ++i) {
            CHECK(r.vertices[i].id == i);  // normalized by Tin::build
            if (i == 10 || i == 20) {
                CHECK(r.vertices[i].kind == NodeKind::Confluence);
            } else {
                CHECK(r.vertices[i].kind == NodeKind::Regular);
            }
            if (i == 5) CHECK(r.vertices[i].erosionDelta == 0.25f);
            else if (i == 51) CHECK(r.vertices[i].erosionDelta == -0.125f);
            else CHECK(r.vertices[i].erosionDelta == 0.0f);
        }
    }
}

// ===========================================================================
// §7 h composition / B17 / determinism
// ===========================================================================

TEST_CASE("h: composition matches apply_stack_post(bake + RBF + runtime) + sparse delta") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();

    noise::CompiledPlan expectedPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRes = noise::NoiseStackEvaluator::create(
        std::move(expectedPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRes.ok());
    auto rbfRes = runtime::SparseRBF::build(arena.erosionPoints);
    REQUIRE(rbfRes.ok());

    const std::uint32_t idxs[] = {0, 5, 10, 20, 51, 95};
    for (std::uint32_t i : idxs) {
        const runtime::ChunkVertex& v = r.vertices[i];
        const CylCoord p{s.tin.vertices[i].pos.lon, s.tin.vertices[i].pos.lat, 0.0};
        const float hb = evRes.value().evaluate_bake(p);
        const float hr = rbfRes.value().evaluate(p);
        const float hd = evRes.value().evaluate_runtime(p);
        const float post = evRes.value().apply_stack_post(hb + hr + hd);
        const float expDelta = (i == 5) ? 0.25f : (i == 51) ? -0.125f : 0.0f;
        CHECK(v.h_bake == hb);
        CHECK(v.h_rbf == hr);
        CHECK(v.h_detail == hd);
        CHECK(approxEq(v.height, post + expDelta, 1e-5));
        CHECK(v.erosionDelta == expDelta);
        CHECK(std::isfinite(v.height));
    }
    // All vertices finite and composed from their fields.
    for (const runtime::ChunkVertex& v : r.vertices) {
        CHECK(std::isfinite(v.h_bake));
        CHECK(std::isfinite(v.h_rbf));
        CHECK(std::isfinite(v.h_detail));
        CHECK(std::isfinite(v.height));
        // Decomposition fields are the pre-post inputs; height is post + delta.
        const float expPost = created.value().evaluator().apply_stack_post(
            v.h_bake + v.h_rbf + v.h_detail);
        CHECK(approxEq(v.height, expPost + v.erosionDelta, 1e-5));
    }
}

TEST_CASE("h: sparse delta is an exact per-vertex correction added after stack.post") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);

    // Reference arena: remove the two erosionDelta exceptions (keep kinds).
    VectorArena noDelta = base;
    noDelta.tinVertices.erase(
        std::remove_if(noDelta.tinVertices.begin(), noDelta.tinVertices.end(),
                       [](const TinVertexRecord& v) { return v.id == 5 || v.id == 51; }),
        noDelta.tinVertices.end());
    REQUIRE(noDelta.tinVertices.size() == 2);
    REQUIRE(validateArenaInvariants(noDelta).ok());

    noise::CompiledPlan planA = compileScenePlan(s, s.runtimeFreq);
    noise::CompiledPlan planB = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probeA;
    RebuildProbe probeB;
    auto genA = runtime::RuntimeChunkGen::create(
        base, std::move(planA), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probeA));
    auto genB = runtime::RuntimeChunkGen::create(
        noDelta, std::move(planB), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probeB));
    REQUIRE(genA.ok());
    REQUIRE(genB.ok());
    auto resA = genA.value().generate();
    auto resB = genB.value().generate();
    REQUIRE(resA.ok());
    REQUIRE(resB.ok());

    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const float diff = resA.value().vertices[i].height - resB.value().vertices[i].height;
        float expected = 0.0f;
        if (i == 5) expected = 0.25f;
        if (i == 51) expected = -0.125f;
        CHECK(approxEq(diff, expected, 1e-6));
        // Kinds are identical (exceptions id 10/20 present in both).
        CHECK(resA.value().vertices[i].kind == resB.value().vertices[i].kind);
    }
}

TEST_CASE("h: deterministic 2x generate (bitwise equal result), fields finite") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto r1 = created.value().generate();
    auto r2 = created.value().generate();
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    CHECK(r1.value() == r2.value());
    for (const auto& v : r1.value().vertices) {
        CHECK(std::isfinite(v.height));
    }
    // Two independent generators over the same inputs agree too.
    noise::CompiledPlan plan2 = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe2;
    auto created2 = runtime::RuntimeChunkGen::create(
        arena, std::move(plan2), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe2));
    REQUIRE(created2.ok());
    auto r3 = created2.value().generate();
    REQUIRE(r3.ok());
    CHECK(r1.value() == r3.value());
}

TEST_CASE("h: post ops bound heights; clamp/terrace active on final h") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    for (const auto& v : generated.value().vertices) {
        // stack.post clamps to [-4, 4]; sparse delta is added after post.
        const float post = v.height - v.erosionDelta;
        CHECK(post >= -4.0001f);
        CHECK(post <= 4.0001f);
    }
}

TEST_CASE("h: stack.post terrace isolated [terrace w=1, clamp] — terrace visibly active (F4b)") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);
    using PV = noise::ParamValue;

    noise::MapConfig cfgTerrace = makePlanConfig(s.mapId, s.runtimeFreq);
    {
        noise::PostOpSpec terrace;
        terrace.op = "terrace";
        terrace.weight = 1.0;
        terrace.params = PV::map({{"steps", PV::number(4.0)},
                                  {"min", PV::number(-4.0)},
                                  {"max", PV::number(4.0)}});
        noise::PostOpSpec clamp;
        clamp.op = "clamp";
        clamp.weight = 1.0;
        clamp.params = PV::map({{"min", PV::number(-4.0)},
                                {"max", PV::number(4.0)}});
        cfgTerrace.post = {terrace, clamp};
    }
    auto compiledTerrace =
        noise::NoiseStackCompiler::compile(cfgTerrace, compileOpts(), kGenSeed);
    REQUIRE(compiledTerrace.ok());
    const std::uint64_t terraceHash = compiledTerrace.value().yaml_hash;

    noise::MapConfig cfgClamp = makePlanConfig(s.mapId, s.runtimeFreq);
    {
        noise::PostOpSpec clamp;
        clamp.op = "clamp";
        clamp.weight = 1.0;
        clamp.params = PV::map({{"min", PV::number(-4.0)},
                                {"max", PV::number(4.0)}});
        cfgClamp.post = {clamp};
    }
    auto compiledClamp =
        noise::NoiseStackCompiler::compile(cfgClamp, compileOpts(), kGenSeed);
    REQUIRE(compiledClamp.ok());
    const std::uint64_t clampHash = compiledClamp.value().yaml_hash;
    REQUIRE(terraceHash != clampHash);

    VectorArena arenaT = base;
    arenaT.noiseHash->yaml_hash = terraceHash;
    REQUIRE(validateArenaInvariants(arenaT).ok());
    RebuildProbe probeT;
    auto genT = runtime::RuntimeChunkGen::create(
        arenaT, std::move(compiledTerrace.value()),
        makeEvalOptions(s.curl, &s.orient), {}, makeRebuildPolicy(probeT));
    REQUIRE(genT.ok());
    auto resT = genT.value().generate();
    REQUIRE(resT.ok());

    VectorArena arenaC = base;
    arenaC.noiseHash->yaml_hash = clampHash;
    REQUIRE(validateArenaInvariants(arenaC).ok());
    RebuildProbe probeC;
    auto genC = runtime::RuntimeChunkGen::create(
        arenaC, std::move(compiledClamp.value()),
        makeEvalOptions(s.curl, &s.orient), {}, makeRebuildPolicy(probeC));
    REQUIRE(genC.ok());
    auto resC = genC.value().generate();
    REQUIRE(resC.ok());

    const auto& vt = resT.value().vertices;
    const auto& vc = resC.value().vertices;
    REQUIRE(vt.size() == kVertexCount);
    REQUIRE(vc.size() == kVertexCount);

    int terraceActive = 0;
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const float pre = vt[i].h_bake + vt[i].h_rbf + vt[i].h_detail;
        const float expT = genT.value().evaluator().apply_stack_post(pre);
        const float expC = std::clamp(pre, -4.0f, 4.0f);
        CHECK(approxEq(vt[i].height, expT + vt[i].erosionDelta, 1e-5));
        CHECK(approxEq(vc[i].height, expC + vc[i].erosionDelta, 1e-5));
        // Post is isolated: pre-post fields and sparse deltas are identical.
        CHECK(vt[i].h_bake == vc[i].h_bake);
        CHECK(vt[i].h_rbf == vc[i].h_rbf);
        CHECK(vt[i].h_detail == vc[i].h_detail);
        CHECK(vt[i].erosionDelta == vc[i].erosionDelta);
        if (expT != expC) ++terraceActive;
    }
    // Terrace (steps 4 over [-4,4], weight 1) quantizes in 2-unit steps and
    // must differ from the pure clamp on at least one vertex.
    CHECK(terraceActive > 0);

    // Independent explicit formula: terrace(-4..4, steps 4) then clamp.
    int sawExplicit = 0;
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const double pre = static_cast<double>(vt[i].h_bake) +
                           static_cast<double>(vt[i].h_rbf) +
                           static_cast<double>(vt[i].h_detail);
        const double u = (pre + 4.0) / 8.0;
        const double terr = -4.0 + std::floor(u * 4.0) / 4.0 * 8.0;
        const double expected = std::clamp(terr, -4.0, 4.0);
        const double expectedNoTerrace = std::clamp(pre, -4.0, 4.0);
        if (std::fabs(expected - expectedNoTerrace) > 1e-4) {
            ++sawExplicit;
            CHECK(approxEq(vt[i].height,
                           static_cast<float>(expected) + vt[i].erosionDelta, 1e-5));
            CHECK(approxEq(vc[i].height,
                           static_cast<float>(expectedNoTerrace) + vc[i].erosionDelta,
                           1e-5));
        }
    }
    CHECK(sawExplicit > 0);
}

TEST_CASE("h: zero EROSION_POINT -> RBF 0, height = apply_stack_post(bake + runtime) + delta") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);
    arena.erosionPoints.clear();
    REQUIRE(validateArenaInvariants(arena).ok());
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    CHECK(created.value().rbf().empty());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const auto& verts = generated.value().vertices;
    REQUIRE(verts.size() == kVertexCount);
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const auto& v = verts[i];
        CHECK(v.h_rbf == 0.0f);
        const float expectedDelta = (i == 5) ? 0.25f : (i == 51) ? -0.125f : 0.0f;
        const float expPost = created.value().evaluator().apply_stack_post(
            v.h_bake + 0.0f + v.h_detail);
        CHECK(approxEq(v.height, expPost + expectedDelta, 1e-5));
    }
}

TEST_CASE("B17: runtime layer change alters h_detail/h only; bake, kinds, flow layers unchanged") {
    const Scene s = makeScene();
    const VectorArena arena1 = makeArena(s, TinStorage::Sparse);
    const VectorArena arena1Snapshot = arena1;

    noise::CompiledPlan plan1 = compileScenePlan(s, kRuntimeFreq);
    noise::CompiledPlan plan2 = compileScenePlan(s, kRuntimeFreq * 2.0);
    REQUIRE(plan1.yaml_hash != plan2.yaml_hash);
    REQUIRE(plan1.generator_seed == plan2.generator_seed);

    RebuildProbe probe1;
    auto gen1 = runtime::RuntimeChunkGen::create(
        arena1, std::move(plan1), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe1));
    REQUIRE(gen1.ok());
    auto res1 = gen1.value().generate();
    REQUIRE(res1.ok());

    // Same baked arena geometry/flow/rivers/caves, new plan identity hash.
    VectorArena arena2 = arena1;
    arena2.noiseHash->yaml_hash = plan2.yaml_hash;
    REQUIRE(validateArenaInvariants(arena2).ok());
    RebuildProbe probe2;
    auto gen2 = runtime::RuntimeChunkGen::create(
        arena2, std::move(plan2), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe2));
    REQUIRE(gen2.ok());
    auto res2 = gen2.value().generate();
    REQUIRE(res2.ok());

    const auto& a = res1.value();
    const auto& b = res2.value();
    REQUIRE(a.vertices.size() == b.vertices.size());
    CHECK(a.yaml_hash != b.yaml_hash);
    CHECK(a.generator_seed == b.generator_seed);
    int detailChanged = 0;
    int heightChanged = 0;
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        // B17: bake part / kinds / exact erosion correction are unchanged.
        CHECK(a.vertices[i].h_bake == b.vertices[i].h_bake);
        CHECK(a.vertices[i].h_rbf == b.vertices[i].h_rbf);
        CHECK(a.vertices[i].kind == b.vertices[i].kind);
        CHECK(a.vertices[i].erosionDelta == b.vertices[i].erosionDelta);
        if (a.vertices[i].h_detail != b.vertices[i].h_detail) ++detailChanged;
        if (a.vertices[i].height != b.vertices[i].height) ++heightChanged;
    }
    CHECK(detailChanged > 0);
    CHECK(heightChanged > 0);
    // Flow-derived data (rivers/caves) and TIN faces are unchanged.
    CHECK(a.faces.size() == b.faces.size());
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        CHECK(a.faces[i].v0 == b.faces[i].v0);
        CHECK(a.faces[i].v1 == b.faces[i].v1);
        CHECK(a.faces[i].v2 == b.faces[i].v2);
    }
    CHECK(a.rivers == b.rivers);
    CHECK(a.caves == b.caves);
    // arena1 was not mutated by either generator.
    CHECK(arena1 == arena1Snapshot);
}

// ===========================================================================
// Fix-R15 [G] 10: optional tectonic base (h_bake = hTect + evaluate_bake)
// ===========================================================================

namespace {

plate_ns::PlateTectonics makeTectonics(std::uint32_t plateCount,
                                       std::uint64_t structureSeed) {
    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = plateCount;
    pc.structureSeed = structureSeed;
    pc.boundarySamples = 9;
    auto res = plate_ns::PlateTectonics::build(pc);
    REQUIRE(res.ok());
    return std::move(res.value());
}

}  // namespace

TEST_CASE("tectonics: default nullptr (and explicit nullptr) keeps noise-only h_bake") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);

    // Backward compatibility: the 5-arg call (no tectonics argument) behaves
    // exactly as before, and passing nullptr explicitly is identical.
    noise::CompiledPlan planDefault = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probeDefault;
    auto genDefault = runtime::RuntimeChunkGen::create(
        arena, std::move(planDefault), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probeDefault));
    REQUIRE(genDefault.ok());
    CHECK(genDefault.value().tectonics() == nullptr);
    CHECK_FALSE(genDefault.value().hasTectonicBase());

    noise::CompiledPlan planNull = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probeNull;
    auto genNull = runtime::RuntimeChunkGen::create(
        arena, std::move(planNull), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probeNull), nullptr);
    REQUIRE(genNull.ok());
    CHECK(genNull.value().tectonics() == nullptr);
    CHECK_FALSE(genNull.value().hasTectonicBase());

    auto resDefault = genDefault.value().generate();
    auto resNull = genNull.value().generate();
    REQUIRE(resDefault.ok());
    REQUIRE(resNull.ok());
    const runtime::ChunkResult& r = resDefault.value();
    CHECK_FALSE(r.has_tectonic_base);
    CHECK(r == resNull.value());  // default param == explicit nullptr, bitwise

    noise::CompiledPlan refPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRef = noise::NoiseStackEvaluator::create(
        std::move(refPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRef.ok());
    auto rbfRef = runtime::SparseRBF::build(arena.erosionPoints);
    REQUIRE(rbfRef.ok());
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const runtime::ChunkVertex& v = r.vertices[i];
        const CylCoord p = s.tin.vertices[i].pos;
        CHECK(v.h_bake == evRef.value().evaluate_bake(p));
        CHECK(v.h_rbf == rbfRef.value().evaluate(p));
        CHECK(v.h_detail == evRef.value().evaluate_runtime(p));
        CHECK(approxEq(v.height,
                       expectedNoDelta(evRef.value(), rbfRef.value(), p) +
                           s.delta[i],
                       1e-5));
    }
}

TEST_CASE("tectonics: h_bake = hTect + evaluate_bake, h formula, parity, determinism") {
    const Scene s = makeScene();
    const VectorArena sparseArena = makeArena(s, TinStorage::Sparse);
    const VectorArena fullArena = makeArena(s, TinStorage::Full);
    const plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    REQUIRE(tect.plates().size() == 6);

    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        sparseArena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe), &tect);
    REQUIRE(created.ok());
    CHECK(probe.calls == 1);
    CHECK(created.value().tectonics() == &tect);
    CHECK(created.value().hasTectonicBase());

    auto genRes = created.value().generate();
    REQUIRE(genRes.ok());
    const runtime::ChunkResult& r = genRes.value();
    CHECK(r.has_tectonic_base);
    REQUIRE(r.vertices.size() == kVertexCount);

    noise::CompiledPlan refPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRef = noise::NoiseStackEvaluator::create(
        std::move(refPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRef.ok());
    auto rbfRef = runtime::SparseRBF::build(sparseArena.erosionPoints);
    REQUIRE(rbfRef.ok());

    int nonzeroTect = 0;
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const runtime::ChunkVertex& v = r.vertices[i];
        const CylCoord p = s.tin.vertices[i].pos;
        const float hTect = tect.hTect(p);
        const float hEval = evRef.value().evaluate_bake(p);
        // Same double-precision sum as H1Field::evaluateBake / sampleBake.
        const float expectedHBake = static_cast<float>(
            static_cast<double>(hTect) + static_cast<double>(hEval));
        CHECK(approxEq(v.h_bake, expectedHBake, 1e-6));
        CHECK(approxEq(v.h_bake, tect.hTect(p) + evRef.value().evaluate_bake(p),
                       1e-5));
        CHECK(v.h_rbf == rbfRef.value().evaluate(p));
        CHECK(approxEq(v.h_detail, evRef.value().evaluate_runtime(p), 1e-6));
        const float pre = v.h_bake + v.h_rbf + v.h_detail;
        const float expected = evRef.value().apply_stack_post(pre) + s.delta[i];
        CHECK(approxEq(v.height, expected, 1e-5));
        if (std::fabs(hTect) > 1e-3f) ++nonzeroTect;
    }
    CHECK(nonzeroTect > 0);

    // Heights include the tectonic term: compare against the noise-only path.
    noise::CompiledPlan noiseOnlyPlan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe noiseOnlyProbe;
    auto noiseOnlyGen = runtime::RuntimeChunkGen::create(
        sparseArena, std::move(noiseOnlyPlan), makeEvalOptions(s.curl, &s.orient),
        {}, makeRebuildPolicy(noiseOnlyProbe));
    REQUIRE(noiseOnlyGen.ok());
    auto noiseOnlyRes = noiseOnlyGen.value().generate();
    REQUIRE(noiseOnlyRes.ok());
    const runtime::ChunkResult& n = noiseOnlyRes.value();
    CHECK_FALSE(n.has_tectonic_base);
    int heightChanged = 0;
    int heightDiffSameSign = 0;
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const CylCoord p = s.tin.vertices[i].pos;
        const float hTect = tect.hTect(p);
        const float hEval = evRef.value().evaluate_bake(p);
        CHECK(n.vertices[i].h_bake == hEval);
        const float preTect = r.vertices[i].h_bake + r.vertices[i].h_rbf +
                              r.vertices[i].h_detail;
        const float preNoise = n.vertices[i].h_bake + n.vertices[i].h_rbf +
                               n.vertices[i].h_detail;
        const float expectedDiff = evRef.value().apply_stack_post(preTect) -
                                   evRef.value().apply_stack_post(preNoise);
        const float diff = r.vertices[i].height - n.vertices[i].height;
        CHECK(approxEq(diff, expectedDiff, 1e-5));
        CHECK(approxEq(n.vertices[i].height,
                       evRef.value().apply_stack_post(preNoise) + s.delta[i],
                       1e-5));
        if (std::fabs(diff) > 1e-4f) ++heightChanged;
        if (std::fabs(hTect) > 1e-3f && diff * hTect > 0.0f) {
            ++heightDiffSameSign;
        }
    }
    CHECK(heightChanged > 0);
    CHECK(heightDiffSameSign > 0);

    // Direct h_tect inclusion: with an identity post (no post ops), the
    // tectonic-vs-noise-only height difference is exactly hTect.
    {
        noise::MapConfig cfgT = makePlanConfig(s.mapId, s.runtimeFreq);
        cfgT.post.clear();
        auto compT =
            noise::NoiseStackCompiler::compile(cfgT, compileOpts(), kGenSeed);
        REQUIRE(compT.ok());
        const std::uint64_t noPostHash = compT.value().yaml_hash;

        VectorArena noPostArena = sparseArena;
        noPostArena.noiseHash->yaml_hash = noPostHash;
        REQUIRE(validateArenaInvariants(noPostArena).ok());

        RebuildProbe probeT;
        auto genT = runtime::RuntimeChunkGen::create(
            noPostArena, std::move(compT.value()),
            makeEvalOptions(s.curl, &s.orient), {}, makeRebuildPolicy(probeT),
            &tect);
        REQUIRE(genT.ok());
        auto resT = genT.value().generate();
        REQUIRE(resT.ok());

        noise::MapConfig cfgN = makePlanConfig(s.mapId, s.runtimeFreq);
        cfgN.post.clear();
        auto compN =
            noise::NoiseStackCompiler::compile(cfgN, compileOpts(), kGenSeed);
        REQUIRE(compN.ok());
        REQUIRE(compN.value().yaml_hash == noPostHash);
        RebuildProbe probeN;
        auto genN = runtime::RuntimeChunkGen::create(
            noPostArena, std::move(compN.value()),
            makeEvalOptions(s.curl, &s.orient), {}, makeRebuildPolicy(probeN));
        REQUIRE(genN.ok());
        auto resN = genN.value().generate();
        REQUIRE(resN.ok());

        int exactTectDiff = 0;
        for (std::uint32_t i = 0; i < kVertexCount; ++i) {
            const CylCoord p = s.tin.vertices[i].pos;
            const float hTect = tect.hTect(p);
            const float diff =
                resT.value().vertices[i].height - resN.value().vertices[i].height;
            CHECK(approxEq(diff, hTect, 1e-4));
            if (std::fabs(hTect) > 1e-3f) ++exactTectDiff;
        }
        CHECK(exactTectDiff > 0);
    }

    // Determinism: repeated generate() bitwise equal; independent generator
    // over an identical tectonic instance also bitwise equal.
    auto genRes2 = created.value().generate();
    REQUIRE(genRes2.ok());
    CHECK(genRes2.value() == r);
    plate_ns::PlateTectonics tect2 = makeTectonics(6, 42);
    noise::CompiledPlan plan2 = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe2;
    auto created2 = runtime::RuntimeChunkGen::create(
        sparseArena, std::move(plan2), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe2), &tect2);
    REQUIRE(created2.ok());
    auto genRes3 = created2.value().generate();
    REQUIRE(genRes3.ok());
    CHECK(genRes3.value() == r);

    // Sparse/full parity with a tectonic base: heights bitwise equal.
    noise::CompiledPlan planF = compileScenePlan(s, s.runtimeFreq);
    auto fullCreated = runtime::RuntimeChunkGen::create(
        fullArena, std::move(planF), makeEvalOptions(s.curl, &s.orient), {}, {},
        &tect);
    REQUIRE(fullCreated.ok());
    CHECK(fullCreated.value().hasTectonicBase());
    auto fullRes = fullCreated.value().generate();
    REQUIRE(fullRes.ok());
    const runtime::ChunkResult& f = fullRes.value();
    CHECK(f.has_tectonic_base);
    REQUIRE(f.vertices.size() == r.vertices.size());
    for (std::size_t i = 0; i < r.vertices.size(); ++i) {
        CHECK(f.vertices[i].id == r.vertices[i].id);
        CHECK(f.vertices[i].lon == r.vertices[i].lon);
        CHECK(f.vertices[i].lat == r.vertices[i].lat);
        CHECK(f.vertices[i].height == r.vertices[i].height);
        CHECK(f.vertices[i].h_bake == r.vertices[i].h_bake);
        CHECK(f.vertices[i].h_rbf == r.vertices[i].h_rbf);
        CHECK(f.vertices[i].h_detail == r.vertices[i].h_detail);
        CHECK(f.vertices[i].erosionDelta == r.vertices[i].erosionDelta);
    }
}

TEST_CASE("tectonics: N=8 plates seed 7 compose h_bake and stay deterministic") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    const plate_ns::PlateTectonics tect = makeTectonics(8, 7);
    REQUIRE(tect.plates().size() == 8);

    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe), &tect);
    REQUIRE(created.ok());
    CHECK(created.value().tectonics() == &tect);
    auto r1 = created.value().generate();
    auto r2 = created.value().generate();
    REQUIRE(r1.ok());
    REQUIRE(r2.ok());
    CHECK(r1.value() == r2.value());
    CHECK(r1.value().has_tectonic_base);

    noise::CompiledPlan refPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRef = noise::NoiseStackEvaluator::create(
        std::move(refPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRef.ok());
    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const CylCoord p = s.tin.vertices[i].pos;
        const float expected = static_cast<float>(
            static_cast<double>(tect.hTect(p)) +
            static_cast<double>(evRef.value().evaluate_bake(p)));
        CHECK(approxEq(r1.value().vertices[i].h_bake, expected, 1e-6));
        CHECK(std::isfinite(r1.value().vertices[i].height));
    }
}

TEST_CASE("tectonics: gates fail before rebuilder work with a tectonic base ptr") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);
    const plate_ns::PlateTectonics tect = makeTectonics(6, 42);

    // yaml_hash tamper -> gate failure, rebuilder never called.
    {
        VectorArena arena = base;
        arena.noiseHash->yaml_hash ^= 1ULL;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe), &tect);
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "yaml_hash"));
        CHECK(probe.calls == 0);
    }
    // generator_seed tamper -> gate failure, rebuilder never called.
    {
        VectorArena arena = base;
        arena.noiseHash->generator_seed ^= 1ULL;
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe), &tect);
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "generator_seed"));
        CHECK(probe.calls == 0);
    }
}

TEST_CASE("tectonics: sparse rebuilder base mismatch (h_tect closure) fails create (W19 F13)") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    const plate_ns::PlateTectonics tect = makeTectonics(6, 42);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    // Scene's sparse records were baked from evaluate_bake alone; a rebuilder
    // that adds h_tect produces a DIFFERENT base elevation than the records,
    // so the sparse overlay consistency check rejects create(). This is the
    // failure mode guarded by chunk_gen [G] 12: when tectonics is attached,
    // the rebuilder must close over the SAME h_tect base as the bake
    // (test_full_pipeline makeSparsePolicy does that).
    runtime::TinRebuildPolicy policy;
    int calls = 0;
    policy.rebuilder = [&](const noise::NoiseStackEvaluator& ev,
                           std::uint64_t) -> core::Result<tin_ns::Tin> {
        ++calls;
        return tin_ns::buildSyntheticCylinderTin(
            kLatBands, kLonBands, [&](const CylCoord& q) {
                return static_cast<double>(tect.hTect(q)) +
                       static_cast<double>(ev.evaluate_bake(q));
            });
    };
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {}, policy,
        &tect);
    REQUIRE_FALSE(created.ok());
    CHECK(calls == 1);
    CHECK(contains(created.error(), "elevation does not match"));
}

// ===========================================================================
// Rivers + caves attach (spec §7 lines 774-782)
// ===========================================================================

TEST_CASE("rivers: RIVER_REACH/POLYLINE_POINT attached, seam-continuous B6 preserved") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const auto& rivers = generated.value().rivers;
    REQUIRE(rivers.size() == 2);

    CHECK(rivers[0].upstream == 75);
    CHECK(rivers[0].downstream == 24);
    CHECK(rivers[0].strahler == 3);
    CHECK(rivers[0].kind == 0);
    REQUIRE(rivers[0].polyline.size() == 3);
    CHECK(rivers[0].polyline[0].lon == 6.20);
    CHECK(rivers[0].polyline[1].lon == 6.45);
    CHECK(rivers[0].polyline[2].lon == 6.70);
    CHECK(rivers[0].polyline[2].lon > core::kTwoPi);  // seam lift preserved
    CHECK(approxEq(rivers[0].polyline[1].lat, 0.15, 1e-12));
    for (std::size_t i = 1; i < rivers[0].polyline.size(); ++i) {
        CHECK(std::fabs(rivers[0].polyline[i].lon - rivers[0].polyline[i - 1].lon) <
              core::kPi);
    }

    CHECK(rivers[1].upstream == 68);
    CHECK(rivers[1].downstream == 37);
    CHECK(rivers[1].strahler == 2);
    CHECK(rivers[1].kind == 1);
    REQUIRE(rivers[1].polyline.size() == 3);
    CHECK(rivers[1].polyline[0].lon == 0.10);
    CHECK(rivers[1].polyline[1].lon == -0.15);
    CHECK(rivers[1].polyline[2].lon == -0.40);
    CHECK(rivers[1].polyline[2].lon < 0.0);  // negative seam lift preserved
    for (std::size_t i = 1; i < rivers[1].polyline.size(); ++i) {
        CHECK(std::fabs(rivers[1].polyline[i].lon - rivers[1].polyline[i - 1].lon) <
              core::kPi);
    }
}

TEST_CASE("caves: only Subterranean FLOW_EDGEs (medium 1 cave, 2 portal), surface excluded") {
    const Scene s = makeScene();
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const auto& caves = generated.value().caves;

    std::size_t subCount = 0;
    std::size_t surfaceCount = 0;
    for (const FlowEdgeRecord& e : arena.flowEdges) {
        if (e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean)) ++subCount;
        if (e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Surface)) ++surfaceCount;
    }
    CHECK(subCount == 2);
    CHECK(surfaceCount > 0);
    REQUIRE(caves.size() == subCount);

    bool sawCave = false;
    bool sawPortal = false;
    for (const runtime::SubterraneanEdge& c : caves) {
        CHECK(c.connect_id != 0);
        CHECK((c.medium_type == 1 || c.medium_type == 2));
        CHECK(std::isfinite(c.length));
        CHECK(c.length > 0.0f);
        CHECK(std::isfinite(c.slope));
        CHECK(c.polyline.empty());  // bakeToArena writes no edge geometry
        if (c.medium_type == 1) {
            sawCave = true;
            CHECK(c.connect_id == s.subConnectId);
            CHECK(c.from == s.subFrom);
            CHECK(c.to == s.subTo);
        }
        if (c.medium_type == 2) {
            sawPortal = true;
            CHECK(c.connect_id == s.portalConnectId);
            CHECK(c.from == s.portalFrom);
            CHECK(c.to == s.portalTo);
        }
    }
    CHECK(sawCave);
    CHECK(sawPortal);
    CHECK(caves[0].connect_id != caves[1].connect_id);

    // Match each cave to its arena FLOW_EDGE record (length/slope preserved).
    for (const runtime::SubterraneanEdge& c : caves) {
        bool found = false;
        for (const FlowEdgeRecord& e : arena.flowEdges) {
            if (e.kind != static_cast<std::uint8_t>(FlowEdgeKind::Subterranean)) continue;
            if (e.connect_id == c.connect_id && e.from == c.from && e.to == c.to) {
                found = true;
                CHECK(e.medium_type == c.medium_type);
                CHECK(e.length == c.length);
                CHECK(e.slope == c.slope);
            }
        }
        CHECK(found);
    }
}

TEST_CASE("caves: Subterranean FLOW_EDGE with a non-empty B6 polyline is attached verbatim (F4a)") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Sparse);

    // Append a 3-point B6-continuous polyline and attach it to the cave edge
    // (kind Subterranean, medium_type 1).
    std::size_t caveIdx = arena.flowEdges.size();
    for (std::size_t i = 0; i < arena.flowEdges.size(); ++i) {
        const FlowEdgeRecord& e = arena.flowEdges[i];
        if (e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean) &&
            e.medium_type == 1) {
            caveIdx = i;
            break;
        }
    }
    REQUIRE(caveIdx < arena.flowEdges.size());
    const std::uint32_t off =
        static_cast<std::uint32_t>(arena.polylinePoints.size());
    arena.polylinePoints.push_back(PolylinePointRecord{1.00, 0.10});
    arena.polylinePoints.push_back(PolylinePointRecord{1.15, 0.12});
    arena.polylinePoints.push_back(PolylinePointRecord{1.30, 0.15});
    arena.flowEdges[caveIdx].polylineOffset = off;
    arena.flowEdges[caveIdx].polylineLen = 3;
    REQUIRE(validateArenaInvariants(arena).ok());

    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();
    REQUIRE(r.caves.size() == 2);

    int withPolyline = 0;
    for (const runtime::SubterraneanEdge& c : r.caves) {
        CHECK(c.connect_id != 0);
        if (c.medium_type == 1) {
            REQUIRE(c.polyline.size() == 3);
            CHECK(c.polyline[0].lon == 1.00);
            CHECK(c.polyline[0].lat == doctest::Approx(0.10).epsilon(1e-12));
            CHECK(c.polyline[1].lon == 1.15);
            CHECK(c.polyline[1].lat == doctest::Approx(0.12).epsilon(1e-12));
            CHECK(c.polyline[2].lon == 1.30);
            CHECK(c.polyline[2].lat == doctest::Approx(0.15).epsilon(1e-12));
            ++withPolyline;
        } else {
            CHECK(c.polyline.empty());  // portal edge untouched
        }
    }
    CHECK(withPolyline == 1);
    // Rivers, TIN faces and surface edges are untouched by the cave polyline.
    CHECK(r.rivers.size() == 2);
    CHECK(r.faces.size() == kFaceCount);
    for (const runtime::SubterraneanEdge& c : r.caves) {
        const bool isSubEdge = (c.connect_id == s.subConnectId);
        const bool isPortalEdge = (c.connect_id == s.portalConnectId);
        CHECK(isSubEdge == (c.medium_type == 1));
        CHECK(isPortalEdge == (c.medium_type == 2));
    }
}

TEST_CASE("rivers/caves: empty sections produce empty vectors") {
    const Scene s = makeScene();
    const VectorArena base = makeArena(s, TinStorage::Sparse);

    // No RIVER_REACH -> empty rivers, caves untouched.
    {
        VectorArena arena = base;
        arena.riverReaches.clear();
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE(created.ok());
        auto generated = created.value().generate();
        REQUIRE(generated.ok());
        CHECK(generated.value().rivers.empty());
        CHECK(generated.value().caves.size() == 2);
    }
    // Remove Subterranean FLOW_EDGEs -> empty caves, rivers untouched.
    {
        VectorArena arena = base;
        arena.flowEdges.erase(
            std::remove_if(arena.flowEdges.begin(), arena.flowEdges.end(),
                           [](const FlowEdgeRecord& e) {
                               return e.kind ==
                                      static_cast<std::uint8_t>(FlowEdgeKind::Subterranean);
                           }),
            arena.flowEdges.end());
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE(created.ok());
        auto generated = created.value().generate();
        REQUIRE(generated.ok());
        CHECK(generated.value().caves.empty());
        CHECK(generated.value().rivers.size() == 2);
    }
}

// ===========================================================================
// Full vs Sparse consistency
// ===========================================================================

TEST_CASE("full vs sparse: same AotBake -> identical heights, kinds, deltas, faces") {
    const Scene s = makeScene();
    const VectorArena sparseArena = makeArena(s, TinStorage::Sparse);
    const VectorArena fullArena = makeArena(s, TinStorage::Full);

    noise::CompiledPlan planS = compileScenePlan(s, s.runtimeFreq);
    noise::CompiledPlan planF = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto sparseGen = runtime::RuntimeChunkGen::create(
        sparseArena, std::move(planS), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    auto fullGen = runtime::RuntimeChunkGen::create(
        fullArena, std::move(planF), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(sparseGen.ok());
    REQUIRE(fullGen.ok());
    CHECK(probe.calls == 1);
    auto sparseRes = sparseGen.value().generate();
    auto fullRes = fullGen.value().generate();
    REQUIRE(sparseRes.ok());
    REQUIRE(fullRes.ok());
    const auto& a = sparseRes.value();
    const auto& b = fullRes.value();

    CHECK(a.tin_storage == kTinStorageSparse);
    CHECK(b.tin_storage == kTinStorageFull);
    REQUIRE(a.vertices.size() == b.vertices.size());
    CHECK(a.faces.size() == b.faces.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        CHECK(a.vertices[i].id == b.vertices[i].id);
        CHECK(a.vertices[i].lon == b.vertices[i].lon);
        CHECK(a.vertices[i].lat == b.vertices[i].lat);
        CHECK(approxEq(a.vertices[i].height, b.vertices[i].height, 1e-6));
        CHECK(a.vertices[i].height == b.vertices[i].height);
        CHECK(a.vertices[i].kind == b.vertices[i].kind);
        CHECK(a.vertices[i].erosionDelta == b.vertices[i].erosionDelta);
        CHECK(a.vertices[i].baseElevation == b.vertices[i].baseElevation);
    }
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        CHECK(a.faces[i].v0 == b.faces[i].v0);
        CHECK(a.faces[i].v1 == b.faces[i].v1);
        CHECK(a.faces[i].v2 == b.faces[i].v2);
    }
    CHECK(a.rivers == b.rivers);
    CHECK(a.caves == b.caves);
    CHECK(a.hash_verified == b.hash_verified);
    CHECK(a.yaml_hash == b.yaml_hash);
    CHECK(a.generator_seed == b.generator_seed);
    CHECK(a.map_id == b.map_id);
}

TEST_CASE("full: NOISE_STACK_HASH gate applies identically (seed mismatch -> failure)") {
    const Scene s = makeScene();
    VectorArena arena = makeArena(s, TinStorage::Full);
    arena.noiseHash->generator_seed ^= 0xFFULL;
    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE_FALSE(created.ok());
    CHECK(contains(created.error(), "generator_seed"));
    CHECK(contains(created.error(), "B8"));
}

// ---------------------------------------------------------------------------
// W18 integration fix [G]: sparse overlay accepts BOTH storage conventions
// (delta-only: rec.elevation = rebuilt base; eroded-Tin: rec.elevation =
// base + exact delta). The exact delta is added ONCE after stack.post.
// ---------------------------------------------------------------------------

namespace {

// Simulate a W13/W14/W15 eroded bake TIN: erosion mutates baseElevation to
// base + delta at the sparse vertices, then the flow graph is rebuilt so that
// FLOW_NODE <-> TIN alignment (Fix-R14) holds for the bake.
void erodeSceneTin(Scene& s) {
    for (std::size_t i = 0; i < s.tin.vertices.size(); ++i) {
        if (s.delta[i] != 0.0f) s.tin.vertices[i].baseElevation += s.delta[i];
    }
    auto flowRes = tin_ns::buildFlowGraph(s.tin, s.seaLevel);
    REQUIRE(flowRes.ok());
    s.flow = std::move(flowRes.value());
}

}  // namespace

TEST_CASE("sparse overlay: eroded-Tin convention (elevation = base + delta) roundtrip ok") {
    Scene s = makeScene();
    erodeSceneTin(s);
    const VectorArena arena = makeArena(s, TinStorage::Sparse);
    REQUIRE(arena.tinVertices.size() == 4);  // ids 5, 10, 20, 51

    noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
    RebuildProbe probe;
    auto created = runtime::RuntimeChunkGen::create(
        arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
        makeRebuildPolicy(probe));
    REQUIRE(created.ok());
    CHECK(probe.calls == 1);
    CHECK(created.value().vertexCount() == kVertexCount);
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    const runtime::ChunkResult& r = generated.value();
    REQUIRE(r.vertices.size() == kVertexCount);

    noise::CompiledPlan expectedPlan = compileScenePlan(s, s.runtimeFreq);
    auto evRes = noise::NoiseStackEvaluator::create(
        std::move(expectedPlan), makeEvalOptions(s.curl, &s.orient));
    REQUIRE(evRes.ok());
    auto rbfRes = runtime::SparseRBF::build(arena.erosionPoints);
    REQUIRE(rbfRes.ok());

    for (std::uint32_t i = 0; i < kVertexCount; ++i) {
        const CylCoord p = s.tin.vertices[i].pos;
        const float exp = expectedNoDelta(evRes.value(), rbfRes.value(), p) + s.delta[i];
        CHECK(approxEq(r.vertices[i].height, exp, 1e-5));
        CHECK(r.vertices[i].erosionDelta == s.delta[i]);
        // The rebuilt base stays the reported base inside the chunk result.
        CHECK(r.vertices[i].baseElevation ==
              static_cast<float>(evRes.value().evaluate_bake(p)));
    }
    // Delta is applied exactly once at id 5 (+0.25), not twice.
    const float noDelta5 =
        expectedNoDelta(evRes.value(), rbfRes.value(), s.tin.vertices[5].pos);
    CHECK(approxEq(r.vertices[5].height, noDelta5 + 0.25f, 1e-5));
    CHECK_FALSE(approxEq(r.vertices[5].height, noDelta5 + 0.5f, 1e-3));
}

TEST_CASE("sparse overlay: elevation matching neither convention -> failure") {
    Scene s = makeScene();
    erodeSceneTin(s);
    const VectorArena base = makeArena(s, TinStorage::Sparse);
    REQUIRE(base.tinVertices.size() == 4);
    REQUIRE(base.tinVertices[0].id == 5);
    REQUIRE(base.tinVertices[3].id == 51);

    // id 5: rec.elevation = base + 0.25 + 0.5 -> matches neither convention.
    {
        VectorArena arena = base;
        arena.tinVertices[0].elevation += 0.5f;
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "elevation"));
        CHECK(contains(created.error(), "delta-only"));
        CHECK(probe.calls == 1);
    }
    // id 51: rec.elevation = base - 0.125 - 0.5 -> matches neither convention.
    {
        VectorArena arena = base;
        arena.tinVertices[3].elevation -= 0.5f;
        REQUIRE(validateArenaInvariants(arena).ok());
        noise::CompiledPlan plan = compileScenePlan(s, s.runtimeFreq);
        RebuildProbe probe;
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), makeEvalOptions(s.curl, &s.orient), {},
            makeRebuildPolicy(probe));
        REQUIRE_FALSE(created.ok());
        CHECK(contains(created.error(), "elevation"));
        CHECK(probe.calls == 1);
    }
}
