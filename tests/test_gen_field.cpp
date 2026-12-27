#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/gen/field.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace riftfall::sgm::gen;

namespace {

bool approx(double a, double b, double tol = 1e-9) {
  const double scale = std::max(1.0, std::max(std::fabs(a), std::fabs(b)));
  return std::fabs(a - b) <= tol * scale;
}

bool vecApprox(const Vec3d& a, double x, double y, double z, double tol = 1e-9) {
  return approx(a.x, x, tol) && approx(a.y, y, tol) && approx(a.z, z, tol);
}

Plate makePlate(int id, double lon, double lat, const char* crust, double pole_lat,
                double pole_lon, double omega, double weight, double radius,
                double mean_height, double age) {
  Plate p;
  p.plate_id = id;
  p.seed_point = std::pair<double, double>{lon, lat};
  p.crust = crust;
  p.pole_lat = pole_lat;
  p.pole_lon = pole_lon;
  p.omega_deg_my = omega;
  p.weight = weight;
  p.radius_deg = radius;
  p.mean_height_m = mean_height;
  p.age = age;
  return p;
}

std::vector<Plate> syntheticPlates() {
  return {
      makePlate(1, 40.0, 60.0, "continental", 30.0, -50.0, 0.4, 0.028, 12.5, 700.0, 0.2),
      makePlate(2, 120.0, 105.0, "oceanic", -20.0, 70.0, -0.3, 0.045, 18.0, -4300.0, 0.55),
      makePlate(3, 210.0, 40.0, "mixed", 55.0, 160.0, 0.22, 0.031, 13.0, -1200.0, 0.4),
      makePlate(4, 300.0, 140.0, "continental", -40.0, 15.0, 0.15, 0.052, 20.0, 1050.0, 0.1),
      makePlate(5, 75.0, 150.0, "oceanic", 10.0, -120.0, -0.5, 0.038, 16.0, -5100.0, 0.75),
  };
}

PlanetParams buildParams() {
  PlanetParams p;
  p.plates_min = 5;
  p.plates_max = 5;
  p.grid = std::array<int, 2>{30, 15};
  p.fine_grid = std::array<int, 2>{60, 30};
  p.land_fraction = 0.32;
  return p;
}

struct GridStats {
  double min = 0.0;
  double max = 0.0;
  double sum = 0.0;
  double sum_sq = 0.0;
  bool finite = true;
};

GridStats statsOf(const FieldGrid& field) {
  GridStats s;
  bool first = true;
  for (const auto& row : field) {
    for (double v : row) {
      if (!std::isfinite(v)) s.finite = false;
      if (first) {
        s.min = v;
        s.max = v;
        first = false;
      } else {
        if (v < s.min) s.min = v;
        if (v > s.max) s.max = v;
      }
      s.sum += v;
      s.sum_sq += v * v;
    }
  }
  return s;
}

bool sameGrid(const FieldGrid& a, const FieldGrid& b) { return a == b; }

bool sameLabels(const std::vector<std::vector<int>>& a,
                const std::vector<std::vector<int>>& b) {
  return a == b;
}

bool polesConstant(const FieldGrid& f, double tol) {
  if (f.empty()) return false;
  const std::vector<double>& top = f.front();
  const std::vector<double>& bottom = f.back();
  for (std::size_t i = 1; i < top.size(); ++i) {
    if (!approx(top[0], top[i], tol)) return false;
  }
  for (std::size_t i = 1; i < bottom.size(); ++i) {
    if (!approx(bottom[0], bottom[i], tol)) return false;
  }
  return true;
}

bool longitudeWrap(const FieldGrid& f, double tol) {
  if (f.empty() || f[0].size() < 2) return false;
  for (const auto& row : f) {
    if (!approx(row.front(), row.back(), tol)) return false;
  }
  return true;
}

struct FieldGolden {
  double min = 0.0;
  double max = 0.0;
  double sum = 0.0;
  double sum_sq = 0.0;
  std::vector<std::array<int, 2>> nodes;
  std::vector<double> node_values;
  std::vector<double> row_sums;
};

void checkFieldGolden(const FieldGrid& f, const FieldGolden& g) {
  REQUIRE(f.size() == 16);
  REQUIRE(f[0].size() == 31);
  const GridStats s = statsOf(f);
  CHECK(s.finite);
  CHECK(approx(s.min, g.min, 1e-9));
  CHECK(approx(s.max, g.max, 1e-9));
  CHECK(approx(s.sum, g.sum, 1e-9));
  CHECK(approx(s.sum_sq, g.sum_sq, 1e-9));
  for (std::size_t k = 0; k < g.nodes.size(); ++k) {
    CHECK(approx(f[static_cast<std::size_t>(g.nodes[k][0])]
                  [static_cast<std::size_t>(g.nodes[k][1])],
                g.node_values[k], 1e-9));
  }
  if (!g.row_sums.empty()) {
    REQUIRE(f.size() == g.row_sums.size());
    for (std::size_t j = 0; j < f.size(); ++j) {
      double row_sum = 0.0;
      for (double v : f[j]) row_sum += v;
      CHECK(approx(row_sum, g.row_sums[j], 1e-9));
    }
  }
}

void checkSyntheticExtras(const FieldExtras& ex, long long labels_sum,
                          const std::vector<std::array<int, 3>>& label_samples,
                          double cont_sum) {
  CHECK(ex.hasLabels);
  REQUIRE(ex.labels.size() == 30);
  REQUIRE(ex.labels[0].size() == 60);
  CHECK(ex.labelGridCols == 60);
  CHECK(ex.labelGridRows == 30);
  long long sum = 0;
  for (const auto& row : ex.labels) {
    for (int v : row) sum += v;
  }
  CHECK(sum == labels_sum);
  for (const auto& smp : label_samples) {
    CHECK(ex.labels[static_cast<std::size_t>(smp[0])]
                    [static_cast<std::size_t>(smp[1])] == smp[2]);
  }
  REQUIRE(ex.contGrid.size() == 16);
  REQUIRE(ex.contGrid[0].size() == 31);
  double csum = 0.0;
  for (const auto& row : ex.contGrid) {
    for (double v : row) csum += v;
  }
  CHECK(approx(csum, cont_sum, 1e-9));
}

} // namespace

