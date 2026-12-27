#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

// W28o: C++20 header-only port golden tests for
//   climate/orbit.hpp + climate/insolation_orbit.hpp
// (PORT of tools/planet-gen/planetgen/orbit.py and the orbit block of
//  tools/planet-gen/planetgen/climate/insolation.py).
//
// Golden numbers were produced by the Python reference
// (W:\Python\Python311\python.exe, PYTHONPATH=...\repos\...\tools\planet-gen)
// for the exact scenarios below. Checks mirror
// tests/test_climate_insolation_orbit.py (e=0/obl=0, e=0/obl=23.44, e>0 phase/
// amplitude, tidal_lock, validation, mesh wrapper, regression vs fixed-sector).

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/insolation.hpp"
#include "riftfall/sgm/climate/insolation_orbit.hpp"
#include "riftfall/sgm/climate/orbit.hpp"

#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

namespace clim = riftfall::sgm::climate;
namespace ins = clim::insolation;
namespace orb = clim::orbit;

namespace {

using VecD = std::vector<double>;

VecD linspace(double a, double b, int n) {
    VecD out(static_cast<std::size_t>(n), 0.0);
    if (n <= 1) {
        if (n == 1) out[0] = a;
        return out;
    }
    const double step = (b - a) / static_cast<double>(n - 1);
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] = a + step * static_cast<double>(i);
    }
    return out;
}

// 180 cell-center latitudes north -> south (89.5 .. -89.5), and 180 longitudes.
VecD latGrid180() { return linspace(89.5, -89.5, 180); }
VecD lonGrid180() { return linspace(-179.0, 179.0, 180); }

double areaMeanCells(const VecD& values, const VecD& latDeg) {
    double totalW = 0.0;
    double num = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double w = std::cos(latDeg[i] * clim::kDegToRad);
        totalW += w;
        num += values[i] * w;
    }
    return num / totalW;
}

double maxAbsDiff(const VecD& a, const VecD& b) {
    double m = 0.0;
    const std::size_t n = a.size() < b.size() ? a.size() : b.size();
    for (std::size_t i = 0; i < n; ++i) {
        const double d = std::abs(a[i] - b[i]);
        if (d > m) m = d;
    }
    return m;
}

VecD monthlyRow(const VecD& monthly, int month, int n) {
    VecD row(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        row[static_cast<std::size_t>(i)] =
            monthly[static_cast<std::size_t>(month) * static_cast<std::size_t>(n) +
                    static_cast<std::size_t>(i)];
    }
    return row;
}

double meanOf(const VecD& v) {
    double s = 0.0;
    for (double x : v) s += x;
    return s / static_cast<double>(v.size());
}

VecD pickWhere(const VecD& values, const VecD& latDeg, bool north30) {
    VecD out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const bool take = north30 ? (latDeg[i] > 30.0) : (latDeg[i] < -30.0);
        if (take) out.push_back(values[i]);
    }
    return out;
}

clim::CellGraph makeFakeGraph(const VecD& lat, const VecD& lon) {
    clim::CellGraph g;
    const int n = static_cast<int>(lat.size());
    g.center_lat_deg = lat;
    g.center_lon_deg = lon;
    g.area_m2.assign(static_cast<std::size_t>(n), 1.0);
    return g;
}

} // namespace

TEST_CASE("orbit config defaults and round-trip") {
    const clim::OrbitConfig c(0.0167, 23.44, 102.9, 365.25, 1361.0);
    CHECK(c.eccentricity == doctest::Approx(0.0167));
    CHECK(c.obliquityDeg == doctest::Approx(23.44));
    CHECK(c.perihelionLongitudeDeg == doctest::Approx(102.9));
    CHECK(c.periodDays == doctest::Approx(365.25));
    CHECK(c.solarConstantWm2 == doctest::Approx(1361.0));

    const VecD b = c.monthBoundariesDays();
    CHECK(b.size() == 13);
    CHECK(b[0] == doctest::Approx(0.0));
    CHECK(b[1] == doctest::Approx(30.4375));
    CHECK(b[2] == doctest::Approx(60.875));
    CHECK(b[12] == doctest::Approx(365.25));

    const VecD w = c.monthWeights();
    CHECK(w.size() == 12);
    double sumW = 0.0;
    for (double x : w) sumW += x;
    CHECK(sumW == doctest::Approx(1.0));
    CHECK(w[0] == doctest::Approx(1.0 / 12.0));
    CHECK(w[11] == doctest::Approx(1.0 / 12.0));
}

