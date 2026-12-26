#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/terrain_flow.hpp"
#include "riftfall/sgm/climate/wind.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <algorithm>
#include <vector>

using namespace riftfall::sgm::climate;
using riftfall::sgm::climate::wind::ThermalWindCellsResult;
using riftfall::sgm::climate::wind::ThermalWindGridResult;

namespace {

CellGraph makeGraph() {
    CellGraph g;
    g.radius_m = kEarthRadiusM;

    static const std::vector<double> area = {12957030262255.355,10112797003510.639,10112797003510.637,12957030262255.354,12957030262255.354,12957030262255.355,12957030262255.355,10112797003510.637,10112797003510.637,12957030262255.354,12957030262255.354,12957030262255.355,12957030262255.354,12957030262255.354,12957030262255.354,12957030262255.354,12957030262255.355,12957030262255.355,10112797003510.639,10112797003510.639,12957030262255.355,12957030262255.355,10112797003510.639,10112797003510.639,12957030262255.355,12957030262255.354,12957030262255.355,12957030262255.354,12957030262255.354,12957030262255.355,12957030262255.354,12957030262255.355,12957030262255.355,10112797003510.637,10112797003510.637,12957030262255.355,12957030262255.355,12957030262255.354,12957030262255.355,10112797003510.64,10112797003510.637,12957030262255.355};
    static const std::vector<double> lon = {-180.0,-180.0,-180.0,-148.282525588539,-148.282525588539,148.282525588539,148.282525588539,-121.717474411461,121.71747441146101,-148.282525588539,-148.282525588539,148.282525588539,148.282525588539,-110.90515744788931,-110.90515744788931,110.90515744788934,110.90515744788934,-90.0,-90.0,-90.0,0.0,0.0,90.0,90.0,90.0,-69.0948425521107,-69.0948425521107,69.09484255211072,69.09484255211072,-31.717474411461012,-31.717474411461012,31.717474411461012,31.717474411461012,-58.28252558853899,58.28252558853899,-31.717474411461012,-31.717474411461012,31.717474411461012,31.717474411461012,0.0,0.0,0.0};
    static const std::vector<double> lat = {0.0,-31.717474411461005,31.717474411461005,-18.000000000000004,18.000000000000004,-18.000000000000004,18.000000000000004,0.0,0.0,-54.00000000000001,54.00000000000001,-54.00000000000001,54.00000000000001,-30.000000000000004,30.000000000000004,-30.000000000000004,30.000000000000004,0.0,-58.282525588538995,58.282525588538995,-90.0,90.0,-58.282525588538995,58.282525588538995,0.0,-30.000000000000004,30.000000000000004,-30.000000000000004,30.000000000000004,-54.00000000000001,54.00000000000001,-54.00000000000001,54.00000000000001,0.0,0.0,-18.000000000000004,18.000000000000004,-18.000000000000004,18.000000000000004,-31.717474411461005,31.717474411461005,0.0};
    static const std::vector<int> ea = {0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,5,5,5,5,6,6,6,7,7,7,8,8,8,9,9,9,9,10,10,10,10,11,11,11,12,12,12,13,13,13,14,14,14,15,15,15,16,16,16,17,17,17,18,18,18,19,19,19,20,20,20,21,21,21,22,22,23,23,24,24,24,25,25,25,26,26,26,27,27,27,28,28,28,29,29,29,30,30,30,31,31,32,32,33,33,34,34,35,35,35,36,36,37,37,37,38,38,39,40};
    static const std::vector<int> eb = {1,2,3,4,5,6,3,5,9,11,4,6,10,12,4,7,9,13,7,10,14,6,8,11,15,8,12,16,13,14,17,15,16,24,11,13,18,20,12,14,19,21,15,20,22,16,21,23,17,18,25,17,19,26,22,24,27,23,24,28,25,26,33,20,25,29,21,26,30,22,29,31,23,30,32,27,31,28,32,27,28,34,29,33,35,30,33,36,31,34,37,32,34,38,31,35,39,32,36,40,37,39,38,40,35,36,37,38,36,39,41,40,41,38,39,41,40,41,41,41};
    static const std::vector<double> el = {3526822.240533075,3526822.240533075,4003017.359204115,4003017.359204115,4003017.359204115,4003017.359204115,3526822.2405330758,3526822.2405330758,3526822.240533075,3526822.240533075,3526822.2405330758,3526822.2405330758,3526822.240533075,3526822.240533075,4003017.3592041144,3526822.240533075,4003017.3592041144,4003017.3592041144,3526822.240533075,4003017.3592041144,4003017.3592041144,4003017.3592041144,3526822.240533075,4003017.3592041144,4003017.3592041144,3526822.240533075,4003017.3592041144,4003017.3592041144,3526822.2405330758,3526822.2405330758,3526822.240533075,3526822.2405330758,3526822.2405330758,3526822.240533075,4003017.3592041144,4003017.3592041144,3526822.2405330758,4003017.359204115,4003017.3592041144,4003017.3592041144,3526822.2405330758,4003017.359204115,4003017.3592041144,4003017.359204115,3526822.2405330758,4003017.3592041144,4003017.359204115,3526822.2405330758,4003017.359204115,3526822.240533075,4003017.3592041144,4003017.359204115,3526822.240533075,4003017.3592041144,3526822.240533075,4003017.359204115,4003017.3592041144,3526822.240533075,4003017.359204115,4003017.3592041144,4003017.359204115,4003017.359204115,3526822.240533075,3526822.240533075,3526822.240533075,3526822.2405330758,3526822.240533075,3526822.240533075,3526822.2405330758,3526822.240533075,4003017.359204115,4003017.359204115,3526822.240533075,4003017.359204115,4003017.359204115,3526822.240533075,3526822.2405330758,3526822.240533075,3526822.2405330758,4003017.359204115,4003017.359204115,3526822.240533075,4003017.3592041144,3526822.2405330758,4003017.3592041144,4003017.3592041144,3526822.2405330758,4003017.3592041144,4003017.3592041144,3526822.2405330758,4003017.3592041144,4003017.3592041144,3526822.2405330758,4003017.3592041144,4003017.3592041144,4003017.3592041144,3526822.240533075,4003017.3592041144,4003017.3592041144,3526822.240533075,4003017.3592041144,3526822.240533075,4003017.3592041144,3526822.240533075,3526822.240533075,3526822.240533075,3526822.240533075,3526822.240533075,4003017.3592041144,3526822.2405330758,4003017.359204115,3526822.2405330758,4003017.359204115,4003017.3592041144,3526822.2405330758,4003017.359204115,3526822.2405330758,4003017.359204115,3526822.240533075,3526822.240533075};
    static const std::vector<double> es = {2299850.403200455,2299850.403200022,2198937.610134992,2198937.610135063,2198937.6101349345,2198937.6101350067,2299850.4032002836,2299850.4032000587,2299850.403200216,2299850.4032001765,2299850.403200422,2299850.403200191,2299850.403200297,2299850.4032002646,2198937.610135101,2299850.403200219,2198937.610134889,2198937.6101350426,2299850.4032001463,2198937.610134914,2198937.6101348978,2198937.6101349,2299850.4032003297,2198937.6101350845,2198937.610135105,2299850.4032002576,2198937.610135108,2198937.6101349546,2299850.403200038,2299850.4032003516,2299850.4032004485,2299850.4032001263,2299850.403200441,2299850.4032000294,2198937.610135101,2198937.6101350267,2299850.4031999228,2198937.6101349485,2198937.6101348996,2198937.6101349923,2299850.403200253,2198937.610135,2198937.6101350044,2198937.6101349997,2299850.4032002804,2198937.6101349685,2198937.6101349494,2299850.4032002822,2198937.6101349504,2299850.4032004387,2198937.6101348996,2198937.6101349974,2299850.4032002124,2198937.6101351003,2299850.4032002646,2198937.610135,2198937.6101348996,2299850.403200041,2198937.6101350496,2198937.6101351003,2198937.610135,2198937.6101350496,2299850.4032000294,2299850.40320045,2299850.4032002646,2299850.4032002236,2299850.4032000294,2299850.403200041,2299850.4032005533,2299850.403200029,2198937.6101349974,2198937.6101350496,2299850.403200449,2198937.61013505,2198937.6101349974,2299850.4032004387,2299850.4032001947,2299850.4032002124,2299850.4032001975,2198937.6101349504,2198937.6101349974,2299850.4032004485,2198937.6101350044,2299850.4032001263,2198937.610135105,2198937.6101349685,2299850.403200441,2198937.6101349546,2198937.6101350267,2299850.403200038,2198937.6101350426,2198937.6101349923,2299850.4032003516,2198937.6101348978,2198937.610135101,2198937.6101350845,2299850.4032001765,2198937.6101348996,2198937.610135108,2299850.4032002646,2198937.610134889,2299850.403200216,2198937.610134914,2299850.403200297,2299850.4032003297,2299850.4032002576,2299850.403200219,2299850.4032001463,2198937.6101349,2299850.4032000587,2198937.6101349345,2299850.403200191,2198937.6101350067,2198937.610135101,2299850.4032002836,2198937.610134992,2299850.403200422,2198937.610135063,2299850.403200455,2299850.403200022};
    g.area_m2 = area;
    g.center_lon_deg = lon;
    g.center_lat_deg = lat;
    g.edge_a = ea;
    g.edge_b = eb;
    g.edge_length_m = el;
    g.edge_shared_m = es;
    return g;
}

std::vector<bool> waterMask(const std::vector<double>& lon_deg) {
    std::vector<bool> w(lon_deg.size(), false);
    for (std::size_t i = 0; i < lon_deg.size(); ++i) w[i] = std::cos(lon_deg[i] * kDegToRad) > 0.0;
    return w;
}

std::vector<double> temperatureField(const std::vector<double>& lat_deg, const std::vector<double>& /*lon_deg*/) {
    std::vector<double> t(lat_deg.size(), 0.0);
    for (std::size_t i = 0; i < lat_deg.size(); ++i) {
        const double latr = lat_deg[i] * kDegToRad;
        const double x = std::sin(latr);
        const double p2 = 0.5 * (3.0 * x * x - 1.0);
        t[i] = 15.0 - 35.0 * p2;
    }
    return t;
}

} // namespace


