#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W15: M8 Stage 9 Streamlines along river channels + meanders (widths and
// floodplain metadata in RiverReach) and M9 Stage 10 Sedimentation.
//
// FLEСS-FREE suite: only std-only headers (core, tin, river, erosion) and the
// W8 synthetic TIN / surface FlowGraph helpers. No flecs include anywhere, so
// the offline CMake GLOB path compiles this as a pure std-only target.

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/types.hpp"
#include "riftfall/sgm/erosion/sedimentation.hpp"
#include "riftfall/sgm/river/river_network.hpp"
#include "riftfall/sgm/river/streamlines.hpp"
#include "riftfall/sgm/tin/flow_graph.hpp"
#include "riftfall/sgm/tin/tin.hpp"
#include "riftfall/sgm/tin/tin_synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace core = riftfall::sgm::core;
namespace tin_ns = riftfall::sgm::tin;
namespace river = riftfall::sgm::river;
namespace erosion = riftfall::sgm::erosion;

using core::CylCoord;
using core::FlowEdgeKind;
using core::NodeKind;

namespace {

constexpr double kNear = 1e-6;
constexpr double kF32Tol = 1e-5;

core::CylCoord mkPt(double lon, double lat, double z = 0.0) {
    core::CylCoord p;
    p.lon = lon;
    p.lat = lat;
    p.z = z;
    return p;
}

river::RiverReach mkReach(std::uint32_t up, std::uint32_t down,
                          std::vector<core::CylCoord> pl,
                          std::int32_t strahler = 1,
                          FlowEdgeKind kind = FlowEdgeKind::Surface) {
    river::RiverReach r;
    r.upstream = up;
    r.downstream = down;
    r.polyline = std::move(pl);
    r.strahler = strahler;
    r.kind = kind;
    return r;
}

struct ManualVert {
    double lon;
    double lat;
    double elev;
};

core::Result<tin_ns::Tin> makeManualTinAt(const std::vector<ManualVert>& pts) {
    std::vector<tin_ns::TinVertex> vs;
    vs.reserve(pts.size());
    for (const ManualVert& m : pts) {
        tin_ns::TinVertex v;
        v.pos = mkPt(m.lon, m.lat);
        v.baseElevation = static_cast<float>(m.elev);
        v.kind = NodeKind::Regular;
        vs.push_back(v);
    }
    return tin_ns::Tin::build(std::move(vs), {});
}

// F10 expected blend helper: given old elevation and a list of (weight,
// target), returns the documented result (0 -> old, 1 -> legacy lerp, >1 ->
// weighted-average target with clamped total weight). Independent test-side
// re-implementation of sedimentation.hpp [G] 5.
double expectedSedBlend(double oldE,
                        const std::vector<std::pair<double, double>>& wt) {
    if (wt.empty()) return oldE;
    if (wt.size() == 1) return oldE + (wt[0].second - oldE) * wt[0].first;
    double sumW = 0.0;
    double sumWT = 0.0;
    for (const auto& p : wt) {
        sumW += p.first;
        sumWT += p.first * p.second;
    }
    double alpha = sumW;
    if (alpha > 1.0) alpha = 1.0;
    if (alpha < 0.0) alpha = 0.0;
    return oldE + (sumWT / sumW - oldE) * alpha;
}

bool sameDoubleBits(double a, double b) {
    return std::memcmp(&a, &b, sizeof(double)) == 0;
}

bool samePolylineBits(const std::vector<core::CylCoord>& a,
                      const std::vector<core::CylCoord>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!sameDoubleBits(a[i].lon, b[i].lon) ||
            !sameDoubleBits(a[i].lat, b[i].lat) ||
            !sameDoubleBits(a[i].z, b[i].z)) {
            return false;
        }
    }
    return true;
}

bool sameNetworkBits(const river::RiverNetwork& a,
                     const river::RiverNetwork& b) {
    if (a.reaches.size() != b.reaches.size()) return false;
    for (std::size_t i = 0; i < a.reaches.size(); ++i) {
        const river::RiverReach& ra = a.reaches[i];
        const river::RiverReach& rb = b.reaches[i];
        if (ra.upstream != rb.upstream || ra.downstream != rb.downstream ||
            ra.strahler != rb.strahler || ra.kind != rb.kind) {
            return false;
        }
        if (!sameDoubleBits(static_cast<double>(ra.channelWidth),
                            static_cast<double>(rb.channelWidth)) ||
            !sameDoubleBits(static_cast<double>(ra.floodplainWidth),
                            static_cast<double>(rb.floodplainWidth)) ||
            !sameDoubleBits(static_cast<double>(ra.meanderAmplitude),
                            static_cast<double>(rb.meanderAmplitude))) {
            return false;
        }
        if (!samePolylineBits(ra.polyline, rb.polyline)) return false;
    }
    return true;
}

bool polylinesDiffer(const std::vector<core::CylCoord>& a,
                     const std::vector<core::CylCoord>& b) {
    if (a.size() != b.size()) return true;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!sameDoubleBits(a[i].lon, b[i].lon) ||
            !sameDoubleBits(a[i].lat, b[i].lat)) {
            return true;
        }
    }
    return false;
}

void checkPolylineContract(const std::vector<core::CylCoord>& pl) {
    REQUIRE(pl.size() >= 2);
    for (std::size_t i = 0; i < pl.size(); ++i) {
        CHECK(std::isfinite(pl[i].lon));
        CHECK(std::isfinite(pl[i].lat));
        CHECK(std::isfinite(pl[i].z));
        CHECK(pl[i].lat >= -core::kHalfPi);
        CHECK(pl[i].lat <= core::kHalfPi);
    }
    // First point canonical in [0, 2*pi).
    CHECK(pl[0].lon >= 0.0);
    CHECK(pl[0].lon < core::kTwoPi);
    // Seam continuity B6 between consecutive output points.
    for (std::size_t i = 1; i < pl.size(); ++i) {
        CHECK(std::abs(pl[i].lon - pl[i - 1].lon) < core::kPi);
    }
}

std::vector<CylCoord> straightLonLine(double lon0, double lat, double dLon,
                                      std::size_t count) {
    std::vector<CylCoord> pl;
    pl.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        pl.push_back(mkPt(lon0 + dLon * static_cast<double>(i), lat));
    }
    return pl;
}

}  // namespace

// ---------------------------------------------------------------------------
// M8: streamlinesRefine
// ---------------------------------------------------------------------------