TEST_CASE("orbit from_params helper") {
    clim::OrbitParams p;
    p.rotationAxisTiltDeg = 23.44;
    p.orbitEccentricity = 0.1;
    p.orbitPerihelionLongitudeDeg = 90.0;
    p.orbitPeriodDays = 400.0;
    p.starLuminosityLsun = 2.0;
    p.starDistanceAu = 2.0;
    p.s0Scale = 0.5;
    const clim::OrbitConfig c = clim::OrbitConfig::fromParams(p);
    CHECK(c.obliquityDeg == doctest::Approx(23.44));
    CHECK(c.eccentricity == doctest::Approx(0.1));
    CHECK(c.perihelionLongitudeDeg == doctest::Approx(90.0));
    CHECK(c.periodDays == doctest::Approx(400.0));
    // S0 = 1361 * 2 / 4 * 0.5 = 340.25
    CHECK(c.solarConstantWm2 == doctest::Approx(340.25));
}

TEST_CASE("orbit kepler and angle helpers") {
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, 1361.0);
    const clim::OrbitConfig orbitE1(0.1, 23.44, 0.0, 365.25, 1361.0);

    const double eAnom = clim::OrbitConfig::solve_eccentric_anomaly(
        100.0 * clim::kDegToRad, 0.1);
    CHECK(eAnom == doctest::Approx(1.8416826624200682).epsilon(1e-12));

    // e=0: mean anomaly maps to same true/solar longitude.
    CHECK(orbit23.meanAnomalyDeg(100.0) == doctest::Approx(98.56262833675564).epsilon(1e-12));
    CHECK(orbit23.trueAnomalyDegFromMean(100.0) == doctest::Approx(100.0).epsilon(1e-9));
    CHECK(orbit23.solarLongitudeDeg(100.0) == doctest::Approx(100.0).epsilon(1e-9));

    // e=0.1: Kepler shifts true anomaly / solar longitude / flux.
    CHECK(orbitE1.trueAnomalyDegFromMean(100.0) == doctest::Approx(110.97777806171158).epsilon(1e-9));
    CHECK(orbitE1.solarLongitudeDeg(100.0) == doctest::Approx(110.97777806171158).epsilon(1e-9));
    CHECK(orbitE1.rOverA(30.0 * clim::kDegToRad) == doctest::Approx(0.911096710352988).epsilon(1e-12));
    CHECK(orbitE1.fluxAtSolarLongitude(30.0) == doctest::Approx(1639.5669981737824).epsilon(1e-9));

    // Declination/daily mean (e=0 reference values).
    CHECK(orbit23.declinationDeg(90.0) == doctest::Approx(23.44).epsilon(1e-12));
    CHECK(orbit23.dailyMeanFlux(45.0, 90.0) == doctest::Approx(499.3191738512338).epsilon(1e-9));
}

TEST_CASE("orbit e=0 obl=0: constant monthly, S0*cos(lat)/pi, area mean S0/4") {
    const double s0 = 1361.0;
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbit0(0.0, 0.0, 0.0, 365.25, s0);

    const ins::OrbitInsolationCellsResult out =
        ins::insolationCellsOrbit(lat, lon, orbit0, false, 0.0, 0.0, 8);

    CHECK(out.monthly.size() == static_cast<std::size_t>(12) * lat.size());
    CHECK(out.annual.size() == lat.size());
    CHECK(out.monthBoundariesDays.size() == 13);
    CHECK(out.monthWeights.size() == 12);

    double sumW = 0.0;
    for (double x : out.monthWeights) sumW += x;
    CHECK(sumW == doctest::Approx(1.0).epsilon(1e-12));

    const VecD m0 = monthlyRow(out.monthly, 0, static_cast<int>(lat.size()));
    const VecD m5 = monthlyRow(out.monthly, 5, static_cast<int>(lat.size()));
    CHECK(maxAbsDiff(m0, m5) < 1e-9);

    // Golden spot values from Python.
    CHECK(out.monthly[0] == doctest::Approx(3.7805075714433043).epsilon(1e-12));
    CHECK(out.monthly[89] == doctest::Approx(433.2032594153247).epsilon(1e-12));
    CHECK(out.monthly[179] == doctest::Approx(3.7805075714433043).epsilon(1e-12));
    CHECK(out.monthly[static_cast<std::size_t>(5) * lat.size() + 45] ==
          doctest::Approx(308.99418490478587).epsilon(1e-12));
    CHECK(out.annual[0] == doctest::Approx(3.780507571443304).epsilon(1e-12));
    CHECK(out.annual[90] == doctest::Approx(433.20325941532457).epsilon(1e-12));

    // Monthly = S0*cos(lat)/pi.
    for (std::size_t i = 0; i < lat.size(); ++i) {
        const double expected = s0 * std::cos(lat[i] * clim::kDegToRad) / clim::kPi;
        CHECK(m0[i] == doctest::Approx(expected).epsilon(1e-9));
    }

    const double mean0 = areaMeanCells(out.annual, lat);
    CHECK(std::abs(mean0 - s0 / 4.0) <= 0.001 * s0 / 4.0);
}

