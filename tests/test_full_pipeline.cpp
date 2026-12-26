// W18 — final end-to-end M1-M10 pipeline integration suite.
//
// One coherent scenario on REAL fixture files (tests/fixtures/noise):
//   YAML fixtures -> compileMapFile (europa extends base) -> plan/validate
//   -> PlateTectonics + curl warp + h1 (M2)
//   -> adaptive TIN from h1_bake (M2/M3)
//   -> CONNECTS flow: 2 Subterranean + 1 Portal (M4)
//   -> stream power (M5) -> thermal (M6) -> particle (M7)
//   -> post-erosion flow + river extraction (M3/M5) -> streamlines (M8)
//   -> sedimentation (M9) -> final flow -> SHM bake Sparse/Full (M9)
//   -> runtime ChunkGen Sparse (rebuilder) / Full + gate + determinism (M10).
//
// SPEC REFERENCES: docs/architecture/vector-first-cpp-spec-v2.md
//   §9.2 integration criteria, §10 milestones M1-M10, §7 runtime formula,
//   Appendix B invariants B1-B8/B16/B18.
//
// PROVENANCE / [G] DECISIONS (all local choices are marked [G] and repeated
// in the task report):
// [G1] generator_seed = kGenSeed (0xC0FFEE1234) drives the noise stack/h1
//      (and the curl warp seed); the plate structure is built from the
//      explicit, independent kStructureSeed (W22, PlateTectonicsConfig::
//      structureSeed). A different generator_seed keeps the PlateMap / hTect
//      / masks structure identical (spec §9.2 "same structure") while h1
//      changes; same explicit params => byte-identical SHM.
// [G2] Sea level = 35% quantile of the adaptive-TIN base elevations (sorted
//      ascending, index floor(0.35*N)) so ~35% vertices are Ocean.
// [G3] CONNECTS endpoints are deterministic: highest 3 vertices -> lowest 3
//      vertices; 2 Subterranean + 1 Portal. Directions are derived (higher ->
//      lower) and pinned by ConnectGraph on the first buildFlowGraph; later
//      rebuilds reuse the pinned directions.
// [G4] Stream power params: K_surface=1.0, K_subterranean=0.05,
//      U_surface=0.01, U_subterranean=0, m=0.5, n=1, iterations=12,
//      dt=0.001 (small dt, K_surf >> K_sub, small uplift).
// [G5] Thermal: criticalTan=0.15, iters=3, rate=0.05.
// [G6] Particle: particles=8, iterations=6, seed = genSeed ^ 0xABCDEF
//      (budget tuned so the natural nonzero-delta density stays < 10% = B7;
//      observed 31/1124 = 2.8% under W21 split accumulation).
// [G7] aCrit is chosen adaptively: first of {maxAccum*0.10, maxAccum*0.05,
//      maxAccum*0.02, 20, 10, 5, 3, 2, 1.5} that yields a non-empty network.
// [G8] Streamline params: widthScale=0.002, floodplainFactor=2.5,
//      meanderBaseAmplitude=0.01, wavelength=0.5, stepLength=0.005,
//      minSlope=1e-4, maxIterations=2. Sedimentation: influenceDistance=0.05,
//      baseGradient=0.01, strength=0.6, distanceFalloff=1.5,
//      useReachFloodplain=true.
// [G9] Sparse/eroded-Tin bake convention (W18 chunk_gen.hpp fix):
//      erosionDeltaByVertex is ADJUSTED for the sparse exception subset S:
//      for id in S, delta[id] = tinFinal.baseElevation[id] - adaptiveBase[id]
//      (total deviation from the analytic h1_bake base: stream power +
//      thermal + particle + sedimentation), zero elsewhere. |S| < 10% by
//      construction (cap floor((N-1)/10)). This makes
//        record.elevation == rebuilt.baseElevation + record.erosionDelta
//      hold within kTinOverlayElevTol (eroded-Tin convention) while the
//      runtime still adds delta ONCE after apply_stack_post. EROSION_POINT[]
//      is the top-8 |delta| subset (same deltaZ values; documented W11/W12
//      contract: RBF field + exact per-vertex exception both add).
// [G10] Runtime [Fix-R15, W18 open [Г10] closure]: RuntimeChunkGen::create
//      accepts an optional non-owning `const plate::PlateTectonics*`
//      (default nullptr keeps the W12 noise-only path bit-identical). The M10
//      checks pass &R.tect, so the W12 h formula is updated to
//        h = apply_stack_post(hTect + evaluate_bake + RBF(EROSION_POINT)
//                             + evaluate_runtime) + sparseDelta
//      with h_bake = hTect + evaluate_bake == H1Field.evaluateBake(p) and
//      h_detail = H1Field.evaluateRuntime(p). The M10 check is the "B16
//      analog" h == apply_stack_post(h1.evaluateBake + h_rbf +
//      evaluate_runtime) + delta + (h1.evaluateBake + h1.evaluateRuntime ==
//      h1.evaluateFull), NOT equality with TIN baseElevation (the base is the
//      pre-erosion adaptive TIN height; see report).

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "flecs.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/bake/bake.hpp"
#include "riftfall/sgm/bake/shm_layout.hpp"
#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/erosion/particle_erosion.hpp"
#include "riftfall/sgm/erosion/sedimentation.hpp"
#include "riftfall/sgm/erosion/stream_power.hpp"
#include "riftfall/sgm/erosion/thermal.hpp"
#include "riftfall/sgm/flow/connect_flow.hpp"
#include "riftfall/sgm/flow/connect_graph.hpp"
#include "riftfall/sgm/noise/map_config_loader.hpp"
#include "riftfall/sgm/noise/noise_evaluator.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/noise_validator.hpp"
#include "riftfall/sgm/noise/plugin_params_adapter.hpp"
#include "riftfall/sgm/noise/plugins/curl.hpp"
#include "riftfall/sgm/noise/plugins/gabor.hpp"
#include "riftfall/sgm/noise/plugins/perlin.hpp"
#include "riftfall/sgm/noise/plugins/ridged_simplex.hpp"
#include "riftfall/sgm/pipeline/h1.hpp"
#include "riftfall/sgm/plate/plate_tectonics.hpp"
#include "riftfall/sgm/plate/plate_types.hpp"
#include "riftfall/sgm/river/river_network.hpp"
#include "riftfall/sgm/river/streamlines.hpp"
#include "riftfall/sgm/runtime/chunk_gen.hpp"
#include "riftfall/sgm/runtime/rbf.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_adaptive.hpp"

namespace core = riftfall::sgm::core;
namespace noise = riftfall::sgm::noise;
namespace tin_ns = riftfall::sgm::tin;
namespace flow_ns = riftfall::sgm::flow;
namespace plate_ns = riftfall::sgm::plate;
namespace pl = riftfall::sgm::pipeline;
namespace erosion = riftfall::sgm::erosion;
namespace river = riftfall::sgm::river;
namespace bake = riftfall::sgm::bake;
namespace runtime = riftfall::sgm::runtime;

namespace fs = std::filesystem;
using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

// The one generator_seed of the coherent scenario [G1] and the explicit
// plate-structure seed (W22), independent from generator_seed.
constexpr std::uint64_t kGenSeed = 0xC0FFEE1234ULL;
constexpr std::uint64_t kOtherSeed = kGenSeed + 1ULL;
constexpr std::uint64_t kStructureSeed = 0xC0FFEEULL;

// ---------------------------------------------------------------------------
// Fixture discovery (__FILE__-relative with UNC repair + cwd walk) — same
// approach as tests/test_yaml_loader.cpp (Fix-R13).
// ---------------------------------------------------------------------------

fs::path fixtureRoot() {
    std::vector<fs::path> candidates;
    std::vector<fs::path> fileForms;
    {
        const std::string raw = __FILE__;
        fileForms.push_back(fs::path(raw));
        if (raw.size() > 1 && raw[0] == '\\' && raw[1] != '\\') {
            fileForms.push_back(fs::path("\\" + raw));
        }
    }
    for (const auto& file : fileForms) {
        candidates.push_back(file.parent_path() / "fixtures" / "noise");
        candidates.push_back(file.parent_path().parent_path() / "tests" /
                             "fixtures" / "noise");
    }
    {
        std::error_code ec;
        fs::path dir = fs::current_path(ec);
        if (!ec) {
            for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
                candidates.push_back(dir / "tests" / "fixtures" / "noise");
                candidates.push_back(dir / "fixtures" / "noise");
                const fs::path parent = dir.parent_path();
                if (parent == dir) break;
                dir = parent;
            }
        }
    }
    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c / "base_noise_stack.yaml", ec)) return c;
    }
    return candidates.front();
}

fs::path fixturePath(const std::string& rel) { return fixtureRoot() / rel; }
fs::path baseFixturePath() { return fixturePath("base_noise_stack.yaml"); }
fs::path europaFixturePath() { return fixturePath("europa_noise_stack.yaml"); }

bool approxEq(double a, double b, double tol) {
    return std::fabs(a - b) <= tol;
}

// W23: independent p-space h_tect formula (plateAt uses the query warp,
// ridge distance is measured from canonical p to the stored boundaries, which
// are warped contours when a warp is active).
double expectedHTectP(const plate_ns::PlateTectonics& tect, const CylCoord& p) {
    CylCoord pc = p;
    pc.wrap();
    const std::uint32_t pid = tect.plateAt(p);
    const double base = static_cast<double>(tect.baseElev(pid));
    const double dMax = tect.config().dMax;
    const double kTect = tect.config().kTect;
    double best = 0.0;
    bool has = false;
    for (const auto& b : tect.boundaries()) {
        if (b.plateA != pid && b.plateB != pid) continue;
        if (b.convergence != plate_ns::Convergence::Convergent) continue;
        const double d = tect.distanceToBoundary(pc, b);
        if (!(d < dMax)) continue;
        const double ridge = 1.0 - d / dMax;
        const plate_ns::Plate& a = tect.plates()[b.plateA];
        const plate_ns::Plate& c = tect.plates()[b.plateB];
        const double dmx = static_cast<double>(a.motionX) - static_cast<double>(c.motionX);
        const double dmy = static_cast<double>(a.motionY) - static_cast<double>(c.motionY);
        const double dm = std::sqrt(dmx * dmx + dmy * dmy);
        const double contrib = ridge * ridge * dm * kTect;
        if (!has || contrib > best) {
            best = contrib;
            has = true;
        }
    }
    return base + (has ? best : 0.0);
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

bool inLon(double lon) {
    return std::isfinite(lon) && lon >= 0.0 && lon < core::kTwoPi;
}

bool inLat(double lat) {
    return std::isfinite(lat) && lat >= -core::kHalfPi - 1e-12 &&
           lat <= core::kHalfPi + 1e-12;
}

bool isSurfaceOrSub(FlowEdgeKind k) {
    return k == FlowEdgeKind::Surface || k == FlowEdgeKind::Subterranean;
}

bool isMedium(std::uint8_t m) { return m == 1 || m == 2; }

bool isRiverKind(std::uint8_t k) { return k == 0 || k == 1; }

// Shortest signed angular difference in (-pi, pi] (test-local copy for the
// sedimentation far/near channel-distance check).
double wrapDiffSigned(double d) {
    d = std::fmod(d, core::kTwoPi);
    if (d <= -core::kPi) {
        d += core::kTwoPi;
    } else if (d > core::kPi) {
        d -= core::kTwoPi;
    }
    return d;
}

// Nearest-channel query mirroring the W15 sedimentation metric [G] 3.
struct NearestChannel {
    double dist = std::numeric_limits<double>::infinity();
    std::size_t reach = 0;
};

NearestChannel nearestChannel(const river::RiverNetwork& net, const CylCoord& p) {
    NearestChannel best;
    for (std::size_t ri = 0; ri < net.reaches.size(); ++ri) {
        const std::vector<CylCoord>& pl_pts = net.reaches[ri].polyline;
        for (std::size_t k = 0; k + 1 < pl_pts.size(); ++k) {
            const CylCoord& a = pl_pts[k];
            const CylCoord& b = pl_pts[k + 1];
            const double ax = wrapDiffSigned(a.lon - p.lon);
            const double bx = ax + wrapDiffSigned(b.lon - a.lon);
            const double ex = bx - ax;
            const double ey = b.lat - a.lat;
            const double len2 = ex * ex + ey * ey;
            double t = 0.0;
            if (len2 > 0.0 && std::isfinite(len2)) {
                t = (-ax * ex + (p.lat - a.lat) * ey) / len2;
                if (t < 0.0) t = 0.0;
                if (t > 1.0) t = 1.0;
            }
            const double qx = ax + t * ex;
            const double qy = a.lat + t * ey;
            const double dx = qx;
            const double dy = qy - p.lat;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (std::isfinite(d) && d < best.dist) {
                best.dist = d;
                best.reach = ri;
            }
        }
    }
    return best;
}

// Wrap-aware distance from p to ONE reach (mirrors sedimentation [G] 3).
double distanceToReach(const river::RiverReach& reach, const CylCoord& p) {
    const std::vector<CylCoord>& pl_pts = reach.polyline;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t k = 0; k + 1 < pl_pts.size(); ++k) {
        const CylCoord& a = pl_pts[k];
        const CylCoord& b = pl_pts[k + 1];
        const double ax = wrapDiffSigned(a.lon - p.lon);
        const double bx = ax + wrapDiffSigned(b.lon - a.lon);
        const double ex = bx - ax;
        const double ey = b.lat - a.lat;
        const double len2 = ex * ex + ey * ey;
        double t = 0.0;
        if (len2 > 0.0 && std::isfinite(len2)) {
            t = (-ax * ex + (p.lat - a.lat) * ey) / len2;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
        }
        const double qx = ax + t * ex;
        const double qy = a.lat + t * ey;
        const double d = std::sqrt(qx * qx + (qy - p.lat) * (qy - p.lat));
        if (std::isfinite(d) && d < best) best = d;
    }
    return best;
}

// F10: per-reach d_effect for a vertex.
double reachDEffect(const river::RiverReach& r,
                    const erosion::SedimentationParams& sp) {
    if (sp.useReachFloodplain && r.floodplainWidth > 0.0f) {
        return static_cast<double>(r.floodplainWidth);
    }
    return static_cast<double>(sp.influenceDistance);
}

// ---------------------------------------------------------------------------
// Plan compilation from files
// ---------------------------------------------------------------------------

// Resolver for `extends: ../base/noise_stack.yaml` of the europa fixture; the
// default parse hook installed by compileMapFile is parseBuiltinParams.
noise::CompileOptions europaOptions() {
    noise::CompileOptions o;
    o.extends_resolver = [](const std::string& rel) -> core::Result<noise::MapConfig> {
        if (rel == "../base/noise_stack.yaml") {
            return noise::loadMapConfigFile(baseFixturePath());
        }
        return core::Result<noise::MapConfig>::failure("unexpected extends '" + rel + "'");
    };
    return o;
}

noise::CompiledPlan mustCompileEuropa(std::uint64_t seed) {
    auto r = noise::compileMapFile(europaFixturePath(), seed, europaOptions());
    REQUIRE(r.ok());
    if (!r.ok()) {
        INFO("europa compile error: " << r.error());
        return noise::CompiledPlan{};
    }
    return std::move(r.value());
}

noise::CompiledPlan mustCompileBase(std::uint64_t seed) {
    auto r = noise::compileMapFile(baseFixturePath(), seed, {});
    REQUIRE(r.ok());
    if (!r.ok()) {
        INFO("base compile error: " << r.error());
        return noise::CompiledPlan{};
    }
    return std::move(r.value());
}

// Extract CurlParams from the merged MapConfig's curl_warp noise_type via the
// strict builtin adapter.
noise::CurlParams curlParamsFromMerged(const noise::MapConfig& merged) {
    for (const auto& nt : merged.noise_types) {
        if (nt.name != "curl_warp") continue;
        const noise::NoisePlugin* plugin =
            noise::NoisePluginRegistry::instance().find(nt.plugin);
        REQUIRE(plugin != nullptr);
        if (plugin == nullptr) break;
        auto parsed = noise::parseBuiltinParams(*plugin, nt.params);
        REQUIRE(parsed.ok());
        if (!parsed.ok()) break;
        const auto* cp = dynamic_cast<const noise::CurlParams*>(parsed.value().get());
        REQUIRE(cp != nullptr);
        if (cp == nullptr) break;
        return *cp;
    }
    return noise::CurlParams{};
}