TEST_CASE("streamlines: invalid params, invalid reach/tin/flow -> failure") {
    auto tr = tin_ns::buildSyntheticCylinderTin(
        4, 6, [](const CylCoord& p) { return 0.2 * std::abs(p.lat) + 0.05 * p.lon; });
    REQUIRE(tr.ok());
    const tin_ns::Tin tin = std::move(tr.value());

    auto mkNet = [&]() {
        river::RiverNetwork net;
        net.reaches.push_back(
            mkReach(0, 1, straightLonLine(0.5, 0.0, 0.1, 5), 2));
        return net;
    };

    // Empty network is a no-op success.
    {
        river::RiverNetwork empty;
        auto r = river::streamlinesRefine(empty, tin, 1);
        CHECK(r.ok());
        CHECK(empty.reaches.empty());
    }

    // Parameter validation.
    {
        river::RiverNetwork net = mkNet();
        const auto snapshot = net;
        river::StreamlineParams p;
        p.meanderBaseAmplitude = -0.1f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.meanderBaseAmplitude = std::numeric_limits<float>::quiet_NaN();
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.meanderWavelength = 0.0f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.widthScale = 0.0f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.floodplainFactor = 1.5f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.floodplainFactor = 3.5f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.stepLength = 0.0f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.minSlope = -1.0f;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        p = {};
        p.maxIterations = -1;
        CHECK(!river::streamlinesRefine(net, tin, 1, p).ok());
        CHECK(sameNetworkBits(net, snapshot));
    }

    // Invalid reach: too few points, seam break, latitude out of range,
    // non-finite coordinate.
    {
        river::RiverNetwork net;
        net.reaches.push_back(mkReach(0, 1, {mkPt(0.5, 0.0)}, 1));
        CHECK(!river::streamlinesRefine(net, tin, 1).ok());

        net = mkNet();
        net.reaches[0].polyline = {mkPt(0.1, 0.0), mkPt(3.5, 0.0)};  // dlon 3.4 >= pi
        CHECK(!river::streamlinesRefine(net, tin, 1).ok());

        net = mkNet();
        net.reaches[0].polyline = {mkPt(0.1, 2.0), mkPt(0.2, 2.0)};  // lat > pi/2
        CHECK(!river::streamlinesRefine(net, tin, 1).ok());

        net = mkNet();
        net.reaches[0].polyline = {mkPt(0.1, 0.0),
                                   mkPt(std::numeric_limits<double>::quiet_NaN(), 0.0)};
        CHECK(!river::streamlinesRefine(net, tin, 1).ok());
    }

    // Atomicity: a valid reach before a broken one is not modified.
    {
        river::RiverNetwork net;
        net.reaches.push_back(
            mkReach(0, 1, straightLonLine(0.5, 0.0, 0.1, 5), 2));
        net.reaches.push_back(mkReach(1, 2, {mkPt(0.5, 0.0)}, 2));
        const auto snapshot = net;
        CHECK(!river::streamlinesRefine(net, tin, 1).ok());
        CHECK(sameNetworkBits(net, snapshot));
        CHECK(net.reaches[0].channelWidth == 0.0f);
    }

    // Non-finite TIN fails.
    {
        river::RiverNetwork net = mkNet();
        tin_ns::Tin bad;
        tin_ns::TinVertex v;
        v.pos = mkPt(0.1, 0.1);
        v.baseElevation = std::numeric_limits<float>::quiet_NaN();
        bad.vertices.push_back(v);
        CHECK(!river::streamlinesRefine(net, bad, 1).ok());
    }

    // Flow-based accumulation validation.
    {
        river::RiverNetwork net = mkNet();
        tin_ns::FlowGraph flow;
        flow.nodes.resize(1);
        flow.nodes[0].id = 0;
        flow.nodes[0].accumulation = 1.0f;
        CHECK(!river::streamlinesRefine(net, tin, &flow, 1).ok());  // endpoint 1 out of range

        flow.nodes.resize(2);
        flow.nodes[1].id = 1;
        flow.nodes[0].accumulation = 1.0f;
        flow.nodes[1].accumulation = std::numeric_limits<float>::infinity();
        CHECK(!river::streamlinesRefine(net, tin, &flow, 1).ok());
    }
}

TEST_CASE("streamlines: W ~ sqrt(A), floodplain ~ 2-3 W, amp ~ A^-0.5") {
    auto tr = tin_ns::buildSyntheticCylinderTin(
        16, 12, [](const CylCoord& p) { return 0.3 * std::abs(p.lat); });
    REQUIRE(tr.ok());
    const tin_ns::Tin tin = std::move(tr.value());

    tin_ns::FlowGraph flow;
    flow.nodes.resize(4);
    for (std::size_t i = 0; i < flow.nodes.size(); ++i) {
        flow.nodes[i].id = static_cast<std::uint32_t>(i);
        flow.nodes[i].pos = mkPt(0.5 + 0.1 * static_cast<double>(i), 0.0);
        flow.nodes[i].accumulation = 1.0f;
    }
    flow.nodes[0].accumulation = 400.0f;  // reach 0: A = max(400, 1) = 400
    flow.nodes[2].accumulation = 100.0f;  // reach 1: A = max(100, 1) = 100

    river::RiverNetwork net;
    net.reaches.push_back(
        mkReach(0, 1, straightLonLine(0.2, 0.0, 0.044, 60), 2));
    net.reaches.push_back(
        mkReach(2, 3, straightLonLine(0.2, 0.0, 0.044, 60), 2));

    river::StreamlineParams p;
    p.meanderBaseAmplitude = 0.02f;
    p.meanderWavelength = 0.5f;
    p.widthScale = 0.01f;
    p.floodplainFactor = 2.5f;
    p.maxIterations = 0;  // pure meander: isolate amplitude measurement

    const std::uint64_t seed = 42;
    auto r = river::streamlinesRefine(net, tin, &flow, seed, p);
    REQUIRE(r.ok());

    const river::RiverReach& r0 = net.reaches[0];
    const river::RiverReach& r1 = net.reaches[1];

    // W = widthScale * sqrt(A).
    CHECK(std::fabs(static_cast<double>(r0.channelWidth) - 0.2) < kF32Tol);
    CHECK(std::fabs(static_cast<double>(r1.channelWidth) - 0.1) < kF32Tol);
    CHECK(std::fabs(static_cast<double>(r0.floodplainWidth) - 2.5 * 0.2) < kF32Tol);
    CHECK(std::fabs(static_cast<double>(r1.floodplainWidth) - 2.5 * 0.1) < kF32Tol);
    CHECK(r0.channelWidth > r1.channelWidth);

    // amp = meanderBaseAmplitude * A^(-1/2).
    const double amp0 = 0.02 / std::sqrt(400.0);
    const double amp1 = 0.02 / std::sqrt(100.0);
    CHECK(std::fabs(static_cast<double>(r0.meanderAmplitude) - amp0) < 1e-6);
    CHECK(std::fabs(static_cast<double>(r1.meanderAmplitude) - amp1) < 1e-6);
    CHECK(std::fabs(static_cast<double>(r0.meanderAmplitude) /
                        static_cast<double>(r1.meanderAmplitude) -
                    0.5) < 1e-5);
    CHECK(r0.meanderAmplitude < r1.meanderAmplitude);

    // Actual perpendicular displacement stays <= amp and reaches a
    // representative fraction of it (sin sampled densely along the line).
    auto maxLatDev = [](const std::vector<CylCoord>& pl) {
        double m = 0.0;
        for (const CylCoord& q : pl) m = std::max(m, std::abs(q.lat));
        return m;
    };
    const double dev0 = maxLatDev(r0.polyline);
    const double dev1 = maxLatDev(r1.polyline);
    CHECK(dev0 <= amp0 + 1e-9);
    CHECK(dev1 <= amp1 + 1e-9);
    CHECK(dev0 > 0.85 * amp0);
    CHECK(dev1 > 0.85 * amp1);
    CHECK(dev0 < dev1);  // larger A -> smaller meander amplitude

    CHECK(r0.polyline.size() == 60);
    CHECK(r1.polyline.size() == 60);
    checkPolylineContract(r0.polyline);
    checkPolylineContract(r1.polyline);
    // Pure latitude displacement: longitudes are unchanged for this straight line.
    for (std::size_t i = 0; i < r0.polyline.size(); ++i) {
        CHECK(std::fabs(r0.polyline[i].lon - (0.2 + 0.044 * static_cast<double>(i))) < 1e-12);
    }
}