TEST_CASE("thermalWindCells matches Python golden (freq=2 icosphere)") {
    const CellGraph g = makeGraph();
    const auto t = temperatureField(g.center_lat_deg, g.center_lon_deg);
    const auto water = waterMask(g.center_lon_deg);
    const auto r = wind::thermalWindCells(g, t, water, g.center_lat_deg, g.center_lon_deg);

    CHECK(r.u.size() == 42);
    CHECK(r.v.size() == 42);
    CHECK(r.phi.size() == 42);
    CHECK(r.flux.size() == 120);
    CHECK(r.wind_kind.size() == 42);
    CHECK(r.solver_converged == true);
    CHECK(r.solver_iterations == 10);
    CHECK(r.clipped_cells == 0);

    CHECK(r.u[0] == doctest::Approx(-2.679321050442976).epsilon(1e-6));
    CHECK(r.u[1] == doctest::Approx(-0.5333345671786912).epsilon(1e-6));
    CHECK(r.u[2] == doctest::Approx(-0.6195046689490089).epsilon(1e-6));
    CHECK(r.u[3] == doctest::Approx(-2.16975101526973).epsilon(1e-6));
    CHECK(r.u[4] == doctest::Approx(-2.355175691534501).epsilon(1e-6));
    CHECK(r.v[0] == doctest::Approx(0.003698580324435488).epsilon(1e-6));
    CHECK(r.v[1] == doctest::Approx(0.019530736636574918).epsilon(1e-6));
    CHECK(r.v[2] == doctest::Approx(-0.0012974125075314684).epsilon(1e-6));
    CHECK(r.v[3] == doctest::Approx(0.2704350553012703).epsilon(1e-6));
    CHECK(r.v[4] == doctest::Approx(-0.27518278372736094).epsilon(1e-6));
    CHECK(r.phi[0] == doctest::Approx(129861.8201974204).epsilon(1e-6));
    CHECK(r.phi[1] == doctest::Approx(152888.37608683988).epsilon(1e-6));
    CHECK(r.phi[2] == doctest::Approx(18733.045657005758).epsilon(1e-6));
    CHECK(r.phi[3] == doctest::Approx(-745454.9938080186).epsilon(1e-6));
    CHECK(r.phi[4] == doctest::Approx(-842241.0022749437).epsilon(1e-6));
    CHECK(r.flux[0] == doctest::Approx(-97551.13981482695).epsilon(1e-5));
    CHECK(r.flux[1] == doctest::Approx(-3567.408602199692).epsilon(1e-5));
    CHECK(r.flux[2] == doctest::Approx(-4812560.482343492).epsilon(1e-5));
    CHECK(r.t_anomaly[0] == doctest::Approx(0.6266629872072116).epsilon(1e-6));
    CHECK(r.geopotential_m[0] == doctest::Approx(12.710073132686173).epsilon(1e-6));
    CHECK(r.u_zonal[0] == doctest::Approx(-0.0).epsilon(1e-6));
    CHECK(r.u_zonal[1] == doctest::Approx(1.0733126291998973).epsilon(1e-6));
    CHECK(r.div_ratio < 1e-8);
    CHECK(r.div_before_max == doctest::Approx(1.098933910537646e-06).epsilon(1e-5));
    CHECK(r.div_after_max < 1e-12);

    double maxSpeed = 0.0;
    for (std::size_t i = 0; i < r.u.size(); ++i) maxSpeed = std::max(maxSpeed, std::hypot(r.u[i], r.v[i]));
    CHECK(maxSpeed == doctest::Approx(2.6793236032333363).epsilon(1e-6));
    CHECK(maxSpeed <= 25.0 + 1e-9);
}