// EvaluatorOptions wired to the plate context + resolved curl warp [G].
noise::EvaluatorOptions evalOptionsFor(const pl::PlateNoiseContext& ctx,
                                       const noise::CurlParams& curl) {
    noise::ResolvedWarp rw;
    rw.type = "curl_warp";
    rw.plugin = noise::NoisePluginRegistry::instance().find("curl");
    rw.params = &curl;
    rw.amplitude = curl.amplitude;
    return pl::makeH1EvaluatorOptions(ctx, {rw});
}

// Sparse TIN rebuilder [G]: the same adaptive params + the same h1_bake
// height function (h_tect + evaluator.evaluate_bake) => identical base TIN.
runtime::TinRebuildPolicy makeSparsePolicy(const tin_ns::AdaptiveTinParams& ap,
                                           const plate_ns::PlateTectonics& tect,
                                           int& calls) {
    runtime::TinRebuildPolicy p;
    p.rebuilder = [&ap, &tect, &calls](
                      const noise::NoiseStackEvaluator& ev,
                      std::uint64_t /*generatorSeed*/) -> core::Result<tin_ns::Tin> {
        ++calls;
        return tin_ns::buildAdaptiveTin(ap, [&](const CylCoord& q) {
            return static_cast<double>(tect.hTect(q)) +
                   static_cast<double>(ev.evaluate_bake(q));
        });
    };
    return p;
}

// ---------------------------------------------------------------------------
// Coherent full scenario result (computed once per seed, cached)
// ---------------------------------------------------------------------------

struct RunResult {
    std::uint64_t genSeed = 0;
    std::uint64_t yamlHash = 0;
    std::string mapId;
    noise::CurlParams curl;
    plate_ns::PlateTectonics tect;
    tin_ns::AdaptiveTinParams adaptive;
    float seaLevel = 0.0f;

    // Stage snapshots (parallel to tin vertices; index = vertex id).
    std::vector<float> baseElev;          // adaptive TIN base (h1_bake)
    std::vector<float> elevAfterSP;
    std::vector<float> elevAfterThermal;
    std::vector<float> elevAfterParticle;
    std::vector<float> elevAfterSed;
    std::vector<float> particleDelta;
    tin_ns::Tin tinBeforeSed;             // Tin snapshot after particle
    tin_ns::Tin tinFinal;

    erosion::StreamPowerParams spParams;
    erosion::ThermalParams thParams;
    erosion::ParticleErosionParams peParams;
    erosion::SedimentationParams sedParams;
    river::StreamlineParams slParams;
    std::uint64_t slSeed = 0;

    std::size_t spChanged = 0;
    std::size_t spLowered = 0;
    std::size_t spOceanChanged = 0;
    float spMinDelta = 0.0f;
    float spMaxDelta = 0.0f;
    std::size_t thChanged = 0;
    double thSumDrift = 0.0;
    bool particleDeltaParallel = false;
    std::size_t particleNonzero = 0;
    std::size_t particleStrong = 0;

    // Flows: g1 (pre-erosion, pristine), g2 (post-erosion), g3 (final).
    tin_ns::FlowGraph g1;
    tin_ns::FlowGraph g2;
    tin_ns::FlowGraph g3;

    // CONNECTS flow edges as resolved and pinned in g1.
    std::vector<std::uint64_t> connectIds;
    std::vector<std::uint8_t> connectMediums;
    std::vector<std::uint32_t> connectFrom;
    std::vector<std::uint32_t> connectTo;
    std::vector<float> connectFromElev;
    std::vector<float> connectToElev;

    // Rivers.
    river::RiverNetwork riversExtracted;  // before streamlines
    river::RiverNetwork rivers;           // after streamlines (used by sed/bake)
    float aCrit = 0.0f;
    std::size_t channelEdges = 0;
    std::size_t riverSegmentsBefore = 0;
    std::size_t sedChanged = 0;
    float sedMaxFloodplain = 0.0f;

    // Bake.
    std::vector<float> bakeDelta;         // adjusted sparse delta [G9]
    std::vector<std::uint32_t> deltaIds;
    bake::VectorArena arenaSparse;
    bake::VectorArena arenaFull;
    std::vector<std::uint8_t> bytesSparse;
    std::vector<std::uint8_t> bytesFull;
};

RunResult runFullPipeline(std::uint64_t genSeed) {
    RunResult R;
    R.genSeed = genSeed;
    const noise::CompileOptions cops = europaOptions();

    // --- Step 1: YAML fixtures -> CompiledPlan (M1) -----------------------
    auto compiled = noise::compileMapFile(europaFixturePath(), genSeed, cops);
    REQUIRE(compiled.ok());
    if (!compiled.ok()) {
        INFO("compileMapFile(europa): " << compiled.error());
        return R;
    }
    R.yamlHash = compiled.value().yaml_hash;
    R.mapId = compiled.value().map_id;

    auto ecfg = noise::loadMapConfigFile(europaFixturePath());
    REQUIRE(ecfg.ok());
    auto merged = noise::NoiseStackCompiler::merge(ecfg.value(), cops);
    REQUIRE(merged.ok());
    R.curl = curlParamsFromMerged(merged.value());

    // --- Step 2: PlateTectonics + curl warp + h1 (M2) ----------------------
    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = kStructureSeed;  // explicit structure seed [G1] W22
    pc.boundarySamples = 9;
    auto tecRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(tecRes.ok());
    R.tect = std::move(tecRes.value());

    // --- Stage 0 plate-boundary warp hook (W19 F3) -------------------------
    // Wire the curl domain-warp plugin into PlateTectonics::setWarp so the
    // production path actually uses the warp (before W19 the hook was left at
    // identity in full_pipeline). Same curl plugin/params/seed as the W6
    // domain warp; displacement amplitude = CurlParams::amplitude (50.0 from
    // the fixture). makeCurlPlateWarp copies CurlParams by value, so the warp
    // stored in R.tect survives RunResult moves.
    {
        const noise::NoisePlugin* curlPlugin =
            noise::NoisePluginRegistry::instance().find("curl");
        REQUIRE(curlPlugin != nullptr);
        if (curlPlugin != nullptr) {
            R.tect.setWarp(pl::makeCurlPlateWarp(
                *curlPlugin, R.curl, R.curl.amplitude, genSeed));
        }
    }

    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);
    auto evRes = noise::NoiseStackEvaluator::create(std::move(compiled.value()),
                                                    eo);
    REQUIRE(evRes.ok());
    noise::NoiseStackEvaluator eval = std::move(evRes.value());
    pl::H1Field h1(R.tect, eval);

    // --- Step 3: adaptive TIN from h1_bake (Stage 2, M2/M3) ---------------
    R.adaptive = tin_ns::AdaptiveTinParams{};
    R.adaptive.baseLatBands = 6;
    R.adaptive.baseLonBands = 8;
    R.adaptive.curvatureThreshold = 0.12;
    R.adaptive.maxDepth = 4;
    R.adaptive.maxVertices = 1500;
    auto tinRes = tin_ns::buildAdaptiveTin(
        R.adaptive, [&](const CylCoord& p) { return h1.sampleBake(p); });
    REQUIRE(tinRes.ok());
    tin_ns::Tin tin = std::move(tinRes.value());
    const std::size_t N = tin.vertices.size();
    R.baseElev.resize(N);
    for (std::size_t i = 0; i < N; ++i) R.baseElev[i] = tin.vertices[i].baseElevation;

    // --- Step 4: seaLevel + CONNECTS flow (M4) -----------------------------
    // [G2] 35% quantile; [G3] highest 3 -> lowest 3 endpoints.
    std::vector<std::uint32_t> orderIds(N);
    std::iota(orderIds.begin(), orderIds.end(), 0u);
    std::sort(orderIds.begin(), orderIds.end(), [&](std::uint32_t a, std::uint32_t b) {
        const float ea = R.baseElev[a];
        const float eb = R.baseElev[b];
        return ea != eb ? ea < eb : a < b;
    });
    R.seaLevel = R.baseElev[orderIds[(N * 35) / 100]];
    const std::uint32_t froms[3] = {orderIds[N - 1], orderIds[N - 2], orderIds[N - 3]};
    const std::uint32_t tos[3] = {orderIds[0], orderIds[1], orderIds[2]};

    flow_ns::ConnectGraph conn(tin);
    auto c0 = conn.addSubterranean(froms[0], tos[0]);
    REQUIRE(c0.ok());
    auto c1 = conn.addSubterranean(froms[1], tos[1]);
    REQUIRE(c1.ok());
    auto c2 = conn.addPortal(froms[2], tos[2]);
    REQUIRE(c2.ok());

    auto g1Res = flow_ns::buildFlowGraph(tin, conn, R.seaLevel);
    REQUIRE(g1Res.ok());
    if (!g1Res.ok()) {
        INFO("g1 build: " << g1Res.error());
        return R;
    }
    tin_ns::FlowGraph g1 = std::move(g1Res.value());
    for (const tin_ns::FlowEdge& e : g1.edges) {
        if (e.kind != FlowEdgeKind::Subterranean) continue;
        R.connectIds.push_back(e.connect_id);
        R.connectMediums.push_back(e.medium_type);
        R.connectFrom.push_back(e.from);
        R.connectTo.push_back(e.to);
        R.connectFromElev.push_back(tin.vertices[e.from].baseElevation);
        R.connectToElev.push_back(tin.vertices[e.to].baseElevation);
    }
    g1.accumulate();
    R.g1 = g1;  // pristine pre-erosion copy

    // --- Step 5: stream power (M5) -----------------------------------------
    // [G4] K_surface >> K_subterranean, small uplift, small dt.
    erosion::StreamPowerParams sp;
    sp.K_surface = 1.0f;
    sp.K_subterranean = 0.05f;
    sp.U_surface = 0.01f;
    sp.U_subterranean = 0.0f;
    sp.m = 0.5f;
    sp.n = 1.0f;
    sp.iterations = 12;
    sp.dt = 0.001f;
    R.spParams = sp;
    {
        tin_ns::FlowGraph gSp = R.g1;  // keep R.g1 pristine
        auto spr = erosion::streamPowerIterate(gSp, tin, sp);
        REQUIRE(spr.ok());
        if (!spr.ok()) {
            INFO("stream power: " << spr.error());
            return R;
        }
    }
    R.elevAfterSP.resize(N);
    for (std::size_t i = 0; i < N; ++i) {
        R.elevAfterSP[i] = tin.vertices[i].baseElevation;
        const float d = R.elevAfterSP[i] - R.baseElev[i];
        if (d != 0.0f) ++R.spChanged;
        if (d < 0.0f) ++R.spLowered;
        R.spMinDelta = std::min(R.spMinDelta, d);
        R.spMaxDelta = std::max(R.spMaxDelta, d);
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (R.g1.nodes[i].kind == NodeKind::Ocean && R.elevAfterSP[i] != R.baseElev[i]) {
            ++R.spOceanChanged;
        }
    }

    // --- Step 6: thermal erosion (M6) --------------------------------------
    // [G5]
    R.thParams.criticalTan = 0.15f;
    R.thParams.iters = 3;
    R.thParams.rate = 0.05f;
    auto thRes = erosion::thermalErosion(tin, R.thParams);
    REQUIRE(thRes.ok());
    if (!thRes.ok()) {
        INFO("thermal: " << thRes.error());
        return R;
    }
    R.elevAfterThermal.resize(N);
    double sumBefore = 0.0;
    double sumAfter = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        R.elevAfterThermal[i] = tin.vertices[i].baseElevation;
        if (R.elevAfterThermal[i] != R.elevAfterSP[i]) ++R.thChanged;
        sumBefore += static_cast<double>(R.elevAfterSP[i]);
        sumAfter += static_cast<double>(R.elevAfterThermal[i]);
    }
    R.thSumDrift = sumAfter - sumBefore;

    // --- Step 7: particle hydraulic erosion (M7) ---------------------------
    // [G6]
    R.peParams.particleCount = 8;
    R.peParams.iterations = 6;
    R.peParams.seed = genSeed ^ 0xABCDEFULL;
    // W26: keep the sequential path for byte-identical SHM determinism.
    R.peParams.threadCount = 1;
    auto peRes = erosion::particleErosion(tin, R.peParams);
    REQUIRE(peRes.ok());
    if (!peRes.ok()) {
        INFO("particle: " << peRes.error());
        return R;
    }
    R.particleDelta = peRes.value().erosionDeltaByVertex;
    R.elevAfterParticle.resize(N);
    for (std::size_t i = 0; i < N; ++i) {
        R.elevAfterParticle[i] = tin.vertices[i].baseElevation;
    }
    R.particleDeltaParallel = (R.particleDelta.size() == N);
    if (R.particleDeltaParallel) {
        for (std::size_t i = 0; i < N; ++i) {
            const double check = static_cast<double>(R.elevAfterThermal[i]) +
                                 static_cast<double>(R.particleDelta[i]);
            if (std::fabs(check - static_cast<double>(R.elevAfterParticle[i])) >
                1e-4) {
                R.particleDeltaParallel = false;
            }
            const float d = R.particleDelta[i];
            if (d != 0.0f) ++R.particleNonzero;
            if (std::fabs(d) > 1e-4f) ++R.particleStrong;
        }
    }
    R.tinBeforeSed = tin;  // snapshot: after particle, before streamlines/sed

    // --- Step 8: post-erosion FlowGraph g2 + RiverNetwork (M3/M5) ----------
    auto g2Res = flow_ns::buildFlowGraph(tin, conn, R.seaLevel);
    REQUIRE(g2Res.ok());
    if (!g2Res.ok()) {
        INFO("g2 build: " << g2Res.error());
        return R;
    }
    R.g2 = std::move(g2Res.value());
    R.g2.accumulate();

    float maxAcc = 0.0f;
    for (const tin_ns::FlowNode& n : R.g2.nodes) {
        maxAcc = std::max(maxAcc, n.accumulation);
    }
    std::vector<float> cands;
    auto addCand = [&](float c) {
        if (std::isfinite(c) && c >= 1.5f) cands.push_back(c);
    };
    addCand(maxAcc * 0.10f);
    addCand(maxAcc * 0.05f);
    addCand(maxAcc * 0.02f);
    addCand(20.0f);
    addCand(10.0f);
    addCand(5.0f);
    addCand(3.0f);
    addCand(2.0f);
    addCand(1.5f);
    for (float c : cands) {
        auto rn = river::extractRiverNetwork(R.g2, c);
        REQUIRE(rn.ok());
        if (!rn.ok()) break;
        if (!rn.value().reaches.empty()) {
            R.aCrit = c;
            R.rivers = std::move(rn.value());
            break;
        }
    }
    REQUIRE(!R.rivers.reaches.empty());
    if (R.rivers.reaches.empty()) {
        INFO("no river network extracted for any aCrit candidate");
        return R;
    }
    R.riversExtracted = R.rivers;
    for (const river::RiverReach& r : R.riversExtracted.reaches) {
        R.riverSegmentsBefore += r.polyline.size() - 1;
    }
    for (const tin_ns::FlowEdge& e : R.g2.edges) {
        if (R.g2.nodes[e.from].kind != NodeKind::Ocean &&
            R.g2.nodes[e.from].accumulation > R.aCrit) {
            ++R.channelEdges;
        }
    }
    REQUIRE(R.riverSegmentsBefore == R.channelEdges);

    // --- Step 9: streamlines + meanders (M8) --------------------------------
    // [G8]
    R.slParams.meanderBaseAmplitude = 0.01f;
    R.slParams.meanderWavelength = 0.5f;
    R.slParams.widthScale = 0.002f;
    R.slParams.floodplainFactor = 2.5f;
    R.slParams.stepLength = 0.005f;
    R.slParams.minSlope = 1e-4f;
    R.slParams.maxIterations = 2;
    R.slSeed = genSeed ^ 0x55ULL;
    auto slRes = river::streamlinesRefine(R.rivers, tin, &R.g2, R.slSeed,
                                          R.slParams);
    REQUIRE(slRes.ok());
    if (!slRes.ok()) {
        INFO("streamlines: " << slRes.error());
        return R;
    }

    // --- Step 10: sedimentation (M9) ----------------------------------------
    R.sedParams.influenceDistance = 0.05f;
    R.sedParams.baseGradient = 0.01f;
    R.sedParams.strength = 0.6f;
    R.sedParams.distanceFalloff = 1.5f;
    R.sedParams.useReachFloodplain = true;
    auto sdRes = erosion::sedimentation(tin, R.rivers, R.sedParams);
    REQUIRE(sdRes.ok());
    if (!sdRes.ok()) {
        INFO("sedimentation: " << sdRes.error());
        return R;
    }
    R.elevAfterSed.resize(N);
    for (std::size_t i = 0; i < N; ++i) {
        R.elevAfterSed[i] = tin.vertices[i].baseElevation;
        if (R.elevAfterSed[i] != R.elevAfterParticle[i]) ++R.sedChanged;
    }
    for (const river::RiverReach& r : R.rivers.reaches) {
        R.sedMaxFloodplain = std::max(R.sedMaxFloodplain, r.floodplainWidth);
    }

    // --- Step 11: final FlowGraph g3 (bake alignment) ----------------------
    auto g3Res = flow_ns::buildFlowGraph(tin, conn, R.seaLevel);
    REQUIRE(g3Res.ok());
    if (!g3Res.ok()) {
        INFO("g3 build: " << g3Res.error());
        return R;
    }
    R.g3 = std::move(g3Res.value());
    R.g3.accumulate();
    R.tinFinal = tin;

    // --- Step 12: adjusted sparse erosion delta [G9] -----------------------
    const std::size_t maxSparse = (N - 1) / 10;  // nonzero * 10 < N
    std::vector<std::uint32_t> candidateIds;
    for (std::size_t i = 0; i < N; ++i) {
        if (std::fabs(R.particleDelta[i]) > 1e-4f) {
            candidateIds.push_back(static_cast<std::uint32_t>(i));
        }
    }
    std::sort(candidateIds.begin(), candidateIds.end(),
              [&](std::uint32_t a, std::uint32_t b) {
                  const float da = std::fabs(R.particleDelta[a]);
                  const float db = std::fabs(R.particleDelta[b]);
                  return da != db ? da > db : a < b;
              });
    if (candidateIds.size() > maxSparse) candidateIds.resize(maxSparse);
    R.bakeDelta.assign(N, 0.0f);
    for (std::uint32_t id : candidateIds) {
        const float d = R.tinFinal.vertices[id].baseElevation - R.baseElev[id];
        if (d != 0.0f) {
            R.bakeDelta[id] = d;
            R.deltaIds.push_back(id);
        }
    }

    // --- Step 13: AotBake -> Sparse + Full SHM (M9) ------------------------
    bake::AotBake b;
    b.plateMap = R.tect.map();
    b.tin = &R.tinFinal;
    b.flow = &R.g3;
    b.erosionDeltaByVertex = R.bakeDelta;
    for (const river::RiverReach& r : R.rivers.reaches) {
        bake::RiverReachInput ri;
        ri.upstream = r.upstream;
        ri.downstream = r.downstream;
        ri.polyline = r.polyline;
        ri.strahler = r.strahler;
        ri.kind = static_cast<std::uint8_t>(r.kind);
        b.rivers.push_back(std::move(ri));
    }
    {
        std::vector<std::uint32_t> byAbs = R.deltaIds;
        std::sort(byAbs.begin(), byAbs.end(), [&](std::uint32_t a, std::uint32_t c) {
            const float da = std::fabs(R.bakeDelta[a]);
            const float db = std::fabs(R.bakeDelta[c]);
            return da != db ? da > db : a < c;
        });
        const std::size_t limit = std::min<std::size_t>(byAbs.size(), 8);
        for (std::size_t k = 0; k < limit; ++k) {
            const std::uint32_t id = byAbs[k];
            if (std::fabs(R.bakeDelta[id]) <= 1e-4f) continue;
            bake::ErosionPoint ep;
            ep.pos = R.tinFinal.vertices[id].pos;
            ep.deltaZ = R.bakeDelta[id];
            b.erosionPoints.push_back(ep);
        }
    }
    b.noiseHash.yaml_hash = R.yamlHash;
    b.noiseHash.generator_seed = genSeed;
    b.noiseHash.map_id = R.mapId;
    b.noiseHash.version = 2;

    b.tinStorage = bake::TinStorage::Sparse;
    auto brSparse = bake::bakeToArena(b);
    REQUIRE(brSparse.ok());
    if (!brSparse.ok()) {
        INFO("bake sparse: " << brSparse.error());
        return R;
    }
    R.arenaSparse = std::move(brSparse.value());
    R.bytesSparse = bake::encode(R.arenaSparse);

    b.tinStorage = bake::TinStorage::Full;
    auto brFull = bake::bakeToArena(b);
    REQUIRE(brFull.ok());
    if (!brFull.ok()) {
        INFO("bake full: " << brFull.error());
        return R;
    }
    R.arenaFull = std::move(brFull.value());
    R.bytesFull = bake::encode(R.arenaFull);
    return R;
}

