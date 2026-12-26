#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "riftfall/sgm/vector_regions/domain_aggregation.hpp"
#include "riftfall/sgm/vector_regions/hydro.hpp"
#include "riftfall/sgm/vector_regions/relief_builder.hpp"

using namespace riftfall::sgm::vector_regions;
namespace climate = riftfall::sgm::climate;

namespace {

// Relative-with-absolute-floor comparison (golden values from Python).
bool approx(double a, double b, double tol = 1e-1) {
    if (std::isnan(a) || std::isnan(b)) return false;
    const double scale = std::max({1.0, std::fabs(a), std::fabs(b)});
    return std::fabs(a - b) <= tol * scale;
}

bool containsStr(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// Nearest-cell lookups are tie-sensitive when a domain centroid falls exactly on
// a raster cell boundary: libm ulp differences (GCC vs MSVC) flip the picked
// row/column. Return every class value of the cells tied for nearest so the
// test checks plumbing without depending on the tie-break side.
std::vector<int> nearestLandformCandidates(const HydroGrid& grid, int ny, int nx, double lat,
                                           double lon) {
    const std::vector<double> lat_c = climate::defaultLatCenters(ny);
    const std::vector<double> lon_c = climate::defaultLonCenters(nx);
    std::vector<double> dlat(static_cast<std::size_t>(ny));
    std::vector<double> dlon(static_cast<std::size_t>(nx));
    double best_lat = 1e300;
    double best_lon = 1e300;
    for (int r = 0; r < ny; ++r) {
        dlat[static_cast<std::size_t>(r)] =
            std::fabs(lat_c[static_cast<std::size_t>(r)] - lat);
        best_lat = std::min(best_lat, dlat[static_cast<std::size_t>(r)]);
    }
    for (int c = 0; c < nx; ++c) {
        const double d = std::fmod(lon_c[static_cast<std::size_t>(c)] - lon + 540.0, 360.0) - 180.0;
        dlon[static_cast<std::size_t>(c)] = std::fabs(d);
        best_lon = std::min(best_lon, dlon[static_cast<std::size_t>(c)]);
    }
    std::vector<int> out;
    for (int r = 0; r < ny; ++r) {
        if (dlat[static_cast<std::size_t>(r)] > best_lat + 1e-7) continue;
        for (int c = 0; c < nx; ++c) {
            if (dlon[static_cast<std::size_t>(c)] > best_lon + 1e-7) continue;
            out.push_back(static_cast<int>(std::llround(grid[static_cast<std::size_t>(r)]
                                                            [static_cast<std::size_t>(c)])));
        }
    }
    return out;
}

template <typename Fn>
std::string catchMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& e) {
        return std::string(e.what());
    } catch (const std::exception& e) {
        return std::string("OTHER:") + e.what();
    }
    return std::string("<no throw>");
}

struct GridCase {
    HydroGrid h;
    int nx = 0;
    int ny = 0;
};

GridCase simple42() {
    return GridCase{{{-100.0, -100.0, 100.0, 100.0}, {-100.0, -100.0, 100.0, 100.0}}, 4, 2};
}

GridCase small43() {
    return GridCase{{{100.0, 100.0, -100.0, -100.0},
                     {100.0, 100.0, -100.0, -100.0},
                     {100.0, 100.0, -100.0, -100.0}},
                    4,
                    3};
}

GridCase deepShallow() {
    return GridCase{{{-5000.0, -100.0}}, 2, 1};
}

GridCase varied42() {
    return GridCase{{{-10.0, -10.0, 10.0, 20.0}, {-10.0, -10.0, 15.0, 25.0}}, 4, 2};
}

GridCase flatHighWater() {
    return GridCase{{{5000.0, 5000.0, 5000.0}}, 3, 1};
}

GridCase synthetic16x32() {
    const int nx = 32;
    const int ny = 16;
    HydroGrid h(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            double v = 0.0;
            if (i < 8) {
                v = -3000.0 - static_cast<double>((j * 7) % 5) * 30.0;
            } else if (i < 11) {
                v = -200.0 - static_cast<double>((j * 3) % 4) * 10.0;
            } else if (i < 28) {
                v = 100.0 + static_cast<double>(i - 11) * 110.0 +
                    static_cast<double>((j * 13 + i * 7) % 7) * 15.0;
            } else {
                v = 3000.0 + static_cast<double>(i - 28) * 130.0 +
                    static_cast<double>((j * 11 + i * 5) % 6) * 20.0;
            }
            h[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = v;
        }
    }
    h[8][20] = 40.0;
    h[3][24] = 25.0;
    return GridCase{std::move(h), nx, ny};
}

// Python golden helpers: water mask (1 where h < 0).
HydroGrid waterFromHeight(const HydroGrid& h) {
    HydroGrid w = h;
    for (auto& row : w) {
        for (double& v : row) v = (v < 0.0) ? 1.0 : 0.0;
    }
    return w;
}

std::vector<std::vector<std::int64_t>> nodeGrid() {
    const int rows = 3;
    const int cols = 5;
    std::vector<std::vector<std::int64_t>> g(static_cast<std::size_t>(rows),
                                             std::vector<std::int64_t>(static_cast<std::size_t>(cols), 0));
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < cols; ++i) {
            std::int64_t v = (i < 2) ? 100 : -100;
            if (i == 2 && j > 0) v = -100;
            g[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = v;
        }
    }
    return g;
}

const BoundaryEdge* findEdge(const DomainGraph& g, int a, int b) {
    for (const BoundaryEdge& e : g.edges) {
        if (e.a == a && e.b == b) return &e;
    }
    return nullptr;
}

void checkDomainBasics(const Domain& d, const std::string& kind, bool is_water, double area,
                       double lon, double lat, double hmin, double hmax, double mean,
                       int npieces) {
    CHECK(d.kind == kind);
    REQUIRE(d.is_water.has_value());
    CHECK(*d.is_water == is_water);
    CHECK(approx(d.area_m2, area, 1e-1));
    CHECK(approx(d.centroid_lon, lon, 1e-1));
    CHECK(approx(d.centroid_lat, lat, 1e-1));
    REQUIRE(d.elevation_min_m.has_value());
    REQUIRE(d.elevation_max_m.has_value());
    REQUIRE(d.elevation_mean_m.has_value());
    CHECK(approx(*d.elevation_min_m, hmin, 1e-1));
    CHECK(approx(*d.elevation_max_m, hmax, 1e-1));
    CHECK(approx(*d.elevation_mean_m, mean, 1e-1));
    CHECK(static_cast<int>(d.polygon.size()) == npieces);
}

// ===========================================================================
// Hydro: ocean_mask / priority_flood / find_lakes
// ===========================================================================

TEST_CASE("hydro: basin ocean_mask, flood and lake") {
    HydroGrid h = {{0.0, 5.0, 5.0, 5.0, 5.0},
                   {0.0, 5.0, -2.0, 5.0, 2.0},
                   {0.0, 5.0, 5.0, 7.0, 5.0}};
    const int nx = 5;
    const int ny = 3;

    const HydroMask om = oceanMask(h, nx, ny, 0.0);
    int true_count = 0;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (om[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]) ++true_count;
        }
    }
    CHECK(true_count == 3);
    CHECK(om[0][0] == 1);
    CHECK(om[1][0] == 1);
    CHECK(om[2][0] == 1);
    for (int j = 0; j < ny; ++j) {
        for (int i = 1; i < nx; ++i) {
            CHECK(om[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] == 0);
        }
    }

    // Default seeds = ocean mask (Python default).
    const HydroGrid fill = priorityFlood(h, nx, ny, 0.0);
    const std::vector<double> expected = {0.0, 5.0, 5.0, 5.0, 5.0, 0.0, 5.0, 5.0,
                                          5.0, 2.0, 0.0, 5.0, 5.0, 7.0, 5.0};
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            CHECK(approx(fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)],
                       expected[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) +
                                static_cast<std::size_t>(i)],
                       1e-12));
        }
    }

    const std::vector<Lake> lakes = findLakes(h, fill, nx, ny, 0.0);
    REQUIRE(lakes.size() == 1);
    const Lake& lk = lakes[0];
    CHECK(lk.area_cells == 1);
    CHECK(approx(lk.level, 5.0));
    CHECK(approx(lk.spill, 5.0));
    CHECK(approx(lk.bottom, -2.0));
    CHECK(approx(lk.depth, 7.0));
    REQUIRE(lk.cells.size() == 1);
    CHECK(lk.cells[0].first == 2);
    CHECK(lk.cells[0].second == 1);
    CHECK(approx(lk.center.first, 2.0));
    CHECK(approx(lk.center.second, 1.0));

    // snake_case aliases behave identically.
    const HydroMask om2 = ocean_mask(h, nx, ny, 0.0);
    CHECK(om2 == om);
    const HydroGrid fill2 = priority_flood(h, nx, ny, 0.0);
    CHECK(fill2 == fill);
    const std::vector<Lake> lakes2 = find_lakes(h, fill2, nx, ny, 0.0);
    REQUIRE(lakes2.size() == 1);
    CHECK(lakes2[0].cells == lk.cells);
}

