#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/core/cyl_coord.hpp"
#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/core/types.hpp"

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace riftfall::sgm::core;

namespace {

constexpr double kEps = 1e-12;

} // namespace

// ---------------------------------------------------------------------------
// CylCoord (spec §4.1/§5, §9.1#1, Прил. A, invariant B5)
// ---------------------------------------------------------------------------

TEST_CASE("CylCoord::wrap normalizes lon into [0, 2pi) and clamps lat") {
    SUBCASE("canonical values are unchanged") {
        CylCoord p{0.0, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == 0.0);
        CHECK(!std::signbit(p.lon));
        CHECK(p.lat == 0.0);
        CHECK(p.z == 0.0);

        CylCoord q{1.25, -0.5, 7.5};
        q.wrap();
        CHECK(q.lon == doctest::Approx(1.25));
        CHECK(q.lat == doctest::Approx(-0.5));
        CHECK(q.z == doctest::Approx(7.5));
    }

    SUBCASE("negative and >2pi longitudes wrap periodically") {
        CylCoord p{-0.25, 0.1, 3.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(kTwoPi - 0.25));
        CHECK(p.lon >= 0.0);
        CHECK(p.lon < kTwoPi);
        CHECK(p.lat == doctest::Approx(0.1));
        CHECK(p.z == doctest::Approx(3.0));

        p = CylCoord{kTwoPi, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(0.0));

        p = CylCoord{kTwoPi + 0.5, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(0.5));

        p = CylCoord{-kTwoPi, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(0.0));

        p = CylCoord{3.0 * kPi, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(kPi));

        p = CylCoord{-1.5 * kPi, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(kHalfPi));

        p = CylCoord{1000.0 * kTwoPi + 0.125, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(0.125));
    }

    SUBCASE("seam neighbourhood stays close to 2pi without crossing it") {
        const double nearSeam = kTwoPi - 1e-12;
        CylCoord p{nearSeam, 0.0, 0.0};
        p.wrap();
        CHECK(p.lon == doctest::Approx(nearSeam));
        CHECK(p.lon < kTwoPi);

        CylCoord tinyNeg{-1e-20, 0.0, 0.0};
        tinyNeg.wrap();
        CHECK(tinyNeg.lon >= 0.0);
        CHECK(tinyNeg.lon < kTwoPi);
    }

    SUBCASE("lat is clamped into [-pi/2, pi/2] (not periodic)") {
        CylCoord p{0.5, kPi, 0.0};
        p.wrap();
        CHECK(p.lat == doctest::Approx(kHalfPi));

        p = CylCoord{0.5, -kPi, 0.0};
        p.wrap();
        CHECK(p.lat == doctest::Approx(-kHalfPi));

        p = CylCoord{0.5, kHalfPi, 0.0};
        p.wrap();
        CHECK(p.lat == doctest::Approx(kHalfPi));

        p = CylCoord{0.5, -kHalfPi, 0.0};
        p.wrap();
        CHECK(p.lat == doctest::Approx(-kHalfPi));

        p = CylCoord{0.5, 0.3, 0.0};
        p.wrap();
        CHECK(p.lat == doctest::Approx(0.3));
    }

    SUBCASE("wrap is idempotent and B5 holds for a range of inputs") {
        const double lons[] = {-100.0, -kTwoPi - 0.3, -0.5, -1e-9, 0.0,
                               0.7, kPi, kTwoPi - 1e-9, kTwoPi + 0.3, 100.0};
        for (double lon : lons) {
            CylCoord once{lon, 0.2, 0.0};
            once.wrap();
            CHECK(once.lon >= 0.0);
            CHECK(once.lon < kTwoPi);

            CylCoord twice = once;
            twice.wrap();
            CHECK(twice.lon == doctest::Approx(once.lon));
            CHECK(twice.lat == doctest::Approx(once.lat));
        }
    }

    SUBCASE("fromDegrees builds canonical coordinates") {
        const CylCoord pole = CylCoord::fromDegrees(180.0, 90.0);
        CHECK(pole.lon == doctest::Approx(kPi));
        CHECK(pole.lat == doctest::Approx(kHalfPi));
        CHECK(pole.z == 0.0);

        const CylCoord neg = CylCoord::fromDegrees(-90.0, -45.0, 2.5);
        CHECK(neg.lon == doctest::Approx(1.5 * kPi));
        CHECK(neg.lat == doctest::Approx(-0.25 * kPi));
        CHECK(neg.z == doctest::Approx(2.5));

        const CylCoord full = CylCoord::fromDegrees(360.0, 0.0);
        CHECK(full.lon == doctest::Approx(0.0));
        CHECK(full.lat == doctest::Approx(0.0));
    }
}

