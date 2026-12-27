#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// [G] Golden tests for hydro.hpp ported from
// tools/planet-gen/planetgen/hydro.py (Python reference) and tests/test_hydro.py.
// Goldens collected with W:\Python\Python311 (numpy 2.4.6),
// PYTHONPATH=.../tools/planet-gen.

#include "riftfall/sgm/gen/hydro.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace riftfall::sgm::gen;

namespace {

constexpr double kTol = 1e-9;

bool nearEq(double a, double b, double eps = kTol) {
    return std::fabs(a - b) <= eps;
}

Grid makeGrid(int nx, int ny, double v) {
    return Grid(static_cast<std::size_t>(ny),
                std::vector<double>(static_cast<std::size_t>(nx), v));
}

void checkGridNear(const Grid& got, const Grid& want, double eps = kTol) {
    REQUIRE(got.size() == want.size());
    for (std::size_t j = 0; j < want.size(); ++j) {
        REQUIRE(got[j].size() == want[j].size());
        for (std::size_t i = 0; i < want[j].size(); ++i) {
            INFO("cell (" << i << "," << j << ")");
            CHECK(nearEq(got[j][i], want[j][i], eps));
        }
    }
}

void checkIntGrid(const IntGrid& got, const IntGrid& want) {
    REQUIRE(got.size() == want.size());
    for (std::size_t j = 0; j < want.size(); ++j) {
        REQUIRE(got[j].size() == want[j].size());
        for (std::size_t i = 0; i < want[j].size(); ++i) {
            INFO("cell (" << i << "," << j << ")");
            CHECK(got[j][i] == want[j][i]);
        }
    }
}

void checkMask(const Mask& got, const Mask& want) {
    REQUIRE(got.size() == want.size());
    for (std::size_t j = 0; j < want.size(); ++j) {
        REQUIRE(got[j].size() == want[j].size());
        for (std::size_t i = 0; i < want[j].size(); ++i) {
            INFO("cell (" << i << "," << j << ")");
            CHECK(static_cast<bool>(got[j][i]) == static_cast<bool>(want[j][i]));
        }
    }
}

Mask maskFromCells(int nx, int ny, const std::vector<Cell>& cells) {
    Mask m = Mask(static_cast<std::size_t>(ny),
                  std::vector<bool>(static_cast<std::size_t>(nx), false));
    for (const Cell& c : cells) {
        m[static_cast<std::size_t>(c.second)][static_cast<std::size_t>(c.first)] = true;
    }
    return m;
}

// test_hydro.py cos_lat variant: 90 - 180*j/(ny-1) (degenerate for ny == 1).
std::vector<double> cosLatTest(int ny) {
    std::vector<double> out(static_cast<std::size_t>(ny), 0.0);
    for (int j = 0; j < ny; ++j) {
        const double deg = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny - 1);
        out[static_cast<std::size_t>(j)] =
            std::max(std::cos(deg * std::numbers::pi / 180.0), 1e-6);
    }
    return out;
}

// cli.py build_water_svg cos_lat variant: 90 - 180*j/ny.
std::vector<double> cosLatCli(int ny) {
    std::vector<double> out(static_cast<std::size_t>(ny), 0.0);
    for (int j = 0; j < ny; ++j) {
        const double deg = 90.0 - 180.0 * static_cast<double>(j) / static_cast<double>(ny);
        out[static_cast<std::size_t>(j)] =
            std::max(std::cos(deg * std::numbers::pi / 180.0), 1e-6);
    }
    return out;
}

Grid bowlField() {
    Grid field = makeGrid(5, 5, 100.0);
    field[2][2] = -100.0;
    field[1][2] = 40.0;
    for (int i = 0; i < 5; ++i) field[0][static_cast<std::size_t>(i)] = -10.0;
    return field;
}

Grid field4() {
    return Grid{
        {-50.0, -50.0, -50.0, -50.0, -50.0, -50.0, -50.0, -50.0},
        {439.0, 400.0, 376.0, 352.0, 313.0, 289.0, 250.0, 226.0},
        {363.0, 339.0, 300.0, 50.0, 252.0, 213.0, 189.0, 150.0},
        {302.0, 263.0, 239.0, 200.0, 176.0, 152.0, 113.0, 89.0},
        {226.0, 202.0, 163.0, 139.0, 100.0, 76.0, 120.0, 13.0},
        {150.0, 126.0, 102.0, 63.0, 39.0, 0.0, -24.0, -48.0},
    };
}

Grid field8() {
    Grid f = makeGrid(7, 5, 0.0);
    for (int j = 0; j < 5; ++j) {
        for (int i = 0; i < 7; ++i) {
            const int d = std::min(i, 7 - i);
            f[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
                10.0 + 20.0 * static_cast<double>(5 - 1 - j) + 12.0 * static_cast<double>(d);
        }
    }
    f[4][0] = -10.0;
    return f;
}

} // namespace