const RunResult& sameSeedRun() {
    static const RunResult run = runFullPipeline(kGenSeed);
    return run;
}

const RunResult& otherSeedRun() {
    static const RunResult run = runFullPipeline(kOtherSeed);
    return run;
}

// Build a sparse runtime ChunkResult for R (helper for the equivalence test).
runtime::ChunkResult generateSparseChunk(const RunResult& R) {
    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);
    int calls = 0;
    auto policy = makeSparsePolicy(R.adaptive, R.tect, calls);
    auto created = runtime::RuntimeChunkGen::create(
        R.arenaSparse, mustCompileEuropa(R.genSeed), eo, {}, policy, &R.tect);
    REQUIRE(created.ok());
    if (!created.ok()) {
        INFO("sparse create: " << created.error());
        return runtime::ChunkResult{};
    }
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    if (!generated.ok()) {
        INFO("sparse generate: " << generated.error());
        return runtime::ChunkResult{};
    }
    return std::move(generated.value());
}

runtime::ChunkResult generateFullChunk(const RunResult& R) {
    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);
    auto created = runtime::RuntimeChunkGen::create(
        R.arenaFull, mustCompileEuropa(R.genSeed), eo, {}, {}, &R.tect);
    REQUIRE(created.ok());
    if (!created.ok()) {
        INFO("full create: " << created.error());
        return runtime::ChunkResult{};
    }
    auto generated = created.value().generate();
    REQUIRE(generated.ok());
    if (!generated.ok()) {
        INFO("full generate: " << generated.error());
        return runtime::ChunkResult{};
    }
    return std::move(generated.value());
}

}  // namespace

// ===========================================================================
// M1 — YAML fixtures from files -> CompiledPlan + validation
// ===========================================================================

TEST_CASE("M1: europa fixture extends base -> 4 layers, known yaml_hash, validate_plan") {
    REQUIRE(fs::exists(europaFixturePath()));
    REQUIRE(fs::exists(baseFixturePath()));

    noise::CompiledPlan plan = mustCompileEuropa(kGenSeed);
    CHECK(plan.map_id == "europa");
    CHECK(plan.generator_seed == kGenSeed);
    CHECK(plan.yaml_hash != 0);
    REQUIRE(plan.layers.size() == 4);
    CHECK(plan.layers[0].id == "base_folds");
    CHECK(plan.layers[1].id == "ridge_boost");
    CHECK(plan.layers[2].id == "micro_detail");
    CHECK(plan.layers[3].id == "new_ice_detail");
    CHECK(plan.layers[0].stage == core::Stage::Bake);
    CHECK(plan.layers[1].stage == core::Stage::Bake);
    CHECK(plan.layers[2].stage == core::Stage::Runtime);
    CHECK(plan.layers[3].stage == core::Stage::Runtime);
    REQUIRE(plan.layers[0].plugin != nullptr);
    REQUIRE(plan.layers[1].plugin != nullptr);
    REQUIRE(plan.layers[2].plugin != nullptr);
    REQUIRE(plan.layers[3].plugin != nullptr);
    CHECK(plan.layers[0].plugin->id() == "gabor");
    CHECK(plan.layers[1].plugin->id() == "gabor");
    CHECK(plan.layers[2].plugin->id() == "ridged_simplex");
    CHECK(plan.layers[3].plugin->id() == "perlin");
    CHECK(plan.layers[1].type_name == "europa_ice");
    CHECK(plan.layers[3].type_name == "europa_detail");

    // Default parse hook (parseBuiltinParams) populated every layer.
    REQUIRE(plan.layers[0].params.has_value());
    REQUIRE(plan.layers[1].params.has_value());
    REQUIRE(plan.layers[2].params.has_value());
    REQUIRE(plan.layers[3].params.has_value());
    const auto* g0 = dynamic_cast<const noise::GaborParams*>(plan.layers[0].params->get());
    const auto* g1 = dynamic_cast<const noise::GaborParams*>(plan.layers[1].params->get());
    const auto* rs =
        dynamic_cast<const noise::RidgedSimplexParams*>(plan.layers[2].params->get());
    const auto* pf = dynamic_cast<const noise::PerlinParams*>(plan.layers[3].params->get());
    REQUIRE(g0 != nullptr);
    REQUIRE(g1 != nullptr);
    REQUIRE(rs != nullptr);
    REQUIRE(pf != nullptr);
    CHECK(approxEq(g0->frequency, 0.04, 1e-12));   // override merge
    CHECK(approxEq(g0->anisotropy, 2.5, 1e-12));   // base preserved
    CHECK(approxEq(g1->frequency, 0.06, 1e-12));   // europa_ice
    CHECK(approxEq(g1->anisotropy, 4.0, 1e-12));
    CHECK(rs->octaves == 7);                        // replace
    CHECK(approxEq(pf->frequency, 0.05, 1e-12));

    // Warps + post.
    REQUIRE(plan.warps.size() == 1);
    CHECK(plan.warps[0].type == "curl_warp");
    REQUIRE(plan.post.size() == 2);
    CHECK(plan.post[0].op == "terrace");
    CHECK(plan.post[1].op == "clamp");

    // yaml_hash is deterministic and equals the merged-config hash.
    noise::CompiledPlan again = mustCompileEuropa(kGenSeed);
    CHECK(again.yaml_hash == plan.yaml_hash);
    CHECK(again.map_id == plan.map_id);
    auto ecfg = noise::loadMapConfigFile(europaFixturePath());
    REQUIRE(ecfg.ok());
    auto merged = noise::NoiseStackCompiler::merge(ecfg.value(), europaOptions());
    REQUIRE(merged.ok());
    CHECK(noise::NoiseStackCompiler::hash_config(merged.value()) == plan.yaml_hash);
    CHECK(merged.value().noise_types.size() == 5);

    // Core validator passes.
    auto vp = noise::validate_plan(plan, {});
    CHECK(vp.ok());
    if (!vp.ok()) INFO("validate_plan: " << vp.error());

    // Base fixture compiles standalone to a 3-layer "base" plan with a
    // different hash.
    noise::CompiledPlan basePlan = mustCompileBase(kGenSeed);
    CHECK(basePlan.map_id == "base");
    CHECK(basePlan.layers.size() == 3);
    CHECK(basePlan.yaml_hash != plan.yaml_hash);
    CHECK(noise::validate_plan(basePlan, {}).ok());

    // Strict: without the resolver the logical extends path is NOT guessed.
    auto noResolver = noise::compileMapFile(europaFixturePath(), kGenSeed);
    CHECK_FALSE(noResolver.ok());
    if (!noResolver.ok()) CHECK(!noResolver.error().empty());

    // CurlParams from merged config match the fixture (0.005 / 50.0).
    noise::CurlParams cp = curlParamsFromMerged(merged.value());
    CHECK(approxEq(cp.frequency, 0.005, 1e-12));
    CHECK(approxEq(cp.amplitude, 50.0, 1e-12));
}

// ===========================================================================
// M2 — PlateTectonics + curl warp + h1 = h_tect + noise_stack
// ===========================================================================