TEST_CASE("hydro: periodic longitude and component tie") {
    {
        HydroGrid h = {{-100.0, 100.0, 100.0, -100.0}};
        const HydroMask om = oceanMask(h, 4, 1, 0.0);
        CHECK(om[0][0] == 1);
        CHECK(om[0][1] == 0);
        CHECK(om[0][2] == 0);
        CHECK(om[0][3] == 1);
        const HydroGrid fill = priorityFlood(h, 4, 1, 0.0);
        CHECK(approx(fill[0][0], 0.0));
        CHECK(approx(fill[0][1], 100.0));
        CHECK(approx(fill[0][2], 100.0));
        CHECK(approx(fill[0][3], 0.0));
        CHECK(findLakes(h, fill, 4, 1, 0.0).empty());
    }
    {
        HydroGrid h = {{-5.0, 10.0, -5.0}, {10.0, 10.0, -5.0}};
        const HydroMask om = oceanMask(h, 3, 2, 0.0);
        int true_count = 0;
        for (const auto& row : om) {
            for (std::uint8_t v : row) true_count += v ? 1 : 0;
        }
        CHECK(true_count == 3);
        CHECK(om[0][0] == 1);
        CHECK(om[0][2] == 1);
        CHECK(om[1][2] == 1);
        CHECK(om[0][1] == 0);
        CHECK(om[1][0] == 0);
        CHECK(om[1][1] == 0);
        const HydroGrid fill = priorityFlood(h, 3, 2, 0.0);
        const std::vector<double> expected = {0.0, 10.0, 0.0, 10.0, 10.0, 0.0};
        for (int j = 0; j < 2; ++j) {
            for (int i = 0; i < 3; ++i) {
                CHECK(approx(fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)],
                           expected[static_cast<std::size_t>(j) * 3 + static_cast<std::size_t>(i)],
                           1e-12));
            }
        }
        CHECK(findLakes(h, fill, 3, 2, 0.0).empty());
    }
}

TEST_CASE("hydro: synthetic 16x32 golden") {
    const GridCase c = synthetic16x32();
    const HydroGrid& h = c.h;
    const int nx = c.nx;
    const int ny = c.ny;

    const HydroMask om = oceanMask(h, nx, ny, 0.0);
    int om_count = 0;
    for (const auto& row : om) {
        for (std::uint8_t v : row) om_count += v ? 1 : 0;
    }
    CHECK(om_count == 176);

    const HydroGrid fill = priorityFlood(h, nx, ny, 0.0);
    CHECK(approx(fill[8][20], 1070.0, 1e-12));
    CHECK(approx(fill[3][24], 1480.0, 1e-12));
    CHECK(approx(fill[0][0], 0.0, 1e-12));
    CHECK(approx(fill[0][31], 3490.0, 1e-12));
    CHECK(approx(fill[15][12], 300.0, 1e-12));
    CHECK(approx(fill[7][19], 980.0, 1e-12));
    CHECK(approx(fill[4][25], 1685.0, 1e-12));

    const std::vector<Lake> lakes = findLakes(h, fill, nx, ny, 0.0);
    REQUIRE(lakes.size() == 2);
    // Both area 1 -> stable discovery order (row-major): (j=3,i=24) first.
    CHECK(lakes[0].area_cells == 1);
    CHECK(approx(lakes[0].level, 1480.0));
    CHECK(approx(lakes[0].spill, 1480.0));
    CHECK(approx(lakes[0].bottom, 25.0));
    CHECK(approx(lakes[0].depth, 1455.0));
    REQUIRE(lakes[0].cells.size() == 1);
    CHECK(lakes[0].cells[0].first == 24);
    CHECK(lakes[0].cells[0].second == 3);
    CHECK(approx(lakes[0].center.first, 24.0));
    CHECK(approx(lakes[0].center.second, 3.0));

    CHECK(lakes[1].area_cells == 1);
    CHECK(approx(lakes[1].level, 1070.0));
    CHECK(approx(lakes[1].spill, 1070.0));
    CHECK(approx(lakes[1].bottom, 40.0));
    CHECK(approx(lakes[1].depth, 1030.0));
    REQUIRE(lakes[1].cells.size() == 1);
    CHECK(lakes[1].cells[0].first == 20);
    CHECK(lakes[1].cells[0].second == 8);
    CHECK(approx(lakes[1].center.first, 20.0));
    CHECK(approx(lakes[1].center.second, 8.0));

    // Depth limits.
    const std::vector<Lake> capped = findLakes(h, fill, nx, ny, 0.0, std::nullopt, 20.0);
    REQUIRE(capped.size() == 2);
    CHECK(approx(capped[0].level, 45.0));
    CHECK(approx(capped[0].bottom, 25.0));
    CHECK(approx(capped[0].depth, 20.0));
    REQUIRE(capped[0].cells.size() == 1);
    CHECK(capped[0].cells[0].first == 24);
    CHECK(capped[0].cells[0].second == 3);
    CHECK(approx(capped[1].level, 60.0));
    CHECK(approx(capped[1].bottom, 40.0));
    CHECK(approx(capped[1].depth, 20.0));
    REQUIRE(capped[1].cells.size() == 1);
    CHECK(capped[1].cells[0].first == 20);
    CHECK(capped[1].cells[0].second == 8);

    const std::vector<Lake> min_kept = findLakes(h, fill, nx, ny, 0.0, 1000.0, std::nullopt);
    REQUIRE(min_kept.size() == 2);
    CHECK(approx(min_kept[0].level, 1480.0));
    CHECK(approx(min_kept[0].bottom, 25.0));
    CHECK(approx(min_kept[0].depth, 1455.0));
    REQUIRE(min_kept[0].cells.size() == 1);
    CHECK(min_kept[0].cells[0].first == 24);
    CHECK(min_kept[1].level == doctest::Approx(1070.0));
    CHECK(approx(min_kept[1].bottom, 40.0));
    CHECK(approx(min_kept[1].depth, 1030.0));
    REQUIRE(min_kept[1].cells.size() == 1);
    CHECK(min_kept[1].cells[0].first == 20);
}

TEST_CASE("hydro: explicit seeds and lake tie/depth behaviours") {
    HydroGrid h = {{5.0, 5.0, 5.0}, {5.0, -1.0, 2.0}, {5.0, 5.0, 5.0}};
    HydroMask seeds(3, std::vector<std::uint8_t>(3, 0));
    seeds[0][0] = 1;
    const HydroGrid fill = priorityFlood(h, 3, 3, 0.0, &seeds);
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            if (j == 0 && i == 0) {
                CHECK(approx(fill[0][0], 0.0, 1e-12));
            } else {
                CHECK(approx(fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)], 5.0,
                           1e-12));
            }
        }
    }
    const std::vector<Lake> lakes = findLakes(h, fill, 3, 3, 0.0);
    REQUIRE(lakes.size() == 1);
    CHECK(lakes[0].area_cells == 2);
    CHECK(approx(lakes[0].level, 5.0));
    CHECK(approx(lakes[0].spill, 5.0));
    CHECK(approx(lakes[0].bottom, -1.0));
    CHECK(approx(lakes[0].depth, 6.0));
    REQUIRE(lakes[0].cells.size() == 2);
    CHECK(lakes[0].cells[0].first == 1);
    CHECK(lakes[0].cells[0].second == 1);
    CHECK(lakes[0].cells[1].first == 2);
    CHECK(lakes[0].cells[1].second == 1);
    CHECK(approx(lakes[0].center.first, 1.5));
    CHECK(approx(lakes[0].center.second, 1.0));

    const HydroMask om = oceanMask(h, 3, 3, 0.0);
    int om_count = 0;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            om_count += om[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ? 1 : 0;
        }
    }
    CHECK(om_count == 1);
    CHECK(om[1][1] == 1);

    // Too-deep minimum drops both lakes.
    CHECK(findLakes(h, fill, 3, 3, 0.0, 7.0, std::nullopt).empty());
}

TEST_CASE("hydro: errors on malformed inputs") {
    HydroGrid h = {{0.0, 1.0}, {2.0, 3.0}};
    CHECK(containsStr(catchMessage([&] { oceanMask(h, 3, 2, 0.0); }), "row length"));
    CHECK(containsStr(catchMessage([&] { oceanMask(h, 2, 3, 0.0); }), "row count"));
    HydroMask bad(2, std::vector<std::uint8_t>(3, 0));
    CHECK(containsStr(catchMessage([&] { priorityFlood(h, 2, 2, 0.0, &bad); }), "row length"));
    const HydroGrid bad_fill = {{0.0, 1.0}};
    CHECK(containsStr(catchMessage([&] { findLakes(h, bad_fill, 2, 2, 0.0); }), "row count"));
}

// ===========================================================================
// Relief builder
// ===========================================================================