TEST_CASE("hydro neighbours order and wraparound") {
    // Python _neighbours: (i-1)%nx, (i+1)%nx, j-1 if j>0, j+1 if j<ny-1.
    const auto n00 = neighbours(0, 0, 5, 5);
    REQUIRE(n00.size() == 3u);
    CHECK(n00[0] == Cell(4, 0));
    CHECK(n00[1] == Cell(1, 0));
    CHECK(n00[2] == Cell(0, 1));

    const auto n22 = neighbours(2, 2, 5, 5);
    REQUIRE(n22.size() == 4u);
    CHECK(n22[0] == Cell(1, 2));
    CHECK(n22[1] == Cell(3, 2));
    CHECK(n22[2] == Cell(2, 1));
    CHECK(n22[3] == Cell(2, 3));

    const auto n40 = neighbours(4, 0, 5, 3);
    REQUIRE(n40.size() == 3u);
    CHECK(n40[0] == Cell(3, 0));
    CHECK(n40[1] == Cell(0, 0));
    CHECK(n40[2] == Cell(4, 1));

    const auto n24 = neighbours(2, 4, 5, 5);
    REQUIRE(n24.size() == 3u);
    CHECK(n24[0] == Cell(1, 4));
    CHECK(n24[1] == Cell(3, 4));
    CHECK(n24[2] == Cell(2, 3));

    // nx == 1 duplicates the wrapped column, like Python.
    const auto n1 = _neighbours(0, 0, 1, 3);
    REQUIRE(n1.size() == 3u);
    CHECK(n1[0] == Cell(0, 0));
    CHECK(n1[1] == Cell(0, 0));
    CHECK(n1[2] == Cell(0, 1));
}

TEST_CASE("hydro ocean_mask bowl, tie, sea level, flat") {
    const Grid field = bowlField();

    // Bowl: only row 0 (field = -10) is below sea level.
    const Mask mask = ocean_mask(field, 5, 5);
    const Mask want = maskFromCells(5, 5, {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}});
    checkMask(mask, want);
    CHECK(mask[0][0]);
    CHECK(!mask[2][2]);

    // sea_level = 5: still only row 0.
    checkMask(ocean_mask(field, 5, 5, 5.0), want);

    // Two equal components: first in scan order (j then i) wins.
    Grid tie = makeGrid(6, 4, 100.0);
    tie[1][1] = -5.0;
    tie[2][1] = -6.0;
    tie[2][4] = -7.0;
    tie[1][4] = -8.0;
    const Mask tieMask = ocean_mask(tie, 6, 4);
    checkMask(tieMask, maskFromCells(6, 4, {{1, 1}, {1, 2}}));

    // Flat zero field: all cells below/equal sea_level (<= 0) -> single component.
    const Grid flat = makeGrid(5, 5, 0.0);
    const Mask flatMask = ocean_mask(flat, 5, 5);
    for (int j = 0; j < 5; ++j) {
        for (int i = 0; i < 5; ++i) {
            CHECK(flatMask[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)]);
        }
    }

    // Steep: row 0 (height 0.0 <= sea_level) only.
    const Grid steep = Grid{
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {200.0, 200.0, 200.0, 200.0, 200.0},
        {300.0, 300.0, 300.0, 300.0, 300.0},
        {400.0, 400.0, 400.0, 400.0, 400.0},
    };
    checkMask(ocean_mask(steep, 5, 5), want);
}

TEST_CASE("hydro priority_flood bowl and synthetic grids") {
    const Grid field = bowlField();
    const Grid fill = priority_flood(field, 5, 5);

    // fill >= field everywhere.
    bool all_ge = true;
    for (std::size_t j = 0; j < 5u; ++j) {
        for (std::size_t i = 0; i < 5u; ++i) {
            if (!(fill[j][i] >= field[j][i] - 1e-9)) all_ge = false;
        }
    }
    CHECK(all_ge);

    // fill of the pit is the spill level 40; ocean row sits at sea_level 0.
    CHECK(nearEq(fill[2][2], 40.0, 1e-6));
    CHECK(nearEq(fill[0][0], 0.0, 1e-6));

    const Grid fillWant = {
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 40.0, 100.0, 100.0},
        {100.0, 100.0, 40.0, 100.0, 100.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
    };
    checkGridNear(fill, fillWant);

    // Steep grid: no depressions, fill == field.
    const Grid steep = Grid{
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {200.0, 200.0, 200.0, 200.0, 200.0},
        {300.0, 300.0, 300.0, 300.0, 300.0},
        {400.0, 400.0, 400.0, 400.0, 400.0},
    };
    const Grid steepFill = priority_flood(steep, 5, 5);
    checkGridNear(steepFill, steep);

    // Flat grid: all zeros.
    const Grid flat = makeGrid(5, 5, 0.0);
    const Grid flatFill = priority_flood(flat, 5, 5);
    checkGridNear(flatFill, flat);
}