TEST_CASE("M2: tectonics 6 plates + curl warp + h1 finite/deterministic/parts") {
    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = kStructureSeed;
    auto tecRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(tecRes.ok());
    const plate_ns::PlateTectonics tect = std::move(tecRes.value());
    CHECK(tect.plates().size() == 6);
    CHECK(!tect.boundaries().empty());

    auto ecfg = noise::loadMapConfigFile(europaFixturePath());
    REQUIRE(ecfg.ok());
    auto merged = noise::NoiseStackCompiler::merge(ecfg.value(), europaOptions());
    REQUIRE(merged.ok());
    const noise::CurlParams curl = curlParamsFromMerged(merged.value());

    pl::PlateNoiseContext ctx(tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, curl);
    auto evRes = noise::NoiseStackEvaluator::create(mustCompileEuropa(kGenSeed), eo);
    REQUIRE(evRes.ok());
    const noise::NoiseStackEvaluator& ev = evRes.value();
    CHECK(ev.warp_count() == 1);
    pl::H1Field h1(tect, ev);

    int nonzeroBake = 0;
    int nonzeroRuntime = 0;
    int nonzeroTect = 0;
    for (int i = 0; i < 20; ++i) {
        CylCoord p;
        p.lon = core::kTwoPi * (static_cast<double>(i % 5) + 0.37) / 5.0;
        p.lat = -0.8 + 1.6 * static_cast<double>(i / 5) / 3.0;
        p.z = 0.0;
        const double sb = h1.sampleBake(p);
        const float eb = h1.evaluateBake(p);
        const float ed = h1.evaluateFull(p);
        const float er = h1.evaluateRuntime(p);
        CHECK(std::isfinite(sb));
        CHECK(std::isfinite(eb));
        CHECK(std::isfinite(ed));
        CHECK(std::isfinite(er));
        // H1Field: evaluateBake = float(hTect + evaluate_bake), sampleBake in
        // double.
        const double expectSample = static_cast<double>(tect.hTect(p)) +
                                    static_cast<double>(ev.evaluate_bake(p));
        CHECK(approxEq(sb, expectSample, 1e-9));
        CHECK(approxEq(eb, static_cast<float>(expectSample), 1e-5));
        // h_tect is part of h1_bake.
        CHECK(approxEq(eb - ev.evaluate_bake(p), tect.hTect(p), 1e-4));
        // B16 analog: evaluateBake + evaluateRuntime == evaluateFull.
        CHECK(approxEq(static_cast<double>(eb) + static_cast<double>(er),
                       static_cast<double>(ed), 1e-4));
        if (std::fabs(eb) > 1e-6f) ++nonzeroBake;
        if (std::fabs(er) > 1e-9f) ++nonzeroRuntime;
        if (std::fabs(tect.hTect(p)) > 1e-6f) ++nonzeroTect;
    }
    CHECK(nonzeroBake > 0);
    CHECK(nonzeroRuntime > 0);  // runtime layers (micro_detail/new_ice_detail)
    CHECK(nonzeroTect > 0);

    // Deterministic h1 for the same seed (same plan + ctx + warp).
    auto ev2Res = noise::NoiseStackEvaluator::create(mustCompileEuropa(kGenSeed), eo);
    REQUIRE(ev2Res.ok());
    pl::H1Field h2(tect, ev2Res.value());
    for (int i = 0; i < 8; ++i) {
        CylCoord p;
        p.lon = 0.7 * static_cast<double>(i);
        p.lat = -0.5 + 0.13 * static_cast<double>(i);
        p.z = 0.0;
        CHECK(h1.sampleBake(p) == h2.sampleBake(p));
    }

    // Warp really participates: amplitude 0 differs from amplitude 50.
    {
        noise::ResolvedWarp rw0;
        rw0.type = "curl_warp";
        rw0.plugin = noise::NoisePluginRegistry::instance().find("curl");
        rw0.params = &curl;
        rw0.amplitude = 0.0;
        noise::EvaluatorOptions eo0 = pl::makeH1EvaluatorOptions(ctx, {rw0});
        auto ev0Res = noise::NoiseStackEvaluator::create(mustCompileEuropa(kGenSeed), eo0);
        REQUIRE(ev0Res.ok());
        int diff = 0;
        for (int i = 0; i < 20; ++i) {
            CylCoord p;
            p.lon = core::kTwoPi * (static_cast<double>(i % 5) + 0.11) / 5.0;
            p.lat = -0.7 + 1.4 * static_cast<double>(i / 5) / 3.0;
            p.z = 0.0;
            if (std::fabs(ev.evaluate_bake(p) - ev0Res.value().evaluate_bake(p)) > 1e-6f) {
                ++diff;
            }
        }
        CHECK(diff > 0);
    }

    // W22: a different generator_seed at the SAME structureSeed keeps the
    // plate structure (PlateMap, plateAt, hTect, masks) identical while h1
    // changes (spec §9.2).
    {
        plate_ns::PlateTectonicsConfig pc2;
        pc2.plateCount = 6;
        pc2.structureSeed = kStructureSeed;  // same structure seed
        auto tec2Res = plate_ns::PlateTectonics::build(pc2);
        REQUIRE(tec2Res.ok());
        const plate_ns::PlateTectonics& tect2 = tec2Res.value();
        REQUIRE(tect2.plates().size() == tect.plates().size());
        REQUIRE(tect2.boundaries().size() == tect.boundaries().size());
        for (std::size_t i = 0; i < tect.plates().size(); ++i) {
            CHECK(tect2.plates()[i].seedLon == tect.plates()[i].seedLon);
            CHECK(tect2.plates()[i].seedLat == tect.plates()[i].seedLat);
            CHECK(tect2.plates()[i].motionX == tect.plates()[i].motionX);
            CHECK(tect2.plates()[i].motionY == tect.plates()[i].motionY);
            CHECK(tect2.plates()[i].baseElev == tect.plates()[i].baseElev);
        }
        for (std::size_t i = 0; i < tect.boundaries().size(); ++i) {
            CHECK(tect2.boundaries()[i].plateA == tect.boundaries()[i].plateA);
            CHECK(tect2.boundaries()[i].plateB == tect.boundaries()[i].plateB);
            CHECK(tect2.boundaries()[i].convergence ==
                  tect.boundaries()[i].convergence);
            REQUIRE(tect2.boundaries()[i].polyline.size() ==
                    tect.boundaries()[i].polyline.size());
            for (std::size_t k = 0; k < tect.boundaries()[i].polyline.size();
                 ++k) {
                CHECK(tect2.boundaries()[i].polyline[k].lon ==
                      tect.boundaries()[i].polyline[k].lon);
                CHECK(tect2.boundaries()[i].polyline[k].lat ==
                      tect.boundaries()[i].polyline[k].lat);
            }
        }
        pl::PlateNoiseContext ctx2(tect2);
        bool structureSame = true;
        for (int a = 0; a < 12; ++a) {
            for (int b = 0; b < 7; ++b) {
                const CylCoord p{core::kTwoPi * (static_cast<double>(a) + 0.31) / 12.0,
                                 -core::kHalfPi + core::kPi * (static_cast<double>(b) + 0.27) / 7.0,
                                 0.0};
                structureSame = structureSame && tect2.plateAt(p) == tect.plateAt(p) &&
                                tect2.hTect(p) == tect.hTect(p);
            }
        }
        CHECK(structureSame);

        noise::EvaluatorOptions eo2 = evalOptionsFor(ctx2, curl);
        auto ev3Res = noise::NoiseStackEvaluator::create(mustCompileEuropa(kOtherSeed), eo2);
        REQUIRE(ev3Res.ok());
        pl::H1Field h3(tect2, ev3Res.value());
        int diff = 0;
        for (int i = 0; i < 12; ++i) {
            CylCoord p;
            p.lon = core::kTwoPi * (static_cast<double>(i) + 0.21) / 12.0;
            p.lat = 0.1 * static_cast<double>(i) - 0.5;
            p.z = 0.0;
            if (std::fabs(h1.sampleBake(p) - h3.sampleBake(p)) > 1e-6) ++diff;
        }
        CHECK(diff > 0);
    }
}

// ===========================================================================
// W19 F3 — Stage 0 plate-boundary curl warp hook
// ===========================================================================

TEST_CASE("F3: curl plate warp hook is wired, applied to plateAt/hTect, deterministic (W19)") {
    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = kStructureSeed;
    pc.boundarySamples = 9;
    auto baseRes = plate_ns::PlateTectonics::build(pc);
    auto warpRes = plate_ns::PlateTectonics::build(pc);
    auto detRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(baseRes.ok());
    REQUIRE(warpRes.ok());
    REQUIRE(detRes.ok());
    const plate_ns::PlateTectonics baseTect = baseRes.value();
    plate_ns::PlateTectonics warpedTect = warpRes.value();
    plate_ns::PlateTectonics detTect = detRes.value();

    auto ecfg = noise::loadMapConfigFile(europaFixturePath());
    REQUIRE(ecfg.ok());
    auto merged = noise::NoiseStackCompiler::merge(ecfg.value(), europaOptions());
    REQUIRE(merged.ok());
    const noise::CurlParams curl = curlParamsFromMerged(merged.value());
    const noise::NoisePlugin* curlPlugin =
        noise::NoisePluginRegistry::instance().find("curl");
    REQUIRE(curlPlugin != nullptr);
    if (curlPlugin == nullptr) return;

    const auto warpFn = pl::makeCurlPlateWarp(*curlPlugin, curl, curl.amplitude, kGenSeed);

    // amplitude 0 => identity warp (warpPoint wraps itself, plate/hTect same).
    warpedTect.setWarp(pl::makeCurlPlateWarp(*curlPlugin, curl, 0.0, kGenSeed));
    for (int i = 0; i < 12; ++i) {
        const CylCoord p{core::kTwoPi * (static_cast<double>(i) + 0.37) / 12.0,
                         -0.7 + 0.12 * static_cast<double>(i), 0.0};
        const CylCoord w = warpedTect.warpPoint(p);
        CylCoord c = p;
        c.wrap();
        CHECK(approxEq(w.lon, c.lon, 1e-12));
        CHECK(approxEq(w.lat, c.lat, 1e-12));
        CHECK(warpedTect.plateAt(p) == baseTect.plateAt(p));
        CHECK(approxEq(warpedTect.hTect(p), baseTect.hTect(p), 1e-6));
    }

    // Real warp (amplitude = 50 from the fixture): applied to plateAt/hTect.
    warpedTect.setWarp(warpFn);
    int moved = 0;
    int plateDiff = 0;
    int hDiff = 0;
    int warpedVsBaseDiff = 0;
    for (int a = 0; a < 17; ++a) {
        for (int b = 0; b < 9; ++b) {
            const CylCoord p{core::kTwoPi * (static_cast<double>(a) + 0.37) / 17.0,
                             -core::kHalfPi + core::kPi * (static_cast<double>(b) + 0.21) / 9.0,
                             0.0};
            const CylCoord w = warpedTect.warpPoint(p);
            CHECK(inLon(w.lon));
            CHECK(inLat(w.lat));
            // Hook plumbing: warpPoint(p) == raw helper(p).
            const CylCoord raw = warpFn(p);
            CHECK(approxEq(w.lon, raw.lon, 1e-12));
            CHECK(approxEq(w.lat, raw.lat, 1e-12));
            const double dlon = wrapDiffSigned(w.lon - p.lon);
            const double dlat = w.lat - p.lat;
            // Displacement is clamped to +-0.5 rad per axis (same as W6).
            CHECK(std::fabs(dlon) <= 0.5 + 1e-9);
            CHECK(std::fabs(dlat) <= 0.5 + 1e-9);
            if (std::fabs(dlon) > 1e-6 || std::fabs(dlat) > 1e-6) ++moved;
            // W23: plateAt(p) = Voronoi(warp(p)) still equals the identity
            // map evaluated at w; hTect now follows the p-space warped
            // boundaries (NOT baseTect.hTect(w) in general).
            CHECK(warpedTect.plateAt(p) == baseTect.plateAt(w));
            CHECK(approxEq(static_cast<double>(warpedTect.hTect(p)),
                           expectedHTectP(warpedTect, p), 1e-4));
            const double hWarped = static_cast<double>(warpedTect.hTect(p));
            if (std::fabs(hWarped - static_cast<double>(baseTect.hTect(w))) > 1e-4) {
                ++warpedVsBaseDiff;
            }
            if (warpedTect.plateAt(p) != baseTect.plateAt(p)) ++plateDiff;
            if (std::fabs(static_cast<double>(warpedTect.hTect(p)) -
                          static_cast<double>(baseTect.hTect(p))) > 1e-6) {
                ++hDiff;
            }
        }
    }
    CHECK(moved > 0);
    CHECK(plateDiff + hDiff > 0);
    CHECK(warpedVsBaseDiff > 0);  // W23: hTect(p) != base.hTect(warp(p))

    // W23: setWarp recomputes the stored boundaries as inverse-warped
    // p-space polylines; midpoint lies on the unwarped Voronoi edge, normal
    // separates A/B and convergence matches the warped normal.
    CHECK(warpedTect.boundaries().size() == baseTect.boundaries().size());
    REQUIRE(!warpedTect.boundaries().empty());
    const auto& wsites = warpedTect.voronoi().sites();
    for (const auto& b : warpedTect.boundaries()) {
        CHECK(b.polyline.size() ==
              std::max<std::uint32_t>(pc.boundarySamples,
                                      plate_ns::kMinWarpedBoundarySamples));
        for (std::size_t k = 1; k < b.polyline.size(); ++k) {
            CHECK(std::fabs(b.polyline[k].lon - b.polyline[k - 1].lon) < core::kPi);
        }
        CHECK(b.polyline.front().lon >= 0.0);
        CHECK(b.polyline.front().lon < core::kTwoPi);
        const auto& cm = b.polyline[b.polyline.size() / 2];
        const CylCoord qm = warpedTect.warpPoint(cm);
        const double dA = qm.distanceTo(
            CylCoord{wsites[b.plateA].lon, wsites[b.plateA].lat, 0.0});
        const double dB = qm.distanceTo(
            CylCoord{wsites[b.plateB].lon, wsites[b.plateB].lat, 0.0});
        CHECK(std::fabs(dA - dB) <= 2e-3);
        const auto nrm = warpedTect.boundaryNormal(b);
        CHECK(std::abs(std::hypot(nrm.first, nrm.second) - 1.0) < 1e-12);
        const double delta = 2e-3;
        CylCoord pB{core::wrapLon(cm.lon + delta * nrm.first),
                    core::clampLat(cm.lat + delta * nrm.second), 0.0};
        CylCoord pA{core::wrapLon(cm.lon - delta * nrm.first),
                    core::clampLat(cm.lat - delta * nrm.second), 0.0};
        CHECK(warpedTect.plateAt(pB) == b.plateB);
        CHECK(warpedTect.plateAt(pA) == b.plateA);
        const plate_ns::Plate& pa = warpedTect.plates()[b.plateA];
        const plate_ns::Plate& pb = warpedTect.plates()[b.plateB];
        CHECK(b.convergence == plate_ns::PlateTectonics::classifyConvergence(
                                   static_cast<double>(pa.motionX) - pb.motionX,
                                   static_cast<double>(pa.motionY) - pb.motionY,
                                   nrm.first, nrm.second, pc.convergenceEps));
        CHECK(warpedTect.distanceToBoundary(CylCoord{cm.lon, cm.lat, 0.0}, b) <=
              1e-12);
    }

    // W23: PlateNoiseContext distances/orientation use p-space warped
    // boundaries (no warpPoint(p)).
    {
        pl::PlateNoiseContext ctxW(warpedTect);
        int pSpaceChecked = 0;
        for (int i = 0; i < 24; ++i) {
            const CylCoord p{core::kTwoPi * (static_cast<double>(i % 6) + 0.31) / 6.0,
                             -1.1 + 2.2 * (static_cast<double>(i / 6) + 0.27) / 4.0,
                             0.0};
            double direct = std::numeric_limits<double>::infinity();
            for (const auto& b : warpedTect.boundaries()) {
                direct = std::min(direct, warpedTect.distanceToBoundary(p, b));
            }
            CHECK(approxEq(ctxW.distanceToBoundary(p, "any"), direct, 1e-12));
            CHECK(ctxW.distanceToBoundary(p, "any") ==
                  ctxW.distanceToBoundary(p, ""));
            CHECK(ctxW.distanceToBoundary(p, "any") ==
                  ctxW.distanceToCoast(p));
            CHECK(std::isfinite(ctxW.orientationAt(p, "boundary")));
            ++pSpaceChecked;
        }
        CHECK(pSpaceChecked == 24);
        // On a warped boundary midpoint the context distance is zero.
        for (const auto& b : warpedTect.boundaries()) {
            const auto& cm = b.polyline[b.polyline.size() / 2];
            const CylCoord pm{cm.lon, cm.lat, 0.0};
            CHECK(ctxW.distanceToBoundary(pm, "any") <= 1e-12);
            if (b.convergence == plate_ns::Convergence::Convergent) {
                CHECK(ctxW.distanceToBoundary(pm, "convergent") <= 1e-12);
                break;
            }
        }
    }

    // h1 = hTect + noise_stack changes too (same evaluator on both tects).
    {
        pl::PlateNoiseContext ctxB(baseTect);
        pl::PlateNoiseContext ctxW(warpedTect);
        auto evB = noise::NoiseStackEvaluator::create(mustCompileEuropa(kGenSeed),
                                                      evalOptionsFor(ctxB, curl));
        auto evW = noise::NoiseStackEvaluator::create(mustCompileEuropa(kGenSeed),
                                                      evalOptionsFor(ctxW, curl));
        REQUIRE(evB.ok());
        REQUIRE(evW.ok());
        pl::H1Field hB(baseTect, evB.value());
        pl::H1Field hW(warpedTect, evW.value());
        int h1Diff = 0;
        for (int i = 0; i < 24; ++i) {
            const CylCoord p{core::kTwoPi * (static_cast<double>(i % 6) + 0.3) / 6.0,
                             -1.1 + 2.2 * (static_cast<double>(i / 6) + 0.2) / 4.0, 0.0};
            if (std::fabs(hW.sampleBake(p) - hB.sampleBake(p)) > 1e-6) ++h1Diff;
        }
        CHECK(h1Diff > 0);
    }

    // The warp itself is periodic/continuous across the lon seam.
    for (double lat : {0.0, 0.4, -0.7}) {
        const CylCoord w0 = warpFn(CylCoord{0.0, lat, 0.0});
        const CylCoord w2 = warpFn(CylCoord{core::kTwoPi, lat, 0.0});
        CHECK(std::fabs(wrapDiffSigned(w0.lon - w2.lon)) < 1e-9);
        CHECK(approxEq(w0.lat, w2.lat, 1e-9));
    }

    // Determinism: independently built tect + warp gives identical results.
    detTect.setWarp(pl::makeCurlPlateWarp(*curlPlugin, curl, curl.amplitude, kGenSeed));
    for (int a = 0; a < 11; ++a) {
        for (int b = 0; b < 7; ++b) {
            const CylCoord p{core::kTwoPi * (static_cast<double>(a) + 0.19) / 11.0,
                             -core::kHalfPi + core::kPi * (static_cast<double>(b) + 0.33) / 7.0,
                             0.0};
            CHECK(detTect.plateAt(p) == warpedTect.plateAt(p));
            CHECK(detTect.hTect(p) == warpedTect.hTect(p));
            const CylCoord wd = detTect.warpPoint(p);
            const CylCoord ww = warpedTect.warpPoint(p);
            CHECK(wd.lon == ww.lon);
            CHECK(wd.lat == ww.lat);
        }
    }
}