TEST_CASE("streamlines: determinism, seed sensitivity, seam wrap and pole clamp") {
    // 1) W8 synthetic TIN -> W8 flow graph -> W13 extraction -> streamlines.
    auto tr = tin_ns::buildSyntheticCylinderTin(
        5, 8, [](const CylCoord& p) { return 1.0 - 2.0 * p.lat; });
    REQUIRE(tr.ok());
    const tin_ns::Tin tin = std::move(tr.value());
    auto fr = tin_ns::buildFlowGraph(tin, 0.0f);
    REQUIRE(fr.ok());
    tin_ns::FlowGraph flow = std::move(fr.value());
    flow.accumulate();
    auto nr = river::extractRiverNetwork(flow, 1.0f);
    REQUIRE(nr.ok());
    const river::RiverNetwork baseNet = std::move(nr.value());
    REQUIRE(!baseNet.reaches.empty());

    river::StreamlineParams p;
    river::RiverNetwork netA = baseNet;
    river::RiverNetwork netB = baseNet;
    river::RiverNetwork netC = baseNet;
    REQUIRE(river::streamlinesRefine(netA, tin, &flow, 99, p).ok());
    REQUIRE(river::streamlinesRefine(netB, tin, &flow, 99, p).ok());
    REQUIRE(river::streamlinesRefine(netC, tin, &flow, 100, p).ok());

    CHECK(sameNetworkBits(netA, netB));  // 2x deterministic, bitwise identical
    bool anyDiff = false;
    for (std::size_t i = 0; i < netA.reaches.size(); ++i) {
        if (polylinesDiffer(netA.reaches[i].polyline, netC.reaches[i].polyline)) {
            anyDiff = true;
        }
        const river::RiverReach& ra = netA.reaches[i];
        const river::RiverReach& rb = baseNet.reaches[i];
        CHECK(ra.polyline.size() == rb.polyline.size());
        CHECK(ra.upstream == rb.upstream);
        CHECK(ra.downstream == rb.downstream);
        CHECK(ra.strahler == rb.strahler);
        CHECK(ra.kind == rb.kind);
        CHECK(ra.channelWidth > 0.0f);
        CHECK(ra.floodplainWidth >= 2.0f * ra.channelWidth - 1e-5f);
        CHECK(ra.floodplainWidth <= 3.0f * ra.channelWidth + 1e-5f);
        CHECK(ra.meanderAmplitude > 0.0f);
        checkPolylineContract(ra.polyline);
    }
    CHECK(anyDiff);  // different seed -> different meander phase

    // Fallback overload without flow (A = max(1, strahler)).
    river::RiverNetwork netD = baseNet;
    river::RiverNetwork netE = baseNet;
    REQUIRE(river::streamlinesRefine(netD, tin, 5, p).ok());
    REQUIRE(river::streamlinesRefine(netE, tin, 5, p).ok());
    CHECK(sameNetworkBits(netD, netE));
    for (const river::RiverReach& r : netD.reaches) {
        CHECK(r.channelWidth > 0.0f);
        CHECK(r.meanderAmplitude > 0.0f);
        checkPolylineContract(r.polyline);
    }

    // 2) Seam-crossing polyline on a face-less TIN: only meanders apply, output
    //    stays seam-continuous with a canonical first longitude.
    {
        tin_ns::Tin noFaces;  // empty TIN: gradient refinement is skipped [G] 5d
        river::RiverNetwork net;
        std::vector<CylCoord> pl;
        for (int k = 0; k <= 10; ++k) {
            pl.push_back(mkPt(core::kTwoPi - 0.4 + 0.1 * static_cast<double>(k), 0.3));
        }
        const std::vector<CylCoord> orig = pl;
        net.reaches.push_back(mkReach(0, 1, pl, 2));
        river::StreamlineParams sp;
        sp.meanderBaseAmplitude = 0.05f;
        sp.meanderWavelength = 0.4f;
        sp.maxIterations = 0;
        REQUIRE(river::streamlinesRefine(net, noFaces, 7, sp).ok());
        const std::vector<CylCoord>& out = net.reaches[0].polyline;
        CHECK(out.size() == orig.size());
        checkPolylineContract(out);
        CHECK(polylinesDiffer(out, orig));
        const double amp = 0.05 / std::sqrt(2.0);
        for (std::size_t i = 0; i < out.size(); ++i) {
            CHECK(std::abs(out[i].lat - 0.3) <= amp + 1e-9);
        }
    }

    // 3) Pole: meander displacement is clamped to [-pi/2, pi/2].
    {
        tin_ns::Tin noFaces;
        river::RiverNetwork net;
        net.reaches.push_back(
            mkReach(0, 1, straightLonLine(0.2, core::kHalfPi - 0.01, 0.055, 40), 2));
        river::StreamlineParams sp;
        sp.meanderBaseAmplitude = 0.5f;
        sp.meanderWavelength = 0.4f;
        sp.maxIterations = 0;
        REQUIRE(river::streamlinesRefine(net, noFaces, 7, sp).ok());
        const std::vector<CylCoord>& out = net.reaches[0].polyline;
        checkPolylineContract(out);
        bool clampedToPole = false;
        for (const CylCoord& q : out) {
            if (q.lat == core::kHalfPi) clampedToPole = true;
        }
        CHECK(clampedToPole);

        // Different seed -> different phase -> different output.
        river::RiverNetwork other;
        other.reaches.push_back(
            mkReach(0, 1, straightLonLine(0.2, core::kHalfPi - 0.01, 0.055, 40), 2));
        REQUIRE(river::streamlinesRefine(other, noFaces, 8, sp).ok());
        CHECK(polylinesDiffer(out, other.reaches[0].polyline));
    }
}