TEST_CASE("hydro priority_flood explicit seeds and sea level") {
    const Grid field = bowlField();
    Mask seeds = Mask(5, std::vector<bool>(5, false));
    seeds[0][0] = true;
    seeds[4][4] = true;
    const Grid fillSeeded = priority_flood(field, 5, 5, 0.0, &seeds);
    const Grid want = {
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 40.0, 100.0, 100.0},
        {100.0, 100.0, 40.0, 100.0, 100.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {100.0, 100.0, 100.0, 100.0, 0.0},
    };
    checkGridNear(fillSeeded, want);
    // South-east seed sits at sea_level 0; its neighbours 100.
    CHECK(nearEq(fillSeeded[4][4], 0.0));

    // sea_level = 5: ocean row still seeded at 5 -> fill row 0 == 5.
    const Grid fillSl = priority_flood(field, 5, 5, 5.0);
    CHECK(nearEq(fillSl[0][0], 5.0));
    CHECK(nearEq(fillSl[1][2], 40.0));
    CHECK(nearEq(fillSl[2][2], 40.0));
}

TEST_CASE("hydro find_lakes bowl (test_hydro.py port)") {
    const Grid field = bowlField();
    const Grid fill = priority_flood(field, 5, 5);

    const std::vector<Lake> lakes = find_lakes(field, fill, 5, 5);
    REQUIRE(lakes.size() == 1u);
    CHECK(nearEq(lakes[0].level, 40.0, 1e-6));
    const double natural = lakes[0].level;

    // depth_max_m caps the level at bottom + depth_max_m.
    const std::vector<Lake> capped = find_lakes(field, fill, 5, 5, 0.0, std::nullopt, 20.0);
    REQUIRE(capped.size() == 1u);
    CHECK(nearEq(capped[0].level, capped[0].bottom + 20.0, 1e-6));

    // depth_min_m filters by natural depth.
    const double depth = lakes[0].level - lakes[0].bottom;
    CHECK(nearEq(depth, 140.0));
    const std::vector<Lake> deepOnly =
        find_lakes(field, fill, 5, 5, 0.0, depth + 1.0, std::nullopt);
    CHECK(deepOnly.empty());
    const std::vector<Lake> keep =
        find_lakes(field, fill, 5, 5, 0.0, depth - 1.0, std::nullopt);
    CHECK(keep.size() == 1u);
    const std::vector<Lake> unlimited =
        find_lakes(field, fill, 5, 5, 0.0, std::nullopt, std::nullopt);
    REQUIRE(unlimited.size() == 1u);
    CHECK(nearEq(unlimited[0].level, natural, 1e-9));

    // Bowl lake: single cell (2,2), bottom -100, spill 40.
    CHECK(lakes[0].spill == 40.0);
    CHECK(lakes[0].bottom == -100.0);
    CHECK(lakes[0].area_cells == 1);
    CHECK(lakes[0].area() == 1);
    REQUIRE(lakes[0].cells.size() == 1u);
    CHECK(lakes[0].cells[0] == Cell(2, 2));
    CHECK(nearEq(lakes[0].center.first, 2.0));
    CHECK(nearEq(lakes[0].center.second, 2.0));
    CHECK(lakes[0].toJson() ==
          "{\"level\":40.0,\"spill\":40.0,\"bottom\":-100.0,\"depth\":140.0,"
          "\"cells\":[[2,2]],\"area_cells\":1,\"center\":[2.0,2.0]}");

    // Capped lake json: level -80.
    CHECK(capped[0].toJson() ==
          "{\"level\":-80.0,\"spill\":40.0,\"bottom\":-100.0,\"depth\":20.0,"
          "\"cells\":[[2,2]],\"area_cells\":1,\"center\":[2.0,2.0]}");

    // No lakes on steep and flat synthetic grids.
    const Grid steep = Grid{
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {200.0, 200.0, 200.0, 200.0, 200.0},
        {300.0, 300.0, 300.0, 300.0, 300.0},
        {400.0, 400.0, 400.0, 400.0, 400.0},
    };
    CHECK(find_lakes(steep, priority_flood(steep, 5, 5), 5, 5).empty());
    const Grid flat = makeGrid(5, 5, 0.0);
    CHECK(find_lakes(flat, priority_flood(flat, 5, 5), 5, 5).empty());
}