TEST_CASE("orbit e=0 obl=23.44: seasons, anti-phase, amplitude") {
    const double s0 = 1361.0;
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, s0);

    const ins::OrbitInsolationCellsResult out =
        ins::insolationCellsOrbit(lat, lon, orbit23, false, 0.0, 0.0, 8);
    const VecD m3 = monthlyRow(out.monthly, 3, static_cast<int>(lat.size()));
    const VecD m9 = monthlyRow(out.monthly, 9, static_cast<int>(lat.size()));

    CHECK(out.monthly.size() == static_cast<std::size_t>(12) * lat.size());

    const double northSummer = meanOf(pickWhere(m3, lat, true));
    const double northWinter = meanOf(pickWhere(m9, lat, true));
    const double southSummer = meanOf(pickWhere(m9, lat, false));
    const double southWinter = meanOf(pickWhere(m3, lat, false));
    CHECK(northSummer > northWinter);
    CHECK(southSummer > southWinter);
    CHECK(meanOf(pickWhere(m3, lat, true)) > meanOf(pickWhere(m3, lat, false)));
    CHECK(meanOf(pickWhere(m9, lat, false)) > meanOf(pickWhere(m9, lat, true)));

    double maxAmp = 0.0;
    for (std::size_t i = 0; i < lat.size(); ++i) {
        double lo = out.monthly[i];
        double hi = out.monthly[i];
        for (int m = 1; m < 12; ++m) {
            const double v = out.monthly[static_cast<std::size_t>(m) * lat.size() + i];
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        const double amp = hi - lo;
        if (amp > maxAmp) maxAmp = amp;
    }
    CHECK(maxAmp > 50.0);

    // Golden spot values.
    CHECK(out.monthly[0] == doctest::Approx(138.54637687273853).epsilon(1e-9));
    CHECK(out.monthly[static_cast<std::size_t>(3) * lat.size() + 30] ==
          doctest::Approx(478.1164444342027).epsilon(1e-9));
    CHECK(out.monthly[static_cast<std::size_t>(9) * lat.size() + 150] ==
          doctest::Approx(477.2708406623233).epsilon(1e-9));
    CHECK(out.monthly[static_cast<std::size_t>(6) * lat.size() + 89] ==
          doctest::Approx(429.62630971316105).epsilon(1e-9));
    CHECK(out.annual[45] == doctest::Approx(309.1112354417767).epsilon(1e-9));
}