// ===========================================================================
// M2/M3 — adaptive TIN built from h1_bake
// ===========================================================================

TEST_CASE("M2/M3: adaptive TIN refines h1_bake, canonical lon, deterministic") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    CHECK(N > 48);                         // > 6*8 base grid
    CHECK(N <= R.adaptive.maxVertices);
    CHECK(R.tinFinal.faces.size() > 80);   // > 2*(6-1)*8 base faces

    for (std::size_t i = 0; i < N; ++i) {
        const tin_ns::TinVertex& v = R.tinFinal.vertices[i];
        CHECK(v.id == static_cast<std::uint32_t>(i));
        CHECK(std::isfinite(v.pos.lon));
        CHECK(std::isfinite(v.pos.lat));
        CHECK(inLon(v.pos.lon));
        CHECK(inLat(v.pos.lat));
        CHECK(std::isfinite(v.baseElevation));
    }
    for (const tin_ns::TinFace& f : R.tinFinal.faces) {
        CHECK(f.v0 < N);
        CHECK(f.v1 < N);
        CHECK(f.v2 < N);
        CHECK(f.v0 != f.v1);
        CHECK(f.v1 != f.v2);
        CHECK(f.v0 != f.v2);
    }

    // Deterministic rebuild from the SAME params + h1_bake height function.
    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);
    auto evRes = noise::NoiseStackEvaluator::create(mustCompileEuropa(R.genSeed), eo);
    REQUIRE(evRes.ok());
    pl::H1Field h1(R.tect, evRes.value());
    auto againRes = tin_ns::buildAdaptiveTin(
        R.adaptive, [&](const CylCoord& p) { return h1.sampleBake(p); });
    REQUIRE(againRes.ok());
    const tin_ns::Tin& again = againRes.value();
    REQUIRE(again.vertices.size() == N);
    REQUIRE(again.faces.size() == R.tinFinal.faces.size());
    for (std::size_t i = 0; i < N; ++i) {
        CHECK(again.vertices[i].id == R.tinFinal.vertices[i].id);
        CHECK(again.vertices[i].pos.lon == R.tinFinal.vertices[i].pos.lon);
        CHECK(again.vertices[i].pos.lat == R.tinFinal.vertices[i].pos.lat);
        // baseElevation == float(h1.sampleBake(pos)) at every vertex.
        CHECK(again.vertices[i].baseElevation ==
              static_cast<float>(h1.sampleBake(R.tinFinal.vertices[i].pos)));
        CHECK(again.vertices[i].baseElevation == R.baseElev[i]);
    }
    for (std::size_t fi = 0; fi < again.faces.size(); ++fi) {
        CHECK(again.faces[fi].v0 == R.tinFinal.faces[fi].v0);
        CHECK(again.faces[fi].v1 == R.tinFinal.faces[fi].v1);
        CHECK(again.faces[fi].v2 == R.tinFinal.faces[fi].v2);
    }
}

// ===========================================================================
// M4 — CONNECTS flow: 2 Subterranean + 1 Portal, B2/B3, topoSort
// ===========================================================================

TEST_CASE("M4: CONNECTS flow (2 Subterranean + 1 Portal), B2/B3/B4, branching split") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.g1.nodes.size() == N);

    // Ocean classification around seaLevel.
    std::size_t ocean = 0;
    for (const tin_ns::FlowNode& n : R.g1.nodes) {
        if (n.kind == NodeKind::Ocean) {
            ++ocean;
            CHECK(n.elevation <= R.seaLevel + 1e-6f);
        } else {
            CHECK(n.elevation > R.seaLevel - 1e-6f);
        }
    }
    CHECK(ocean > 0);
    CHECK(ocean < N);

    // Graph invariants.
    CHECK(R.g1.allReachOcean());
    CHECK(R.g1.allNonOceanRouted());
    CHECK(R.g1.oceanHasNoOutgoing());
    CHECK(flow_ns::allSubterraneanHaveConnect(R.g1));
    CHECK(flow_ns::allSurfaceEdgesArePlain(R.g1));
    auto topo = R.g1.topoSort();
    CHECK(topo.ok());
    if (topo.ok()) CHECK(topo.value().size() == N);

    // Exactly 3 CONNECTS flow edges: 2 Subterranean (medium 1) + 1 Portal (2),
    // distinct non-zero connect ids, valid endpoints.
    REQUIRE(R.connectIds.size() == 3);
    int nSub = 0;
    int nPortal = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(R.connectIds[k] != 0);
        CHECK(R.connectFrom[k] < N);
        CHECK(R.connectTo[k] < N);
        CHECK(R.connectFrom[k] != R.connectTo[k]);
        if (R.connectMediums[k] == 1) ++nSub;
        if (R.connectMediums[k] == 2) ++nPortal;
        // Direction derived higher -> lower on first build.
        CHECK(R.connectFromElev[k] >= R.connectToElev[k]);
    }
    CHECK(nSub == 2);
    CHECK(nPortal == 1);
    CHECK(R.connectIds[0] != R.connectIds[1]);
    CHECK(R.connectIds[1] != R.connectIds[2]);
    CHECK(R.connectIds[0] != R.connectIds[2]);

    // Branching is expected (high sources keep their surface edge and gain a
    // Subterranean/Portal edge). Variant C equal split ([G] 8): B4 holds
    // unconditionally for this DAG because every node reaches Ocean;
    // allNonOceanSingleOut()/branchingNodes() are diagnostic only.
    const std::vector<std::uint32_t> br = flow_ns::branchingNodes(R.g1);
    CHECK(!br.empty());
    CHECK(!flow_ns::allNonOceanSingleOut(R.g1));
    CHECK(flow_ns::massConserved(R.g1));
    CHECK(flow_ns::oceanAccumulationSum(R.g1) ==
          doctest::Approx(static_cast<double>(N)).epsilon(1e-4));
}

// ===========================================================================
// M5 — stream power carves surface, Ocean untouched
// ===========================================================================

TEST_CASE("M5: stream power carves TIN (K_surf>K_sub, U small, Ocean untouched)") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.elevAfterSP.size() == N);
    CHECK(R.spParams.K_surface > R.spParams.K_subterranean);
    CHECK(R.spParams.U_surface >= 0.0f);
    CHECK(R.spParams.U_surface < 0.1f);
    CHECK(R.spParams.U_subterranean == 0.0f);
    CHECK(R.spParams.m == 0.5f);
    CHECK(R.spParams.n == 1.0f);
    CHECK(R.spParams.iterations == 12);
    CHECK(R.spParams.dt == 0.001f);

    CHECK(R.spChanged > 0);
    CHECK(R.spLowered > 0);
    CHECK(R.spMinDelta < 0.0f);
    CHECK(std::isfinite(R.spMinDelta));
    CHECK(std::isfinite(R.spMaxDelta));
    CHECK(R.spMinDelta > -5.0f);  // bounded carving
    CHECK(R.spMaxDelta < 5.0f);

    // Ocean nodes are skipped by stream power (bitwise unchanged).
    CHECK(R.spOceanChanged == 0);

    // Recompute stats from snapshots and cross-check the stored aggregates.
    std::size_t changed = 0;
    std::size_t lowered = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const float d = R.elevAfterSP[i] - R.baseElev[i];
        CHECK(std::isfinite(R.elevAfterSP[i]));
        if (d != 0.0f) ++changed;
        if (d < 0.0f) ++lowered;
    }
    CHECK(changed == R.spChanged);
    CHECK(lowered == R.spLowered);
    CHECK(changed < N);  // Ocean nodes untouched
}

// ===========================================================================
// M6 — thermal erosion
// ===========================================================================

TEST_CASE("M6: thermal erosion changes talus, keeps heights finite, ~mass conserved") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.elevAfterThermal.size() == N);
    CHECK(R.thParams.criticalTan == 0.15f);
    CHECK(R.thParams.iters == 3);
    CHECK(R.thParams.rate == 0.05f);
    CHECK(R.thChanged > 0);

    double sumAbs = 0.0;
    std::size_t changed = 0;
    for (std::size_t i = 0; i < N; ++i) {
        CHECK(std::isfinite(R.elevAfterThermal[i]));
        sumAbs += std::fabs(static_cast<double>(R.elevAfterThermal[i]));
        if (R.elevAfterThermal[i] != R.elevAfterSP[i]) ++changed;
    }
    CHECK(changed == R.thChanged);
    // Per-move mass conservation: sum drift only from float rounding.
    CHECK(std::fabs(R.thSumDrift) <= 1e-5 * sumAbs + 1e-4);
}

// ===========================================================================
// M7 — particle hydraulic erosion (sparse < 10%, parallel delta, determinism)
// ===========================================================================

TEST_CASE("M7: particle erosion (sparse density < 10%, delta parallel, deterministic)") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.particleDelta.size() == N);
    CHECK(R.particleDeltaParallel);
    CHECK(R.peParams.particleCount == 8);
    CHECK(R.peParams.iterations == 6);
    CHECK(R.peParams.seed == (kGenSeed ^ 0xABCDEFULL));
    CHECK(R.particleNonzero > 0);
    CHECK(R.particleStrong > 0);
    CHECK(R.particleStrong <= R.particleNonzero);

    // B7 precondition: natural nonzero delta density < 10%.
    CHECK(R.particleNonzero * 10 < N);
    std::size_t nonzero = 0;
    std::size_t mutated = 0;
    bool anyNegative = false;
    for (std::size_t i = 0; i < N; ++i) {
        CHECK(std::isfinite(R.particleDelta[i]));
        if (R.particleDelta[i] != 0.0f) ++nonzero;
        if (R.particleDelta[i] < 0.0f) anyNegative = true;
        if (R.elevAfterParticle[i] != R.elevAfterThermal[i]) ++mutated;
    }
    CHECK(nonzero == R.particleNonzero);
    CHECK(mutated > 0);
    CHECK(anyNegative);

    // Determinism: same Tin before particle + same params => bitwise deltas.
    tin_ns::Tin copy = R.tinBeforeSed;  // after particle snapshot
    // Re-create the pre-particle Tin from the thermal snapshot + face/pos by
    // using the snapshot's geometry and restoring thermal elevations.
    for (std::size_t i = 0; i < N; ++i) {
        copy.vertices[i].baseElevation = R.elevAfterThermal[i];
    }
    auto pe2 = erosion::particleErosion(copy, R.peParams);
    REQUIRE(pe2.ok());
    CHECK(pe2.value().erosionDeltaByVertex == R.particleDelta);
    for (std::size_t i = 0; i < N; ++i) {
        CHECK(copy.vertices[i].baseElevation == R.elevAfterParticle[i]);
    }

    // Adjusted sparse bake delta [G9]: subset S of the particle hits, sparse,
    // exactly bridges analytic base -> final eroded height.
    std::size_t deltaNonzero = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (R.bakeDelta[i] != 0.0f) {
            ++deltaNonzero;
            const double bridged = static_cast<double>(R.baseElev[i]) +
                                   static_cast<double>(R.bakeDelta[i]);
            CHECK(std::fabs(static_cast<double>(R.tinFinal.vertices[i].baseElevation) -
                            bridged) <= 1e-4);
        } else {
            CHECK(R.bakeDelta[i] == 0.0f);
        }
    }
    CHECK(deltaNonzero == R.deltaIds.size());
    CHECK(deltaNonzero > 0);
    CHECK(deltaNonzero * 10 < N);  // B7 strict
}

// ===========================================================================
// M3/M5 — post-erosion flow graph g2 + RiverNetwork extraction
// ===========================================================================

TEST_CASE("M3/M5: post-erosion flow + river extraction (non-empty, coverage, B6)") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.g2.nodes.size() == N);

    for (std::size_t i = 0; i < N; ++i) {
        CHECK(R.g2.nodes[i].id == static_cast<std::uint32_t>(i));
        CHECK(R.g2.nodes[i].elevation == R.elevAfterParticle[i]);
        CHECK(R.g2.nodes[i].pos.distanceTo(R.tinFinal.vertices[i].pos) <= 1e-9);
    }
    CHECK(R.g2.allReachOcean());
    CHECK(R.g2.oceanHasNoOutgoing());
    CHECK(flow_ns::allSubterraneanHaveConnect(R.g2));
    CHECK(flow_ns::allSurfaceEdgesArePlain(R.g2));
    CHECK(flow_ns::massConserved(R.g2));  // B4 (variant C split)
    CHECK(flow_ns::oceanAccumulationSum(R.g2) ==
          doctest::Approx(static_cast<double>(N)).epsilon(1e-4));
    auto topo = R.g2.topoSort();
    CHECK(topo.ok());

    // Pinned CONNECTS directions survive the erosion rebuild (g2).
    std::size_t pinned = 0;
    for (const tin_ns::FlowEdge& e : R.g2.edges) {
        if (e.kind != FlowEdgeKind::Subterranean) continue;
        for (std::size_t k = 0; k < R.connectIds.size(); ++k) {
            if (R.connectIds[k] != e.connect_id) continue;
            ++pinned;
            CHECK(e.from == R.connectFrom[k]);
            CHECK(e.to == R.connectTo[k]);
            CHECK(e.medium_type == R.connectMediums[k]);
        }
    }
    CHECK(pinned == 3);

    // aCrit chosen adaptively so that the network is non-empty.
    CHECK(R.aCrit >= 1.5f);
    CHECK(std::isfinite(R.aCrit));
    REQUIRE(!R.riversExtracted.reaches.empty());
    CHECK(R.channelEdges > 0);

    // Extraction contract is checked on the PRE-streamline network (points are
    // the FlowNode positions verbatim; streamlines refine them later, M8).
    std::size_t segments = 0;
    for (const river::RiverReach& r : R.riversExtracted.reaches) {
        CHECK(r.polyline.size() >= 2);
        segments += r.polyline.size() - 1;
        CHECK(r.upstream < N);
        CHECK(r.downstream < N);
        CHECK(r.upstream != r.downstream);
        CHECK(r.strahler >= 1);
        CHECK(isSurfaceOrSub(r.kind));
        // Upstream point canonical in [0, 2*pi), lat matches the node.
        const CylCoord& first = r.polyline.front();
        CHECK(inLon(first.lon));
        CHECK(first.lon == R.g2.nodes[r.upstream].pos.lon);
        CHECK(first.lat == R.g2.nodes[r.upstream].pos.lat);
        const CylCoord& last = r.polyline.back();
        CHECK(last.lat == R.g2.nodes[r.downstream].pos.lat);
        // B6 seam continuity + lat range + finiteness.
        for (std::size_t k = 0; k < r.polyline.size(); ++k) {
            const CylCoord& q = r.polyline[k];
            CHECK(std::isfinite(q.lon));
            CHECK(std::isfinite(q.lat));
            CHECK(inLat(q.lat));
            if (k > 0) {
                CHECK(std::fabs(q.lon - r.polyline[k - 1].lon) < core::kPi);
            }
        }
    }
    // Channel-edge coverage: every channel edge appears in exactly one reach
    // segment.
    CHECK(segments == R.channelEdges);
    CHECK(segments == R.riverSegmentsBefore);
    CHECK(R.rivers.maxStrahler() >= 1);
}

// ===========================================================================
// M8 — streamlines: widths, floodplain, meanders, seam contract, determinism
// ===========================================================================