TEST_CASE("hydro find_lakes field4 golden") {
    const Grid field = field4();
    const Grid fill = priority_flood(field, 8, 6);

    const Grid fillWant = {
        {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0},
        {439.0, 400.0, 376.0, 352.0, 313.0, 289.0, 250.0, 226.0},
        {363.0, 339.0, 300.0, 226.0, 252.0, 226.0, 226.0, 226.0},
        {302.0, 263.0, 239.0, 226.0, 226.0, 226.0, 226.0, 226.0},
        {226.0, 226.0, 226.0, 226.0, 226.0, 226.0, 226.0, 226.0},
        {226.0, 226.0, 226.0, 226.0, 226.0, 226.0, 226.0, 226.0},
    };
    checkGridNear(fill, fillWant);

    const Mask ocean = ocean_mask(field, 8, 6);
    checkMask(ocean, maskFromCells(8, 6,
                                   {{0, 0}, {1, 0}, {2, 0}, {3, 0},
                                    {4, 0}, {5, 0}, {6, 0}, {7, 0}}));

    const std::vector<Lake> lakes = find_lakes(field, fill, 8, 6);
    REQUIRE(lakes.size() == 1u);
    CHECK(nearEq(lakes[0].level, 226.0));
    CHECK(nearEq(lakes[0].spill, 226.0));
    CHECK(nearEq(lakes[0].bottom, -48.0));
    CHECK(nearEq(lakes[0].depth, 274.0));
    CHECK(lakes[0].area_cells == 24);
    CHECK(nearEq(lakes[0].center.first, 4.25));
    CHECK(nearEq(lakes[0].center.second, 3.7916666666666665));
    const std::vector<Cell> wantCells = {
        {3, 2}, {3, 3}, {3, 4}, {3, 5}, {4, 5}, {5, 5}, {5, 4}, {5, 3},
        {5, 2}, {6, 2}, {7, 2}, {7, 3}, {7, 4}, {7, 5}, {0, 5}, {1, 5},
        {1, 4}, {6, 3}, {6, 4}, {6, 5}, {2, 5}, {4, 4}, {2, 4}, {4, 3},
    };
    REQUIRE(lakes[0].cells.size() == wantCells.size());
    for (std::size_t k = 0; k < wantCells.size(); ++k) {
        CHECK(lakes[0].cells[k] == wantCells[k]);
    }
    CHECK(lakes[0].toJson().find("{\"level\":226.0,\"spill\":226.0,\"bottom\":-48.0,"
                                "\"depth\":274.0,\"cells\":[[3,2],[3,3],[3,4],[3,5],") == 0);
    CHECK(lakes[0].toJson().find("\"area_cells\":24,\"center\":[4.25,") != std::string::npos);

    // depth_max_m = 25: only the two deepest bottom cells remain.
    const std::vector<Lake> capped = find_lakes(field, fill, 8, 6, 0.0, std::nullopt, 25.0);
    REQUIRE(capped.size() == 1u);
    CHECK(nearEq(capped[0].level, -23.0));
    CHECK(nearEq(capped[0].spill, 226.0));
    CHECK(nearEq(capped[0].bottom, -48.0));
    CHECK(nearEq(capped[0].depth, 25.0));
    CHECK(capped[0].area_cells == 2);
    REQUIRE(capped[0].cells.size() == 2u);
    CHECK(capped[0].cells[0] == Cell(7, 5));
    CHECK(capped[0].cells[1] == Cell(6, 5));
    CHECK(nearEq(capped[0].center.first, 6.5));
    CHECK(nearEq(capped[0].center.second, 5.0));
    CHECK(capped[0].toJson() ==
          "{\"level\":-23.0,\"spill\":226.0,\"bottom\":-48.0,\"depth\":25.0,"
          "\"cells\":[[7,5],[6,5]],\"area_cells\":2,\"center\":[6.5,5.0]}");

    // depth_min_m = 30: natural depth 274 passes, uncapped.
    const std::vector<Lake> minLakes = find_lakes(field, fill, 8, 6, 0.0, 30.0, std::nullopt);
    REQUIRE(minLakes.size() == 1u);
    CHECK(nearEq(minLakes[0].level, 226.0));
    CHECK(minLakes[0].area_cells == 24);
}