TEST_CASE("field: vector math and helpers") {
  CHECK(approx(_smoothstep(0.0, 1.0, 0.5), 0.5));
  CHECK(approx(_smoothstep(0.0, 1.0, -1.0), 0.0));
  CHECK(approx(_smoothstep(0.0, 1.0, 2.0), 1.0));
  CHECK(approx(_smoothstep(2.0, 2.0, 2.0), 1.0));
  CHECK(approx(_smoothstep(2.0, 2.0, 1.9), 0.0));
  CHECK(approx(_smoothstep(0.0, 10.0, 3.0), 0.216));
  CHECK(approx(_smoothstep(-5.0, 5.0, 0.0), 0.5));
  CHECK(approx(_smoothstep(0.0, 0.5, 0.25), 0.5));
  CHECK(approx(smoothstep(0.0, 10.0, 3.0), 0.216));

  CHECK(vecApprox(_normalize(Vec3d{3.0, 4.0, 0.0}), 0.6, 0.8, 0.0));
  CHECK(vecApprox(_normalize(Vec3d{0.0, 0.0, 0.0}), 0.0, 0.0, 0.0));
  CHECK(vecApprox(_normalize(Vec3d{1e-13, 0.0, 0.0}), 0.0, 0.0, 0.0));
  CHECK(vecApprox(_normalize(Vec3d{-2.0, 1.0, 2.0}), -2.0 / 3.0, 1.0 / 3.0, 2.0 / 3.0));
  CHECK(vecApprox(normalizeVec(Vec3d{3.0, 4.0, 0.0}), 0.6, 0.8, 0.0));

  CHECK(approx(_dot(Vec3d{1.0, 2.0, 3.0}, Vec3d{4.0, 5.0, 6.0}), 32.0));
  CHECK(vecApprox(_cross(Vec3d{1.0, 2.0, 3.0}, Vec3d{4.0, 5.0, 6.0}), -3.0, 6.0, -3.0));
  CHECK(vecApprox(crossVec(Vec3d{1.0, 2.0, 3.0}, Vec3d{4.0, 5.0, 6.0}), -3.0, 6.0, -3.0));
  CHECK(approx(dotVec(Vec3d{1.0, 2.0, 3.0}, Vec3d{4.0, 5.0, 6.0}), 32.0));

  CHECK(vecApprox(_unit(0.0, 0.0), 1.0, 0.0, 0.0));
  CHECK(vecApprox(_unit(90.0, 0.0), 6.123233995736766e-17, 0.0, 1.0));
  CHECK(vecApprox(_unit(45.0, -90.0), 4.329780281177467e-17, -0.7071067811865476,
                  0.7071067811865476));
  CHECK(vecApprox(_unit(-30.0, 123.0), -0.4716712402156559, 0.7263100172470603,
                  -0.49999999999999994));
  CHECK(vecApprox(unitVec(0.0, 0.0), 1.0, 0.0, 0.0));
}

TEST_CASE("field: PlateMotion and _boundary_kind") {
  const Plate p1 = makePlate(1, 40.0, 60.0, "continental", 30.0, -50.0, 0.4, 0.0, 0.0, 0.0, 0.0);
  const Plate p2 = makePlate(2, 200.0, 100.0, "oceanic", -20.0, 70.0, -0.3, 0.0, 0.0, 0.0, 0.0);
  const PlateMotion m1(p1, 9556500.0);
  const PlateMotion m2(p2, 9556500.0);
  CHECK(vecApprox(m1.axis, 0.5566703992264195, -0.6634139481689384, 0.49999999999999994));
  CHECK(approx(m1.omega_rad_per_year, 6.981317007977318e-09, 1e-12));
  const Vec3d vel = m1.velocity(Vec3d{0.3, 0.5, 0.8});
  CHECK(vecApprox(vel, -52.08800634146247, -19.70394022143561, 31.847965016445677));

  const Vec3d s1 = _unit(90.0 - p1.seed_point.second, p1.seed_point.first - 180.0);
  const Vec3d s2 = _unit(90.0 - p2.seed_point.second, p2.seed_point.first - 180.0);
  CHECK(vecApprox(s1, -0.6634139481689383, -0.5566703992264196, 0.49999999999999994));
  CHECK(vecApprox(s2, 0.9254165783983234, 0.33682408883346515, -0.17364817766693033));

  struct BoundaryGolden {
    Vec3d r;
    double nx;
    double ny;
    double nz;
    const char* kind;
    double approach;
  };
  const BoundaryGolden goldens[4] = {
      {Vec3d{0.0, 0.0, 1.0}, 0.0, 0.0, 1.0, "divergent", -26.154053235422335},
      {Vec3d{0.6, 0.3, -0.1}, 0.8846517369293828, 0.4423258684646914, -0.14744195615489714,
       "divergent", -18.2804709131587},
      {s1, -0.6634139481689383, -0.5566703992264196, 0.49999999999999994, "transform",
       1.945035956699634},
      {Vec3d{-0.2, 0.9, 0.4}, -0.1990074380419978, 0.8955334711889901, 0.3980148760839956,
       "divergent", -39.90774966262126},
  };
  for (const auto& g : goldens) {
    const Vec3d rn = _normalize(g.r);
    CHECK(vecApprox(rn, g.nx, g.ny, g.nz));
    const std::pair<std::string, double> kind = _boundary_kind(m1, m2, rn, s1, s2);
    CHECK(kind.first == g.kind);
    CHECK(approx(kind.second, g.approach));
    CHECK(boundaryKind(m1, m2, rn, s1, s2).first == g.kind);
  }
}