TEST_CASE("streamlines: lateral gradient refinement moves channel toward valley floor") {
    auto tr = tin_ns::buildSyntheticCylinderTin(
        16, 12, [](const CylCoord& p) { return std::abs(p.lat); });
    REQUIRE(tr.ok());
    const tin_ns::Tin tin = std::move(tr.value());

    tin_ns::FlowGraph flow;
    flow.nodes.resize(2);
    for (std::size_t i = 0; i < flow.nodes.size(); ++i) {
        flow.nodes[i].id = static_cast<std::uint32_t>(i);
        flow.nodes[i].pos = mkPt(0.5, 0.3);
        flow.nodes[i].accumulation = 1.0f;
    }
    flow.nodes[0].accumulation = 100.0f;  // A = 100 -> W = 0.2, corridor = 0.1

    const std::vector<CylCoord> orig = straightLonLine(0.5, 0.3, 0.1, 11);
    river::RiverNetwork net;
    net.reaches.push_back(mkReach(0, 1, orig, 2));

    river::StreamlineParams p;
    p.meanderBaseAmplitude = 0.0f;  // isolate gradient refinement
    p.widthScale = 0.02f;           // W = 0.02 * 10 = 0.2
    p.floodplainFactor = 2.5f;
    p.stepLength = 0.02f;
    p.minSlope = 1e-4f;
    p.maxIterations = 4;

    auto r = river::streamlinesRefine(net, tin, &flow, 1, p);
    REQUIRE(r.ok());
    const river::RiverReach& rr = net.reaches[0];
    CHECK(rr.polyline.size() == orig.size());
    CHECK(rr.upstream == 0);
    CHECK(rr.downstream == 1);
    checkPolylineContract(rr.polyline);

    // h = |lat| on the north slope has lateral gradient +1; normal is +lat,
    // so each micro-step lowers lat by stepLength (4 * 0.02 = 0.08), inside
    // the 0.1 corridor.
    for (std::size_t i = 0; i < rr.polyline.size(); ++i) {
        CHECK(std::fabs(rr.polyline[i].lat - (0.3 - 0.08)) < kF32Tol);
        CHECK(std::fabs(rr.polyline[i].lon - orig[i].lon) < 1e-12);
        CHECK(std::abs(rr.polyline[i].lat - 0.3) <= 0.1 + 1e-9);
    }
}

// ---------------------------------------------------------------------------
// M9: sedimentation
// ---------------------------------------------------------------------------

TEST_CASE("sedimentation: floodplain flattening, gradient, far untouched, determinism") {
    auto height = [](const CylCoord& p) {
        return 0.4 * std::abs(p.lat - 0.06) + 0.1 * std::cos(p.lon);
    };
    auto tr = tin_ns::buildSyntheticCylinderTin(20, 12, height);
    REQUIRE(tr.ok());
    tin_ns::Tin tin = std::move(tr.value());
    const tin_ns::Tin origTin = tin;

    // Channel along lat = 0 from lon 0.5 to 2.5.
    std::vector<CylCoord> ch;
    for (int k = 0; k <= 40; ++k) {
        ch.push_back(mkPt(0.5 + 0.05 * static_cast<double>(k), 0.0));
    }
    river::RiverNetwork net;
    net.reaches.push_back(mkReach(0, 1, ch, 2));
    // floodplainWidth stays 0 -> influenceDistance is used.
    net.reaches[0].channelWidth = 0.05f;

    erosion::SedimentationParams sp;
    sp.influenceDistance = 0.12f;
    sp.baseGradient = 0.02f;
    sp.strength = 1.0f;
    sp.distanceFalloff = 1.0f;
    sp.useReachFloodplain = false;

    const double dLat = core::kPi / 20.0;
    const auto rowLat = [&](int j) {
        return -core::kHalfPi + (static_cast<double>(j) + 0.5) * dLat;
    };
    const double nearLat = std::abs(rowLat(9));  // 0.07854, rows 9 and 10
    const double distNear = nearLat;
    const double weightNear = 1.0 - distNear / 0.12;

    tin_ns::Tin tin2 = tin;
    REQUIRE(erosion::sedimentation(tin, net, sp).ok());
    REQUIRE(erosion::sedimentation(tin2, net, sp).ok());

    // 2x determinism, bitwise identical elevations.
    for (std::size_t i = 0; i < tin.vertices.size(); ++i) {
        CHECK(sameDoubleBits(static_cast<double>(tin.vertices[i].baseElevation),
                             static_cast<double>(tin2.vertices[i].baseElevation)));
        CHECK(std::isfinite(tin.vertices[i].baseElevation));
    }

    bool anyChanged = false;
    for (std::size_t i = 0; i < tin.vertices.size(); ++i) {
        const double oldE = static_cast<double>(origTin.vertices[i].baseElevation);
        const double newE = static_cast<double>(tin.vertices[i].baseElevation);
        const CylCoord& p = origTin.vertices[i].pos;
        const int col = static_cast<int>(i % 12);
        const int row = static_cast<int>(i / 12);
        const bool nearChannel =
            (row == 9 || row == 10) && col >= 1 && col <= 4;  // lon 0.52..2.09
        if (!nearChannel) {
            CHECK(newE == oldE);  // far vertices untouched bit-for-bit
            continue;
        }
        anyChanged = true;
        // TIN base at the channel point (lon, 0): barycentric linear
        // interpolation between the two vertex rows around lat = 0.
        const double base =
            0.5 * (height(mkPt(p.lon, rowLat(9))) +
                   height(mkPt(p.lon, rowLat(10))));
        const double target = base + sp.baseGradient * distNear;
        const double expected = oldE + (target - oldE) * weightNear;
        CHECK(std::fabs(newE - expected) < 1e-5);
        CHECK(std::abs(newE - target) < std::abs(oldE - target));  // moved to target
    }
    CHECK(anyChanged);

    // Cross-section spread between the two near rows shrinks at each channel column.
    for (int col = 1; col <= 4; ++col) {
        const std::size_t iTop = static_cast<std::size_t>(9 * 12 + col);
        const std::size_t iBot = static_cast<std::size_t>(10 * 12 + col);
        const double spreadBefore = std::abs(
            static_cast<double>(origTin.vertices[iTop].baseElevation) -
            static_cast<double>(origTin.vertices[iBot].baseElevation));
        const double spreadAfter = std::abs(
            static_cast<double>(tin.vertices[iTop].baseElevation) -
            static_cast<double>(tin.vertices[iBot].baseElevation));
        CHECK(spreadAfter < spreadBefore);
    }

    // Along-channel monotonic descent is inherited by the flattened floodplain.
    for (int col = 1; col + 1 <= 4; ++col) {
        const std::size_t a = static_cast<std::size_t>(10 * 12 + col);
        const std::size_t b = static_cast<std::size_t>(10 * 12 + (col + 1));
        CHECK(tin.vertices[a].baseElevation > tin.vertices[b].baseElevation);
    }
}