TEST_CASE("hydro flow_directions bowl, steep, flat golden") {
    const Grid field = bowlField();
    const Grid fill = priority_flood(field, 5, 5);
    const std::vector<double> clTest = cosLatTest(5);

    const auto [receiver, area] = flow_directions(field, fill, 5, 5, clTest);
    const IntGrid receiverWant = {
        {-1, -1, -1, -1, -1},
        {0, 1, 2, 3, 4},
        {-1, 12, -1, 12, -1},
        {-1, -1, 12, -1, -1},
        {-1, -1, -1, -1, -1},
    };
    checkIntGrid(receiver, receiverWant);

    // Every receiver is not higher than its source.
    bool all_downhill = true;
    for (int j = 0; j < 5; ++j) {
        for (int i = 0; i < 5; ++i) {
            const int t = receiver[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (t >= 0) {
                if (!(fill[static_cast<std::size_t>(t / 5)][static_cast<std::size_t>(t % 5)] <=
                      fill[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] + 1e-9)) {
                    all_downhill = false;
                }
            }
        }
    }
    CHECK(all_downhill);

    // Accumulated area: pit (2,2) gathers all 4 neighbours + itself.
    // Golden values from Python with test cos_lat (90 - 180*j/(ny-1)).
    checkGridNear(area, Grid{
        {0.7071077811865476, 0.7071077811865476, 0.7071077811865476,
         0.7071077811865476, 0.7071077811865476},
        {0.70710678118654757, 0.70710678118654757, 0.70710678118654757,
         0.70710678118654757, 0.70710678118654757},
        {1.0, 1.0, 3.7071067811865475, 1.0, 1.0},
        {0.70710678118654757, 0.70710678118654757, 0.70710678118654757,
         0.70710678118654757, 0.70710678118654757},
        {1e-6, 1e-6, 1e-6, 1e-6, 1e-6},
    });

    // cli.py cos_lat (j/(ny)) variant golden.
    const auto [receiverCli, areaCli] = flow_directions(field, fill, 5, 5, cosLatCli(5));
    checkIntGrid(receiverCli, receiverWant);
    CHECK(nearEq(areaCli[0][0], 0.58778625229247317));
    CHECK(nearEq(areaCli[1][0], 0.58778525229247314));
    CHECK(nearEq(areaCli[2][2], 3.8042260651806141));
    CHECK(nearEq(areaCli[4][0], 0.58778525229247314));

    // Steep: each row drains into the row above; accumulation above 2.0 at bottom.
    const Grid steep = Grid{
        {0.0, 0.0, 0.0, 0.0, 0.0},
        {100.0, 100.0, 100.0, 100.0, 100.0},
        {200.0, 200.0, 200.0, 200.0, 200.0},
        {300.0, 300.0, 300.0, 300.0, 300.0},
        {400.0, 400.0, 400.0, 400.0, 400.0},
    };
    const Grid steepFill = priority_flood(steep, 5, 5);
    const auto [sRecv, sArea] = flow_directions(steep, steepFill, 5, 5, cosLatCli(5));
    const IntGrid sRecvWant = {
        {-1, -1, -1, -1, -1},
        {0, 1, 2, 3, 4},
        {5, 6, 7, 8, 9},
        {10, 11, 12, 13, 14},
        {15, 16, 17, 18, 19},
    };
    checkIntGrid(sRecv, sRecvWant);
    CHECK(nearEq(sArea[0][2], 3.0776845371752533));
    CHECK(nearEq(sArea[4][2], 0.58778525229247314));
    CHECK(sArea[0][2] > 2.0);
    CHECK(nearEq(sArea[1][0], 3.0776835371752531));
}

TEST_CASE("hydro flow_directions field4 and field8 golden") {
    // field4: receiver grid, area spot checks, no receiver points uphill.
    const Grid f4 = field4();
    const Grid fill4 = priority_flood(f4, 8, 6);
    const auto [rec4, area4] = flow_directions(f4, fill4, 8, 6, cosLatCli(6));
    const IntGrid rec4Want = {
        {-1, -1, -1, -1, -1, -1, -1, -1},
        {0, 1, 2, 3, 4, 5, 6, 7},
        {23, 25, 19, -1, 19, -1, -1, -1},
        {31, 33, 27, -1, -1, -1, -1, -1},
        {-1, -1, -1, -1, -1, -1, -1, -1},
        {-1, -1, -1, -1, -1, -1, -1, -1},
    };
    checkIntGrid(rec4, rec4Want);
    CHECK(nearEq(area4[2][3], 2.598076211353316));
    CHECK(nearEq(area4[3][1], 1.8660254037844388));
    CHECK(nearEq(area4[4][1], 2.7320508075688776));
    CHECK(nearEq(area4[0][0], 0.50000100000000014));

    bool downhill4 = true;
    for (int j = 0; j < 6; ++j) {
        for (int i = 0; i < 8; ++i) {
            const int t = rec4[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)];
            if (t >= 0) {
                if (!(fill4[static_cast<std::size_t>(t / 8)][static_cast<std::size_t>(t % 8)] <=
                      fill4[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] + 1e-9)) {
                    downhill4 = false;
                }
            }
        }
    }
    CHECK(downhill4);

    // field8: fill golden, receiver, area and cos_lat golden.
    const Grid f8 = field8();
    const Grid fill8 = priority_flood(f8, 7, 5);
    const Grid fill8Want = {
        {90.0, 102.0, 114.0, 126.0, 126.0, 114.0, 102.0},
        {70.0, 82.0, 94.0, 106.0, 106.0, 94.0, 82.0},
        {50.0, 62.0, 74.0, 86.0, 86.0, 74.0, 62.0},
        {30.0, 42.0, 54.0, 66.0, 66.0, 54.0, 42.0},
        {0.0, 22.0, 34.0, 46.0, 46.0, 34.0, 22.0},
    };
    checkGridNear(fill8, fill8Want);

    const std::vector<double> cl8 = cosLatCli(5);
    CHECK(nearEq(cl8[0], 1e-6));
    CHECK(nearEq(cl8[1], 0.58778525229247314));
    CHECK(nearEq(cl8[2], 0.95105651629515353));
    CHECK(nearEq(cl8[4], 0.58778525229247314));

    const auto [rec8, area8] = flow_directions(f8, fill8, 7, 5, cl8);
    const IntGrid rec8Want = {
        {7, 8, 9, 10, 11, 12, 13},
        {14, 15, 16, 17, 18, 19, 20},
        {21, 22, 23, 24, 25, 26, 27},
        {28, 29, 30, 31, 32, 33, 34},
        {-1, 28, 29, 30, 33, 34, 28},
    };
    checkIntGrid(rec8, rec8Want);

    const Grid area8Want = {
        {1e-6, 1e-6, 1e-6, 1e-6, 1e-6, 1e-6, 1e-6},
        {0.58778625229247317, 0.58778625229247317, 0.58778625229247317,
         0.58778625229247317, 0.58778625229247317, 0.58778625229247317,
         0.58778625229247317},
        {1.5388427685876267, 1.5388427685876267, 1.5388427685876267,
         1.5388427685876267, 1.5388427685876267, 1.5388427685876267,
         1.5388427685876267},
        {2.4898992848827803, 2.4898992848827803, 2.4898992848827803,
         2.4898992848827803, 2.4898992848827803, 2.4898992848827803,
         2.4898992848827803},
        {21.543791760226775, 9.2330536115257598, 6.1553690743505065,
         3.0776845371752533, 3.0776845371752533, 6.1553690743505065,
         9.2330536115257598},
    };
    checkGridNear(area8, area8Want);
}