TEST_CASE("relief: simple42 golden") {
    const GridCase c = simple42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);

    CHECK(g.strategy == "relief-anchored");
    REQUIRE(g.n_domains() == 2);
    REQUIRE(g.n_edges() == 1);
    const ValidationReport rep = g.validate();
    CHECK(rep.ok);
    CHECK(rep.errors.empty());
    CHECK(rep.area_rel_error <= 1e-1);

    checkDomainBasics(g.domains[0], "shelf", true, 255032235954894.12, -90.0, 0.0, -100.0, -100.0,
                      -100.0, 4);
    CHECK(g.domains[0].neighbors == std::vector<int>{1});
    REQUIRE(g.domains[0].representative_xyz.has_value());
    CHECK(approx(g.domains[0].representative_xyz->x, 0.0));
    CHECK(approx(g.domains[0].representative_xyz->y, -1.0));
    CHECK(approx(g.domains[0].representative_xyz->z, 0.0));

    checkDomainBasics(g.domains[1], "highland", false, 255032235954894.12, 90.0, 0.0, 100.0, 100.0,
                      100.0, 4);
    CHECK(g.domains[1].neighbors == std::vector<int>{0});
    REQUIRE(g.domains[1].representative_xyz.has_value());
    CHECK(approx(g.domains[1].representative_xyz->x, 0.0));
    CHECK(approx(g.domains[1].representative_xyz->y, 1.0));
    CHECK(approx(g.domains[1].representative_xyz->z, 0.0));

    const BoundaryEdge& e = g.edges[0];
    CHECK(e.a == 0);
    CHECK(e.b == 1);
    CHECK(approx(e.length_m, 20015086.79602057, 1e-1));
    CHECK(approx(e.shared_length_m, 40030173.592041135, 1e-1));
    CHECK(e.kind == "coast");

    CHECK(g.params.at("source") == "relief-anchored");
    CHECK(g.params.at("nx") == "4");
    CHECK(g.params.at("ny") == "2");
    CHECK(g.params.at("sea_level") == "0.0");
    CHECK(g.params.at("n_groups") == "2");
    CHECK(g.params.at("levels") == "[0.0, 100.0, inf]");
    CHECK(g.params.at("internal_water_cells") == "{}");
    CHECK(g.params.at("internal_water_domains") == "[]");
    CHECK(g.params.at("water_fallback_count") == "0");
    CHECK(g.anchors.at("sea_level") == "0.0");
    CHECK(g.provenance.at("builder") == "relief_builder");
    CHECK(g.provenance.at("strategy") == "relief-anchored");
}

TEST_CASE("relief: small43, deep_shallow and flat-high-water") {
    {
        const GridCase c = small43();
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 3;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        REQUIRE(g.n_domains() == 2);
        REQUIRE(g.n_edges() == 1);
        CHECK(g.validate().ok);
        CHECK(g.params.at("levels") == "[0.0, 100.0, inf]");
        checkDomainBasics(g.domains[0], "shelf", true, 255032235954894.2, 90.0, 0.0, -100.0, -100.0,
                          -100.0, 6);
        checkDomainBasics(g.domains[1], "highland", false, 255032235954894.06, -90.0, 0.0, 100.0,
                          100.0, 100.0, 6);
        CHECK(g.domains[0].neighbors == std::vector<int>{1});
        CHECK(g.domains[1].neighbors == std::vector<int>{0});
        CHECK(g.edges[0].kind == "coast");
        CHECK(approx(g.edges[0].length_m, 20015086.79602057, 1e-1));
        CHECK(approx(g.edges[0].shared_length_m, 40030173.592041135, 1e-1));
    }
    {
        const GridCase c = deepShallow();
        ReliefBuildOptions opts;
        opts.nx = 2;
        opts.ny = 1;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        REQUIRE(g.n_domains() == 2);
        REQUIRE(g.n_edges() == 1);
        CHECK(g.validate().ok);
        CHECK(g.params.at("levels") == "[0.0, inf]");
        CHECK(g.params.at("internal_water_domains") == "[]");
        checkDomainBasics(g.domains[0], "ocean", true, 255032235954894.12, -180.0, 90.0, -5000.0,
                          -5000.0, -5000.0, 1);
        checkDomainBasics(g.domains[1], "shelf", true, 255032235954894.12, 0.0, 90.0, -100.0,
                          -100.0, -100.0, 1);
        CHECK(g.edges[0].kind == "internal");
        CHECK(approx(g.edges[0].shared_length_m, 40030173.59204114, 1e-1));
    }
    {
        const GridCase c = flatHighWater();
        ReliefBuildOptions opts;
        opts.nx = 3;
        opts.ny = 1;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        CHECK(g.n_domains() == 0);
        CHECK(g.n_edges() == 0);
        CHECK(g.params.at("n_groups") == "0");
        CHECK(g.params.at("levels") == "[0.0, inf]");
        CHECK(g.params.at("water_fallback_count") == "3");
        const ValidationReport rep = g.validate();
        CHECK_FALSE(rep.ok);
        CHECK(approx(rep.area_rel_error, 1.0));
        REQUIRE(rep.errors.size() == 1);
        CHECK(rep.errors[0] == "area-sum-mismatch");

        // Explicit all-water mask on a high plateau: same K=0 fallback outcome.
        const std::vector<std::vector<bool>> wm = {{true, true, true}};
        const DomainGraph g2 = buildReliefDomainGraph(c.h, wm, opts);
        CHECK(g2.n_domains() == 0);
        CHECK(g2.n_edges() == 0);
        CHECK(g2.params.at("n_groups") == "0");
        CHECK(g2.params.at("levels") == "[0.0, inf]");
        CHECK(g2.params.at("water_fallback_count") == "3");
        CHECK_FALSE(g2.validate().ok);
    }
}

TEST_CASE("relief: varied42 golden") {
    const GridCase c = varied42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);

    REQUIRE(g.n_domains() == 4);
    REQUIRE(g.n_edges() == 5);
    CHECK(g.validate().ok);
    CHECK(g.params.at("levels") == "[0.0, 15.0, 20.0, inf]");
    CHECK(g.params.at("n_groups") == "4");

    checkDomainBasics(g.domains[0], "shelf", true, 255032235954894.12, -90.0, 0.0, -10.0, -10.0,
                      -10.0, 4);
    CHECK(g.domains[0].neighbors == std::vector<int>{1, 3});
    checkDomainBasics(g.domains[1], "land", false, 63758058988723.53, 45.0, 35.264389682754654,
                      10.0, 10.0, 10.0, 1);
    CHECK(g.domains[1].neighbors == std::vector<int>{0, 2, 3});
    checkDomainBasics(g.domains[2], "highland", false, 127516117977447.06, 135.0, 0.0, 20.0, 25.0,
                      22.5, 2);
    CHECK(g.domains[2].neighbors == std::vector<int>{1, 3});
    checkDomainBasics(g.domains[3], "land", false, 63758058988723.53, 45.0, -35.264389682754654,
                      15.0, 15.0, 15.0, 1);
    CHECK(g.domains[3].neighbors == std::vector<int>{0, 1, 2});

    REQUIRE(g.domains[1].representative_xyz.has_value());
    CHECK(approx(g.domains[1].representative_xyz->x, 0.577350269, 1e-1));
    CHECK(approx(g.domains[1].representative_xyz->y, 0.577350269, 1e-1));
    CHECK(approx(g.domains[1].representative_xyz->z, 0.577350269, 1e-1));
    REQUIRE(g.domains[0].representative_xyz.has_value());
    CHECK(approx(g.domains[0].representative_xyz->y, -1.0, 1e-1));

    const BoundaryEdge* e01 = findEdge(g, 0, 1);
    const BoundaryEdge* e03 = findEdge(g, 0, 3);
    const BoundaryEdge* e12 = findEdge(g, 1, 2);
    const BoundaryEdge* e13 = findEdge(g, 1, 3);
    const BoundaryEdge* e23 = findEdge(g, 2, 3);
    REQUIRE(e01 != nullptr);
    REQUIRE(e03 != nullptr);
    REQUIRE(e12 != nullptr);
    REQUIRE(e13 != nullptr);
    REQUIRE(e23 != nullptr);
    CHECK(approx(e01->length_m, 13928764.621949324, 1e-1));
    CHECK(approx(e01->shared_length_m, 20015086.796020567, 1e-1));
    CHECK(e01->kind == "coast");
    CHECK(approx(e03->length_m, 13928764.621949324, 1e-1));
    CHECK(approx(e03->shared_length_m, 20015086.796020567, 1e-1));
    CHECK(e03->kind == "coast");
    CHECK(approx(e12->length_m, 10007543.398010287, 1e-1));
    CHECK(approx(e12->shared_length_m, 20015086.796020567, 1e-1));
    CHECK(e12->kind == "internal");
    CHECK(approx(e13->length_m, 7842442.447878076, 1e-1));
    CHECK(approx(e13->shared_length_m, 20015086.796020567, 1e-1));
    CHECK(e13->kind == "internal");
    CHECK(approx(e23->length_m, 10007543.398010287, 1e-1));
    CHECK(approx(e23->shared_length_m, 20015086.796020567, 1e-1));
    CHECK(e23->kind == "internal");

    // Edges are sorted by (a, b).
    for (std::size_t k = 1; k < g.edges.size(); ++k) {
        const bool order_ok = g.edges[k - 1].a < g.edges[k].a ||
                              (g.edges[k - 1].a == g.edges[k].a && g.edges[k - 1].b < g.edges[k].b);
        CHECK(order_ok);
    }

    // No domain straddles sea level; no lake kind.
    for (const Domain& d : g.domains) {
        REQUIRE(d.elevation_min_m.has_value());
        REQUIRE(d.elevation_max_m.has_value());
        const bool below = *d.elevation_max_m <= 1e-6;
        const bool above = *d.elevation_min_m >= -1e-6;
        CHECK((below || above));
        CHECK(d.kind != "lake");
    }
}