TEST_CASE("orbit e>0: perihelion phase shifts distribution, area mean ~ S0/(4*sqrt(1-e^2))") {
    const double s0 = 1361.0;
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbitE1(0.1, 23.44, 0.0, 365.25, s0);
    const clim::OrbitConfig orbitE2(0.1, 23.44, 180.0, 365.25, s0);

    const VecD mE1 = ins::monthlyFluxCellsOrbit(lat, lon, orbitE1, false, 0.0, 0.0, 8);
    const VecD mE2 = ins::monthlyFluxCellsOrbit(lat, lon, orbitE2, false, 0.0, 0.0, 8);

    const double maxDiff = maxAbsDiff(mE1, mE2);
    CHECK(maxDiff > 1.0);

    // Golden spots.
    CHECK(mE1[0] == doctest::Approx(202.9143069708607).epsilon(1e-9));
    CHECK(mE1[static_cast<std::size_t>(2) * lat.size() + 60] ==
          doctest::Approx(504.910739686148).epsilon(1e-9));
    CHECK(mE2[static_cast<std::size_t>(2) * lat.size() + 60] ==
          doctest::Approx(233.2391395561878).epsilon(1e-9));
    CHECK(maxDiff == doctest::Approx(551.6820837142615).epsilon(1e-6));

    // Annual area mean.
    VecD annualE1(static_cast<std::size_t>(lat.size()), 0.0);
    for (int m = 0; m < 12; ++m) {
        for (std::size_t i = 0; i < lat.size(); ++i) {
            annualE1[i] += mE1[static_cast<std::size_t>(m) * lat.size() + i];
        }
    }
    for (std::size_t i = 0; i < lat.size(); ++i) annualE1[i] /= 12.0;
    const double meanE1 = areaMeanCells(annualE1, lat);
    const double expectedE1 = (s0 / 4.0) / std::sqrt(1.0 - 0.1 * 0.1);
    CHECK(std::abs(meanE1 - expectedE1) <= 0.01 * expectedE1);
    CHECK(meanE1 == doctest::Approx(341.9619389115866).epsilon(1e-9));
}

TEST_CASE("orbit tidal_lock: 12 identical rows, matches tidalLockedCells with orbit S0") {
    const double s0 = 1361.0;
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, s0);

    const ins::OrbitInsolationCellsResult out =
        ins::insolationCellsOrbit(lat, lon, orbit23, true, 15.0, 30.0, 8);
    CHECK(out.monthly.size() == static_cast<std::size_t>(12) * lat.size());

    const VecD row0 = monthlyRow(out.monthly, 0, static_cast<int>(lat.size()));
    for (int m = 1; m < 12; ++m) {
        const VecD rowM = monthlyRow(out.monthly, m, static_cast<int>(lat.size()));
        CHECK(maxAbsDiff(row0, rowM) < 1e-12);
    }

    const VecD refTl = ins::tidalLockedCells(lat, lon, 15.0, 30.0, s0);
    CHECK(maxAbsDiff(row0, refTl) < 1e-12);

    CHECK(row0[0] == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(row0[90] == doctest::Approx(1147.0646614800394).epsilon(1e-9));
    CHECK(row0[179] == doctest::Approx(292.09448857840124).epsilon(1e-9));
}

TEST_CASE("orbit insolation validation and annual shape") {
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbit0(0.0, 0.0, 0.0, 365.25, 1361.0);

    VecD latBadSize = lat;
    latBadSize.resize(10);
    CHECK_THROWS_AS(ins::monthlyFluxCellsOrbit(latBadSize, lon, orbit0),
                    std::invalid_argument);

    VecD latNan = lat;
    latNan[0] = std::nan("");
    CHECK_THROWS_AS(ins::monthlyFluxCellsOrbit(latNan, lon, orbit0),
                    std::invalid_argument);

    VecD lonInf = lon;
    lonInf[5] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(ins::monthlyFluxCellsOrbit(lat, lonInf, orbit0),
                    std::invalid_argument);

    const VecD ann = ins::annualFluxCellsOrbit(lat, lon, orbit0);
    CHECK(ann.size() == lat.size());
}

TEST_CASE("orbit insolation_mesh_orbit matches cells and exposes boundaries/weights") {
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const VecD lat20(lat.begin(), lat.begin() + 20);
    const VecD lon20(lon.begin(), lon.begin() + 20);
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, 1361.0);

    const clim::CellGraph graph = makeFakeGraph(lat20, lon20);
    const ins::OrbitInsolationCellsResult outMesh =
        ins::insolationMeshOrbit(graph, orbit23, false, 0.0, 0.0, 8);
    const ins::OrbitInsolationCellsResult outCells =
        ins::insolationCellsOrbit(lat20, lon20, orbit23, false, 0.0, 0.0, 8);

    CHECK(outMesh.annual.size() == outCells.annual.size());
    CHECK(outMesh.monthly.size() == outCells.monthly.size());
    CHECK(maxAbsDiff(outMesh.annual, outCells.annual) < 1e-12);
    CHECK(maxAbsDiff(outMesh.monthly, outCells.monthly) < 1e-12);
    CHECK(outMesh.monthBoundariesDays.size() == outCells.monthBoundariesDays.size());
    CHECK(outMesh.monthWeights.size() == outCells.monthWeights.size());
    for (std::size_t i = 0; i < outMesh.monthBoundariesDays.size(); ++i) {
        CHECK(outMesh.monthBoundariesDays[i] ==
              doctest::Approx(outCells.monthBoundariesDays[i]).epsilon(1e-15));
    }
    for (std::size_t i = 0; i < outMesh.monthWeights.size(); ++i) {
        CHECK(outMesh.monthWeights[i] ==
              doctest::Approx(outCells.monthWeights[i]).epsilon(1e-15));
    }

    CHECK(outMesh.annual[0] == doctest::Approx(172.35403923121524).epsilon(1e-9));
    CHECK(outMesh.monthly[static_cast<std::size_t>(3) * 20 + 10] ==
          doctest::Approx(508.42322393615996).epsilon(1e-9));
}