TEST_CASE("sedimentation: seam symmetry, invalid params/tin/reach, empty no-op") {
    auto height = [](const CylCoord& p) {
        return 0.3 * std::abs(p.lat) + 0.1 * std::cos(p.lon);
    };
    auto tr = tin_ns::buildSyntheticCylinderTin(16, 12, height);
    REQUIRE(tr.ok());
    const tin_ns::Tin origTin = std::move(tr.value());

    // Vertical channel near the seam, tested from both sides (+0.03 and 2*pi-0.03).
    auto mkNetAt = [](double lon) {
        river::RiverNetwork net;
        std::vector<CylCoord> pl;
        for (int k = 0; k <= 20; ++k) {
            pl.push_back(mkPt(lon, -0.5 + 0.05 * static_cast<double>(k)));
        }
        net.reaches.push_back(mkReach(0, 1, pl, 2));
        return net;
    };
    erosion::SedimentationParams sp;
    sp.influenceDistance = 0.1f;
    sp.baseGradient = 0.01f;
    sp.strength = 1.0f;
    sp.distanceFalloff = 1.0f;
    sp.useReachFloodplain = false;

    tin_ns::Tin tinA = origTin;
    tin_ns::Tin tinB = origTin;
    REQUIRE(erosion::sedimentation(tinA, mkNetAt(0.03), sp).ok());
    REQUIRE(erosion::sedimentation(tinB, mkNetAt(core::kTwoPi - 0.03), sp).ok());

    bool anySeamChanged = false;
    for (std::size_t j = 0; j < 16; ++j) {
        const std::size_t idx = j * 12;  // lon == 0 column
        const double ea = static_cast<double>(tinA.vertices[idx].baseElevation);
        const double eb = static_cast<double>(tinB.vertices[idx].baseElevation);
        const double eo = static_cast<double>(origTin.vertices[idx].baseElevation);
        CHECK(std::fabs(ea - eb) < kF32Tol);  // symmetric across the seam
        if (std::fabs(ea - eo) > 1e-4) anySeamChanged = true;
    }
    CHECK(anySeamChanged);  // seam column was affected, not skipped

    // Invalid params.
    {
        river::RiverNetwork net = mkNetAt(0.03);
        const tin_ns::Tin snap = origTin;
        tin_ns::Tin t = origTin;
        erosion::SedimentationParams p;
        p.influenceDistance = 0.0f;
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.influenceDistance = std::numeric_limits<float>::quiet_NaN();
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.baseGradient = -0.1f;
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.strength = 1.5f;
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.strength = -0.1f;
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.distanceFalloff = 0.0f;
        CHECK(!erosion::sedimentation(t, net, p).ok());
        p = {};
        p.distanceFalloff = std::numeric_limits<float>::infinity();
        CHECK(!erosion::sedimentation(t, net, p).ok());
        // TIN untouched by failed parameter validation.
        for (std::size_t i = 0; i < t.vertices.size(); ++i) {
            CHECK(sameDoubleBits(static_cast<double>(t.vertices[i].baseElevation),
                                 static_cast<double>(snap.vertices[i].baseElevation)));
        }
    }

    // Non-finite TIN fails.
    {
        tin_ns::Tin bad = origTin;
        bad.vertices[3].baseElevation = std::numeric_limits<float>::quiet_NaN();
        tin_ns::Tin t = bad;
        CHECK(!erosion::sedimentation(t, mkNetAt(0.03), sp).ok());
    }

    // Empty network is a no-op success; empty TIN is a no-op success.
    {
        tin_ns::Tin t = origTin;
        river::RiverNetwork empty;
        REQUIRE(erosion::sedimentation(t, empty, sp).ok());
        for (std::size_t i = 0; i < t.vertices.size(); ++i) {
            CHECK(t.vertices[i].baseElevation == origTin.vertices[i].baseElevation);
        }
        tin_ns::Tin emptyTin;
        REQUIRE(erosion::sedimentation(emptyTin, mkNetAt(0.03), sp).ok());
        CHECK(emptyTin.vertices.empty());
    }

    // Malformed reaches fail.
    {
        tin_ns::Tin t = origTin;
        river::RiverNetwork net;
        net.reaches.push_back(mkReach(0, 1, {mkPt(0.5, 0.0)}, 1));
        CHECK(!erosion::sedimentation(t, net, sp).ok());

        net = mkNetAt(0.03);
        net.reaches[0].polyline[1].lon =
            net.reaches[0].polyline[0].lon + core::kPi;  // seam break
        CHECK(!erosion::sedimentation(t, net, sp).ok());

        net = mkNetAt(0.03);
        net.reaches[0].polyline[1].lat =
            std::numeric_limits<double>::quiet_NaN();
        CHECK(!erosion::sedimentation(t, net, sp).ok());

        net = mkNetAt(0.03);
        net.reaches[0].floodplainWidth = -1.0f;
        CHECK(!erosion::sedimentation(t, net, sp).ok());
    }
}