TEST_CASE("hydro trace_rivers field8 golden") {
    const Grid f8 = field8();
    const Grid fill8 = priority_flood(f8, 7, 5);
    const std::vector<double> cl8 = cosLatCli(5);
    const auto [rec8, area8] = flow_directions(f8, fill8, 7, 5, cl8);

    // min_area_km2 = 400 with cell_area = 100: area >= 4 -> 1 chain [(2,4),(1,4),(0,4)].
    const std::vector<RiverChain> riv400 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 400.0);
    REQUIRE(riv400.size() == 1u);
    REQUIRE(riv400[0].size() == 3u);
    CHECK(riv400[0][0] == Cell(2, 4));
    CHECK(riv400[0][1] == Cell(1, 4));
    CHECK(riv400[0][2] == Cell(0, 4));

    // min_area_km2 = 100: five chains, sorted by length desc (stable on ties).
    const std::vector<RiverChain> riv100 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0);
    REQUIRE(riv100.size() == 5u);
    const std::vector<int> lens = {5, 3, 3, 3, 3};
    for (std::size_t k = 0; k < riv100.size(); ++k) {
        CHECK(static_cast<int>(riv100[k].size()) == lens[k]);
    }
    // Chain 0 starts at head (4,2), runs to (6,4) and stops before used (0,4).
    const RiverChain want0 = {{4, 2}, {4, 3}, {4, 4}, {5, 4}, {6, 4}};
    CHECK(riv100[0] == want0);
    const RiverChain want1 = {{0, 2}, {0, 3}, {0, 4}};
    const RiverChain want2 = {{1, 2}, {1, 3}, {1, 4}};
    const RiverChain want3 = {{2, 2}, {2, 3}, {2, 4}};
    const RiverChain want4 = {{3, 2}, {3, 3}, {3, 4}};
    CHECK(riv100[1] == want1);
    CHECK(riv100[2] == want2);
    CHECK(riv100[3] == want3);
    CHECK(riv100[4] == want4);

    // upstream_count > 0 cells: merge cell (0,4) is never a chain head.
    for (std::size_t k = 0; k < riv100.size(); ++k) {
        CHECK(riv100[k].front() != Cell(0, 4));
    }

    // No rivers when threshold is unreachable.
    CHECK(trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 1e9).empty());
}