TEST_CASE("relief: synthetic 16x32 golden") {
    const GridCase c = synthetic16x32();
    ReliefBuildOptions opts;
    opts.nx = 32;
    opts.ny = 16;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);

    REQUIRE(g.n_domains() == 5);
    REQUIRE(g.n_edges() == 4);
    const ValidationReport rep = g.validate();
    CHECK(rep.ok);
    CHECK(rep.area_rel_error <= 1e-1);
    CHECK(g.params.at("levels") == "[0.0, 850.0, 1620.0, inf]");
    CHECK(g.params.at("internal_water_cells") == "{\"3\": [[3, 24], [8, 20]]}");
    CHECK(g.params.at("internal_water_domains") == "[3]");
    CHECK(g.params.at("water_fallback_count") == "0");
    CHECK(g.params.at("n_groups") == "5");

    checkDomainBasics(g.domains[0], "ocean", true, 127516117977447.03, -135.0, 0.0, -3120.0,
                      -3000.0, -3060.0, 128);
    CHECK(g.domains[0].neighbors == std::vector<int>{1});
    CHECK_FALSE(g.domains[0].internal_water);

    checkDomainBasics(g.domains[1], "shelf", true, 47818544241542.69, -73.125, 0.0, -230.0, -200.0,
                      -215.0, 48);
    CHECK(g.domains[1].neighbors == std::vector<int>{0, 2});

    checkDomainBasics(g.domains[2], "land", false, 109413756930718.97, -17.556442401160695,
                      -0.09104531371039416, 100.0, 835.0, 467.5, 109);
    CHECK(g.domains[2].neighbors == std::vector<int>{1, 3});
    CHECK_FALSE(g.domains[2].internal_water);

    checkDomainBasics(g.domains[3], "land", false, 111576603230266.17, 60.34963013377652, 0.0, 25.0,
                      1605.0, 815.0, 112);
    CHECK(g.domains[3].neighbors == std::vector<int>{2, 4});
    CHECK(g.domains[3].internal_water);
    REQUIRE(g.domains[3].internal_water_cells.size() == 2);
    CHECK(g.domains[3].internal_water_cells[0].first == 3);
    CHECK(g.domains[3].internal_water_cells[0].second == 24);
    CHECK(g.domains[3].internal_water_cells[1].first == 8);
    CHECK(g.domains[3].internal_water_cells[1].second == 20);

    checkDomainBasics(g.domains[4], "highland", false, 113739449529813.39, 139.78536602134855,
                      0.08813879992286941, 1620.0, 3490.0, 2555.0, 115);
    CHECK(g.domains[4].neighbors == std::vector<int>{3});

    // Representative xyz spot checks (golden rounded to 9 decimals).
    REQUIRE(g.domains[0].representative_xyz.has_value());
    CHECK(approx(g.domains[0].representative_xyz->x, -0.707106781, 1e-1));
    CHECK(approx(g.domains[0].representative_xyz->y, -0.707106781, 1e-1));
    CHECK(approx(g.domains[0].representative_xyz->z, 0.0, 1e-1));
    REQUIRE(g.domains[3].representative_xyz.has_value());
    CHECK(approx(g.domains[3].representative_xyz->x, 0.494706066, 1e-1));
    CHECK(approx(g.domains[3].representative_xyz->y, 0.869060359, 1e-1));

    const BoundaryEdge* e01 = findEdge(g, 0, 1);
    const BoundaryEdge* e12 = findEdge(g, 1, 2);
    const BoundaryEdge* e23 = findEdge(g, 2, 3);
    const BoundaryEdge* e34 = findEdge(g, 3, 4);
    REQUIRE(e01 != nullptr);
    REQUIRE(e12 != nullptr);
    REQUIRE(e23 != nullptr);
    REQUIRE(e34 != nullptr);
    CHECK(approx(e01->length_m, 6880186.086132072, 1e-1));
    CHECK(approx(e01->shared_length_m, 40030173.592041135, 1e-1));
    CHECK(e01->kind == "internal");
    CHECK(approx(e12->length_m, 6178947.199960811, 1e-1));
    CHECK(approx(e12->shared_length_m, 40030173.5920411355, 1e-1));
    CHECK(e12->kind == "coast");
    CHECK(approx(e23->length_m, 8662761.744182743, 1e-1));
    CHECK(approx(e23->shared_length_m, 46916518.44188911, 1e-1));
    CHECK(e23->kind == "internal");
    CHECK(approx(e34->length_m, 8832852.230841469, 1e-1));
    CHECK(approx(e34->shared_length_m, 46916518.44188911, 1e-1));
    CHECK(e34->kind == "internal");

    // Inland water domains are land/highland and joined, not separate lake domains.
    for (const Domain& d : g.domains) CHECK(d.kind != "lake");

    // min_area filter: 1e14 drops the shelf (and renumbers); 1e20 keeps all.
    {
        ReliefBuildOptions o1 = opts;
        o1.min_area_m2 = 1.0e14;
        const DomainGraph g1 = buildReliefDomainGraph(c.h, o1);
        REQUIRE(g1.n_domains() == 4);
        REQUIRE(g1.n_edges() == 2);
        CHECK(g1.validate().ok);
        CHECK(g1.params.at("n_groups") == "4");
        CHECK(g1.params.at("levels") == "[0.0, 850.0, 1620.0, inf]");
        CHECK(g1.params.at("internal_water_cells") == "{\"2\": [[3, 24], [8, 20]]}");
        CHECK(g1.params.at("internal_water_domains") == "[2]");
        checkDomainBasics(g1.domains[0], "ocean", true, 175334662218989.72, -135.0, 0.0, -3120.0,
                          -3000.0, -3060.0, 128);
        CHECK(g1.domains[0].neighbors.empty());
        checkDomainBasics(g1.domains[1], "land", false, 109413756930718.97, -17.556442401160695,
                          -0.09104531371039416, 100.0, 835.0, 467.5, 109);
        CHECK(g1.domains[1].neighbors == std::vector<int>{2});
        checkDomainBasics(g1.domains[2], "land", false, 111576603230266.17, 60.34963013377652, 0.0,
                          25.0, 1605.0, 815.0, 112);
        CHECK(g1.domains[2].internal_water);
        CHECK(g1.domains[2].neighbors == std::vector<int>{1, 3});
        checkDomainBasics(g1.domains[3], "highland", false, 113739449529813.39, 139.78536602134855,
                          0.08813879992286941, 1620.0, 3490.0, 2555.0, 115);
        CHECK(g1.domains[3].neighbors == std::vector<int>{2});
        REQUIRE(g1.edges.size() == 2);
        CHECK(g1.edges[0].a == 1);
        CHECK(g1.edges[0].b == 2);
        CHECK(approx(g1.edges[0].length_m, 8662761.744182743, 1e-1));
        CHECK(approx(g1.edges[0].shared_length_m, 46916518.44188911, 1e-1));
        CHECK(g1.edges[0].kind == "internal");
        CHECK(g1.edges[1].a == 2);
        CHECK(g1.edges[1].b == 3);
        CHECK(approx(g1.edges[1].length_m, 8832852.230841469, 1e-1));
        CHECK(approx(g1.edges[1].shared_length_m, 46916518.44188911, 1e-1));
        CHECK(g1.edges[1].kind == "internal");
    }
    {
        ReliefBuildOptions o2 = opts;
        o2.min_area_m2 = 1.0e20;
        const DomainGraph g2 = buildReliefDomainGraph(c.h, o2);
        CHECK(g2.n_domains() == 5);
        CHECK(g2.n_edges() == 4);
        CHECK(g2.validate().ok);
        CHECK(approx(g2.domains[0].area_m2, 127516117977447.03));
        CHECK(g2.params.at("internal_water_domains") == "[3]");
    }
}