TEST_CASE("sedimentation: per-reach d_effect, tie-break and overlap (F10)") {
    // Manual face-less TIN: fallback base elevation is the nearest TIN vertex.
    auto mkManualTin = [](const std::vector<std::pair<double, double>>& latElev) {
        std::vector<tin_ns::TinVertex> vs;
        for (const auto& le : latElev) {
            tin_ns::TinVertex v;
            v.pos = mkPt(0.5, le.first);
            v.baseElevation = static_cast<float>(le.second);
            v.kind = NodeKind::Regular;
            vs.push_back(v);
        }
        return tin_ns::Tin::build(std::move(vs), {});
    };

    // Tie at dist 0.1 to two reaches at lat +0.1 and lat -0.1.
    {
        auto t0 = mkManualTin({{0.0, 0.5}, {0.1, 0.2}, {-0.1, 0.8}});
        REQUIRE(t0.ok());

        river::RiverNetwork wide;
        wide.reaches.push_back(
            mkReach(0, 1, {mkPt(0.5, 0.1), mkPt(0.7, 0.1)}, 1));
        wide.reaches[0].floodplainWidth = 0.2f;  // wide: d = 0.2 > dist 0.1

        river::RiverNetwork narrow;
        narrow.reaches.push_back(
            mkReach(0, 1, {mkPt(0.5, -0.1), mkPt(0.7, -0.1)}, 1));
        narrow.reaches[0].floodplainWidth = 0.0f;  // fallback d = influenceDistance 0.05 < 0.1

        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.05f;
        sp.baseGradient = 0.0f;
        sp.strength = 1.0f;
        sp.distanceFalloff = 1.0f;
        sp.useReachFloodplain = true;

        // F10: EVERY reach has its own d_effect. The narrow reach (d = 0.05)
        // never reaches the vertex at dist 0.1; the wide reach contributes in
        // both orders. weight = 1 - 0.1/0.2 = 0.5; base = 0.2 ->
        // new = 0.5 + (0.2-0.5)*0.5 = 0.35.
        tin_ns::Tin tA = t0.value();
        river::RiverNetwork netA;
        netA.reaches.push_back(wide.reaches[0]);
        netA.reaches.push_back(narrow.reaches[0]);
        REQUIRE(erosion::sedimentation(tA, netA, sp).ok());
        CHECK(std::fabs(static_cast<double>(tA.vertices[0].baseElevation) - 0.35) < 1e-5);

        tin_ns::Tin tB = t0.value();
        river::RiverNetwork netB;
        netB.reaches.push_back(narrow.reaches[0]);
        netB.reaches.push_back(wide.reaches[0]);
        REQUIRE(erosion::sedimentation(tB, netB, sp).ok());
        CHECK(std::fabs(static_cast<double>(tB.vertices[0].baseElevation) - 0.35) < 1e-5);
        CHECK(sameDoubleBits(static_cast<double>(tA.vertices[0].baseElevation),
                             static_cast<double>(tB.vertices[0].baseElevation)));
    }

    // Overlapping reaches with different base levels blend (F10).
    {
        auto t0 = mkManualTin({{0.0, 0.5}, {0.05, 0.1}, {-0.2, 0.9}});
        REQUIRE(t0.ok());
        tin_ns::Tin t = t0.value();

        river::RiverNetwork net;
        river::RiverReach nearR =
            mkReach(0, 1, {mkPt(0.5, 0.05), mkPt(0.7, 0.05)}, 1);
        nearR.floodplainWidth = 0.4f;
        river::RiverReach farR =
            mkReach(2, 3, {mkPt(0.5, -0.2), mkPt(0.7, -0.2)}, 1);
        farR.floodplainWidth = 0.4f;
        net.reaches.push_back(farR);   // order does not matter (canonical sum)
        net.reaches.push_back(nearR);

        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.5f;
        sp.baseGradient = 0.0f;
        sp.strength = 1.0f;
        sp.distanceFalloff = 1.0f;
        sp.useReachFloodplain = true;

        REQUIRE(erosion::sedimentation(t, net, sp).ok());
        // near: dist 0.05, d 0.4 -> w = 0.875, target = 0.1
        // far : dist 0.20, d 0.4 -> w = 0.5,   target = 0.9
        // sumW = 1.375 (alpha 1) -> avg = (0.875*0.1 + 0.5*0.9)/1.375
        const double wNear = 1.0 - 0.05 / 0.4;
        const double wFar = 1.0 - 0.2 / 0.4;
        const double expected = 0.5 + (((wNear * 0.1 + wFar * 0.9) / (wNear + wFar)) - 0.5) * 1.0;
        CHECK(std::fabs(static_cast<double>(t.vertices[0].baseElevation) - expected) < 1e-5);
    }
}

TEST_CASE("sedimentation F10: overlapping reaches blend with weights, falloff, strength") {
    // Face-less manual TIN: v0 is the vertex under test at lat 0 (old 0.3);
    // the two channel base levels are 0.2 (lat +0.05) and 0.8 (lat -0.1).
    const std::vector<ManualVert> pts{
        {0.5, 0.0, 0.3}, {0.5, 0.05, 0.2}, {0.5, -0.1, 0.8}};
    const double distA = 0.05;
    const double distB = 0.10;
    const double dEff = 0.2;
    const double baseA = 0.2;
    const double baseB = 0.8;
    const double oldE = 0.3;

    river::RiverReach reachA =
        mkReach(0, 1, {mkPt(0.5, 0.05), mkPt(0.7, 0.05)}, 1);
    river::RiverReach reachB =
        mkReach(2, 3, {mkPt(0.5, -0.1), mkPt(0.7, -0.1)}, 1);
    reachA.floodplainWidth = static_cast<float>(dEff);
    reachB.floodplainWidth = static_cast<float>(dEff);

    auto runCase = [&](double strength, double falloff, bool withA, bool withB,
                       bool reverseOrder) {
        auto tr = makeManualTinAt(pts);
        REQUIRE(tr.ok());
        tin_ns::Tin t = tr.value();
        river::RiverNetwork net;
        if (reverseOrder) {
            if (withB) net.reaches.push_back(reachB);
            if (withA) net.reaches.push_back(reachA);
        } else {
            if (withA) net.reaches.push_back(reachA);
            if (withB) net.reaches.push_back(reachB);
        }
        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.05f;
        sp.baseGradient = 0.0f;
        sp.strength = static_cast<float>(strength);
        sp.distanceFalloff = static_cast<float>(falloff);
        sp.useReachFloodplain = true;
        REQUIRE(erosion::sedimentation(t, net, sp).ok());
        return static_cast<double>(t.vertices[0].baseElevation);
    };

    auto weightFor = [dEff](double dist, double strength, double falloff) {
        double ratio = 1.0 - dist / dEff;
        if (ratio < 0.0) ratio = 0.0;
        if (ratio > 1.0) ratio = 1.0;
        double w = strength * std::pow(ratio, falloff);
        if (w > 1.0) w = 1.0;
        if (w < 0.0) w = 0.0;
        return w;
    };

    // 1) Linear falloff, full strength: both weights contribute; result is
    // strictly between the two single-reach results and closer to the nearer
    // (stronger) reach A.
    {
        const double wA = weightFor(distA, 1.0, 1.0);
        const double wB = weightFor(distB, 1.0, 1.0);
        CHECK(wA == doctest::Approx(0.75));
        CHECK(wB == doctest::Approx(0.5));
        const double singleA = runCase(1.0, 1.0, true, false, false);
        const double singleB = runCase(1.0, 1.0, false, true, false);
        const double both = runCase(1.0, 1.0, true, true, false);
        const double expected = expectedSedBlend(
            oldE, {{wA, baseA}, {wB, baseB}});
        CHECK(singleA == doctest::Approx(expectedSedBlend(oldE, {{wA, baseA}})));
        CHECK(singleB == doctest::Approx(expectedSedBlend(oldE, {{wB, baseB}})));
        CHECK(both == doctest::Approx(expected));
        CHECK(both > std::min(singleA, singleB));
        CHECK(both < std::max(singleA, singleB));
        // Reach order is irrelevant (canonical contribution sorting).
        const double bothRev = runCase(1.0, 1.0, true, true, true);
        CHECK(sameDoubleBits(both, bothRev));
    }

    // 2) distanceFalloff exponent changes the per-reach weights (w_i =
    // strength * ratio^falloff) and therefore the blended target.
    {
        const double wA = weightFor(distA, 1.0, 2.0);
        const double wB = weightFor(distB, 1.0, 2.0);
        CHECK(wA == doctest::Approx(0.75 * 0.75));
        CHECK(wB == doctest::Approx(0.25));
        const double both = runCase(1.0, 2.0, true, true, false);
        const double bothLin = runCase(1.0, 1.0, true, true, false);
        const double expected = expectedSedBlend(
            oldE, {{wA, baseA}, {wB, baseB}});
        CHECK(both == doctest::Approx(expected));
        CHECK(both != doctest::Approx(bothLin));
    }

    // 3) Partial strength: sum of weights < 1 is used as the lerp alpha.
    {
        const double wA = weightFor(distA, 0.6, 1.0);
        const double wB = weightFor(distB, 0.6, 1.0);
        CHECK(wA + wB < 1.0);
        const double both = runCase(0.6, 1.0, true, true, false);
        const double expected = expectedSedBlend(
            oldE, {{wA, baseA}, {wB, baseB}});
        CHECK(both == doctest::Approx(expected));
    }

    // 4) Weight saturation: two strong overlapping reaches sum > 1 -> alpha
    // is clamped to 1 (lerp fully to the weighted-average target).
    {
        const double both = runCase(1.0, 1.0, true, true, false);
        // Dist == 0 reaches would give w=1 each; verify clamping via ratio 0.75
        // and 0.5 is 1.25 > 1 and result equals the bare average target.
        const double wA = weightFor(distA, 1.0, 1.0);
        const double wB = weightFor(distB, 1.0, 1.0);
        CHECK(wA + wB > 1.0);
        const double avg = (wA * baseA + wB * baseB) / (wA + wB);
        CHECK(both == doctest::Approx(avg));
    }
}