TEST_CASE("CylCoord::distanceTo cylindrical metric with longitude wrap") {
    SUBCASE("identical points have zero distance") {
        const CylCoord a{0.7, -0.2, 0.0};
        CHECK(a.distanceTo(a) == doctest::Approx(0.0));
    }

    SUBCASE("same meridian uses latitude difference") {
        const CylCoord a{0.4, -0.3, 0.0};
        const CylCoord b{0.4, 0.7, 0.0};
        CHECK(a.distanceTo(b) == doctest::Approx(1.0));
    }

    SUBCASE("longitude difference wraps across the seam") {
        const CylCoord a{0.0, 0.3, 0.0};
        const CylCoord b{kTwoPi - 0.1, 0.3, 0.0};
        CHECK(a.distanceTo(b) == doctest::Approx(0.1));

        const CylCoord c{0.1, 0.0, 0.0};
        const CylCoord d{kTwoPi - 0.1, 0.0, 0.0};
        CHECK(c.distanceTo(d) == doctest::Approx(0.2));

        // 0 vs 2pi-eps are neighbours on the cylinder.
        const CylCoord p{0.0, 0.0, 0.0};
        const CylCoord q{kTwoPi - 1e-12, 0.0, 0.0};
        CHECK(p.distanceTo(q) == doctest::Approx(1e-12).epsilon(1e-3));
    }

    SUBCASE("diagonal distance is sqrt(dlon^2 + dlat^2)") {
        const CylCoord a{0.0, 0.0, 0.0};
        const CylCoord b{0.3, 0.4, 0.0};
        CHECK(a.distanceTo(b) == doctest::Approx(0.5));
    }

    SUBCASE("maximum wrapped longitude separation is pi") {
        const CylCoord a{0.0, 0.0, 0.0};
        const CylCoord b{kPi, 0.0, 0.0};
        CHECK(a.distanceTo(b) == doctest::Approx(kPi));

        const CylCoord c{0.2, 0.0, 0.0};
        const CylCoord d{0.2 + kPi, 0.0, 0.0};
        CHECK(c.distanceTo(d) == doctest::Approx(kPi));
    }

    SUBCASE("distance is symmetric") {
        const CylCoord a{0.15, 0.35, 10.0};
        const CylCoord b{kTwoPi - 0.25, -0.45, -3.0};
        CHECK(a.distanceTo(b) == doctest::Approx(b.distanceTo(a)));
    }

    SUBCASE("z is auxiliary and does not affect distance") {
        const CylCoord a{0.2, 0.3, 1000.0};
        const CylCoord b{0.2, 0.3, -50.0};
        CHECK(a.distanceTo(b) == doctest::Approx(0.0));

        const CylCoord c{0.6, 0.9, 0.0};
        CHECK(a.distanceTo(c) == doctest::Approx(b.distanceTo(c)));
    }

    SUBCASE("distance is invariant to non-normalized longitudes") {
        const CylCoord base{0.0, 0.0, 0.0};
        const CylCoord canonical{0.2, 0.1, 0.0};
        const CylCoord shifted{kTwoPi + 0.2, 0.1, 0.0};
        const CylCoord negative{-kTwoPi + 0.2, 0.1, 0.0};
        const double expected = std::sqrt(0.2 * 0.2 + 0.1 * 0.1);
        CHECK(base.distanceTo(canonical) == doctest::Approx(expected));
        CHECK(base.distanceTo(shifted) == doctest::Approx(expected));
        CHECK(base.distanceTo(negative) == doctest::Approx(expected));
    }
}