TEST_CASE("thermalWindCells divergence after projection near zero and phi mean zero") {
    const CellGraph g = makeGraph();
    const auto t = temperatureField(g.center_lat_deg, g.center_lon_deg);
    const auto water = waterMask(g.center_lon_deg);
    const auto r = wind::thermalWindCells(g, t, water, g.center_lat_deg, g.center_lon_deg);

    auto divAfter = divergence(g, r.flux);
    double maxDiv = 0.0;
    for (double d : divAfter) maxDiv = std::max(maxDiv, std::abs(d));
    CHECK(maxDiv < 1e-10);

    double sumA = 0.0, sumPhiA = 0.0;
    for (std::size_t i = 0; i < g.area_m2.size(); ++i) { sumA += g.area_m2[i]; sumPhiA += g.area_m2[i] * r.phi[i]; }
    CHECK(std::abs(sumPhiA / sumA) < 1e-6);

    int c1=0,c2=0,c3=0,c5=0;
    for (auto k : r.wind_kind) { if (k==1) ++c1; else if (k==2) ++c2; else if (k==3) ++c3; else if (k==5) ++c5; }
    CHECK(c1 == 8);
    CHECK(c2 == 24);
    CHECK(c3 == 2);
    CHECK(c5 == 8);
}

TEST_CASE("thermalWindCells is deterministic") {
    const CellGraph g = makeGraph();
    const auto t = temperatureField(g.center_lat_deg, g.center_lon_deg);
    const auto water = waterMask(g.center_lon_deg);
    const auto a = wind::thermalWindCells(g, t, water, g.center_lat_deg, g.center_lon_deg);
    const auto b = wind::thermalWindCells(g, t, water, g.center_lat_deg, g.center_lon_deg);
    CHECK(a.u == b.u);
    CHECK(a.v == b.v);
    CHECK(a.phi == b.phi);
    CHECK(a.flux == b.flux);
    CHECK(a.wind_kind == b.wind_kind);
}