TEST_CASE("field: sphere noise and fbm") {
  {
    std::unique_ptr<Stream> rng = create(0x1234ULL, "noise-test", "pcg32");
    const SphereNoise noise = make_sphere_noise(*rng, 5);
    CHECK(approx(noise.sample(1.0, 0.0, 0.0), -0.09373696148395538));
    CHECK(approx(noise.sample(0.3, 0.4, 0.5), -0.017535296523419674));
    CHECK(approx(noise.sample(-0.7, 0.2, 0.68), 0.4848240911960602));
    CHECK(noise(1.0, 0.0, 0.0) == noise.sample(1.0, 0.0, 0.0));
    CHECK(rng->next_u32() == 2320262414U);
  }
  {
    std::unique_ptr<Stream> rng = create(0x1234ULL, "noise-test", "pcg32");
    const SphereFbm fbm = make_sphere_fbm(*rng, 3, 4, 0.5, 8);
    CHECK(approx(fbm.sample(1.0, 0.0, 0.0), 0.2060616910457611));
    CHECK(approx(fbm.sample(0.3, 0.4, 0.5), 0.6396851073164939));
    CHECK(approx(fbm.sample(-0.7, 0.2, 0.68), -0.2574378914174296));
    CHECK(approx(fbm.sample(0.0, 0.0, -1.0), 0.11338376998901367));
    CHECK(fbm(1.0, 0.0, 0.0) == fbm.sample(1.0, 0.0, 0.0));
    CHECK(rng->next_u32() == 375122960U);
  }
  {
    std::unique_ptr<Stream> rng = create(0x1234ULL, "noise-test", "pcg32");
    const SphereNoise noise = makeSphereNoise(*rng, 5);
    CHECK(approx(noise.sample(1.0, 0.0, 0.0), -0.09373696148395538));
  }
}

TEST_CASE("field: grid helpers (_blur_grid/_sample_grid/_sample_nodes/_flatten_poles)") {
  FieldGrid g(4, std::vector<double>(5, 0.0));
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 5; ++i) {
      g[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
          static_cast<double>(j * 10 + i * i);
    }
  }
  const double sample_grid_golden[5] = {13.0, 19.0, 38.0, 5.0, 38.08};
  const double sample_uv[5][2] = {{0.0, 0.0}, {0.5, 0.5}, {1.0, 1.0},
                                  {0.1, 0.25}, {0.999, 0.999}};
  for (int k = 0; k < 5; ++k) {
    CHECK(approx(_sample_grid(g, 5, 4, sample_uv[k][0], sample_uv[k][1]),
                 sample_grid_golden[k]));
  }
  CHECK(approx(sampleGrid(g, 5, 4, 0.5, 0.5), 19.0));

  FieldGrid g5(5, std::vector<double>(6, 0.0));
  for (int j = 0; j < 5; ++j) {
    for (int i = 0; i < 6; ++i) {
      g5[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
          static_cast<double>(j * 10 + i * i);
    }
  }
  const double sample_nodes_golden[5] = {0.0, 26.5, 40.0, 10.5, 40.04};
  for (int k = 0; k < 5; ++k) {
    CHECK(approx(_sample_nodes(g5, 5, 4, sample_uv[k][0], sample_uv[k][1]),
                 sample_nodes_golden[k]));
  }
  CHECK(approx(sampleNodes(g5, 5, 4, 0.5, 0.5), 26.5));

  FieldGrid b(4, std::vector<double>(5, 0.0));
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 5; ++i) {
      b[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
          static_cast<double>(j * 10 + i * i);
    }
  }
  _blur_grid(b, 5, 4, 2);
  const double blur_golden[4][5] = {
      {9.859375, 7.46875, 9.53125, 13.234375, 13.89453125},
      {16.8125, 14.421875, 16.484375, 20.1875, 20.84765625},
      {25.162109375, 22.771484375, 24.833984375, 28.537109375, 29.197265625},
      {30.94091796875, 28.55029296875, 30.61279296875, 34.31591796875, 34.97607421875},
  };
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 5; ++i) {
      CHECK(b[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] ==
            doctest::Approx(blur_golden[j][i]).epsilon(1e-12));
    }
  }

  FieldGrid fp(13, std::vector<double>(5, 0.0));
  for (int j = 0; j < 13; ++j) {
    for (int i = 0; i < 5; ++i) {
      fp[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
          10.0 * j + i + 0.25 * i * i;
    }
  }
  _flatten_poles(fp, 12, 3);
  const double flatten_golden[13][5] = {
      {33.5, 33.5, 33.5, 33.5, 33.5},
      {25.666666666666668, 26.083333333333336, 26.666666666666668, 27.416666666666668,
       28.333333333333336},
      {24.5, 25.333333333333336, 26.5, 28.0, 29.833333333333332},
      {30.0, 31.25, 33.0, 35.25, 38.0},
      {40.0, 41.25, 43.0, 45.25, 48.0},
      {50.0, 51.25, 53.0, 55.25, 58.0},
      {60.0, 61.25, 63.0, 65.25, 68.0},
      {70.0, 71.25, 73.0, 75.25, 78.0},
      {80.0, 81.25, 83.0, 85.25, 88.0},
      {90.0, 91.25, 93.0, 95.25, 98.0},
      {97.83333333333333, 98.66666666666667, 99.83333333333333, 101.33333333333333,
       103.16666666666667},
      {99.0, 99.41666666666667, 100.0, 100.75, 101.66666666666666},
      {93.5, 93.5, 93.5, 93.5, 93.5},
  };
  for (int j = 0; j < 13; ++j) {
    for (int i = 0; i < 5; ++i) {
      CHECK(approx(fp[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)],
                   flatten_golden[j][i]));
    }
  }
  FieldGrid fp2(13, std::vector<double>(5, 1.0));
  flattenPoles(fp2, 12, 3);
  CHECK(approx(fp2[0][0], 1.0));
}