TEST_CASE("M8: streamlines (W~A^0.5, floodplain 2-3W, meanders, seam, det)") {
    const RunResult& R = sameSeedRun();
    REQUIRE(R.rivers.reaches.size() == R.riversExtracted.reaches.size());
    CHECK(!R.rivers.reaches.empty());

    std::size_t segments = 0;
    std::size_t movedPoints = 0;
    for (std::size_t k = 0; k < R.rivers.reaches.size(); ++k) {
        const river::RiverReach& r = R.rivers.reaches[k];
        const river::RiverReach& before = R.riversExtracted.reaches[k];
        segments += r.polyline.size() - 1;
        CHECK(r.polyline.size() == before.polyline.size());
        CHECK(r.upstream == before.upstream);
        CHECK(r.downstream == before.downstream);
        CHECK(r.strahler == before.strahler);
        CHECK(r.kind == before.kind);

        CHECK(std::isfinite(r.channelWidth));
        CHECK(std::isfinite(r.floodplainWidth));
        CHECK(std::isfinite(r.meanderAmplitude));
        CHECK(r.channelWidth > 0.0f);
        CHECK(r.meanderAmplitude >= 0.0f);
        CHECK(static_cast<double>(r.floodplainWidth) >=
              2.0 * static_cast<double>(r.channelWidth) - 1e-6);
        CHECK(static_cast<double>(r.floodplainWidth) <=
              3.0 * static_cast<double>(r.channelWidth) + 1e-6);

        // Formula checks against the accumulated g2.
        const double aUp = static_cast<double>(R.g2.nodes[r.upstream].accumulation);
        const double aDown = static_cast<double>(R.g2.nodes[r.downstream].accumulation);
        double A = std::max(aUp, aDown);
        if (A < 1e-6) A = 1e-6;
        const double expW = static_cast<double>(R.slParams.widthScale) * std::sqrt(A);
        const double expFp =
            static_cast<double>(R.slParams.floodplainFactor) * expW;
        const double expAmp =
            static_cast<double>(R.slParams.meanderBaseAmplitude) / std::sqrt(A);
        CHECK(approxEq(r.channelWidth, expW, 1e-6 + 1e-5 * expW));
        CHECK(approxEq(r.floodplainWidth, expFp, 1e-6 + 1e-5 * expFp));
        CHECK(approxEq(r.meanderAmplitude, expAmp, 1e-6 + 1e-5 * expAmp));

        // Seam contract (B6) + canonical first lon + lat range.
        const CylCoord& first = r.polyline.front();
        CHECK(inLon(first.lon));
        for (std::size_t i = 0; i < r.polyline.size(); ++i) {
            const CylCoord& q = r.polyline[i];
            CHECK(std::isfinite(q.lon));
            CHECK(std::isfinite(q.lat));
            CHECK(inLat(q.lat));
            if (i > 0) {
                CHECK(std::fabs(q.lon - r.polyline[i - 1].lon) < core::kPi);
            }
        }
        // Meanders/gradient moved at least some points.
        REQUIRE(r.polyline.size() == before.polyline.size());
        for (std::size_t i = 0; i < r.polyline.size(); ++i) {
            if (r.polyline[i].lon != before.polyline[i].lon ||
                r.polyline[i].lat != before.polyline[i].lat) {
                ++movedPoints;
            }
        }
    }
    CHECK(segments == R.riverSegmentsBefore);
    CHECK(movedPoints > 0);

    // Determinism: same seed => bitwise identical refinement.
    river::RiverNetwork same = R.riversExtracted;
    auto sameRes = river::streamlinesRefine(same, R.tinBeforeSed, &R.g2,
                                            R.slSeed, R.slParams);
    REQUIRE(sameRes.ok());
    REQUIRE(same.reaches.size() == R.rivers.reaches.size());
    for (std::size_t k = 0; k < same.reaches.size(); ++k) {
        CHECK(same.reaches[k].channelWidth == R.rivers.reaches[k].channelWidth);
        CHECK(same.reaches[k].floodplainWidth ==
              R.rivers.reaches[k].floodplainWidth);
        CHECK(same.reaches[k].meanderAmplitude ==
              R.rivers.reaches[k].meanderAmplitude);
        REQUIRE(same.reaches[k].polyline.size() ==
                R.rivers.reaches[k].polyline.size());
        for (std::size_t i = 0; i < same.reaches[k].polyline.size(); ++i) {
            CHECK(same.reaches[k].polyline[i].lon ==
                  R.rivers.reaches[k].polyline[i].lon);
            CHECK(same.reaches[k].polyline[i].lat ==
                  R.rivers.reaches[k].polyline[i].lat);
        }
    }

    // A different seed changes the meander phase (phase derived per seed).
    river::RiverNetwork diffNet = R.riversExtracted;
    auto diffRes = river::streamlinesRefine(diffNet, R.tinBeforeSed, &R.g2,
                                            R.slSeed ^ 1ULL, R.slParams);
    REQUIRE(diffRes.ok());
    std::size_t diffPts = 0;
    for (std::size_t k = 0; k < diffNet.reaches.size(); ++k) {
        for (std::size_t i = 0; i < diffNet.reaches[k].polyline.size(); ++i) {
            if (diffNet.reaches[k].polyline[i].lon !=
                    R.rivers.reaches[k].polyline[i].lon ||
                diffNet.reaches[k].polyline[i].lat !=
                    R.rivers.reaches[k].polyline[i].lat) {
                ++diffPts;
            }
        }
    }
    CHECK(diffPts > 0);
}

// ===========================================================================
// M9 — sedimentation
// ===========================================================================

TEST_CASE("M9: sedimentation flattens near-channel, leaves far vertices untouched") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.elevAfterSed.size() == N);
    REQUIRE(R.elevAfterParticle.size() == N);
    REQUIRE(!R.rivers.reaches.empty());

    std::size_t changed = 0;
    std::size_t farBeyondMax = 0;
    std::size_t untouchedFar = 0;
    // F10: the maximum d_effect over all reaches (the strict outer bound).
    double maxReachEffect = static_cast<double>(R.sedParams.influenceDistance);
    if (R.sedParams.useReachFloodplain) {
        for (const river::RiverReach& r : R.rivers.reaches) {
            if (r.floodplainWidth > 0.0f) {
                maxReachEffect =
                    std::max(maxReachEffect, static_cast<double>(r.floodplainWidth));
            }
        }
    }
    for (std::size_t i = 0; i < N; ++i) {
        CHECK(std::isfinite(R.elevAfterSed[i]));
        const double before = static_cast<double>(R.elevAfterParticle[i]);
        const double after = static_cast<double>(R.elevAfterSed[i]);
        const NearestChannel nc =
            nearestChannel(R.rivers, R.tinFinal.vertices[i].pos);
        // F10: EVERY reach contributes within its own d_effect, so a vertex
        // may change when it lies within any reach's d_effect (not only the
        // nearest reach's).
        bool withinAnyReach = false;
        for (std::size_t ri = 0; ri < R.rivers.reaches.size(); ++ri) {
            const river::RiverReach& r = R.rivers.reaches[ri];
            const double d = distanceToReach(r, R.tinFinal.vertices[i].pos);
            if (d <= reachDEffect(r, R.sedParams) + 1e-5) {
                withinAnyReach = true;
                break;
            }
        }
        if (before != after) {
            ++changed;
            // Only vertices within some reach's d_effect may be modified.
            CHECK(withinAnyReach);
        } else if (!withinAnyReach) {
            ++untouchedFar;
        }
        if (nc.dist > maxReachEffect + 1e-5) {
            // Strictly beyond every reach's d_effect: bitwise untouched.
            CHECK(R.elevAfterSed[i] == R.elevAfterParticle[i]);
            ++farBeyondMax;
        }
    }
    CHECK(changed > 0);
    CHECK(changed == R.sedChanged);
    CHECK(R.sedMaxFloodplain > 0.0f);
    CHECK(R.sedMaxFloodplain < 0.5f);  // localized, not planet-wide
    CHECK(farBeyondMax > 0);
    CHECK(untouchedFar >= farBeyondMax);
}

// ===========================================================================
// M9 — SHM bake (Sparse + Full), invariants, hash gate, encode/decode
// ===========================================================================

TEST_CASE("M9 bake: SHM Sparse+Full, invariants, NOISE_STACK_HASH, encode/decode") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.arenaSparse.tin_storage == bake::kTinStorageSparse);
    REQUIRE(R.arenaFull.tin_storage == bake::kTinStorageFull);

    // Invariants + NOISE_STACK_HASH gate.
    CHECK(bake::validateArenaInvariants(R.arenaSparse).ok());
    CHECK(bake::validateArenaInvariants(R.arenaFull).ok());
    CHECK(bake::verifyNoiseHash(R.arenaSparse, R.yamlHash, R.genSeed).ok());
    CHECK(bake::verifyNoiseHash(R.arenaFull, R.yamlHash, R.genSeed).ok());
    CHECK_FALSE(bake::verifyNoiseHash(R.arenaSparse, R.yamlHash ^ 1ULL, R.genSeed).ok());
    CHECK_FALSE(bake::verifyNoiseHash(R.arenaSparse, R.yamlHash, R.genSeed + 1ULL).ok());

    // TIN storage structure.
    CHECK(R.arenaSparse.tinVertexTotal == static_cast<std::uint32_t>(N));
    CHECK(R.arenaFull.tinVertexTotal == static_cast<std::uint32_t>(N));
    CHECK(R.arenaSparse.tinVertices.size() == R.deltaIds.size());
    CHECK(R.arenaSparse.tinFaces.empty());
    CHECK(R.arenaFull.tinVertices.size() == N);
    CHECK(R.arenaFull.tinFaces.size() == R.tinFinal.faces.size());

    // B7 density strict for both modes.
    CHECK(bake::b7DensityOk(R.arenaSparse));
    CHECK(bake::b7DensityOk(R.arenaFull));
    CHECK(bake::countNonzeroErosionDelta(R.arenaSparse) == R.deltaIds.size());
    CHECK(bake::countNonzeroErosionDelta(R.arenaFull) == R.deltaIds.size());
    CHECK(bake::countNonzeroErosionDelta(R.arenaFull) * 10 < N);

    // Noise hash payload.
    REQUIRE(R.arenaSparse.noiseHash.has_value());
    REQUIRE(R.arenaFull.noiseHash.has_value());
    const bake::NoiseStackHashRecord& nh = R.arenaSparse.noiseHash.value();
    CHECK(nh.yaml_hash == R.yamlHash);
    CHECK(nh.generator_seed == R.genSeed);
    CHECK(nh.version == 2);
    CHECK(bake::noiseMapIdString(nh) == "europa");
    CHECK(R.arenaFull.noiseHash.value() == nh);

    // encode -> decode roundtrip both modes.
    REQUIRE(R.bytesSparse.size() > bake::kArenaTableEnd);
    REQUIRE(R.bytesFull.size() > bake::kArenaTableEnd);
    CHECK(bake::encode(R.arenaSparse) == R.bytesSparse);
    CHECK(bake::encode(R.arenaFull) == R.bytesFull);
    auto decS = bake::decode(R.bytesSparse);
    REQUIRE(decS.ok());
    CHECK(decS.value() == R.arenaSparse);
    CHECK(bake::encode(decS.value()) == R.bytesSparse);
    auto decF = bake::decode(R.bytesFull);
    REQUIRE(decF.ok());
    CHECK(decF.value() == R.arenaFull);
    CHECK(bake::encode(decF.value()) == R.bytesFull);

    // Flow / rivers / erosion points payload.
    CHECK(R.arenaSparse.flowNodes.size() == N);
    CHECK(R.arenaSparse.flowEdges.size() == R.g3.edges.size());
    CHECK(R.arenaSparse.riverReaches.size() == R.rivers.reaches.size());
    CHECK(R.arenaSparse.erosionPoints.size() > 0);
    CHECK(R.arenaSparse.erosionPoints.size() <= 8);
    CHECK(R.arenaSparse.plates.size() == R.tect.plates().size());
    CHECK(R.arenaSparse.plateBoundaries.size() == R.tect.boundaries().size());
    CHECK(R.arenaSparse.polylinePoints.size() >=
          R.arenaSparse.riverReaches.size() * 2);
}

// ===========================================================================
// §9.2 — determinism: two full runs same seed -> byte-identical SHM;
//        different seed -> different hash/SHM, same YAML plan structure
// ===========================================================================

TEST_CASE("§9.2: two same-seed runs -> byte-identical SHM; other seed differs") {
    const RunResult& R = sameSeedRun();

    // Same seed, fresh full run from scratch.
    RunResult second = runFullPipeline(kGenSeed);
    CHECK(second.yamlHash == R.yamlHash);
    CHECK(second.bytesSparse == R.bytesSparse);
    CHECK(second.bytesFull == R.bytesFull);
    CHECK(second.arenaSparse == R.arenaSparse);
    CHECK(second.arenaFull == R.arenaFull);
    CHECK(second.baseElev == R.baseElev);
    CHECK(second.elevAfterSP == R.elevAfterSP);
    CHECK(second.elevAfterThermal == R.elevAfterThermal);
    CHECK(second.elevAfterParticle == R.elevAfterParticle);
    CHECK(second.elevAfterSed == R.elevAfterSed);
    CHECK(second.tinFinal.vertices.size() == R.tinFinal.vertices.size());
    CHECK(second.rivers.reaches.size() == R.rivers.reaches.size());

    // Different generator_seed -> different SHM bytes and different h1.
    const RunResult& O = otherSeedRun();
    REQUIRE(O.genSeed == kOtherSeed);
    CHECK(O.yamlHash == R.yamlHash);   // yaml_hash excludes generator_seed
    CHECK(O.mapId == R.mapId);
    CHECK(O.arenaSparse.noiseHash.has_value());
    if (O.arenaSparse.noiseHash.has_value()) {
        CHECK(O.arenaSparse.noiseHash.value().generator_seed == kOtherSeed);
        CHECK(O.arenaSparse.noiseHash.value().yaml_hash == R.yamlHash);
    }
    CHECK(O.bytesSparse != R.bytesSparse);
    CHECK(O.bytesFull != R.bytesFull);
    CHECK(O.bytesSparse.size() > bake::kArenaTableEnd);
    CHECK(bake::validateArenaInvariants(O.arenaSparse).ok());
    CHECK(bake::verifyNoiseHash(O.arenaSparse, O.yamlHash, kOtherSeed).ok());
    CHECK_FALSE(bake::verifyNoiseHash(O.arenaSparse, O.yamlHash, kGenSeed).ok());
    // Another seed changes h1 (different base elevations / TIN).
    CHECK((O.baseElev != R.baseElev));

    // YAML plan structure (ids/stages/plugins/hash) is the same; only the
    // generator_seed carried in the plan differs.
    noise::CompiledPlan pSame = mustCompileEuropa(kGenSeed);
    noise::CompiledPlan pOther = mustCompileEuropa(kOtherSeed);
    CHECK(pSame.yaml_hash == pOther.yaml_hash);
    CHECK(pSame.map_id == pOther.map_id);
    CHECK(pSame.generator_seed == kGenSeed);
    CHECK(pOther.generator_seed == kOtherSeed);
    REQUIRE(pSame.layers.size() == pOther.layers.size());
    REQUIRE(pSame.layers.size() == 4);
    for (std::size_t i = 0; i < pSame.layers.size(); ++i) {
        CHECK(pSame.layers[i].id == pOther.layers[i].id);
        CHECK(pSame.layers[i].stage == pOther.layers[i].stage);
        CHECK(pSame.layers[i].type_name == pOther.layers[i].type_name);
        CHECK(pSame.layers[i].plugin->id() == pOther.layers[i].plugin->id());
    }
    CHECK(O.tect.plates().size() == R.tect.plates().size());
    // W22: the plate structure (explicit kStructureSeed) is identical across
    // generator_seed values - only the noise/h1 changed above. The warp hook
    // is seeded by generator_seed and W23 stores warped contours in
    // PlateMap.boundaries, so the UNWARPED Voronoi structure (voronoi()) is
    // identical while the warped boundary polylines differ.
    CHECK(O.tect.config().structureSeed == R.tect.config().structureSeed);
    CHECK(O.tect.config().structureSeed == kStructureSeed);
    for (std::size_t i = 0; i < R.tect.plates().size(); ++i) {
        CHECK(O.tect.plates()[i].id == R.tect.plates()[i].id);
        CHECK(O.tect.plates()[i].seedLon == R.tect.plates()[i].seedLon);
        CHECK(O.tect.plates()[i].seedLat == R.tect.plates()[i].seedLat);
        CHECK(O.tect.plates()[i].motionX == R.tect.plates()[i].motionX);
        CHECK(O.tect.plates()[i].motionY == R.tect.plates()[i].motionY);
        CHECK(O.tect.plates()[i].baseElev == R.tect.plates()[i].baseElev);
    }
    const auto& vR = R.tect.voronoi().boundaries();
    const auto& vO = O.tect.voronoi().boundaries();
    REQUIRE(vO.size() == vR.size());
    for (std::size_t i = 0; i < vR.size(); ++i) {
        CHECK(vO[i].plateA == vR[i].plateA);
        CHECK(vO[i].plateB == vR[i].plateB);
        REQUIRE(vO[i].polyline.size() == vR[i].polyline.size());
        for (std::size_t k = 0; k < vR[i].polyline.size(); ++k) {
            CHECK(vO[i].polyline[k].lon == vR[i].polyline[k].lon);
            CHECK(vO[i].polyline[k].lat == vR[i].polyline[k].lat);
        }
    }
    REQUIRE(O.tect.boundaries().size() == R.tect.boundaries().size());
    bool warpedBoundaryDiff = false;
    for (std::size_t i = 0; i < R.tect.boundaries().size(); ++i) {
        CHECK(O.tect.boundaries()[i].plateA == R.tect.boundaries()[i].plateA);
        CHECK(O.tect.boundaries()[i].plateB == R.tect.boundaries()[i].plateB);
        REQUIRE(O.tect.boundaries()[i].polyline.size() ==
                R.tect.boundaries()[i].polyline.size());
        for (std::size_t k = 0; k < R.tect.boundaries()[i].polyline.size();
             ++k) {
            if (O.tect.boundaries()[i].polyline[k].lon !=
                    R.tect.boundaries()[i].polyline[k].lon ||
                O.tect.boundaries()[i].polyline[k].lat !=
                    R.tect.boundaries()[i].polyline[k].lat) {
                warpedBoundaryDiff = true;
            }
        }
    }
    CHECK(warpedBoundaryDiff);
}