TEST_CASE("sedimentation F10: order invariance, far untouched, seam overlap, identical targets") {
    // 1) Order invariance + far vertex untouched bit-for-bit.
    {
        const std::vector<ManualVert> pts{
            {0.5, 0.0, 0.3}, {0.5, 0.05, 0.2}, {0.5, -0.1, 0.8},
            {0.5, 1.2, 0.7}};  // lat 1.2 is far from both channels
        river::RiverReach reachA =
            mkReach(0, 1, {mkPt(0.5, 0.05), mkPt(0.7, 0.05)}, 1);
        river::RiverReach reachB =
            mkReach(2, 3, {mkPt(0.5, -0.1), mkPt(0.7, -0.1)}, 1);
        reachA.floodplainWidth = 0.2f;
        reachB.floodplainWidth = 0.2f;
        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.05f;
        sp.baseGradient = 0.0f;
        sp.strength = 1.0f;
        sp.distanceFalloff = 1.0f;
        sp.useReachFloodplain = true;

        auto tr = makeManualTinAt(pts);
        REQUIRE(tr.ok());
        tin_ns::Tin tAB = tr.value();
        tin_ns::Tin tBA = tr.value();
        river::RiverNetwork netAB;
        netAB.reaches.push_back(reachA);
        netAB.reaches.push_back(reachB);
        river::RiverNetwork netBA;
        netBA.reaches.push_back(reachB);
        netBA.reaches.push_back(reachA);
        REQUIRE(erosion::sedimentation(tAB, netAB, sp).ok());
        REQUIRE(erosion::sedimentation(tBA, netBA, sp).ok());
        for (std::size_t i = 0; i < tAB.vertices.size(); ++i) {
            CHECK(sameDoubleBits(static_cast<double>(tAB.vertices[i].baseElevation),
                                 static_cast<double>(tBA.vertices[i].baseElevation)));
        }
        // Far vertex unchanged bit-for-bit (outside every d_effect).
        CHECK(sameDoubleBits(static_cast<double>(tAB.vertices[3].baseElevation),
                             static_cast<double>(tr.value().vertices[3].baseElevation)));
        // Near vertex did blend.
        CHECK(tAB.vertices[0].baseElevation != tr.value().vertices[0].baseElevation);
    }

    // 2) Seam: two reaches on opposite sides of lon == 0 both contribute to a
    // vertex at the seam (wrap-aware distances, bases from both channels).
    {
        const std::vector<ManualVert> pts{
            {0.0, 0.0, 0.3},                       // vertex on the seam
            {0.04, 0.0, 0.2},                      // channel A base
            {core::kTwoPi - 0.04, 0.0, 0.8},       // channel B base (across seam)
            {0.0, 1.2, 0.7}};                      // far vertex
        auto mkVertical = [](double lon) {
            std::vector<CylCoord> pl;
            for (int k = 0; k <= 20; ++k) {
                pl.push_back(mkPt(lon, -0.2 + 0.02 * static_cast<double>(k)));
            }
            river::RiverReach r = mkReach(0, 1, std::move(pl), 1);
            r.floodplainWidth = 0.1f;
            return r;
        };
        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.05f;
        sp.baseGradient = 0.0f;
        sp.strength = 1.0f;
        sp.distanceFalloff = 1.0f;
        sp.useReachFloodplain = true;

        auto tr = makeManualTinAt(pts);
        REQUIRE(tr.ok());
        tin_ns::Tin t = tr.value();
        river::RiverNetwork net;
        net.reaches.push_back(mkVertical(0.04));
        net.reaches.push_back(mkVertical(core::kTwoPi - 0.04));
        REQUIRE(erosion::sedimentation(t, net, sp).ok());
        // Both reaches are at wrap-aware distance 0.04 <= d 0.1 -> ratio 0.6,
        // w = 0.6 each; targets 0.2 and 0.8 -> avg 0.5, sumW 1.2 -> alpha 1.
        CHECK(std::fabs(static_cast<double>(t.vertices[0].baseElevation) - 0.5) < 1e-5);
        CHECK(sameDoubleBits(static_cast<double>(t.vertices[3].baseElevation),
                             static_cast<double>(tr.value().vertices[3].baseElevation)));

        // Sanity: each channel alone moves the seam vertex toward its own base.
        auto trA = makeManualTinAt(pts);
        REQUIRE(trA.ok());
        tin_ns::Tin tA = trA.value();
        river::RiverNetwork netA;
        netA.reaches.push_back(mkVertical(0.04));
        REQUIRE(erosion::sedimentation(tA, netA, sp).ok());
        CHECK(tA.vertices[0].baseElevation < 0.3f);
        auto trB = makeManualTinAt(pts);
        REQUIRE(trB.ok());
        tin_ns::Tin tB = trB.value();
        river::RiverNetwork netB;
        netB.reaches.push_back(mkVertical(core::kTwoPi - 0.04));
        REQUIRE(erosion::sedimentation(tB, netB, sp).ok());
        CHECK(tB.vertices[0].baseElevation > 0.3f);
    }

    // 3) Two overlapping reaches with identical targets == one single reach
    // carrying the summed strength.
    {
        const std::vector<ManualVert> pts{{0.5, 0.0, 0.3}, {0.5, 0.1, 0.2}};
        river::RiverReach r =
            mkReach(0, 1, {mkPt(0.5, 0.1), mkPt(0.7, 0.1)}, 1);
        r.floodplainWidth = 0.2f;  // dist 0.1 -> ratio 0.5

        // Single reach strength 0.7 -> w = 0.7 * 0.5 = 0.35.
        erosion::SedimentationParams spSingle;
        spSingle.influenceDistance = 0.05f;
        spSingle.baseGradient = 0.0f;
        spSingle.strength = 0.7f;
        spSingle.distanceFalloff = 1.0f;
        spSingle.useReachFloodplain = true;
        auto trS = makeManualTinAt(pts);
        REQUIRE(trS.ok());
        tin_ns::Tin tSingle = trS.value();
        river::RiverNetwork netSingle;
        netSingle.reaches.push_back(r);
        REQUIRE(erosion::sedimentation(tSingle, netSingle, spSingle).ok());
        const double expectedSingle = 0.3 + (0.2 - 0.3) * 0.35;
        CHECK(std::fabs(static_cast<double>(tSingle.vertices[0].baseElevation) -
                        expectedSingle) < 1e-5);

        // Two identical reaches with strength 0.35 each -> w = 0.175 each,
        // sum = 0.35, identical target 0.2 => same result as the single call.
        erosion::SedimentationParams spDouble = spSingle;
        spDouble.strength = 0.35f;
        auto trD = makeManualTinAt(pts);
        REQUIRE(trD.ok());
        tin_ns::Tin tDouble = trD.value();
        river::RiverNetwork netDouble;
        netDouble.reaches.push_back(r);
        netDouble.reaches.push_back(r);
        REQUIRE(erosion::sedimentation(tDouble, netDouble, spDouble).ok());
        CHECK(std::fabs(static_cast<double>(tDouble.vertices[0].baseElevation) -
                        static_cast<double>(tSingle.vertices[0].baseElevation)) < 1e-6);
    }

    // 4) Atomic failure: a malformed later reach aborts without changing the
    // TIN even though the first reach is valid and would contribute.
    {
        const std::vector<ManualVert> pts{{0.5, 0.0, 0.3}, {0.5, 0.05, 0.2}};
        auto tr = makeManualTinAt(pts);
        REQUIRE(tr.ok());
        tin_ns::Tin t = tr.value();
        river::RiverNetwork net;
        river::RiverReach good =
            mkReach(0, 1, {mkPt(0.5, 0.05), mkPt(0.7, 0.05)}, 1);
        good.floodplainWidth = 0.2f;
        net.reaches.push_back(good);
        net.reaches.push_back(mkReach(1, 2, {mkPt(0.5, 0.0)}, 1));
        CHECK(!erosion::sedimentation(t, net, erosion::SedimentationParams{}).ok());
        for (std::size_t i = 0; i < t.vertices.size(); ++i) {
            CHECK(sameDoubleBits(static_cast<double>(t.vertices[i].baseElevation),
                                 static_cast<double>(tr.value().vertices[i].baseElevation)));
        }
    }
}