TEST_CASE("hydro trace_rivers max_nodes, max_rivers, metrics golden") {
    const Grid f8 = field8();
    const Grid fill8 = priority_flood(f8, 7, 5);
    const std::vector<double> cl8 = cosLatCli(5);
    const auto [rec8, area8] = flow_directions(f8, fill8, 7, 5, cl8);

    // max_nodes = 4 truncates the long chain to 4 nodes; 6 chains survive.
    const std::vector<RiverChain> riv4 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0, 2.0, 0.05, 4);
    REQUIRE(riv4.size() == 6u);
    CHECK(riv4[0].size() == 4u);
    const RiverChain wantTrunc = {{4, 2}, {4, 3}, {4, 4}, {5, 4}};
    CHECK(riv4[0] == wantTrunc);
    CHECK(riv4[1] == RiverChain{{0, 2}, {0, 3}, {0, 4}});
    CHECK(riv4[5] == RiverChain{{6, 2}, {6, 3}, {6, 4}});

    // max_nodes = 3: every chain truncated/accepted at exactly 3 nodes -> 7 chains.
    const std::vector<RiverChain> riv3 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0, 2.0, 0.05, 3);
    REQUIRE(riv3.size() == 7u);
    for (std::size_t k = 0; k < riv3.size(); ++k) {
        CHECK(riv3[k].size() == 3u);
    }
    CHECK(riv3[0] == RiverChain{{0, 2}, {0, 3}, {0, 4}});
    CHECK(riv3[2] == RiverChain{{2, 2}, {2, 3}, {2, 4}});
    CHECK(riv3[6] == RiverChain{{6, 2}, {6, 3}, {6, 4}});

    // max_nodes = 2: chains shorter than 3 nodes are dropped -> empty.
    CHECK(trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0, 2.0, 0.05, 2).empty());

    // cli.py build_water_svg metrics for the five threshold-100 chains.
    const std::vector<RiverChain> riv100 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0);
    RiverOptions opts;
    opts.cell_area_km2 = 100.0;
    const std::vector<River> rivers = build_rivers(riv100, area8, opts);
    REQUIRE(rivers.size() == 5u);
    const double wantTotal[5] = {
        923.30536115257598, 2154.3791760226773, 923.30536115257598,
        615.53690743505069, 307.76845371752535,
    };
    const double wantWidth[5] = {
        60.771880377443516, 92.830580651478797, 60.771880377443516,
        49.620032544731394, 35.086661495076747,
    };
    const double wantDepth[5] = {
        0.58774860757844516, 0.75785242480917503, 0.58774860757844516,
        0.52043228624043925, 0.42272237163995108,
    };
    for (std::size_t k = 0; k < 5u; ++k) {
        INFO("river " << k);
        CHECK(nearEq(rivers[k].total_area_km2, wantTotal[k], 1e-6));
        CHECK(nearEq(rivers[k].width_m, wantWidth[k], 1e-6));
        CHECK(nearEq(rivers[k].depth_m, wantDepth[k], 1e-6));
        CHECK(rivers[k].nodes == riv100[k]);
    }

    // max_rivers slices the chain list (cli.py rivers[:params.max_rivers]).
    opts.max_rivers = 2;
    const std::vector<River> two = build_rivers(riv100, area8, opts);
    REQUIRE(two.size() == 2u);
    CHECK(two[0].nodes == riv100[0]);
    CHECK(two[1].nodes == riv100[1]);
    opts.max_rivers = 0;
    CHECK(build_rivers(riv100, area8, opts).empty());

    // River json shape: nodes / total_area_km2 / width_m / depth_m.
    const std::string j0 = rivers[0].toJson();
    CHECK(j0.find("{\"nodes\":[[4,2],[4,3],[4,4],[5,4],[6,4]],\"total_area_km2\":") == 0);
    CHECK(j0.find("\"width_m\":") != std::string::npos);
    CHECK(j0.find("\"depth_m\":") != std::string::npos);
    CHECK(j0.back() == '}');
}

TEST_CASE("hydro river_width_m and river_depth_m clamps") {
    // Below 1 km2 the area is clamped to 1.0: width = max(min, 2.0).
    CHECK(nearEq(river_width_m(0.001, 8.0, 2.0), 8.0));
    CHECK(nearEq(river_width_m(0.001, 0.0, 2.0), 2.0));
    CHECK(nearEq(river_width_m(4.0, 0.0, 2.0), 4.0));
    CHECK(nearEq(river_width_m(923.30536115257598, 8.0, 2.0), 60.771880377443516, 1e-9));

    // Depth = max(min_depth, depth_coeff * width^exponent).
    CHECK(nearEq(river_depth_m(8.0, 0.4, 0.05, 0.6), 0.4));
    CHECK(nearEq(river_depth_m(92.830580651478797, 0.4, 0.05, 0.6), 0.75785242480917503, 1e-9));
    CHECK(nearEq(river_depth_m(10.0, 0.0, 0.05, 1.0), 0.5));

    // build_rivers with tiny cell area hits both minimum clamps (8 m, 0.4 m).
    const Grid f8 = field8();
    const Grid fill8 = priority_flood(f8, 7, 5);
    const std::vector<double> cl8 = cosLatCli(5);
    const auto [rec8, area8] = flow_directions(f8, fill8, 7, 5, cl8);
    const std::vector<RiverChain> riv100 =
        trace_rivers(rec8, area8, f8, fill8, 7, 5, cl8, 100.0, 100.0);
    RiverOptions opts;
    opts.cell_area_km2 = 0.001;
    const std::vector<River> tiny = build_rivers(riv100, area8, opts);
    REQUIRE(tiny.size() == 5u);
    for (std::size_t k = 0; k < tiny.size(); ++k) {
        CHECK(tiny[k].total_area_km2 < 1.0);
        CHECK(tiny[k].width_m == 8.0);
        CHECK(tiny[k].depth_m == 0.4);
    }

    // Empty chain list -> empty river list.
    const std::vector<River> none = build_rivers({}, area8, opts);
    CHECK(none.empty());
}