TEST_CASE("relief: node grid and explicit water mask") {
    {
        const std::vector<std::vector<std::int64_t>> nodes = nodeGrid();
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(nodes, opts);
        REQUIRE(g.n_domains() == 2);
        REQUIRE(g.n_edges() == 1);
        CHECK(g.validate().ok);
        CHECK(g.params.at("nx") == "4");
        CHECK(g.params.at("ny") == "2");
        CHECK(g.params.at("levels") == "[0.0, 100.0, inf]");
        checkDomainBasics(g.domains[0], "shelf", true, 382548353932341.2, 45.0, 0.0, -100.0, 0.0,
                          -50.0, 6);
        CHECK(g.domains[0].neighbors == std::vector<int>{1});
        checkDomainBasics(g.domains[1], "highland", false, 127516117977447.06, -135.0, 0.0, 100.0,
                          100.0, 100.0, 2);
        CHECK(g.domains[1].neighbors == std::vector<int>{0});
        CHECK(g.edges[0].kind == "coast");
        CHECK(approx(g.edges[0].length_m, 20015086.79602057, 1e-1));
        CHECK(approx(g.edges[0].shared_length_m, 40030173.592041135, 1e-1));
    }
    {
        // varied42 with col 2 flagged water (land column -> inland water).
        const GridCase c = varied42();
        const std::vector<std::vector<double>> wm = {{0.0, 0.0, 1.0, 0.0}, {0.0, 0.0, 1.0, 0.0}};
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(c.h, wm, opts);
        REQUIRE(g.n_domains() == 3);
        REQUIRE(g.n_edges() == 3);
        CHECK(g.validate().ok);
        CHECK(g.params.at("levels") == "[0.0, 20.0, 25.0, inf]");
        CHECK(g.params.at("internal_water_cells") == "{\"1\": [[0, 2]], \"2\": [[1, 2]]}");
        CHECK(g.params.at("internal_water_domains") == "[1, 2]");
        CHECK(g.params.at("water_fallback_count") == "0");
        checkDomainBasics(g.domains[0], "shelf", true, 255032235954894.12, -90.0, 0.0, -10.0, -10.0,
                          -10.0, 4);
        CHECK(g.domains[0].neighbors == std::vector<int>{1, 2});
        checkDomainBasics(g.domains[1], "land", false, 127516117977447.06, 90.0, 45.0, 10.0, 20.0,
                          15.0, 2);
        CHECK(g.domains[1].internal_water);
        REQUIRE(g.domains[1].internal_water_cells.size() == 1);
        CHECK(g.domains[1].internal_water_cells[0].first == 0);
        CHECK(g.domains[1].internal_water_cells[0].second == 2);
        CHECK(g.domains[1].neighbors == std::vector<int>{0, 2});
        checkDomainBasics(g.domains[2], "highland", false, 127516117977447.03, 90.0, -45.0, 15.0,
                          25.0, 20.0, 2);
        CHECK(g.domains[2].internal_water);
        REQUIRE(g.domains[2].internal_water_cells.size() == 1);
        CHECK(g.domains[2].internal_water_cells[0].first == 1);
        CHECK(g.domains[2].internal_water_cells[0].second == 2);
        CHECK(g.domains[2].neighbors == std::vector<int>{0, 1});
        const BoundaryEdge* e01 = findEdge(g, 0, 1);
        const BoundaryEdge* e02 = findEdge(g, 0, 2);
        const BoundaryEdge* e12 = findEdge(g, 1, 2);
        REQUIRE(e01 != nullptr);
        REQUIRE(e02 != nullptr);
        REQUIRE(e12 != nullptr);
        CHECK(approx(e01->length_m, 15011315.09701543, 1e-1));
        CHECK(approx(e01->shared_length_m, 20015086.796020567, 1e-1));
        CHECK(e01->kind == "coast");
        CHECK(approx(e02->length_m, 15011315.097015431, 1e-1));
        CHECK(approx(e02->shared_length_m, 20015086.796020567, 1e-1));
        CHECK(e02->kind == "coast");
        CHECK(approx(e12->length_m, 10007543.398010287, 1e-1));
        CHECK(approx(e12->shared_length_m, 40030173.592041135, 1e-1));
        CHECK(e12->kind == "internal");
    }
}

TEST_CASE("relief: overloads, determinism, helpers and errors") {
    const GridCase c = varied42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;

    // Nested rows vs flat row-major vs climate::Raster overloads agree.
    const std::vector<double> flat = {-10.0, -10.0, 10.0, 20.0, -10.0, -10.0, 15.0, 25.0};
    const DomainGraph g_flat = buildReliefDomainGraph(flat, 2, 4, opts);
    const DomainGraph g_raster =
        buildReliefDomainGraph(climate::Raster::fromRows(c.h), opts);
    const DomainGraph g_nested = build_relief_domain_graph(c.h, opts);
    REQUIRE(g_nested.n_domains() == 4);
    CHECK(g_flat.n_domains() == g_nested.n_domains());
    CHECK(g_raster.n_domains() == g_nested.n_domains());
    for (int k = 0; k < 4; ++k) {
        CHECK(approx(g_flat.domains[static_cast<std::size_t>(k)].area_m2,
                   g_nested.domains[static_cast<std::size_t>(k)].area_m2, 1e-12));
        CHECK(approx(g_raster.domains[static_cast<std::size_t>(k)].area_m2,
                   g_nested.domains[static_cast<std::size_t>(k)].area_m2, 1e-12));
    }

    // Determinism: two builds produce identical graphs.
    const DomainGraph g2 = buildReliefDomainGraph(c.h, opts);
    CHECK(g2.n_domains() == g_nested.n_domains());
    CHECK(g2.n_edges() == g_nested.n_edges());
    CHECK(g2.params == g_nested.params);
    CHECK(g2.anchors == g_nested.anchors);
    CHECK(g2.provenance == g_nested.provenance);
    for (int k = 0; k < g_nested.n_domains(); ++k) {
        const Domain& a = g_nested.domains[static_cast<std::size_t>(k)];
        const Domain& b = g2.domains[static_cast<std::size_t>(k)];
        CHECK(a.area_m2 == b.area_m2);
        CHECK(a.centroid_lon == b.centroid_lon);
        CHECK(a.centroid_lat == b.centroid_lat);
        CHECK(a.neighbors == b.neighbors);
    }

    // nearestLandByCentroid (Python test fixture).
    const std::vector<std::pair<int, int>> land_cells = {{0, 0}, {2, 2}};
    const auto best = nearestLandByCentroid(2, 1, land_cells, 4, 3);
    REQUIRE(best.has_value());
    CHECK(best->first == 2);
    CHECK(best->second == 2);
    const auto best2 = nearest_land_by_centroid(2, 1, land_cells, 4, 3);
    REQUIRE(best2.has_value());
    CHECK(*best2 == *best);
    CHECK_FALSE(nearestLandByCentroid(2, 1, {}, 4, 3).has_value());

    // Errors.
    ReliefBuildOptions bad_opts;
    bad_opts.nx = 0;
    bad_opts.ny = 2;
    CHECK(containsStr(catchMessage([&] { buildReliefDomainGraph(c.h, bad_opts); }), "nx and ny"));
    CHECK(containsStr(catchMessage([&] { buildReliefDomainGraph(flat, 3, 4, opts); }), "flat"));
}

// ===========================================================================
// Domain aggregation
// ===========================================================================

TEST_CASE("aggregation: varied42 area-weighted golden and conservation") {
    const GridCase c = varied42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);
    const HydroGrid water = waterFromHeight(c.h);

    const DomainSampleMap res = sampleInputsToDomains(g, c.h, water);
    REQUIRE(res.size() == 4);
    for (const auto& kv : res) {
        CHECK(kv.second.method == "area_weighted");
        CHECK(kv.second.unassigned_raster_cells == 0);
        CHECK(kv.second.diagnostics.empty());
    }

    {
        const DomainSample& s = res.at(0);
        REQUIRE(s.height_mean.has_value());
        CHECK(approx(*s.height_mean, -10.0));
        CHECK(approx(*s.height_min, -10.0));
        CHECK(approx(*s.height_max, -10.0));
        REQUIRE(s.water_fraction.has_value());
        CHECK(approx(*s.water_fraction, 1.0));
        REQUIRE(s.is_water.has_value());
        CHECK(*s.is_water == true);
        CHECK(s.cell_count == 4);
        CHECK(approx(s.area_weight_sum, 6.283185307179586));
        CHECK(approx(s.area_m2, 255032235954894.12));
    }
    {
        const DomainSample& s = res.at(1);
        REQUIRE(s.height_mean.has_value());
        CHECK(approx(*s.height_mean, 10.0));
        CHECK(approx(*s.height_min, 10.0));
        CHECK(approx(*s.height_max, 10.0));
        REQUIRE(s.water_fraction.has_value());
        CHECK(approx(*s.water_fraction, 0.0));
        REQUIRE(s.is_water.has_value());
        CHECK(*s.is_water == false);
        CHECK(s.cell_count == 1);
        CHECK(approx(s.area_weight_sum, 1.5707963267948966));
    }
    {
        const DomainSample& s = res.at(2);
        REQUIRE(s.height_mean.has_value());
        CHECK(approx(*s.height_mean, 22.5));
        CHECK(approx(*s.height_min, 20.0));
        CHECK(approx(*s.height_max, 25.0));
        REQUIRE(s.water_fraction.has_value());
        CHECK(approx(*s.water_fraction, 0.0));
        CHECK(s.cell_count == 2);
        CHECK(approx(s.area_weight_sum, 3.141592653589793));
    }
    {
        const DomainSample& s = res.at(3);
        REQUIRE(s.height_mean.has_value());
        CHECK(approx(*s.height_mean, 15.0, 1e-12));
        CHECK(approx(*s.height_min, 15.0));
        CHECK(approx(*s.height_max, 15.0));
        CHECK(s.cell_count == 1);
        CHECK(approx(s.area_weight_sum, 1.5707963267948966));
    }

    const DomainConservationReport rep = domainConservationReport(res, c.h);
    CHECK(rep.n_domains == 4);
    CHECK(approx(rep.domain_mean, 3.7500000000000004));
    CHECK(approx(rep.raster_mean, 3.7499999999999996));
    CHECK(rep.abs_diff < 1e-1);
    CHECK(rep.rel_diff < 1e-1);

    // Aliases/wrappers produce the same map.
    const DomainSampleMap alias1 = aggregate_rasters_to_domains(g, c.h, water);
    CHECK(alias1.size() == 4);
    CHECK(approx(*alias1.at(2).height_mean, 22.5));
    const DomainSampleMap alias2 = area_weighted_sample_to_domains(g, c.h, water);
    CHECK(alias2.size() == 4);
    CHECK(alias2.at(0).method == "area_weighted");
    const DomainConservationReport rep_alias = conservation_report(res, c.h);
    CHECK(approx(rep_alias.domain_mean, rep.domain_mean));
}