TEST_CASE("integration: W13 extraction -> streamlinesRefine -> sedimentation") {
    auto tr = tin_ns::buildSyntheticCylinderTin(
        5, 8, [](const CylCoord& p) { return 1.0 - 2.0 * p.lat; });
    REQUIRE(tr.ok());
    tin_ns::Tin tin = std::move(tr.value());
    auto fr = tin_ns::buildFlowGraph(tin, 0.0f);
    REQUIRE(fr.ok());
    tin_ns::FlowGraph flow = std::move(fr.value());
    flow.accumulate();
    auto nr = river::extractRiverNetwork(flow, 1.0f);
    REQUIRE(nr.ok());
    river::RiverNetwork net = std::move(nr.value());
    REQUIRE(!net.reaches.empty());

    std::vector<std::size_t> sizes;
    for (const river::RiverReach& r : net.reaches) sizes.push_back(r.polyline.size());

    auto sr = river::streamlinesRefine(net, tin, &flow, 1234);
    REQUIRE(sr.ok());
    for (std::size_t i = 0; i < net.reaches.size(); ++i) {
        const river::RiverReach& r = net.reaches[i];
        CHECK(r.polyline.size() == sizes[i]);
        CHECK(r.channelWidth > 0.0f);
        CHECK(r.floodplainWidth >= 2.0f * r.channelWidth - 1e-5f);
        CHECK(r.floodplainWidth <= 3.0f * r.channelWidth + 1e-5f);
        CHECK(r.meanderAmplitude > 0.0f);
        checkPolylineContract(r.polyline);
    }

    tin_ns::Tin before = tin;
    tin_ns::Tin after = tin;
    REQUIRE(erosion::sedimentation(after, net).ok());
    for (std::size_t i = 0; i < after.vertices.size(); ++i) {
        CHECK(std::isfinite(after.vertices[i].baseElevation));
        // Positions and kinds untouched; only baseElevation may change.
        CHECK(sameDoubleBits(after.vertices[i].pos.lon, before.vertices[i].pos.lon));
        CHECK(sameDoubleBits(after.vertices[i].pos.lat, before.vertices[i].pos.lat));
        CHECK(after.vertices[i].kind == before.vertices[i].kind);
    }
    CHECK(after.faces.size() == before.faces.size());
    CHECK(after.edges().size() == before.edges().size());
    // Second call is deterministic on an identical copy.
    tin_ns::Tin after2 = tin;
    REQUIRE(erosion::sedimentation(after2, net).ok());
    for (std::size_t i = 0; i < after.vertices.size(); ++i) {
        CHECK(sameDoubleBits(static_cast<double>(after.vertices[i].baseElevation),
                             static_cast<double>(after2.vertices[i].baseElevation)));
    }
}