TEST_CASE("field: land fraction / quantile / land freeboard goldens") {
  FieldGrid sc(11, std::vector<double>(8, 0.0));
  FieldGrid sc2(11, std::vector<double>(8, 0.0));
  FieldGrid mask(11, std::vector<double>(8, 0.0));
  for (int j = 0; j < 11; ++j) {
    const double lat = 90.0 - 180.0 * static_cast<double>(j) / 10.0;
    const double base = 100.0 * std::cos(field_detail::radians(lat));
    for (int i = 0; i < 8; ++i) {
      sc[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = base - 30.0 - 5.0 * i;
      sc2[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] = base - 150.0 - 7.0 * i;
      mask[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] =
          ((i + j) % 3 == 0) ? 1.0 : 0.0;
    }
  }
  CHECK(approx(land_fraction_of(sc), 0.8678006095166112));
  CHECK(approx(landFractionOf(sc), 0.8678006095166112));
  CHECK(land_fraction_of(FieldGrid{}) == 0.0);
  CHECK(_quantile_level(FieldGrid{}, 0.5) == 0.0);
  CHECK(approx(_quantile_level(sc, 0.3), 45.90169943749474));
  CHECK(approx(_quantile_level(sc, 0.5), 35.10565162951535));
  CHECK(approx(_quantile_level(sc, 0.9), -4.098300562505255));
  CHECK(approx(quantileLevel(sc, 0.5), 35.10565162951535));

  CHECK(approx(_land_freeboard(sc, mask, 0.3), 0.0));
  CHECK(approx(_land_freeboard(sc, mask, 0.05), 0.0));
  CHECK(approx(_land_freeboard(sc2, mask, 0.3), 140.22147477075268));
  CHECK(approx(_land_freeboard(sc2, mask, 0.1), 78.00000000000003));
  CHECK(approx(_land_freeboard(sc2, mask, 0.9), 161.09830056250527));
  CHECK(approx(landFreeboard(sc2, mask, 0.1), 78.00000000000003));
  CHECK(approx(_quantile_level(sc2, 0.3), -78.0));
  CHECK(approx(_quantile_level(sc2, 0.5), -92.0));
  CHECK(approx(_quantile_level(sc2, 0.9), -133.22147477075268));
}

TEST_CASE("field: _flip_one_plate goldens") {
  std::vector<Plate> pls;
  {
    Plate p = makePlate(1, 40.0, 60.0, "continental", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 100.0;
    pls.push_back(p);
    p = makePlate(2, 80.0, 30.0, "oceanic", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 500.0;
    pls.push_back(p);
    p = makePlate(3, 200.0, 100.0, "oceanic", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 700.0;
    pls.push_back(p);
    p = makePlate(4, 300.0, 120.0, "continental", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 250.0;
    pls.push_back(p);
  }
  Plate* ch = _flip_one_plate(pls, true, std::pair<double, double>{600.0, 1600.0});
  REQUIRE(ch != nullptr);
  CHECK(ch->plate_id == 3);
  CHECK(ch->crust == "continental");
  CHECK(approx(ch->mean_height_m, 1100.0));
  ch = _flip_one_plate(pls, false, std::nullopt, std::pair<double, double>{3800.0, 5600.0});
  REQUIRE(ch != nullptr);
  CHECK(ch->plate_id == 1);
  CHECK(ch->crust == "oceanic");
  CHECK(approx(ch->mean_height_m, -4700.0));
  CHECK(pls[0].crust == "oceanic");
  CHECK(approx(pls[0].mean_height_m, -4700.0));
  CHECK(pls[1].crust == "oceanic");
  CHECK(approx(pls[1].mean_height_m, 0.0));
  CHECK(pls[2].crust == "continental");
  CHECK(approx(pls[2].mean_height_m, 1100.0));
  CHECK(pls[3].crust == "continental");
  CHECK(approx(pls[3].mean_height_m, 0.0));

  std::vector<Plate> rest;
  {
    Plate p = makePlate(1, 0.0, 0.0, "continental", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 1.0;
    rest.push_back(p);
    p = makePlate(2, 0.0, 0.0, "oceanic", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    p.area_value = 2.0;
    rest.push_back(p);
  }
  const bool first_null = _flip_one_plate(rest, true) == nullptr;
  const bool second_null = _flip_one_plate(rest, false) == nullptr;
  CHECK_FALSE(first_null);
  CHECK_FALSE(second_null);

  std::vector<Plate> only = {makePlate(1, 0.0, 0.0, "continental", 0.0, 0.0, 0.0, 0.0, 0.0,
                                       0.0, 0.0)};
  CHECK(flipOnePlate(only, false) == nullptr);
  CHECK(flipOnePlate(only, true) == nullptr);
}

TEST_CASE("field: _land_mask_from_labels goldens") {
  const std::vector<std::vector<int>> lab = {{0, 1, 1, 0}, {0, 2, 2, 1}, {0, 0, 1, 1}};
  std::vector<Plate> splates = {
      makePlate(1, 0.0, 0.0, "oceanic", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0),
      makePlate(2, 0.0, 0.0, "continental", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0),
      makePlate(3, 0.0, 0.0, "mixed", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0),
  };
  const std::optional<FieldGrid> m = _land_mask_from_labels(&lab, splates, 6, 4);
  REQUIRE(m.has_value());
  const double golden[5][7] = {
      {0.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0},
      {0.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0},
      {0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0},
      {0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0},
      {0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 0.0},
  };
  REQUIRE(m->size() == 5);
  for (int j = 0; j < 5; ++j) {
    REQUIRE((*m)[static_cast<std::size_t>(j)].size() == 7);
    for (int i = 0; i < 7; ++i) {
      CHECK((*m)[static_cast<std::size_t>(j)][static_cast<std::size_t>(i)] == golden[j][i]);
    }
  }
  CHECK_FALSE(_land_mask_from_labels(nullptr, splates, 6, 4).has_value());
  const std::vector<std::vector<int>> empty_labels;
  CHECK_FALSE(_land_mask_from_labels(&empty_labels, splates, 6, 4).has_value());
  const std::vector<Plate> no_continent = {splates[0], splates[2]};
  CHECK_FALSE(_land_mask_from_labels(&lab, no_continent, 6, 4).has_value());
  const std::optional<FieldGrid> m2 = landMaskFromLabels(&lab, splates, 6, 4);
  CHECK(m2.has_value());
  CHECK(sameGrid(m2.value(), m.value()));
}

TEST_CASE("field: build_field synthetic goldens") {
  const std::vector<Plate> plates = syntheticPlates();
  const PlanetParams params = buildParams();

  // base with extras
  FieldExtras ex;
  const FieldGrid base = build_field(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "pcg32",
                                     &params, 9556500.0, &ex);
  const FieldGolden base_golden{
      -7394.009192222722,
      2651.165040805217,
      -717228.0553787432,
      4475465481.26847,
      {{0, 0}, {0, 15}, {0, 30}, {1, 7}, {4, 28}, {8, 15}, {11, 3}, {15, 0}, {15, 15}, {15, 30}},
      {-529.0000131872814, -529.0000131872814, -529.0000131872814, -445.5413238142572,
       1094.5813386220022, -1731.721456043117, -6946.6891641647, -2514.5566620675377,
       -2514.5566620675377, -2514.5566620675377},
      {-16399.000408805732, -32473.553929412843, -20114.27586985423, -11343.164196254289,
       -17475.449602462635, -27665.24668520704, -30134.09490326548, -27872.8297672732,
       -23710.523442284066, -32773.617718460955, -64476.26298814863, -71818.15479764725,
       -75274.35859211517, -85356.07539398536, -102390.19055947268, -77951.25652409367},
  };
  checkFieldGolden(base, base_golden);
  checkSyntheticExtras(ex, 3774,
                       {{0, 0, 2}, {0, 59, 2}, {15, 30, 2}, {29, 59, 4}, {7, 13, 0}},
                       273.04805657338244);
  CHECK(approx(ex.contGrid[0][0], 0.6433973275125027));
  CHECK(approx(ex.contGrid[0][30], 0.6433973275125027));
  CHECK(approx(ex.contGrid[7][15], 0.4347698660567403));
  CHECK(approx(ex.contGrid[15][30], 0.053804357792900034));
  CHECK(approx(ex.contGrid[8][7], 0.1270150132407959));

  // no extras must be identical; camelCase alias too
  const FieldGrid noextras = build_field(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "pcg32",
                                         &params, 9556500.0, nullptr);
  CHECK(sameGrid(noextras, base));
  const FieldGrid alias = buildField(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "pcg32",
                                     &params, 9556500.0, nullptr);
  CHECK(sameGrid(alias, base));

  // splitmix64 variant
  FieldExtras ex_sm;
  const FieldGrid sm = build_field(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "splitmix64",
                                   &params, 9556500.0, &ex_sm);
  const FieldGolden sm_golden{
      -7527.254744682474,
      3141.4120985162535,
      -837101.7881940763,
      5109167581.921713,
      {{0, 0}, {0, 15}, {0, 30}, {1, 7}, {4, 28}},
      {-609.2652509685341, -609.2652509685341, -609.2652509685341, -507.28013720872417,
       -42.547408910784014},
      {-18887.222780024564, -35781.63707159201, -24319.235627850823, -13789.020710450463,
       -18638.22087292429, -26606.03668094429, -31205.763689243162, -33230.39011162129,
       -33797.27325661279, -44013.855651848055, -71953.67795855054, -86196.64700453417,
       -88932.81427906523, -93439.41109980945, -127402.08949903875, -88908.49189996622},
  };
  checkFieldGolden(sm, sm_golden);
  checkSyntheticExtras(ex_sm, 3852,
                       {{0, 0, 2}, {0, 59, 2}, {15, 30, 1}, {29, 59, 4}, {7, 13, 0}},
                       260.7454573374953);
  CHECK(approx(ex_sm.contGrid[7][15], 0.31911988090723753));
  CHECK(approx(ex_sm.contGrid[15][30], 0.01707681613423497));
  CHECK(approx(ex_sm.contGrid[8][7], 0.1300053525411713));

  // coast_roughness_m = 0 variant
  PlanetParams params_nc = buildParams();
  params_nc.coast_roughness_m = 0.0;
  FieldExtras ex_nc;
  const FieldGrid nc = build_field(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "pcg32",
                                   &params_nc, 9556500.0, &ex_nc);
  const FieldGolden nc_golden{
      -7394.009192222722,
      2651.165040805217,
      -719392.8108254189,
      4468004063.004299,
      {{0, 0}, {0, 15}, {0, 30}, {1, 7}, {4, 28}},
      {-528.6742354189802, -528.6742354189802, -528.6742354189802, -446.078130696329,
       1197.0867232199614},
      {-16388.901297988396, -32263.06201536999, -20452.632435471998, -11754.597661628979,
       -16959.473796864175, -27829.610714007944, -29353.18471663009, -29041.060258719135,
       -24000.869154433803, -33519.01697309675, -63562.65641553907, -72474.80001885422,
       -75126.95626266717, -86252.01329075961, -102462.71928929405, -77951.25652409367},
  };
  checkFieldGolden(nc, nc_golden);
  checkSyntheticExtras(ex_nc, 3774,
                       {{0, 0, 2}, {0, 59, 2}, {15, 30, 2}, {29, 59, 4}, {7, 13, 0}},
                       273.04805657338244);

  // max_uplift_m = 500 cap variant
  PlanetParams params_cap = buildParams();
  params_cap.max_uplift_m = 500.0;
  FieldExtras ex_cap;
  const FieldGrid cap = build_field(plates, 30, 15, 360.0, 180.0, 0x5eedULL, "pcg32",
                                    &params_cap, 9556500.0, &ex_cap);
  const FieldGolden cap_golden{
      -7394.009192222722,
      2407.759937015689,
      -741365.1241380883,
      4527679840.394286,
      {{0, 0}, {0, 15}, {0, 30}, {1, 7}, {4, 28}},
      {-529.0997741069175, -529.0997741069175, -529.0997741069175, -445.3890926630881,
       1104.162902827147},
      {-16402.092997314434, -32489.485683858675, -20097.02043943678, -11374.136265711242,
       -17510.556913169996, -27616.54626877823, -30926.411044141347, -29533.775267847665,
       -28419.021133096052, -41851.465155115206, -68923.36201964659, -72219.91019704739,
       -75273.31581431424, -85757.56050693906, -104752.3710509245, -78218.09338074601},
  };
  checkFieldGolden(cap, cap_golden);
  checkSyntheticExtras(ex_cap, 3774,
                       {{0, 0, 2}, {0, 59, 2}, {15, 30, 2}, {29, 59, 4}, {7, 13, 0}},
                       273.04805657338244);
  // synthetic field is not flattened at poles beyond _flatten_poles row 0 / last row
  CHECK(polesConstant(base, 1e-9));
}

TEST_CASE("field: solve_planet small planet invariants and structure") {
  constexpr std::uint64_t kSeed = 0x5eedULL;
  PlanetParams p;
  p.plates_min = 6;
  p.plates_max = 10;
  p.grid = std::array<int, 2>{30, 15};
  p.land_fraction = 0.32;

  FieldExtras ex;
  const PlanetSolution sol = solve_planet(kSeed, 360.0, 180.0, p, "pcg32", &ex);

  struct PlateGolden {
    int id;
    const char* crust;
    double mean_height;
    double radius;
    double weight;
    double pole_lat;
    double pole_lon;
    double omega;
    double area;
    double age;
    double lon;
    double lat;
  };
  const PlateGolden goldens[8] = {
      {1, "continental", 622.1012183465064, 13.70587096363306, 0.028611328059464702,
       -35.2071800455451, -31.490794038400054, 0.08394183373311534, 1333.3721905181744,
       0.45752828661352396, 76.56453475356102, 108.11210166595757},
      {2, "continental", 896.8991282396019, 10.699563613627106, 0.017436401864161677,
       74.72664467990398, 136.73978520557284, 0.1271949036279693, 13960.880731998725,
       0.2318055653013289, 306.90297642722726, 97.27215321407827},
      {3, "oceanic", -3826.286401040852, 17.604615989606827, 0.04720389677271273,
       -3.790350928902626, 123.04410964250565, -0.17463001750875262, 8538.700318896983,
       0.45958993677049875, 75.56415452621877, 126.11211093184409},
      {4, "oceanic", -3953.3748034387827, 22.319516113959253, 0.07587422870062145,
       14.587363973259926, -17.39039526320994, 0.1495603077346459, 7271.8035739264815,
       0.8506014698650688, 78.34819042123854, 69.8627721740844},
      {5, "oceanic", -5516.054851235822, 10.668955333996564, 0.01733678380365119,
       31.507893092930317, 27.22219543531537, -0.5885981773026288, 7754.188835707798,
       0.6063113186974078, 284.0084217209369, 21.715640304620223},
      {6, "oceanic", -5359.148179925978, 8.006904574111104, 0.009764590722613285,
       69.81655139476061, -160.41134200058877, -0.18281608698889612, 6974.536432255534,
       0.006526888115331531, 14.991002809256315, 89.81137936965735},
      {7, "oceanic", -5112.932660151273, 7.568865685723722, 0.008725419909145887,
       -20.179870128631592, 162.06818483769894, 0.057530163810588425, 6391.225855529692,
       0.9135016445070505, 105.79583373852074, 107.3388693339688},
      {8, "continental", 1344.6943882387131, 18.649826176464558, 0.05297540874000965,
       12.429280988872051, -92.13437536731362, -0.4254994484013877, 12575.49767838085,
       0.26021329942159355, 177.08992819301784, 41.40884299385272},
  };
  REQUIRE(sol.plates.size() == 8);
  for (std::size_t k = 0; k < 8; ++k) {
    const Plate& q = sol.plates[k];
    const PlateGolden& g = goldens[k];
    CHECK(q.plate_id == g.id);
    CHECK(q.crust == g.crust);
    CHECK(approx(q.mean_height_m, g.mean_height, 1e-9));
    CHECK(approx(q.radius_deg, g.radius, 1e-9));
    CHECK(approx(q.weight, g.weight, 1e-9));
    CHECK(approx(q.pole_lat, g.pole_lat, 1e-9));
    CHECK(approx(q.pole_lon, g.pole_lon, 1e-9));
    CHECK(approx(q.omega_deg_my, g.omega, 1e-9));
    CHECK(approx(q.area_value, g.area, 1e-9));
    CHECK(approx(q.area(), g.area, 1e-9));
    CHECK(approx(q.age, g.age, 1e-9));
    CHECK(approx(q.seed_point.first, g.lon, 1e-9));
    CHECK(approx(q.seed_point.second, g.lat, 1e-9));
  }

  const FieldGrid& field = sol.field;
  REQUIRE(field.size() == 16);
  REQUIRE(field[0].size() == 31);
  const GridStats st = statsOf(field);
  CHECK(st.finite);
  CHECK(st.min > -12000.0);
  CHECK(st.max < 12000.0);
  CHECK(st.min < 0.0);
  CHECK(st.max > 0.0);
  CHECK(st.max - st.min > 1000.0);
  CHECK(polesConstant(field, 1e-9));
  CHECK(longitudeWrap(field, 1e-9));
  const double lf = land_fraction_of(field);
  CHECK(lf > 0.30);
  CHECK(lf < 0.34);

  CHECK(ex.hasLabels);
  REQUIRE(ex.labels.size() == 180);
  REQUIRE(ex.labels[0].size() == 360);
  CHECK(ex.labelGridCols == 360);
  CHECK(ex.labelGridRows == 180);
  long long lsum = 0;
  for (const auto& row : ex.labels) {
    for (int v : row) lsum += v;
  }
  CHECK(lsum == 235292);
  CHECK(ex.labels[0][0] == 4);
  CHECK(ex.labels[0][1] == 4);
  CHECK(ex.labels[0][359] == 4);
  CHECK(ex.labels[90][180] == 7);
  CHECK(ex.labels[179][359] == 2);
  CHECK(ex.labels[45][200] == 7);
  CHECK(ex.labels[12][77] == 4);

  REQUIRE(ex.contGrid.size() == 16);
  REQUIRE(ex.contGrid[0].size() == 31);
  double csum = 0.0;
  for (const auto& row : ex.contGrid) {
    for (double v : row) csum += v;
  }
  CHECK(approx(csum, 163.2044611071212, 1e-9));
  CHECK(approx(ex.contGrid[0][0], 0.0, 1e-12));
  CHECK(approx(ex.contGrid[0][15], 0.0, 1e-12));
  CHECK(approx(ex.contGrid[0][30], 0.0, 1e-12));
  CHECK(approx(ex.contGrid[7][15], 1.0, 1e-12));
  CHECK(approx(ex.contGrid[15][0], 3.3036554416224855e-19, 1e-9));
  CHECK(approx(ex.contGrid[15][15], 5.570316434310149e-34, 1e-9));
  CHECK(approx(ex.contGrid[15][30], 3.3036554416224855e-19, 1e-9));
  CHECK(approx(ex.landFreeboardM, -924.5049001636221, 1e-9));

  CHECK(ex.pluginsApplied == std::vector<std::string>({"plateau", "volcano"}));
  const std::vector<std::string> expected_names = {
      "abyssal_hills", "canyon",      "depression_basin", "dune_field",
      "hills",         "impact_crater", "mid_ocean_ridge", "mountain_range",
      "plateau",       "ridge",       "rift",            "shelf",
      "trench",        "volcano"};
  REQUIRE(ex.landformsExtras.landforms.size() == 14);
  for (std::size_t k = 0; k < expected_names.size(); ++k) {
    const auto& summary = ex.landformsExtras.landforms[k];
    const auto it = summary.find("name");
    REQUIRE(it != summary.end());
    CHECK(std::get<std::string>(it->second) == expected_names[k]);
  }
  REQUIRE(ex.landformsExtras.landformProvenance.size() == 14);
  const char* applied_names[2] = {"plateau", "volcano"};
  for (std::size_t k = 0; k < ex.landformsExtras.landformProvenance.size(); ++k) {
    const auto& rec = ex.landformsExtras.landformProvenance[k];
    CHECK(rec.name == expected_names[k]);
    const bool should_apply =
        rec.name == applied_names[0] || rec.name == applied_names[1];
    CHECK(rec.status == (should_apply ? "applied" : "skipped"));
  }
  CHECK(ex.landformsExtras.hasLandformClass);
  CHECK(ex.landformsExtras.hasLandformClassifier);
  REQUIRE(ex.landformsExtras.landformClass.size() == 15);
  REQUIRE(ex.landformsExtras.landformClass[0].size() == 30);
  CHECK_FALSE(ex.landformsExtras.landformClassifierStats.empty());

  // determinism and "no extras" equivalence
  FieldExtras ex2;
  const PlanetSolution sol2 = solve_planet(kSeed, 360.0, 180.0, p, "pcg32", &ex2);
  CHECK(sameGrid(sol2.field, sol.field));
  CHECK(sol2.plates.size() == sol.plates.size());
  for (std::size_t k = 0; k < sol2.plates.size(); ++k) {
    CHECK(sol2.plates[k].crust == sol.plates[k].crust);
  }
  CHECK(sameLabels(ex2.labels, ex.labels));
  CHECK(approx(ex2.landFreeboardM, ex.landFreeboardM, 1e-12));
  const PlanetSolution sol_noextras = solve_planet(kSeed, 360.0, 180.0, p, "pcg32", nullptr);
  CHECK(sameGrid(sol_noextras.field, sol.field));
  const PlanetSolution sol_alias = solvePlanet(kSeed, 360.0, 180.0, p, "pcg32", nullptr);
  CHECK(sameGrid(sol_alias.field, sol.field));
  const PlanetSolution sol_other = solve_planet(0x5eeeULL, 360.0, 180.0, p, "pcg32", nullptr);
  CHECK_FALSE(sameGrid(sol_other.field, sol.field));
}

TEST_CASE("field: solve_planet with landforms disabled") {
  constexpr std::uint64_t kSeed = 0x5eedULL;
  PlanetParams p;
  p.plates_min = 6;
  p.plates_max = 10;
  p.grid = std::array<int, 2>{30, 15};
  p.land_fraction = 0.32;
  p.landforms_enabled = false;

  FieldExtras ex;
  const PlanetSolution sol = solve_planet(kSeed, 360.0, 180.0, p, "pcg32", &ex);
  CHECK(ex.pluginsApplied.empty());
  CHECK(ex.landformsExtras.landforms.empty());
  CHECK(ex.landformsExtras.pluginSummaries.empty());
  CHECK(ex.landformsExtras.landformProvenance.empty());
  CHECK(ex.landformsExtras.hasLandformClass);
  CHECK(ex.landformsExtras.hasLandformClassifier);
  REQUIRE(ex.landformsExtras.landformClass.size() == 15);
  REQUIRE(ex.landformsExtras.landformClass[0].size() == 30);

  const FieldGrid& field = sol.field;
  REQUIRE(field.size() == 16);
  REQUIRE(field[0].size() == 31);
  const GridStats st = statsOf(field);
  CHECK(st.finite);
  CHECK(approx(st.sum, -1689477.2105278592, 1e-9));
  CHECK(approx(field[0][15], -3673.9353687691387, 1e-9));
  CHECK(approx(field[7][15], 498.5100746161379, 1e-9));
  CHECK(approx(field[15][15], -3146.493730712012, 1e-9));
  CHECK(st.min > -12000.0);
  CHECK(st.max < 12000.0);
  CHECK(st.max - st.min > 1000.0);
  CHECK(polesConstant(field, 1e-9));
  CHECK(longitudeWrap(field, 1e-9));
  const double lf = land_fraction_of(field);
  CHECK(lf > 0.30);
  CHECK(lf < 0.34);
  CHECK(approx(ex.landFreeboardM, -924.5049001636221, 1e-9));
}