TEST_CASE("orbit regression: e=0 fixed-sector monthly_mean_flux == orbit.monthly_mean_flux") {
    const double s0 = 1361.0;
    const VecD lat = latGrid180();
    const VecD lon = lonGrid180();
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, s0);

    const VecD oldMonthly = ins::monthlyMeanFlux(lat, 23.44, s0, 0.0, 8);
    const VecD newMonthly = orbit23.monthlyMeanFlux(lat, 8);
    CHECK(oldMonthly.size() == newMonthly.size());
    CHECK(maxAbsDiff(oldMonthly, newMonthly) < 1e-9);

    // Smoke: old insolation_cells shape.
    const ins::InsolationCellsResult oldCells =
        ins::insolationCells(lat, lon, 23.44, s0, 0.0, false, 0.0, 0.0, 8);
    CHECK(oldCells.annual.size() == lat.size());
    CHECK(oldCells.monthly.size() == static_cast<std::size_t>(12) * lat.size());

    // Old tidal_lock: 12 identical rows.
    const VecD lat10(lat.begin(), lat.begin() + 10);
    const VecD lon10(lon.begin(), lon.begin() + 10);
    const ins::InsolationCellsResult oldTl =
        ins::insolationCells(lat10, lon10, 23.44, s0, 0.0, true, 0.0, 0.0, 8);
    const VecD row0 = monthlyRow(oldTl.monthly, 0, 10);
    for (int m = 1; m < 12; ++m) {
        CHECK(maxAbsDiff(row0, monthlyRow(oldTl.monthly, m, 10)) < 1e-12);
    }
}

TEST_CASE("orbit annual_mean_flux vector and validation") {
    const VecD lat = latGrid180();
    const clim::OrbitConfig orbit23(0.0, 23.44, 0.0, 365.25, 1361.0);
    const VecD am = orbit23.annualMeanFlux(lat, 8);
    CHECK(am.size() == lat.size());
    CHECK(am[0] == doctest::Approx(172.35403923121524).epsilon(1e-9));
    CHECK(am[90] == doctest::Approx(415.5224051406413).epsilon(1e-9));

    // Validation errors.
    CHECK_THROWS_AS(clim::OrbitConfig(-0.1, 23.0, 0.0, 365.0, 1361.0), std::invalid_argument);
    CHECK_THROWS_AS(clim::OrbitConfig(0.1, 100.0, 0.0, 365.0, 1361.0), std::invalid_argument);
    CHECK_THROWS_AS(clim::OrbitConfig(0.1, 23.0, 360.0, 365.0, 1361.0), std::invalid_argument);
    CHECK_THROWS_AS(clim::OrbitConfig(0.1, 23.0, 0.0, 0.0, 1361.0), std::invalid_argument);
    CHECK_THROWS_AS(clim::OrbitConfig(0.1, 23.0, 0.0, 365.0, 0.0), std::invalid_argument);

    const clim::OrbitConfig ok(0.0, 0.0, 0.0, 365.25, 1361.0);
    CHECK_THROWS_AS(ok.monthlyMeanFlux(VecD{}, 8), std::invalid_argument);
    VecD badLat = {0.0, std::nan("")};
    CHECK_THROWS_AS(ok.monthlyMeanFlux(badLat, 8), std::invalid_argument);
    VecD outOfRange = {0.0, 91.0};
    CHECK_THROWS_AS(ok.monthlyMeanFlux(outOfRange, 8), std::invalid_argument);
    CHECK_THROWS_AS(ok.monthlyMeanFlux(VecD{0.0}, 0), std::invalid_argument);
}
