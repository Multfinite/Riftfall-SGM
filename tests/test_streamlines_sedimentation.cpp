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

TEST_CASE("sedimentation: nearest reach and deterministic tie-break") {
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

        // Order [wide, narrow]: earliest reach wins the tie -> effect.
        tin_ns::Tin tA = t0.value();
        river::RiverNetwork netA;
        netA.reaches.push_back(wide.reaches[0]);
        netA.reaches.push_back(narrow.reaches[0]);
        REQUIRE(erosion::sedimentation(tA, netA, sp).ok());
        // weight = 1 - 0.1/0.2 = 0.5; base = 0.2 -> 0.5 + (0.2-0.5)*0.5 = 0.35
        CHECK(std::fabs(static_cast<double>(tA.vertices[0].baseElevation) - 0.35) < 1e-5);

        // Order [narrow, wide]: earliest reach now has d = 0.05 -> untouched.
        tin_ns::Tin tB = t0.value();
        river::RiverNetwork netB;
        netB.reaches.push_back(narrow.reaches[0]);
        netB.reaches.push_back(wide.reaches[0]);
        REQUIRE(erosion::sedimentation(tB, netB, sp).ok());
        CHECK(tB.vertices[0].baseElevation == 0.5f);
    }

    // Nearest reach wins by distance (near at +0.05 vs far at -0.2).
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
        net.reaches.push_back(farR);   // put far first; nearest still must win
        net.reaches.push_back(nearR);

        erosion::SedimentationParams sp;
        sp.influenceDistance = 0.5f;
        sp.baseGradient = 0.0f;
        sp.strength = 1.0f;
        sp.distanceFalloff = 1.0f;
        sp.useReachFloodplain = true;

        REQUIRE(erosion::sedimentation(t, net, sp).ok());
        // base = 0.1, dist = 0.05, d = 0.4 -> weight = 0.875
        // new = 0.5 + (0.1 - 0.5) * 0.875 = 0.15
        CHECK(std::fabs(static_cast<double>(t.vertices[0].baseElevation) - 0.15) < 1e-5);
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