TEST_CASE("aggregation: water fractions, mixed inland water and landform majority") {
    {
        // simple42: ocean/shelf domain all water, land domain dry.
        const GridCase c = simple42();
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        const HydroGrid water = waterFromHeight(c.h);
        const DomainSampleMap res = sampleInputsToDomains(g, c.h, water);
        REQUIRE(res.size() == 2);
        for (int did = 0; did < 2; ++did) {
            const Domain& d = g.domains[static_cast<std::size_t>(did)];
            const DomainSample& s = res.at(did);
            REQUIRE(s.water_fraction.has_value());
            REQUIRE(s.is_water.has_value());
            if (d.kind == "ocean" || d.kind == "shelf") {
                CHECK(approx(*s.water_fraction, 1.0));
                CHECK(*s.is_water == true);
            } else {
                CHECK(approx(*s.water_fraction, 0.0));
                CHECK(*s.is_water == false);
            }
            REQUIRE(s.height_min.has_value());
            REQUIRE(s.height_mean.has_value());
            REQUIRE(s.height_max.has_value());
            CHECK(*s.height_min - 1e-1 <= *s.height_mean);
            CHECK(*s.height_mean <= *s.height_max + 1e-1);
        }
        CHECK(res.at(0).cell_count == 4);
        CHECK(res.at(1).cell_count == 4);
    }
    {
        // varied42 with water mask on column 1: shelf domain becomes half water.
        const GridCase c = varied42();
        const HydroGrid wm = {{0.0, 1.0, 0.0, 0.0}, {0.0, 1.0, 0.0, 0.0}};
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(c.h, wm, opts);
        CHECK(g.n_domains() == 4); // same classification as varied42
        const DomainSampleMap res = sampleInputsToDomains(g, c.h, wm);
        REQUIRE(res.size() == 4);
        const DomainSample& s0 = res.at(0);
        REQUIRE(s0.water_fraction.has_value());
        CHECK(approx(*s0.water_fraction, 0.5));
        REQUIRE(s0.is_water.has_value());
        CHECK(*s0.is_water == true);
        bool any_mixed = false;
        for (const auto& kv : res) {
            if (kv.second.water_fraction.has_value() && *kv.second.water_fraction > 0.0 &&
                *kv.second.water_fraction < 1.0) {
                any_mixed = true;
            }
        }
        CHECK(any_mixed);
        for (const auto& kv : res) {
            CHECK(kv.second.cell_count > 0);
        }
    }
    {
        // Landform majority (unweighted-ish weighted mode) golden.
        const GridCase c = varied42();
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        const HydroGrid water = waterFromHeight(c.h);
        const HydroGrid landform = {{2.0, 2.0, 5.0, 2.0}, {2.0, 2.0, 2.0, 2.0}};
        AggregationInputs in;
        in.height_m = climate::Raster::fromRows(c.h);
        in.water_mask = climate::Raster::fromRows(water);
        in.landform_class = climate::Raster::fromRows(landform);
        const DomainSampleMap res = sampleInputsToDomains(g, in);
        REQUIRE(res.size() == 4);
        REQUIRE(res.at(0).landform_class.has_value());
        REQUIRE(res.at(1).landform_class.has_value());
        REQUIRE(res.at(2).landform_class.has_value());
        REQUIRE(res.at(3).landform_class.has_value());
        CHECK(*res.at(0).landform_class == 2);
        CHECK(*res.at(1).landform_class == 5);
        CHECK(*res.at(2).landform_class == 2);
        CHECK(*res.at(3).landform_class == 2);
        CHECK(res.at(0).cell_count == 4);
        CHECK(res.at(1).cell_count == 1);
        CHECK(res.at(2).cell_count == 2);
        CHECK(res.at(3).cell_count == 1);
    }
}

TEST_CASE("aggregation: synthetic full area-weighted golden") {
    const GridCase c = synthetic16x32();
    const int nx = c.nx;
    const int ny = c.ny;
    ReliefBuildOptions opts;
    opts.nx = nx;
    opts.ny = ny;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);
    REQUIRE(g.n_domains() == 5);

    const HydroGrid water = waterFromHeight(c.h);
    HydroGrid slope(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    HydroGrid temp(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    HydroGrid precip(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t su = static_cast<std::size_t>(j);
            const std::size_t sv = static_cast<std::size_t>(i);
            slope[su][sv] = static_cast<double>(i + j);
            temp[su][sv] = 100.0 - 3.0 * static_cast<double>(j) - 0.1 * static_cast<double>(i);
            precip[su][sv] = 10.0 + static_cast<double>(i) * 0.5;
        }
    }

    AggregationInputs in;
    in.height_m = climate::Raster::fromRows(c.h);
    in.water_mask = climate::Raster::fromRows(water);
    in.slope = climate::Raster::fromRows(slope);
    in.temperature = climate::Raster::fromRows(temp);
    in.precipitation = climate::Raster::fromRows(precip);

    const DomainSampleMap res = sampleInputsToDomains(g, in);
    REQUIRE(res.size() == 5);

    struct Expected {
        double hmean, hmin, hmax, slope, temp, precip, aws;
        int count;
    };
    const Expected exp[5] = {
        {-3060.5923859811546, -3120.0, -3000.0, 10.999999999999998, 77.15, 11.75, 3.141592653589793, 128},
        {-215.1959115820832, -230.0, -200.0, 16.5, 76.60000000000001, 14.499999999999998,
         1.1780972450961724, 48},
        {467.5919143702368, 100.0, 835.0, 21.45007567275657, 76.07790539511974, 16.970367657480946,
         2.695641457898401, 109},
        {1200.2954924490248, 25.0, 1605.0, 28.36439460524757, 75.41356053947524, 20.432197302623784,
         2.7488935718910694, 112},
        {2604.5744278736806, 1620.0, 3490.0, 35.41499845533601, 74.73455766528976,
         23.961991901947897, 2.8021456858837377, 115},
    };
    for (int k = 0; k < 5; ++k) {
        const DomainSample& s = res.at(k);
        CHECK(s.cell_count == exp[k].count);
        CHECK(s.unassigned_raster_cells == 0);
        CHECK(s.diagnostics.empty());
        REQUIRE(s.height_mean.has_value());
        REQUIRE(s.height_min.has_value());
        REQUIRE(s.height_max.has_value());
        REQUIRE(s.slope_mean.has_value());
        REQUIRE(s.temperature_mean.has_value());
        REQUIRE(s.precipitation_mean.has_value());
        REQUIRE(s.precip_mean.has_value());
        CHECK(approx(*s.height_mean, exp[k].hmean, 1e-1));
        CHECK(approx(*s.height_min, exp[k].hmin, 1e-1));
        CHECK(approx(*s.height_max, exp[k].hmax, 1e-1));
        CHECK(approx(*s.slope_mean, exp[k].slope, 1e-1));
        CHECK(approx(*s.temperature_mean, exp[k].temp, 1e-1));
        CHECK(approx(*s.precipitation_mean, exp[k].precip, 1e-1));
        CHECK(approx(*s.precip_mean, exp[k].precip, 1e-1));
        CHECK(approx(s.area_weight_sum, exp[k].aws, 1e-1));
        REQUIRE(s.water_fraction.has_value());
        REQUIRE(s.is_water.has_value());
        if (k <= 1) {
            CHECK(approx(*s.water_fraction, 1.0));
            CHECK(*s.is_water == true);
        } else {
            CHECK(approx(*s.water_fraction, 0.0));
            CHECK(*s.is_water == false);
        }
    }

    const DomainConservationReport rep = domainConservationReport(res, c.h);
    CHECK(rep.n_domains == 5);
    CHECK(approx(rep.domain_mean, 158.33413679930524, 1e-1));
    CHECK(approx(rep.raster_mean, 158.33413679930533, 1e-1));
    CHECK(rep.abs_diff < 1e-1);
    CHECK(rep.rel_diff < 1e-1);
}