TEST_CASE("CylCoord::antipode invariants") {
    SUBCASE("antipode adds pi to lon and negates lat") {
        const CylCoord p{0.7, 0.4, 12.5};
        const CylCoord a = p.antipode();
        CHECK(a.lon == doctest::Approx(wrapLon(0.7 + kPi)));
        CHECK(a.lat == doctest::Approx(-0.4));
        CHECK(a.z == doctest::Approx(12.5)); // z is auxiliary, carried unchanged
        CHECK(a.lon >= 0.0);
        CHECK(a.lon < kTwoPi);
        CHECK(a.lat >= -kHalfPi);
        CHECK(a.lat <= kHalfPi);
    }

    SUBCASE("seam longitudes wrap correctly in antipode") {
        const CylCoord p{0.0, 0.2, 0.0};
        const CylCoord a = p.antipode();
        CHECK(a.lon == doctest::Approx(kPi));
        CHECK(a.lat == doctest::Approx(-0.2));

        const CylCoord q{kPi, -0.2, 0.0};
        const CylCoord b = q.antipode();
        CHECK(b.lon == doctest::Approx(0.0));
        CHECK(b.lat == doctest::Approx(0.2));

        const CylCoord r{kTwoPi - 0.1, 0.0, 0.0};
        const CylCoord c = r.antipode();
        CHECK(c.lon == doctest::Approx(kPi - 0.1));
    }

    SUBCASE("double antipode returns the original point") {
        const CylCoord p{2.35, -0.45, -7.5};
        const CylCoord back = p.antipode().antipode();
        CHECK(back.lon == doctest::Approx(p.lon).epsilon(1e-12));
        CHECK(back.lat == doctest::Approx(p.lat));
        CHECK(back.z == doctest::Approx(p.z));

        // Also true starting from a non-normalized longitude.
        const CylCoord raw{2.35 + 3.0 * kTwoPi, -0.45, -7.5};
        const CylCoord rawBack = raw.antipode().antipode();
        CHECK(rawBack.lon == doctest::Approx(wrapLon(raw.lon)).epsilon(1e-12));
        CHECK(rawBack.lat == doctest::Approx(raw.lat));
    }

    SUBCASE("poles map to the opposite pole") {
        const CylCoord north{1.0, kHalfPi, 3.0};
        const CylCoord south = north.antipode();
        CHECK(south.lat == doctest::Approx(-kHalfPi));
        CHECK(south.lon == doctest::Approx(wrapLon(1.0 + kPi)));
        CHECK(south.z == doctest::Approx(3.0));

        const CylCoord back = south.antipode();
        CHECK(back.lat == doctest::Approx(kHalfPi));
        CHECK(back.lon == doctest::Approx(1.0));
    }

    SUBCASE("out-of-range latitude is clamped before negation") {
        const CylCoord p{0.0, 2.0, 0.0};
        const CylCoord a = p.antipode();
        CHECK(a.lat == doctest::Approx(-kHalfPi));
    }

    SUBCASE("equatorial antipode is at cylindrical distance pi") {
        // On the cylinder the metric is not spherical, so only the equator
        // gives distance pi to the antipode.
        const CylCoord p{0.1, 0.0, 0.0};
        CHECK(p.distanceTo(p.antipode()) == doctest::Approx(kPi));
    }
}

// ---------------------------------------------------------------------------
// Result<T> / Result<void> (spec §6.2)
// ---------------------------------------------------------------------------

TEST_CASE("Result<T> success and failure") {
    const Result<int> ok = Result<int>::success(42);
    CHECK(ok.ok());
    CHECK(static_cast<bool>(ok));
    CHECK(ok.value() == 42);
    CHECK(ok.error().empty());

    const Result<int> bad = Result<int>::failure("boom");
    CHECK(!bad.ok());
    CHECK(!static_cast<bool>(bad));
    CHECK(bad.error() == "boom");

    static_assert(std::is_copy_constructible_v<Result<int>>);
    static_assert(std::is_move_constructible_v<Result<int>>);

    // value() mutation on a successful result.
    Result<std::string> text = Result<std::string>::success("abc");
    text.value() += "d";
    CHECK(text.value() == "abcd");
}

TEST_CASE("Result<T> supports move-only payloads") {
    Result<std::unique_ptr<int>> ok = Result<std::unique_ptr<int>>::success(std::make_unique<int>(7));
    REQUIRE(ok.ok());
    REQUIRE(ok.value() != nullptr);
    CHECK(*ok.value() == 7);
    CHECK(ok.error().empty());

    static_assert(!std::is_copy_constructible_v<Result<std::unique_ptr<int>>>);
    static_assert(std::is_move_constructible_v<Result<std::unique_ptr<int>>>);

    Result<std::unique_ptr<int>> moved = std::move(ok);
    REQUIRE(moved.ok());
    REQUIRE(moved.value() != nullptr);
    CHECK(*std::move(moved).value() == 7);

    Result<std::unique_ptr<int>> bad = Result<std::unique_ptr<int>>::failure("no value");
    CHECK(!bad.ok());
    CHECK(bad.error() == "no value");
}

TEST_CASE("Result<void> success and failure") {
    const Result<void> ok = Result<void>::success();
    CHECK(ok.ok());
    CHECK(static_cast<bool>(ok));
    CHECK(ok.error().empty());

    const Result<void> bad = Result<void>::failure("invalid params");
    CHECK(!bad.ok());
    CHECK(!static_cast<bool>(bad));
    CHECK(bad.error() == "invalid params");
}

// ---------------------------------------------------------------------------
// Stage / StageMask (spec §6.2, §6.7 rules 8-9)
// ---------------------------------------------------------------------------