TEST_CASE("hydro camelCase aliases and determinism") {
    const Grid field = bowlField();

    const Mask m1 = ocean_mask(field, 5, 5);
    const Mask m2 = oceanMask(field, 5, 5);
    for (std::size_t j = 0; j < 5u; ++j) {
        for (std::size_t i = 0; i < 5u; ++i) {
            CHECK(m1[j][i] == m2[j][i]);
        }
    }

    const Grid f1 = priority_flood(field, 5, 5);
    const Grid f2 = priorityFlood(field, 5, 5);
    checkGridNear(f1, f2, 0.0);

    const std::vector<Lake> l1 = find_lakes(field, f1, 5, 5);
    const std::vector<Lake> l2 = findLakes(field, f1, 5, 5);
    REQUIRE(l1.size() == l2.size());
    for (std::size_t k = 0; k < l1.size(); ++k) {
        CHECK(l1[k].toJson() == l2[k].toJson());
    }

    const std::vector<double> cl = cosLatTest(5);
    const auto [r1, a1] = flow_directions(field, f1, 5, 5, cl);
    const auto [r2, a2] = flowDirections(field, f1, 5, 5, cl);
    checkIntGrid(r1, r2);
    checkGridNear(a1, a2, 0.0);

    const auto [r8, a8] = flow_directions(field, f1, 5, 5, cl);
    const std::vector<RiverChain> tr1 = trace_rivers(r8, a8, field, f1, 5, 5, cl, 100.0);
    const std::vector<RiverChain> tr2 = traceRivers(r8, a8, field, f1, 5, 5, cl, 100.0);
    CHECK(tr1 == tr2);

    // Determinism: repeated calls give identical results.
    const Grid det = priority_flood(field, 5, 5);
    checkGridNear(det, f1, 0.0);
    const std::vector<Lake> lakesDet = find_lakes(field, det, 5, 5);
    REQUIRE(lakesDet.size() == 1u);
    CHECK(lakesDet[0].toJson() == l1[0].toJson());
}

TEST_CASE("hydro 1-column and 1-row grids edge cases") {
    // nx = 1: neighbours duplicate the wrapped column; ocean at (0,0).
    const Grid col = {{-5.0}, {10.0}, {20.0}};
    const Grid colFill = priority_flood(col, 1, 3);
    checkGridNear(colFill, Grid{{0.0}, {10.0}, {20.0}});
    const Mask colOcean = ocean_mask(col, 1, 3);
    REQUIRE(colOcean.size() == 3u);
    CHECK(colOcean[0][0]);
    CHECK(!colOcean[1][0]);
    CHECK(!colOcean[2][0]);

    const std::vector<double> clCol = {1.0, 1.0, 0.5};
    const auto [recCol, areaCol] = flow_directions(col, colFill, 1, 3, clCol);
    checkIntGrid(recCol, IntGrid{{-1}, {0}, {1}});
    CHECK(nearEq(areaCol[0][0], 2.5));
    CHECK(nearEq(areaCol[1][0], 1.5));
    CHECK(nearEq(areaCol[2][0], 0.5));

    // ny = 1: no vertical neighbours; horizontal wrap only.
    const Grid row = {{-5.0, 10.0, 20.0, 30.0}};
    const Grid rowFill = priority_flood(row, 4, 1);
    checkGridNear(rowFill, Grid{{0.0, 10.0, 20.0, 30.0}});
    const Mask rowOcean = ocean_mask(row, 4, 1);
    REQUIRE(rowOcean.size() == 1u);
    CHECK(rowOcean[0][0]);
    CHECK(!rowOcean[0][1]);
    CHECK(!rowOcean[0][2]);
    CHECK(!rowOcean[0][3]);

    const std::vector<double> clRow = {1.0};
    const auto [recRow, areaRow] = flow_directions(row, rowFill, 4, 1, clRow);
    checkIntGrid(recRow, IntGrid{{-1, 0, 1, 0}});
    CHECK(nearEq(areaRow[0][0], 4.0));
    CHECK(nearEq(areaRow[0][1], 2.0));
    CHECK(nearEq(areaRow[0][2], 1.0));
    CHECK(nearEq(areaRow[0][3], 1.0));
}