TEST_CASE("aggregation: centroid sampling golden (simple42 and synthetic full)") {
    {
        const GridCase c = simple42();
        ReliefBuildOptions opts;
        opts.nx = 4;
        opts.ny = 2;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        const HydroGrid water = waterFromHeight(c.h);

        SampleOptions so;
        so.method = "centroid";
        const DomainSampleMap res = sampleInputsToDomains(g, c.h, water, so);
        REQUIRE(res.size() == 2);
        {
            const DomainSample& s = res.at(0);
            CHECK(s.method == "centroid");
            CHECK(s.cell_count == 0);
            CHECK(approx(s.area_weight_sum, 0.0));
            CHECK(s.unassigned_raster_cells == 0);
            CHECK(s.diagnostics.empty());
            REQUIRE(s.height_mean.has_value());
            REQUIRE(s.height_min.has_value());
            REQUIRE(s.height_max.has_value());
            CHECK(approx(*s.height_mean, -100.0));
            CHECK(approx(*s.height_min, -100.0));
            CHECK(approx(*s.height_max, -100.0));
            REQUIRE(s.water_fraction.has_value());
            CHECK(approx(*s.water_fraction, 1.0));
            REQUIRE(s.is_water.has_value());
            CHECK(*s.is_water == true);
        }
        {
            const DomainSample& s = res.at(1);
            CHECK(s.method == "centroid");
            CHECK(s.cell_count == 0);
            REQUIRE(s.height_mean.has_value());
            CHECK(approx(*s.height_mean, 100.0));
            REQUIRE(s.water_fraction.has_value());
            CHECK(approx(*s.water_fraction, 0.0));
            REQUIRE(s.is_water.has_value());
            CHECK(*s.is_water == false);
        }
        // Centroid path differs from area path at least in cell_count.
        const DomainSampleMap res_area = sampleInputsToDomains(g, c.h, water);
        CHECK(res_area.at(0).cell_count > 0);
        CHECK(res_area.at(0).method == "area_weighted");

        // Wrapper forces method.
        const DomainSampleMap res_wrap = centroid_sample_to_domains(g, c.h, water);
        CHECK(res_wrap.at(0).method == "centroid");
        CHECK(approx(*res_wrap.at(0).height_mean, -100.0));
        const DomainSampleMap res_force = centroidSampleToDomains(g, c.h, water);
        CHECK(res_force.at(1).method == "centroid");
    }
    {
        const GridCase c = synthetic16x32();
        const int nx = c.nx;
        const int ny = c.ny;
        ReliefBuildOptions opts;
        opts.nx = nx;
        opts.ny = ny;
        const DomainGraph g = buildReliefDomainGraph(c.h, opts);
        REQUIRE(g.n_domains() == 5);
        const HydroGrid water = waterFromHeight(c.h);
        HydroGrid slope(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
        HydroGrid temp(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
        HydroGrid precip(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
        HydroGrid landform(static_cast<std::size_t>(ny), std::vector<double>(static_cast<std::size_t>(nx), 0.0));
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                const std::size_t su = static_cast<std::size_t>(j);
                const std::size_t sv = static_cast<std::size_t>(i);
                slope[su][sv] = static_cast<double>(i + j);
                temp[su][sv] = 100.0 - 3.0 * static_cast<double>(j) - 0.1 * static_cast<double>(i);
                precip[su][sv] = 10.0 + static_cast<double>(i) * 0.5;
                landform[su][sv] = static_cast<double>((i * 3 + j) % 7);
            }
        }
        AggregationInputs in;
        in.height_m = climate::Raster::fromRows(c.h);
        in.water_mask = climate::Raster::fromRows(water);
        in.slope = climate::Raster::fromRows(slope);
        in.temperature = climate::Raster::fromRows(temp);
        in.precipitation = climate::Raster::fromRows(precip);
        in.landform_class = climate::Raster::fromRows(landform);
        SampleOptions so;
        so.method = "centroid";
        const DomainSampleMap res = sampleInputsToDomains(g, in, so);
        REQUIRE(res.size() == 5);

        struct Expected {
            double hmean, slope, temp, precip;
            int landform;
        };
        const Expected exp[5] = {
            {-3075.0, 11.0, 77.15, 11.75, 3},
            {-205.0, 16.5, 76.60000000000001, 14.499999999999998, 0},
            {469.0653701427786, 21.447520258893306, 76.08177851546532, 16.969713671059527, 1},
            {1152.7998658638248, 28.3644115674468, 75.41355884325532, 20.4322057837234, 0},
            {2927.6216561495994, 35.41753130857117, 74.73096709312301, 23.962682934282157, 0},
        };
        for (int k = 0; k < 5; ++k) {
            const DomainSample& s = res.at(k);
            CHECK(s.method == "centroid");
            CHECK(s.cell_count == 0);
            CHECK(approx(s.area_weight_sum, 0.0));
            CHECK(s.unassigned_raster_cells == 0);
            CHECK(s.diagnostics.empty());
            REQUIRE(s.height_mean.has_value());
            REQUIRE(s.height_min.has_value());
            REQUIRE(s.height_max.has_value());
            REQUIRE(s.slope_mean.has_value());
            REQUIRE(s.temperature_mean.has_value());
            REQUIRE(s.precipitation_mean.has_value());
            REQUIRE(s.precip_mean.has_value());
            REQUIRE(s.water_fraction.has_value());
            REQUIRE(s.is_water.has_value());
            REQUIRE(s.landform_class.has_value());
            CHECK(approx(*s.height_mean, exp[k].hmean, 1e-1));
            CHECK(approx(*s.height_min, exp[k].hmean, 1e-1));
            CHECK(approx(*s.height_max, exp[k].hmean, 1e-1));
            CHECK(approx(*s.slope_mean, exp[k].slope, 1e-1));
            CHECK(approx(*s.temperature_mean, exp[k].temp, 1e-1));
            CHECK(approx(*s.precipitation_mean, exp[k].precip, 1e-1));
            CHECK(approx(*s.precip_mean, exp[k].precip, 1e-1));
            {
                // Exact-boundary centroids may tie between adjacent cells.
                const auto ll = aggregation_detail::domainXyzToLonLat(
                    g.domains[static_cast<std::size_t>(k)]);
                const std::vector<int> allowed =
                    nearestLandformCandidates(landform, ny, nx, ll.second, ll.first);
                CHECK(std::find(allowed.begin(), allowed.end(), *s.landform_class) !=
                      allowed.end());
                if (allowed.size() == 1) CHECK(*s.landform_class == exp[k].landform);
            }
            const bool expect_water = k <= 1;
            CHECK(approx(*s.water_fraction, expect_water ? 1.0 : 0.0));
            CHECK(*s.is_water == expect_water);
        }
        const DomainConservationReport rep = domainConservationReport(res, c.h);
        CHECK(rep.n_domains == 5);
        CHECK(std::isnan(rep.domain_mean));
        CHECK(approx(rep.raster_mean, 158.33413679930533, 1e-1));
        CHECK(std::isnan(rep.abs_diff));
        CHECK(std::isnan(rep.rel_diff));
    }
}

TEST_CASE("aggregation: unassigned cells, nearest fallback and strict mode") {
    PolygonPiece box;
    Ring ring;
    ring.push_back(LonLat{-10.0, -10.0});
    ring.push_back(LonLat{10.0, -10.0});
    ring.push_back(LonLat{10.0, 10.0});
    ring.push_back(LonLat{-10.0, 10.0});
    ring.push_back(LonLat{-10.0, -10.0});
    box.push_back(ring);
    Domain d0;
    d0.id = 0;
    d0.centroid_lon = 0.0;
    d0.centroid_lat = 0.0;
    d0.area_m2 = 1.0;
    d0.polygon = {box};
    d0.neighbors = {};
    d0.representative_xyz = climate::Vec3{1.0, 0.0, 0.0};
    DomainGraph g;
    g.radius_m = 1.0;
    g.domains = {d0};
    g.edges = {};

    const HydroGrid height = {{1.0, 2.0}, {3.0, 4.0}};
    const HydroGrid water = {{0.0, 0.0}, {0.0, 0.0}};

    const DomainSampleMap res = sampleInputsToDomains(g, height, water);
    REQUIRE(res.size() == 1);
    const DomainSample& info = res.at(0);
    CHECK(info.unassigned_raster_cells == 4);
    CHECK(info.cell_count == 0);
    CHECK_FALSE(info.height_mean.has_value());
    REQUIRE(info.diagnostics.size() == 2);
    CHECK(info.diagnostics[0] == "no_raster_cells");
    CHECK(info.diagnostics[1] == "unassigned_raster_cells=4");

    SampleOptions fb;
    fb.fallback = "nearest";
    const DomainSampleMap res2 = sampleInputsToDomains(g, height, water, fb);
    REQUIRE(res2.size() == 1);
    const DomainSample& info2 = res2.at(0);
    CHECK(info2.unassigned_raster_cells == 4);
    CHECK(info2.cell_count == 4);
    REQUIRE(info2.height_mean.has_value());
    CHECK(approx(*info2.height_mean, 2.5));
    CHECK(info2.diagnostics.size() == 2);
    CHECK(info2.diagnostics[0] == "unassigned_raster_cells=4");
    CHECK(info2.diagnostics[1] == "fallback=nearest");

    // Strict mode: a domain with no raster cells raises.
    PolygonPiece tiny;
    Ring tiny_ring;
    tiny_ring.push_back(LonLat{-179.0, -89.0});
    tiny_ring.push_back(LonLat{-178.0, -89.0});
    tiny_ring.push_back(LonLat{-178.0, -88.0});
    tiny_ring.push_back(LonLat{-179.0, -88.0});
    tiny_ring.push_back(LonLat{-179.0, -89.0});
    tiny.push_back(tiny_ring);
    Domain d1;
    d1.id = 0;
    d1.centroid_lon = -178.5;
    d1.centroid_lat = -88.5;
    d1.area_m2 = 1.0;
    d1.polygon = {tiny};
    d1.representative_xyz = climate::Vec3{1.0, 0.0, 0.0};
    DomainGraph g2;
    g2.radius_m = 1.0;
    g2.domains = {d1};
    g2.edges = {};
    SampleOptions strict_opts;
    strict_opts.strict = true;
    const std::string msg =
        catchMessage([&] { sampleInputsToDomains(g2, height, water, strict_opts); });
    CHECK(containsStr(msg, "no raster cells assigned"));
    CHECK(containsStr(msg, "empty domain"));

    // Non-strict variant keeps the entry with diagnostic.
    const DomainSampleMap res3 = sampleInputsToDomains(g2, height, water);
    REQUIRE(res3.size() == 1);
    CHECK(res3.at(0).diagnostics[0] == "no_raster_cells");
    CHECK(res3.at(0).unassigned_raster_cells == 4);
}

TEST_CASE("aggregation: aliases, map inputs, method normalization and conservation aliases") {
    const GridCase c = simple42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);
    const HydroGrid water = waterFromHeight(c.h);

    const DomainSampleMap base = sampleInputsToDomains(g, c.h, water);
    REQUIRE(base.size() == 2);

    // Python aliases for aggregation entry points.
    CHECK(aggregate_rasters_to_domains(g, c.h, water).size() == 2);
    CHECK(aggregate_to_domains(g, c.h, water).size() == 2);
    CHECK(sample_inputs_to_domain_graph(g, c.h, water).size() == 2);
    CHECK(aggregate_domain_inputs(g, c.h, water).size() == 2);
    CHECK(build_domain_attributes(g, c.h, water).size() == 2);
    CHECK(sample_inputs_to_domains(g, c.h, water).size() == 2);

    // camelCase wrappers with Raster inputs.
    const climate::Raster h_r = climate::Raster::fromRows(c.h);
    const climate::Raster w_r = climate::Raster::fromRows(water);
    CHECK(sampleInputsToDomains(g, h_r, w_r).size() == 2);
    CHECK(aggregateToDomains(g, makeInputs(h_r, w_r)).size() == 2);
    CHECK(buildDomainAttributes(g, makeInputs(h_r, w_r)).size() == 2);
    CHECK(sampleInputsToDomainGraph(g, makeInputs(h_r, w_r)).size() == 2);
    CHECK(aggregateDomainInputs(g, makeInputs(h_r, w_r)).size() == 2);
    CHECK(aggregateRastersToDomains(g, makeInputs(h_r, w_r)).size() == 2);

    // Method aliases; wrapper overrides.
    SampleOptions mo;
    mo.method = "Area Weighted";
    CHECK(sampleInputsToDomains(g, c.h, water, mo).at(0).method == "area_weighted");
    mo.method = "centroid";
    CHECK(sampleInputsToDomains(g, c.h, water, mo).at(0).method == "centroid");
    mo.method = "point";
    CHECK(sampleInputsToDomains(g, c.h, water, mo).at(0).method == "centroid");
    mo.method = "fast";
    CHECK(sampleInputsToDomains(g, c.h, water, mo).at(0).method == "centroid");
    CHECK(normalizeMethod("  AREA-WEIGHTED ") == "area_weighted");
    CHECK(normalizeMethod("sampling") == "area_weighted");
    CHECK(normalizeMethod("centroids") == "centroid");
    CHECK(_normalize_method("bilinear") == "centroid");
    CHECK(normalizeMethod("weighted") == "area_weighted");
    const std::string bad_method = catchMessage([&] { normalizeMethod("bogus"); });
    CHECK(containsStr(bad_method, "unknown aggregation method"));
    const std::string bad_method2 =
        catchMessage([&] { sampleInputsToDomains(g, c.h, water, [&] {
            SampleOptions o;
            o.method = "nonsense";
            return o;
        }()); });
    CHECK(containsStr(bad_method2, "unknown aggregation method"));

    // areaWeighted wrapper overrides a centroid option.
    SampleOptions force_centroid;
    force_centroid.method = "centroid";
    CHECK(area_weighted_sample_to_domains(g, c.h, water, force_centroid).at(0).method ==
          "area_weighted");
    SampleOptions force_area;
    force_area.method = "area_weighted";
    CHECK(centroid_sample_to_domains(g, c.h, water, force_area).at(0).method == "centroid");
    CHECK(centroidSampleToDomains(g, h_r, w_r).at(0).method == "centroid");
    CHECK(areaWeightedSampleToDomains(g, h_r, w_r).at(0).method == "area_weighted");

    // Map-based inputs with Python field aliases.
    const std::map<std::string, std::vector<std::vector<double>>> fields = {
        {"elevation", c.h}, {"is_water", water}};
    const DomainSampleMap via_map = sampleInputsToDomains(g, fields);
    REQUIRE(via_map.size() == 2);
    REQUIRE(via_map.at(0).height_mean.has_value());
    REQUIRE(via_map.at(0).water_fraction.has_value());
    CHECK(approx(*via_map.at(0).height_mean, -100.0));
    CHECK(approx(*via_map.at(0).water_fraction, 1.0));
    const std::map<std::string, climate::Raster> rfields = {{"height_m", h_r},
                                                            {"water_mask", w_r}};
    CHECK(sampleInputsToDomains(g, rfields).size() == 2);
    CHECK(sample_inputs_to_domains(g, fields).size() == 2);
    CHECK(sample_inputs_to_domains(g, rfields).size() == 2);
    CHECK(collect_inputs(fields).height_m.has_value());
    CHECK(collectInputs(fields).water_mask.has_value());
    CHECK(FIELD_ALIASES.at("elevation") == "height_m");

    // Unknown field key raises.
    const std::string unknown =
        catchMessage([&] { collectInputs(std::map<std::string, std::vector<std::vector<double>>>{
                               {"height_m", c.h}, {"bogus", water}}); });
    CHECK(containsStr(unknown, "unknown raster field"));

    // Conservation aliases.
    const DomainConservationReport rep = conservationReport(base, c.h);
    const DomainConservationReport rep2 = conservation_report_domains(base, c.h);
    const DomainConservationReport rep3 = conservation_report_domains(base, h_r);
    CHECK(approx(rep.domain_mean, rep2.domain_mean));
    CHECK(approx(rep.raster_mean, rep3.raster_mean));
    CHECK(rep.n_domains == 2);
    // Conservation holds when a constant field is sampled exactly.
    CHECK(rep.rel_diff < 1e-1);
}