TEST_CASE("StageMask special values and contains/contains_warp") {
    SUBCASE("None is empty") {
        CHECK(StageMask::None.empty());
        CHECK(!StageMask::None.contains(Stage::Bake));
        CHECK(!StageMask::None.contains(Stage::Runtime));
        CHECK(!StageMask::None.contains_warp());
        CHECK(StageMask{} == StageMask::None);
    }

    SUBCASE("BakeOnly (gabor)") {
        CHECK(!StageMask::BakeOnly.empty());
        CHECK(StageMask::BakeOnly.contains(Stage::Bake));
        CHECK(!StageMask::BakeOnly.contains(Stage::Runtime));
        CHECK(!StageMask::BakeOnly.contains_warp());
    }

    SUBCASE("RuntimeOnly") {
        CHECK(!StageMask::RuntimeOnly.empty());
        CHECK(!StageMask::RuntimeOnly.contains(Stage::Bake));
        CHECK(StageMask::RuntimeOnly.contains(Stage::Runtime));
        CHECK(!StageMask::RuntimeOnly.contains_warp());
    }

    SUBCASE("Both (simplex/value/ridged_simplex/perlin)") {
        CHECK(!StageMask::Both.empty());
        CHECK(StageMask::Both.contains(Stage::Bake));
        CHECK(StageMask::Both.contains(Stage::Runtime));
        CHECK(!StageMask::Both.contains_warp());
    }

    SUBCASE("DomainWarpOnly (curl)") {
        CHECK(!StageMask::DomainWarpOnly.empty());
        CHECK(StageMask::DomainWarpOnly.contains_warp());
        // Rule §6.7 #8: a DomainWarpOnly plugin is rejected in `layers`
        // because it has neither Bake nor Runtime capability.
        CHECK(!StageMask::DomainWarpOnly.contains(Stage::Bake));
        CHECK(!StageMask::DomainWarpOnly.contains(Stage::Runtime));
    }

    SUBCASE("bitwise combination and comparison") {
        CHECK((StageMask::BakeOnly | StageMask::RuntimeOnly) == StageMask::Both);
        CHECK((StageMask::Both & StageMask::BakeOnly) == StageMask::BakeOnly);
        CHECK((StageMask::Both & StageMask::RuntimeOnly) == StageMask::RuntimeOnly);
        CHECK((StageMask::BakeOnly & StageMask::RuntimeOnly).empty());
        CHECK((StageMask::Both & StageMask::RuntimeOnly) != StageMask::Both);
        CHECK((StageMask::Both | StageMask::DomainWarpOnly).contains_warp());
        CHECK(Stage::Bake != Stage::Runtime);
    }
}

// ---------------------------------------------------------------------------
// NodeKind / FlowEdgeKind (spec §4.2)
// ---------------------------------------------------------------------------

TEST_CASE("NodeKind and FlowEdgeKind values, names and parsing") {
    static_assert(sizeof(NodeKind) == 1);
    static_assert(sizeof(FlowEdgeKind) == 1);
    static_assert(static_cast<std::uint8_t>(NodeKind::Regular) == 0);
    static_assert(static_cast<std::uint8_t>(NodeKind::Ponor) == 1);
    static_assert(static_cast<std::uint8_t>(NodeKind::Spring) == 2);
    static_assert(static_cast<std::uint8_t>(NodeKind::Confluence) == 3);
    static_assert(static_cast<std::uint8_t>(NodeKind::Ocean) == 4);
    static_assert(static_cast<std::uint8_t>(FlowEdgeKind::Surface) == 0);
    static_assert(static_cast<std::uint8_t>(FlowEdgeKind::Subterranean) == 1);

    const NodeKind kinds[] = {NodeKind::Regular, NodeKind::Ponor, NodeKind::Spring,
                              NodeKind::Confluence, NodeKind::Ocean};
    for (NodeKind k : kinds) {
        const std::string_view name = to_string(k);
        const std::optional<NodeKind> parsed = parse_node_kind(name);
        REQUIRE(parsed.has_value());
        CHECK(*parsed == k);
    }
    CHECK(to_string(NodeKind::Regular) == "Regular");
    CHECK(to_string(NodeKind::Ponor) == "Ponor");
    CHECK(to_string(NodeKind::Spring) == "Spring");
    CHECK(to_string(NodeKind::Confluence) == "Confluence");
    CHECK(to_string(NodeKind::Ocean) == "Ocean");
    CHECK(!parse_node_kind("regular").has_value());
    CHECK(!parse_node_kind("").has_value());
    CHECK(!parse_node_kind("Unknown").has_value());

    CHECK(to_string(FlowEdgeKind::Surface) == "Surface");
    CHECK(to_string(FlowEdgeKind::Subterranean) == "Subterranean");
    CHECK(parse_flow_edge_kind("Surface") == std::optional<FlowEdgeKind>{FlowEdgeKind::Surface});
    CHECK(parse_flow_edge_kind("Subterranean") ==
          std::optional<FlowEdgeKind>{FlowEdgeKind::Subterranean});
    CHECK(!parse_flow_edge_kind("surface").has_value());
    CHECK(!parse_flow_edge_kind("Portal").has_value());
}