// ===========================================================================
// W22 - explicit structureSeed: same structureSeed + different generator_seed
//        => identical unwarped PlateMap/hTect and plate partition, different
//        h1; identical explicit inputs => identical h1/evaluator output.
// ===========================================================================

TEST_CASE("W22: structureSeed explicit - plates/hTect independent from generator_seed") {
    plate_ns::PlateTectonicsConfig pc;
    pc.plateCount = 6;
    pc.structureSeed = kStructureSeed;
    pc.boundarySamples = 9;
    auto aRes = plate_ns::PlateTectonics::build(pc);
    auto bRes = plate_ns::PlateTectonics::build(pc);
    REQUIRE(aRes.ok());
    REQUIRE(bRes.ok());
    const plate_ns::PlateTectonics& ta = aRes.value();
    const plate_ns::PlateTectonics& tb = bRes.value();
    CHECK(ta.config().structureSeed == kStructureSeed);
    REQUIRE(ta.plates().size() == tb.plates().size());
    REQUIRE(ta.boundaries().size() == tb.boundaries().size());
    for (std::size_t i = 0; i < ta.plates().size(); ++i) {
        CHECK(ta.plates()[i].id == tb.plates()[i].id);
        CHECK(ta.plates()[i].seedLon == tb.plates()[i].seedLon);
        CHECK(ta.plates()[i].seedLat == tb.plates()[i].seedLat);
        CHECK(ta.plates()[i].motionX == tb.plates()[i].motionX);
        CHECK(ta.plates()[i].motionY == tb.plates()[i].motionY);
        CHECK(ta.plates()[i].baseElev == tb.plates()[i].baseElev);
    }
    for (std::size_t i = 0; i < ta.boundaries().size(); ++i) {
        CHECK(ta.boundaries()[i].plateA == tb.boundaries()[i].plateA);
        CHECK(ta.boundaries()[i].plateB == tb.boundaries()[i].plateB);
        CHECK(ta.boundaries()[i].convergence == tb.boundaries()[i].convergence);
        REQUIRE(ta.boundaries()[i].polyline.size() ==
                tb.boundaries()[i].polyline.size());
        for (std::size_t k = 0; k < ta.boundaries()[i].polyline.size(); ++k) {
            CHECK(ta.boundaries()[i].polyline[k].lon ==
                  tb.boundaries()[i].polyline[k].lon);
            CHECK(ta.boundaries()[i].polyline[k].lat ==
                  tb.boundaries()[i].polyline[k].lat);
        }
    }
    // hTect and plateAt are bit-identical for identical structureSeed.
    bool structureSame = true;
    for (int i = 0; i < 32; ++i) {
        const CylCoord p{core::kTwoPi * (static_cast<double>(i) + 0.17) / 32.0,
                         -1.2 + 2.4 * (static_cast<double>(i % 8) + 0.5) / 8.0,
                         0.0};
        structureSame = structureSame && ta.plateAt(p) == tb.plateAt(p) &&
                        ta.hTect(p) == tb.hTect(p);
    }
    CHECK(structureSame);

    // The cached full-scenario runs (kGenSeed vs kOtherSeed, same
    // kStructureSeed) keep the UNWARPED Voronoi structure identical; their
    // stored warped boundaries differ because the curl warp is seeded by
    // generator_seed (W23).
    const RunResult& R = sameSeedRun();
    const RunResult& O = otherSeedRun();
    REQUIRE(O.tect.plates().size() == R.tect.plates().size());
    for (std::size_t i = 0; i < R.tect.plates().size(); ++i) {
        CHECK(O.tect.plates()[i].seedLon == R.tect.plates()[i].seedLon);
        CHECK(O.tect.plates()[i].seedLat == R.tect.plates()[i].seedLat);
        CHECK(O.tect.plates()[i].motionX == R.tect.plates()[i].motionX);
        CHECK(O.tect.plates()[i].motionY == R.tect.plates()[i].motionY);
        CHECK(O.tect.plates()[i].baseElev == R.tect.plates()[i].baseElev);
    }
    const auto& vrW = R.tect.voronoi().boundaries();
    const auto& voW = O.tect.voronoi().boundaries();
    REQUIRE(voW.size() == vrW.size());
    for (std::size_t i = 0; i < vrW.size(); ++i) {
        REQUIRE(voW[i].polyline.size() == vrW[i].polyline.size());
        for (std::size_t k = 0; k < vrW[i].polyline.size(); ++k) {
            CHECK(voW[i].polyline[k].lon == vrW[i].polyline[k].lon);
            CHECK(voW[i].polyline[k].lat == vrW[i].polyline[k].lat);
        }
    }
    REQUIRE(O.tect.boundaries().size() == R.tect.boundaries().size());
    // Same explicit inputs => identical evaluator/h1 (no hidden inputs).
    {
        pl::PlateNoiseContext ctxA(ta);
        pl::PlateNoiseContext ctxB(tb);
        const noise::CurlParams curl = R.curl;
        auto evA1 = noise::NoiseStackEvaluator::create(
            mustCompileEuropa(kGenSeed), evalOptionsFor(ctxA, curl));
        auto evA2 = noise::NoiseStackEvaluator::create(
            mustCompileEuropa(kGenSeed), evalOptionsFor(ctxB, curl));
        REQUIRE(evA1.ok());
        REQUIRE(evA2.ok());
        pl::H1Field hA1(ta, evA1.value());
        pl::H1Field hA2(tb, evA2.value());
        bool exact = true;
        for (int i = 0; i < 32; ++i) {
            const CylCoord p{core::kTwoPi * (static_cast<double>(i) + 0.29) / 32.0,
                             -1.1 + 2.2 * (static_cast<double>(i % 8) + 0.4) / 8.0,
                             0.0};
            exact = exact && hA1.sampleBake(p) == hA2.sampleBake(p) &&
                    hA1.evaluateBake(p) == hA2.evaluateBake(p) &&
                    hA1.evaluateFull(p) == hA2.evaluateFull(p) &&
                    hA1.evaluateRuntime(p) == hA2.evaluateRuntime(p);
        }
        CHECK(exact);
    }
}

// ===========================================================================
// M10 — runtime chunk generation (Sparse with rebuilder): formula, rivers,
//        caves, determinism, B16 analog
// ===========================================================================

TEST_CASE("M10 runtime sparse: rebuilder, §7/B16 formula, rivers, caves, determinism") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.arenaSparse.tin_storage == bake::kTinStorageSparse);

    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);
    int rebuildCalls = 0;
    auto policy = makeSparsePolicy(R.adaptive, R.tect, rebuildCalls);
    auto created = runtime::RuntimeChunkGen::create(
        R.arenaSparse, mustCompileEuropa(R.genSeed), eo, {}, policy, &R.tect);
    REQUIRE(created.ok());
    if (!created.ok()) {
        INFO("sparse create: " << created.error());
        return;
    }
    const runtime::RuntimeChunkGen& gen = created.value();
    CHECK(rebuildCalls == 1);
    CHECK(gen.tinStorage() == bake::kTinStorageSparse);
    CHECK(gen.vertexCount() == N);
    CHECK(&gen.arena() == &R.arenaSparse);
    CHECK(gen.rbf().pointCount() == R.arenaSparse.erosionPoints.size());
    CHECK(gen.hasTectonicBase());
    CHECK(gen.tectonics() == &R.tect);

    const noise::NoiseStackEvaluator& ev = gen.evaluator();
    const runtime::SparseRBF& rbf = gen.rbf();
    const pl::H1Field h1(R.tect, ev);

    auto genRes = gen.generate();
    REQUIRE(genRes.ok());
    if (!genRes.ok()) {
        INFO("sparse generate: " << genRes.error());
        return;
    }
    const runtime::ChunkResult& chunk = genRes.value();
    CHECK(chunk.hash_verified);
    CHECK(chunk.yaml_hash == R.yamlHash);
    CHECK(chunk.generator_seed == R.genSeed);
    CHECK(chunk.map_id == "europa");
    CHECK(chunk.tin_storage == bake::kTinStorageSparse);
    CHECK(chunk.has_tectonic_base);
    REQUIRE(chunk.vertices.size() == N);
    REQUIRE(chunk.faces.size() == R.tinFinal.faces.size());

    std::size_t tectNonzero = 0;
    std::size_t heightDiffTect = 0;
    std::size_t heightDiffSameSign = 0;
    std::size_t heightDiffNearTect = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const runtime::ChunkVertex& cv = chunk.vertices[i];
        CHECK(cv.id == static_cast<std::uint32_t>(i));
        CHECK(std::isfinite(cv.height));
        CHECK(std::isfinite(cv.h_bake));
        CHECK(std::isfinite(cv.h_rbf));
        CHECK(std::isfinite(cv.h_detail));
        CHECK(std::isfinite(cv.baseElevation));
        CHECK(inLon(cv.lon));
        CHECK(inLat(cv.lat));
        CHECK(cv.kind == NodeKind::Regular);
        const CylCoord p{cv.lon, cv.lat, 0.0};
        // Rebuilt base stays the reported baseElevation.
        CHECK(cv.baseElevation == R.baseElev[i]);
        CHECK(cv.erosionDelta == R.bakeDelta[i]);
        // [G10] h_bake = hTect + evaluate_bake == H1Field.evaluateBake(p).
        const float hTect = R.tect.hTect(p);
        CHECK(approxEq(cv.h_bake, h1.evaluateBake(p), 1e-6));
        CHECK(approxEq(cv.h_bake, hTect + ev.evaluate_bake(p), 1e-5));
        CHECK(cv.h_rbf == rbf.evaluate(p));
        CHECK(approxEq(cv.h_detail, ev.evaluate_runtime(p), 1e-6));
        CHECK(approxEq(cv.h_detail, h1.evaluateRuntime(p), 0.0));
        // §7 [G10]: apply_stack_post(h1.evaluateBake + h_rbf + h_detail) + delta.
        const float pre = cv.h_bake + cv.h_rbf + cv.h_detail;
        const float expected = ev.apply_stack_post(pre) + R.bakeDelta[i];
        CHECK(approxEq(cv.height, expected, 1e-5));
        // B16 analog on H1Field: evaluateBake + evaluateRuntime == evaluateFull.
        CHECK(approxEq(static_cast<double>(h1.evaluateBake(p)) +
                           static_cast<double>(h1.evaluateRuntime(p)),
                       static_cast<double>(h1.evaluateFull(p)), 1e-4));
        // W6 invariant (noise stack only) still holds.
        const double full = static_cast<double>(ev.evaluate_bake(p)) +
                            static_cast<double>(ev.evaluate_runtime(p));
        CHECK(approxEq(full, ev.evaluate_full_stack(p), 1e-4));
        // Heights include h_tect: compare with the previous noise-only formula.
        const float noisePre =
            ev.evaluate_bake(p) + cv.h_rbf + ev.evaluate_runtime(p);
        const float noiseExpected =
            ev.apply_stack_post(noisePre) + R.bakeDelta[i];
        const float diff = cv.height - noiseExpected;
        CHECK(approxEq(diff, ev.apply_stack_post(pre) -
                                 ev.apply_stack_post(noisePre),
                       1e-5));
        if (std::fabs(hTect) > 1e-4f) ++tectNonzero;
        if (std::fabs(diff) > 1e-4f) ++heightDiffTect;
        if (std::fabs(hTect) > 1e-4f && diff * hTect > 0.0f) {
            ++heightDiffSameSign;
        }
        // On the linear pieces of the fixture's stack.post (terrace weight
        // 0.3 blends toward the quantized value) the height difference is
        // 0.7*hTect; accept the whole blend range [0.5, 1.5]*|hTect|.
        if (std::fabs(hTect) > 1e-4f &&
            std::fabs(diff - hTect) <= 0.5f * std::fabs(hTect)) {
            ++heightDiffNearTect;
        }
    }
    REQUIRE(N > 0);
    CHECK(tectNonzero > 0);
    CHECK(heightDiffTect > 0);
    CHECK(heightDiffSameSign > 0);
    CHECK(heightDiffNearTect > 0);
    for (std::size_t fi = 0; fi < chunk.faces.size(); ++fi) {
        CHECK(chunk.faces[fi].v0 == R.tinFinal.faces[fi].v0);
        CHECK(chunk.faces[fi].v1 == R.tinFinal.faces[fi].v1);
        CHECK(chunk.faces[fi].v2 == R.tinFinal.faces[fi].v2);
    }

    // Rivers attached == extracted (upstream/downstream/strahler/kind/polyline).
    REQUIRE(chunk.rivers.size() == R.rivers.reaches.size());
    for (std::size_t k = 0; k < chunk.rivers.size(); ++k) {
        const runtime::RiverPolyline& rp = chunk.rivers[k];
        const river::RiverReach& rr = R.rivers.reaches[k];
        CHECK(rp.upstream == rr.upstream);
        CHECK(rp.downstream == rr.downstream);
        CHECK(rp.strahler == rr.strahler);
        CHECK(rp.kind == static_cast<std::uint8_t>(rr.kind));
        REQUIRE(rp.polyline.size() == rr.polyline.size());
        for (std::size_t i = 0; i < rp.polyline.size(); ++i) {
            CHECK(rp.polyline[i].lon == rr.polyline[i].lon);
            CHECK(rp.polyline[i].lat == rr.polyline[i].lat);
            CHECK(rp.polyline[i].z == rr.polyline[i].z);
        }
    }

    // Caves == Subterranean/Portal FLOW_EDGEs of g3.
    std::vector<const tin_ns::FlowEdge*> subEdges;
    for (const tin_ns::FlowEdge& e : R.g3.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) subEdges.push_back(&e);
    }
    REQUIRE(subEdges.size() == 3);
    REQUIRE(chunk.caves.size() == subEdges.size());
    for (const runtime::SubterraneanEdge& ce : chunk.caves) {
        CHECK(ce.connect_id != 0);
        CHECK(isMedium(ce.medium_type));
        CHECK(std::isfinite(ce.length));
        CHECK(std::isfinite(ce.slope));
        bool matched = false;
        for (const tin_ns::FlowEdge* e : subEdges) {
            if (e->connect_id != ce.connect_id) continue;
            matched = true;
            CHECK(ce.from == e->from);
            CHECK(ce.to == e->to);
            CHECK(ce.length == e->length);
            CHECK(ce.slope == e->slope);
            CHECK(ce.medium_type == e->medium_type);
        }
        CHECK(matched);
    }

    // Determinism: two generate() calls bitwise equal.
    auto genRes2 = gen.generate();
    REQUIRE(genRes2.ok());
    CHECK(genRes2.value() == chunk);
    // The arena is read-only: encoded bytes unchanged after generation.
    CHECK(bake::encode(R.arenaSparse) == R.bytesSparse);
}