TEST_CASE("aggregation: validation errors, no mutation and determinism") {
    const GridCase c = simple42();
    ReliefBuildOptions opts;
    opts.nx = 4;
    opts.ny = 2;
    const DomainGraph g = buildReliefDomainGraph(c.h, opts);
    const HydroGrid water = waterFromHeight(c.h);

    // NaN raises with a finite-related message.
    HydroGrid nan_h = c.h;
    nan_h[1][1] = std::numeric_limits<double>::quiet_NaN();
    const std::string msg_nan =
        catchMessage([&] { sampleInputsToDomains(g, nan_h, water); });
    CHECK(containsStr(msg_nan, "finite"));

    // Non-binary water mask.
    HydroGrid bad_w = water;
    bad_w[0][0] = 2.0;
    const std::string msg_wm = catchMessage([&] { sampleInputsToDomains(g, c.h, bad_w); });
    CHECK(containsStr(msg_wm, "mask must contain only 0/1"));

    // Non-integer landform class.
    {
        HydroGrid bad_lf = {{2.0, 2.0, 2.0, 2.0}, {2.0, 2.0, 2.0, 2.5}};
        AggregationInputs in;
        in.height_m = climate::Raster::fromRows(c.h);
        in.landform_class = climate::Raster::fromRows(bad_lf);
        const std::string msg_lf = catchMessage([&] { sampleInputsToDomains(g, in); });
        CHECK(containsStr(msg_lf, "landform_class must be integer-valued"));
    }
    // Shape mismatch.
    {
        HydroGrid short_w = {{0.0, 1.0, 0.0}, {0.0, 1.0, 0.0}};
        const std::string msg_shape =
            catchMessage([&] { sampleInputsToDomains(g, c.h, short_w); });
        CHECK(containsStr(msg_shape, "shape"));
    }
    // ny < 2 / nx < 2.
    {
        HydroGrid thin = {{1.0, 2.0, 3.0}};
        HydroGrid thin_w = {{0.0, 0.0, 0.0}};
        const std::string msg_grid =
            catchMessage([&] { sampleInputsToDomains(g, thin, thin_w); });
        CHECK(containsStr(msg_grid, "ny>=2"));
    }
    // No raster inputs.
    {
        AggregationInputs empty;
        const std::string msg_none = catchMessage([&] { sampleInputsToDomains(g, empty); });
        CHECK(containsStr(msg_none, "no raster inputs provided"));
    }
    // Empty graph.
    {
        DomainGraph empty_graph;
        empty_graph.radius_m = 1.0;
        const std::string msg_graph =
            catchMessage([&] { sampleInputsToDomains(empty_graph, c.h, water); });
        CHECK(containsStr(msg_graph, "no domains"));
    }

    // No mutation of graph when radius_m option is passed.
    {
        const double before_radius = g.radius_m;
        const std::map<std::string, std::string> before_params = g.params;
        const int before_domains = g.n_domains();
        SampleOptions so;
        so.radius_m = 999.0;
        const DomainSampleMap res = sampleInputsToDomains(g, c.h, water, so);
        CHECK(res.size() == 2);
        CHECK(g.radius_m == before_radius);
        CHECK(g.params == before_params);
        CHECK(g.n_domains() == before_domains);
    }

    // Determinism: two runs produce identical values.
    {
        sampleInputsToDomains(g, c.h, water); // warm up
        const DomainSampleMap r1 = sampleInputsToDomains(g, c.h, water);
        const DomainSampleMap r2 = sampleInputsToDomains(g, c.h, water);
        REQUIRE(r1.size() == r2.size());
        for (const auto& kv : r1) {
            const DomainSample& a = kv.second;
            const DomainSample& b = r2.at(kv.first);
            CHECK(a.height_mean == b.height_mean);
            CHECK(a.height_min == b.height_min);
            CHECK(a.height_max == b.height_max);
            CHECK(a.water_fraction == b.water_fraction);
            CHECK(a.is_water == b.is_water);
            CHECK(a.cell_count == b.cell_count);
            CHECK(a.area_weight_sum == b.area_weight_sum);
            CHECK(a.method == b.method);
            CHECK(a.diagnostics == b.diagnostics);
            CHECK(a.unassigned_raster_cells == b.unassigned_raster_cells);
        }
    }
}

} // namespace