TEST_CASE("thermalWindCells rejects bad inputs") {
    const CellGraph g = makeGraph();
    const auto t = temperatureField(g.center_lat_deg, g.center_lon_deg);
    const auto water = waterMask(g.center_lon_deg);
    auto tbad = t; tbad[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS((void)wind::thermalWindCells(g, tbad, water, g.center_lat_deg, g.center_lon_deg), std::invalid_argument);
    std::vector<double> shortT(t.begin(), t.end()-1);
    CHECK_THROWS_AS((void)wind::thermalWindCells(g, shortT, water, g.center_lat_deg, g.center_lon_deg), std::invalid_argument);
    std::vector<bool> shortW(water.begin(), water.end()-1);
    CHECK_THROWS_AS((void)wind::thermalWindCells(g, t, shortW, g.center_lat_deg, g.center_lon_deg), std::invalid_argument);
    CHECK_THROWS_AS((void)wind::thermalWindCells(g, t, water, g.center_lat_deg, g.center_lon_deg, 86400.0, 9.81, "BAD"), std::invalid_argument);
}


TEST_CASE("terrain flow grid reduces ridge speed (golden from Python)") {
    const int ny = 18, nx = 36;
    std::vector<double> lat(ny);
    for (int j=0;j<ny;++j) lat[j] = 85.0 - (170.0 * j / (ny-1));
    std::vector<double> t(static_cast<std::size_t>(ny*nx), 0.0);
    std::vector<bool> water(static_cast<std::size_t>(ny*nx), false);
    for (int j=0;j<ny;++j) {
        const double v = 15.0 - 30.0 * std::pow(std::sin(lat[j]*kDegToRad), 2);
        for (int i=0;i<nx;++i) t[static_cast<std::size_t>(j)*nx+i] = v;
    }
    std::vector<double> flat(static_cast<std::size_t>(ny*nx), 0.0);
    std::vector<double> mountains = flat;
    for (int j=0;j<ny;++j) for (int i=10;i<14;++i) mountains[static_cast<std::size_t>(j)*nx+i] = 4000.0;
    std::vector<double> basin = flat;
    for (int j=7;j<11;++j) for (int i=20;i<26;++i) basin[static_cast<std::size_t>(j)*nx+i] = -300.0;

    auto base = wind::thermalWindGrid(t, water, lat, ny, nx, kEarthRadiusM, 86400.0, wind::kGravityDefault, wind::kModeSphericalProxy, wind::kU0Default, wind::kSpeedLimitMs, &flat, false);
    auto terr = wind::thermalWindGrid(t, water, lat, ny, nx, kEarthRadiusM, 86400.0, wind::kGravityDefault, wind::kModeSphericalProxy, wind::kU0Default, wind::kSpeedLimitMs, &mountains, true);
    auto basinOut = wind::thermalWindGrid(t, water, lat, ny, nx, kEarthRadiusM, 86400.0, wind::kGravityDefault, wind::kModeSphericalProxy, wind::kU0Default, wind::kSpeedLimitMs, &basin, true);

    auto mean = [&](const std::vector<double>& u, const std::vector<double>& vv, auto maskFn) {
        double s=0; int c=0; for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) if (maskFn(j,i)) { s+=std::hypot(u[j*nx+i], vv[j*nx+i]); ++c; } return s/std::max(1,c);
    };
    const double baseRidge = mean(base.u, base.v, [&](int, int i){ return i>=10 && i<14; });
    const double terrRidge = mean(terr.u, terr.v, [&](int, int i){ return i>=10 && i<14; });
    double basinMean=0, terrMean=0; for(std::size_t k=0;k<terr.u.size();++k){ basinMean+=std::hypot(basinOut.u[k],basinOut.v[k]); terrMean+=std::hypot(terr.u[k],terr.v[k]); }
    basinMean/=terr.u.size(); terrMean/=terr.u.size();

    CHECK(terr.terrainInfluence.applied == true);
    CHECK(terrRidge < baseRidge);
    CHECK(std::abs(baseRidge - 3.9999999999999982) < 0.15);
    CHECK(std::abs(terrRidge - 1.760584924281507) < 0.15);
    CHECK(basinMean >= terrMean - 1e-6);
}


TEST_CASE("terrain flow cells: mountain barrier drag golden (1D)") {
    std::vector<double> u(10, 5.0), v(10, 0.0);
    std::vector<double> h = {0,0,1000,2000,3000,4000,3000,2000,1000,0};
    std::vector<double> slope(10,0.0), dhdx(10,0.0), dhdy(10,0.0), lat(10,0.0);
    auto plugins = terrain::defaultTerrainFlowPlugins();
    auto [summary, ok] = terrain::applyTerrainFlowCells(u, v, h, slope, dhdx, dhdy, lat, plugins);
    CHECK(ok);
    CHECK(summary.applied);
    CHECK(u[0] == doctest::Approx(5.0).epsilon(1e-12));
    CHECK(u[3] == doctest::Approx(4.0540540540540535).epsilon(1e-9));
    CHECK(u[5] == doctest::Approx(3.409090909090909).epsilon(1e-9));
    CHECK(u[9] == doctest::Approx(5.0).epsilon(1e-12));
    CHECK(summary.plugins.size() == 5);
}