// ===========================================================================
// M10 — Full storage + sparse vs full equivalence
// ===========================================================================

TEST_CASE("M10 runtime full: sparse vs full heights equal, bases differ [G9]") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    REQUIRE(R.arenaFull.tin_storage == bake::kTinStorageFull);

    const runtime::ChunkResult sparse = generateSparseChunk(R);
    const runtime::ChunkResult full = generateFullChunk(R);

    CHECK(sparse.hash_verified);
    CHECK(full.hash_verified);
    CHECK(sparse.has_tectonic_base);
    CHECK(full.has_tectonic_base);
    CHECK(full.tin_storage == bake::kTinStorageFull);
    REQUIRE(full.vertices.size() == sparse.vertices.size());
    REQUIRE(full.vertices.size() == N);
    CHECK(full.faces.size() == sparse.faces.size());
    CHECK(full.faces.size() == R.tinFinal.faces.size());

    std::size_t baseDiffer = 0;
    std::size_t heightExact = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const runtime::ChunkVertex& a = sparse.vertices[i];
        const runtime::ChunkVertex& b = full.vertices[i];
        CHECK(a.id == b.id);
        CHECK(a.lon == b.lon);
        CHECK(a.lat == b.lat);
        CHECK(a.kind == b.kind);
        CHECK(a.erosionDelta == b.erosionDelta);
        // Heights come from hTect + evaluator + RBF + delta only; both
        // storage modes must agree (bitwise observed; tolerance asserted).
        CHECK(approxEq(a.height, b.height, 1e-6));
        if (a.height == b.height) ++heightExact;
        CHECK(approxEq(a.h_bake, b.h_bake, 0.0));
        CHECK(approxEq(a.h_rbf, b.h_rbf, 0.0));
        CHECK(approxEq(a.h_detail, b.h_detail, 0.0));
        // Base elevations differ: Full stores the final eroded Tin height,
        // Sparse keeps the rebuilt analytic base (eroded-Tin convention).
        CHECK(b.baseElevation == R.elevAfterSed[i]);
        CHECK(a.baseElevation == R.baseElev[i]);
        if (a.baseElevation != b.baseElevation) ++baseDiffer;
    }
    CHECK(heightExact == N);
    CHECK(baseDiffer > 0);
    for (std::size_t fi = 0; fi < full.faces.size(); ++fi) {
        CHECK(full.faces[fi].v0 == sparse.faces[fi].v0);
        CHECK(full.faces[fi].v1 == sparse.faces[fi].v1);
        CHECK(full.faces[fi].v2 == sparse.faces[fi].v2);
    }
    CHECK(full.rivers == sparse.rivers);
    CHECK(full.caves == sparse.caves);
    CHECK(full.yaml_hash == sparse.yaml_hash);
    CHECK(full.generator_seed == sparse.generator_seed);
    CHECK(full.map_id == sparse.map_id);
}

// ===========================================================================
// M10 — NOISE_STACK_HASH gate failures (yaml_hash/seed/version/missing/map_id)
// ===========================================================================

TEST_CASE("M10 gate: tampered SHM (hash/seed/version/missing/map_id/plan) -> create fails") {
    const RunResult& R = sameSeedRun();
    REQUIRE(R.arenaSparse.noiseHash.has_value());
    pl::PlateNoiseContext ctx(R.tect);
    const noise::EvaluatorOptions eo = evalOptionsFor(ctx, R.curl);

    // Positive control.
    {
        int calls = 0;
        auto policy = makeSparsePolicy(R.adaptive, R.tect, calls);
        auto created = runtime::RuntimeChunkGen::create(
            R.arenaSparse, mustCompileEuropa(R.genSeed), eo, {}, policy, &R.tect);
        REQUIRE(created.ok());
        CHECK(calls == 1);
        auto generated = created.value().generate();
        REQUIRE(generated.ok());
        CHECK(generated.value().hash_verified);
        CHECK(generated.value().has_tectonic_base);
    }

    auto expectFailure = [&](const bake::VectorArena& arena,
                             noise::CompiledPlan plan,
                             const std::string& needleA,
                             const std::string& needleB) {
        int calls = 0;
        auto policy = makeSparsePolicy(R.adaptive, R.tect, calls);
        auto created = runtime::RuntimeChunkGen::create(
            arena, std::move(plan), eo, {}, policy, &R.tect);
        REQUIRE_FALSE(created.ok());
        if (!created.ok()) {
            CHECK(contains(created.error(), needleA));
            if (!needleB.empty()) CHECK(contains(created.error(), needleB));
        }
        CHECK(calls == 0);  // gate fails before rebuilder work
    };

    // (a) yaml_hash tampered in arena.
    {
        bake::VectorArena arena = R.arenaSparse;
        arena.noiseHash->yaml_hash ^= 1ULL;
        expectFailure(arena, mustCompileEuropa(R.genSeed), "yaml_hash", "B18");
    }
    // (b) generator_seed tampered in arena.
    {
        bake::VectorArena arena = R.arenaSparse;
        arena.noiseHash->generator_seed ^= 0x10ULL;
        expectFailure(arena, mustCompileEuropa(R.genSeed), "generator_seed", "B8");
    }
    // (c) NOISE_STACK_HASH version != 2.
    {
        bake::VectorArena arena = R.arenaSparse;
        arena.noiseHash->version = 1;
        expectFailure(arena, mustCompileEuropa(R.genSeed), "version", "NOISE_STACK_HASH");
    }
    // (d) NOISE_STACK_HASH missing.
    {
        bake::VectorArena arena = R.arenaSparse;
        arena.noiseHash.reset();
        expectFailure(arena, mustCompileEuropa(R.genSeed),
                      "NOISE_STACK_HASH missing", "");
    }
    // (e) map_id mismatch (canonical "other_map", invariants still pass).
    {
        bake::VectorArena arena = R.arenaSparse;
        std::memset(arena.noiseHash->map_id, 0, sizeof(arena.noiseHash->map_id));
        std::memcpy(arena.noiseHash->map_id, "other_map", 10);
        REQUIRE(bake::validateArenaInvariants(arena).ok());
        expectFailure(arena, mustCompileEuropa(R.genSeed), "map_id mismatch", "europa");
    }
    // (f) plan compiled from the base fixture (different yaml_hash/map_id).
    {
        noise::CompiledPlan basePlan = mustCompileBase(R.genSeed);
        expectFailure(R.arenaSparse, std::move(basePlan), "yaml_hash", "gate");
    }
    // (g) plan compiled for a different generator_seed -> seed gate failure.
    {
        expectFailure(R.arenaSparse, mustCompileEuropa(R.genSeed + 1), "generator_seed", "B8");
    }
    // (h) Full mode: seed mismatch in arena also fails before any TIN rebuild.
    {
        bake::VectorArena arena = R.arenaFull;
        arena.noiseHash->generator_seed ^= 1ULL;
        auto created = runtime::RuntimeChunkGen::create(
            arena, mustCompileEuropa(R.genSeed), eo, {}, {}, &R.tect);
        REQUIRE_FALSE(created.ok());
        if (!created.ok()) CHECK(contains(created.error(), "generator_seed"));
    }
}

// ===========================================================================
// Appendix B invariants on the baked arena (B3/B5/B6/B7/B8/B18 + alignment)
// ===========================================================================

TEST_CASE("Invariants: arena B3/B5/B6/B7/B8/B18, FLOW_NODE<->TIN alignment") {
    const RunResult& R = sameSeedRun();
    const std::size_t N = R.tinFinal.vertices.size();
    const bake::VectorArena& a = R.arenaSparse;

    // PLATE: sorted ids, canonical coords.
    CHECK(a.plates.size() == 6);
    for (std::size_t i = 0; i < a.plates.size(); ++i) {
        const bake::PlateRecord& p = a.plates[i];
        if (i > 0) CHECK(p.id > a.plates[i - 1].id);
        CHECK(inLon(p.seedLon));
        CHECK(inLat(p.seedLat));
        CHECK(std::isfinite(p.motionX));
        CHECK(std::isfinite(p.motionY));
        CHECK(std::isfinite(p.baseElev));
    }

    // PLATE_BOUNDARY: per-component, plateA < plateB, B6 polyline slices.
    REQUIRE(!a.plateBoundaries.empty());
    CHECK(a.plateBoundaries.size() == R.tect.boundaries().size());
    for (const bake::PlateBoundaryRecord& b : a.plateBoundaries) {
        CHECK(b.plateA < b.plateB);
        CHECK(b.plateA < a.plates.size());
        CHECK(b.plateB < a.plates.size());
        CHECK(b.convergence <= 2);
        CHECK(b.polylineLen >= 2);
        REQUIRE(static_cast<std::size_t>(b.polylineOffset) +
                    static_cast<std::size_t>(b.polylineLen) <=
                a.polylinePoints.size());
        for (std::uint32_t k = 0; k < b.polylineLen; ++k) {
            const bake::PolylinePointRecord& p =
                a.polylinePoints[static_cast<std::size_t>(b.polylineOffset) + k];
            CHECK(std::isfinite(p.lon));
            CHECK(std::isfinite(p.lat));
            CHECK(inLat(p.lat));
            if (k > 0) {
                const bake::PolylinePointRecord& prev =
                    a.polylinePoints[static_cast<std::size_t>(b.polylineOffset) + k - 1];
                CHECK(std::fabs(p.lon - prev.lon) < core::kPi);
            }
        }
    }

    // FLOW_NODE <-> TIN alignment (Fix-R14) + B5.
    REQUIRE(a.flowNodes.size() == N);
    for (std::size_t i = 0; i < N; ++i) {
        const bake::FlowNodeRecord& n = a.flowNodes[i];
        CHECK(n.id == static_cast<std::uint32_t>(i));
        CHECK(inLon(n.lon));
        CHECK(inLat(n.lat));
        CHECK(n.kind <= static_cast<std::uint8_t>(NodeKind::Ocean));
        CHECK(std::isfinite(n.elevation));
        CHECK(std::isfinite(n.accumulation));
        const tin_ns::TinVertex& tv = R.tinFinal.vertices[i];
        CHECK(approxEq(n.lon, tv.pos.lon, 1e-9));
        CHECK(approxEq(n.lat, tv.pos.lat, 1e-9));
        CHECK(std::fabs(static_cast<double>(n.elevation) -
                        static_cast<double>(tv.baseElevation)) <= 1e-4);
        CHECK(approxEq(n.accumulation, R.g3.nodes[i].accumulation, 0.0));
    }

    // FLOW_EDGE: B3 (subterranean connect_id != 0 + medium 1/2; surface 0/0).
    std::size_t subCount = 0;
    for (const bake::FlowEdgeRecord& e : a.flowEdges) {
        CHECK(e.from < N);
        CHECK(e.to < N);
        CHECK(e.from != e.to);
        CHECK(std::isfinite(e.length));
        CHECK(std::isfinite(e.slope));
        if (e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Surface)) {
            CHECK(e.connect_id == 0);
            CHECK(e.medium_type == 0);
        } else {
            REQUIRE(e.kind == static_cast<std::uint8_t>(FlowEdgeKind::Subterranean));
            CHECK(e.connect_id != 0);
            CHECK(isMedium(e.medium_type));
            ++subCount;
        }
    }
    CHECK(subCount == 3);
    CHECK(bake::b3SubterraneanHaveConnect(a));
    CHECK(bake::b3SurfaceEdgesPlain(a));

    // RIVER_REACH: endpoints/kind/polyline B6.
    CHECK(a.riverReaches.size() == R.rivers.reaches.size());
    for (const bake::RiverReachRecord& r : a.riverReaches) {
        CHECK(r.upstream < N);
        CHECK(r.downstream < N);
        CHECK(isRiverKind(r.kind));
        CHECK(r.strahler >= 1);
        CHECK(r.polylineLen >= 2);
        REQUIRE(static_cast<std::size_t>(r.polylineOffset) +
                    static_cast<std::size_t>(r.polylineLen) <=
                a.polylinePoints.size());
        for (std::uint32_t k = 1; k < r.polylineLen; ++k) {
            const bake::PolylinePointRecord& p =
                a.polylinePoints[static_cast<std::size_t>(r.polylineOffset) + k];
            const bake::PolylinePointRecord& prev =
                a.polylinePoints[static_cast<std::size_t>(r.polylineOffset) + k - 1];
            CHECK(std::fabs(p.lon - prev.lon) < core::kPi);
        }
    }

    // EROSION_POINT: B5 canonical, finite deltaZ.
    CHECK(a.erosionPoints.size() <= 8);
    for (const bake::ErosionPointRecord& p : a.erosionPoints) {
        CHECK(inLon(p.lon));
        CHECK(inLat(p.lat));
        CHECK(std::isfinite(p.deltaZ));
    }

    // Sparse TIN_VERTEX exceptions: ascending ids, exception rule, B5.
    std::uint32_t prevId = 0;
    for (std::size_t i = 0; i < a.tinVertices.size(); ++i) {
        const bake::TinVertexRecord& v = a.tinVertices[i];
        CHECK(v.id < a.tinVertexTotal);
        if (i > 0) CHECK(v.id > prevId);
        prevId = v.id;
        CHECK((v.erosionDelta != 0.0f ||
               v.kind != static_cast<std::uint8_t>(NodeKind::Regular)));
        CHECK(v.erosionDelta != 0.0f);  // selected S all have nonzero delta
        CHECK(inLon(v.lon));
        CHECK(inLat(v.lat));
        CHECK(std::isfinite(v.elevation));
        CHECK(std::isfinite(v.erosionDelta));
        // Eroded-Tin convention: elevation = base + delta.
        const double base = static_cast<double>(R.baseElev[v.id]);
        const double bridged = base + static_cast<double>(v.erosionDelta);
        CHECK(std::fabs(static_cast<double>(v.elevation) - bridged) <= 1e-4);
    }

    // Full TIN_VERTEX: all vertices, ids == index; faces valid.
    const bake::VectorArena& f = R.arenaFull;
    REQUIRE(f.tinVertices.size() == N);
    for (std::size_t i = 0; i < N; ++i) {
        const bake::TinVertexRecord& v = f.tinVertices[i];
        CHECK(v.id == static_cast<std::uint32_t>(i));
        CHECK(inLon(v.lon));
        CHECK(inLat(v.lat));
        CHECK(v.elevation == R.tinFinal.vertices[i].baseElevation);
        CHECK(v.erosionDelta == R.bakeDelta[i]);
    }
    for (const bake::TinFaceRecord& tf : f.tinFaces) {
        CHECK(tf.v0 < N);
        CHECK(tf.v1 < N);
        CHECK(tf.v2 < N);
        CHECK(tf.v0 != tf.v1);
        CHECK(tf.v1 != tf.v2);
        CHECK(tf.v0 != tf.v2);
    }

    // NOISE_STACK_HASH B8/B18 on both arenas.
    CHECK(a.noiseHash.has_value());
    CHECK(f.noiseHash.has_value());
    if (a.noiseHash.has_value()) {
        const bake::NoiseStackHashRecord& h = a.noiseHash.value();
        CHECK(h.version == 2);
        CHECK(h.yaml_hash == R.yamlHash);
        CHECK(h.generator_seed == R.genSeed);
        const std::string id = bake::noiseMapIdString(h);
        CHECK(id == "europa");
        for (std::size_t k = id.size() + 1; k < bake::kNoiseMapIdCap; ++k) {
            CHECK(h.map_id[k] == '\0');
        }
    }
    CHECK(bake::verifyNoiseHash(a, R.yamlHash, R.genSeed).ok());
    CHECK(bake::verifyNoiseHash(f, R.yamlHash, R.genSeed).ok());
}

