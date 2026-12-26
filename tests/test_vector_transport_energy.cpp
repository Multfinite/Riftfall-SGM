// tests/test_vector_transport_energy.cpp
// doctest port of planetgen tests/test_vector_energy_transport.py and
// tests/test_vector_transport_bridge.py against the C++20 header-only port
// (vector_regions/transport.hpp + vector_regions/domain_energy.hpp).
// Golden values were produced by the Python reference on the same fixtures
// (see Q:\Temp\Multfinite\opencode\w29c\gen_golden.py).
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/vector_regions/domain_energy.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/vector_regions/transport.hpp"

using namespace riftfall::sgm;
using namespace riftfall::sgm::vector_regions;

namespace {

bool closeVal(double a, double b, double rel, double abs_tol) {
    if (!std::isfinite(a) || !std::isfinite(b)) return false;
    return std::fabs(a - b) <= abs_tol + rel * std::fabs(b);
}

void expectVec(const std::vector<double>& got, const std::vector<double>& want,
               double rel = 1e-9, double abs_tol = 1e-9) {
    REQUIRE(got.size() == want.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        INFO("index " << i << " got " << got[i] << " want " << want[i] << " diff " << (got[i] - want[i]));
        CHECK(closeVal(got[i], want[i], rel, abs_tol));
    }
}

void expectVecInt(const std::vector<int>& got, const std::vector<int>& want) {
    REQUIRE(got.size() == want.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        INFO("index " << i);
        CHECK(got[i] == want[i]);
    }
}

double stdDev(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double mean = 0.0;
    for (double x : v) mean += x;
    mean /= static_cast<double>(v.size());
    double var = 0.0;
    for (double x : v) var += (x - mean) * (x - mean);
    return std::sqrt(var / static_cast<double>(v.size()));
}

// Single boundary edge graph for the conservative CFL test (Python
// test_vector_energy_transport.py:400). Domains 0/1, area 1000 / 1.
DomainGraph makeSingleEdge() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    Domain d0;
    d0.id = 0;
    d0.centroid_lon = 0.0;
    d0.centroid_lat = 0.0;
    d0.area_m2 = 1000.0;
    d0.neighbors = {1};
    Domain d1;
    d1.id = 1;
    d1.centroid_lon = 1.0;
    d1.centroid_lat = 0.0;
    d1.area_m2 = 1.0;
    d1.neighbors = {0};
    g.domains = {d0, d1};
    BoundaryEdge e;
    e.a = 0;
    e.b = 1;
    e.length_m = 1.0;
    e.shared_length_m = 1.0;
    g.edges = {e};
    return g;
}

} // namespace


// G5 fixture: Python _make_graph(seed=1) relief DomainGraph after enrich_boundary_edges
inline DomainGraph makeG5() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    {
        Domain d;
        d.id = 0; d.centroid_lon = 65.55967598754144; d.centroid_lat = 39.1432767449296;
        d.area_m2 = 344114765956274.5; d.kind = "ocean";
        d.is_water = true;
        d.neighbors = {1, 2, 3, 4};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 1; d.centroid_lon = 158.9234819082545; d.centroid_lat = -32.11928658783346;
        d.area_m2 = 31303108037227.88; d.kind = "shelf";
        d.is_water = true;
        d.neighbors = {0, 2, 3, 4};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 2; d.centroid_lon = -87.1237732942284; d.centroid_lat = -3.7375692630273236;
        d.area_m2 = 48767442432379.44; d.kind = "land";
        d.is_water = false;
        d.neighbors = {0, 1, 3, 4};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 3; d.centroid_lon = -144.84153547543679; d.centroid_lat = -54.92440410761531;
        d.area_m2 = 41037987212754.766; d.kind = "land";
        d.is_water = false;
        d.neighbors = {0, 1, 2, 4};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 4; d.centroid_lon = -104.61043474863398; d.centroid_lat = -43.38725776302488;
        d.area_m2 = 44841168271151.68; d.kind = "highland";
        d.is_water = false;
        d.neighbors = {0, 1, 2, 3};
        g.domains.push_back(d);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 1; e.length_m = 12450856.63397341; e.shared_length_m = 85201053.99211007;
        e.normal_azimuth_deg_a_to_b = 114.2570180497575;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 2; e.length_m = 15209581.76970718; e.shared_length_m = 33112572.618473977;
        e.normal_azimuth_deg_a_to_b = 318.0298845306805;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 3; e.length_m = 17156643.409729935; e.shared_length_m = 25195792.764298014;
        e.normal_azimuth_deg_a_to_b = 137.89999717114995;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 4; e.length_m = 19068528.58308578; e.shared_length_m = 24777643.24960971;
        e.normal_azimuth_deg_a_to_b = 236.94576712950766;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 1; e.b = 2; e.length_m = 12005284.38664264; e.shared_length_m = 26009217.59321606;
        e.normal_azimuth_deg_a_to_b = 106.52753785176827;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 1; e.b = 3; e.length_m = 5017063.889700374; e.shared_length_m = 29124646.977359027;
        e.normal_azimuth_deg_a_to_b = 137.60784276329014;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 1; e.b = 4; e.length_m = 8093622.947239916; e.shared_length_m = 20826805.52856716;
        e.normal_azimuth_deg_a_to_b = 130.89064953368472;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 2; e.b = 3; e.length_m = 7663943.201501617; e.shared_length_m = 48265440.161060736;
        e.normal_azimuth_deg_a_to_b = 211.37668819765904;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 2; e.b = 4; e.length_m = 4733606.759212028; e.shared_length_m = 26458209.201551974;
        e.normal_azimuth_deg_a_to_b = 198.8320945870591;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 3; e.b = 4; e.length_m = 3139709.51600467; e.shared_length_m = 52581713.39133908;
        e.normal_azimuth_deg_a_to_b = 82.79797071107197;
        g.edges.push_back(e);
    }
    return g;
}

// G4 fixture: Python _synthetic_graph() (4 equatorial cells, enriched; normals 90 deg)
inline DomainGraph makeG4() {
    DomainGraph g;
    g.radius_m = 6371000.0;
    {
        Domain d;
        d.id = 0; d.centroid_lon = 0.0; d.centroid_lat = 0.0;
        d.area_m2 = 1.0e6;
        d.neighbors = {1, 2};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 1; d.centroid_lon = 10.0; d.centroid_lat = 0.0;
        d.area_m2 = 1.0e6;
        d.neighbors = {0, 3};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 2; d.centroid_lon = 20.0; d.centroid_lat = 0.0;
        d.area_m2 = 1.0e6;
        d.neighbors = {0, 3};
        g.domains.push_back(d);
    }
    {
        Domain d;
        d.id = 3; d.centroid_lon = 30.0; d.centroid_lat = 0.0;
        d.area_m2 = 1.0e6;
        d.neighbors = {1, 2};
        g.domains.push_back(d);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 1; e.length_m = 1.0e5; e.shared_length_m = 1.0e4;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 0; e.b = 2; e.length_m = 1.0e5; e.shared_length_m = 1.0e4;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 1; e.b = 3; e.length_m = 1.0e5; e.shared_length_m = 1.0e4;
        g.edges.push_back(e);
    }
    {
        BoundaryEdge e;
        e.a = 2; e.b = 3; e.length_m = 1.0e5; e.shared_length_m = 1.0e4;
        g.edges.push_back(e);
    }
    return g;
}

// ---- transport golden (Python transport on G5 / G4) ----
const std::vector<double> kTrConductance = {6.842987313790961, 2.177086334117619, 1.468573552680409, 1.2993998536199614, 2.1664807559373207, 5.805117817444895, 2.5732364435965613, 6.297729366209807, 5.589439627628953, 16.747317904189476};
const std::vector<double> kTrEdgeLengths = {12450856.63397341, 15209581.76970718, 17156643.409729935, 19068528.58308578, 12005284.38664264, 5017063.889700374, 8093622.947239916, 7663943.201501617, 4733606.759212028, 3139709.51600467};
const std::vector<double> kTrSharedLengths = {85201053.99211007, 33112572.618473977, 25195792.764298014, 24777643.24960971, 26009217.59321606, 29124646.977359027, 20826805.52856716, 48265440.161060736, 26458209.201551974, 52581713.39133908};
const std::vector<double> kTrNormals = {114.2570180497575, 318.0298845306805, 137.89999717114995, 236.94576712950766, 106.52753785176827, 137.60784276329014, 130.89064953368472, 211.37668819765904, 198.8320945870591, 82.79797071107197};
const std::vector<int> kTrEdgeA = {0, 0, 0, 0, 1, 1, 1, 2, 2, 3};
const std::vector<int> kTrEdgeB = {1, 2, 3, 4, 2, 3, 4, 3, 4, 4};
const std::vector<double> kTrAreas = {344114765956274.5, 31303108037227.88, 48767442432379.44, 41037987212754.766, 44841168271151.68};
const std::vector<double> kTrDiv = {-5.085512663593072e-15, 5.590499185955516e-14, -3.383404824413085e-14, 7.066623382295585e-14, -2.7876169337099556e-14};
const std::vector<double> kTrEdgeDiff = {10.0, 20.0, 30.0, 40.0, 10.0, 20.0, 30.0, 10.0, 20.0, 10.0};
const std::vector<double> kTrEdgeGrad = {8.031575893913996e-07, 1.3149605493974766e-06, 1.7485937828017277e-06, 2.097697251558304e-06, 8.329665235690904e-07, 3.9863953179983185e-06, 3.706621891773521e-06, 1.304811340204175e-06, 4.2251080449549775e-06, 3.185008023520965e-06};
const std::vector<double> kTrGrad = {68.42987313790961, 43.541726682352376, 44.05720658041227, 51.975994144798456, 21.66480755937321, 116.1023563488979, 77.19709330789684, 62.97729366209807, 111.78879255257905, 167.47317904189475};
const std::vector<double> kTrLap = {-6.044634555783729e-13, -4.6811448851656914e-12, -2.2465716163989113e-12, 1.356393949365358e-12, 9.108483895365713e-12};
const std::vector<double> kTrProjFlux = {-0.7620375006048956, -1.0718557251538026, 1.7154645344631285, 0.1184286912955694, -0.42194627547090197, 1.445886484243741, -1.7859777093777354, -0.7123228095884313, -0.7814791910362731, 2.4490282091184388};
const std::vector<double> kTrFluxToVel = {4.5489235780739305e-09, 3.345793381352539e-08, -3.9735406091493146e-08, 3.9114122245222875e-08, 3.905942602977074e-08, -3.576336159268912e-08, -6.257745564774813e-08, -6.1194054926111995e-09, 4.5489854728377844e-08, 2.7569176522444284e-08, -2.8184548663537456e-08, -4.4305470304505446e-09, -3.442073664432798e-08, 2.853382899059126e-09, 6.2644584631100885e-09};
const std::vector<double> kTrVelToFlux = {0.4670959312767823, -0.8424051886161045, 0.9631060336456636, 0.6702860288007692, -0.793496578684068, 0.5339856076054085, -0.37950252819634894, -0.9197396960199022, -0.2052906392226469, 0.4284136333861438};
const std::vector<double> kTrVelRound = {1.7621345946424624e-08, 2.301705312941624e-08, -3.4702253075091046e-08, 4.452566990910936e-08, 3.264706218565695e-08, -4.748026837030276e-08, -5.88697395257497e-08, -6.01531400482226e-09, 4.6746444322457704e-08, -1.0442284990874917e-08, -2.6169965890098383e-08, 1.657621048660457e-08, -2.3730179742092383e-08, -8.855679586417764e-09, 1.5398496783791898e-08};
inline constexpr double kTrFluxResidualSum = 6.661338147750939e-16;
inline constexpr int kTrProjIters = 4;

const std::vector<double> kDiff123T0 = {6.823518632481434, 0.5382101880222268, 2.2035987277261135, 1.843718106986697, 1.7590590108503035};
const std::vector<double> kDiff123T = {6.823518630379833, 0.5382102078047851, 2.2035987281023233, 1.843718107140177, 1.7590590126185683};
inline constexpr int kDiff123Nsub = 1;
inline constexpr double kDiff123MaxRes = 0.5;
inline constexpr double kDiff123MassBefore = 2626925784178340.0;
inline constexpr double kDiff123MinT = 0.5382101880222268;
inline constexpr double kDiff123MaxT = 6.823518632481434;

const std::vector<double> kStep42T0 = {7.739560485559633, 4.388784397520523, 8.585979199113824, 6.973680290593639, 0.9417734788764953};
const std::vector<double> kStep42Flux = {3047.1707975443137, -10399.841062404956, 7504.511958064572, 9405.64716391214, -19510.351886538363, -13021.795068623182, 1278.4040316728538, -3162.425923435822, -168.01157504288796, -8530.4392757358};
const std::vector<double> kStep42T = {7.739560385247985, 4.388788346670188, 8.585977232292226, 6.973680268310522, 0.9417736512487754};
const std::vector<double> kStep42CondD1 = {6.842987313790961, 2.177086334117619, 1.468573552680409, 1.2993998536199614, 2.1664807559373207, 5.805117817444895, 2.5732364435965613, 6.297729366209807, 5.589439627628953, 16.747317904189476};
const std::vector<double> kStep42HeatFlux = {22.929318261805733, -1.842726614220244, 1.124751398848775, 8.833043441423746, -9.093141766572048, -15.005625205118877, 8.869974117330075, 10.15382218329559, 42.726826374442446, 101.01826094427298};
inline constexpr int kStep42Nsub = 1;
inline constexpr double kStep42CflMax = 4.23880588042445e-06;
inline constexpr double kStep42MaxRate = 1.1774460778956805e-09;
inline constexpr double kStep42CflMacro = 4.23880588042445e-06;
inline constexpr double kStep42DtSub = 3600.0;
inline constexpr double kStep42EnergyBefore = 3547811909189689.5;
inline constexpr double kStep42EnergyAfter = 3547811909189690.0;
inline constexpr double kStep42EnergyResidual = 0.5;
inline constexpr double kStep42EnergyResidualRel = 1.4093193573900556e-16;
inline constexpr double kStep42TransportNet = 0.15886574797332287;
inline constexpr double kStep42SourcesNet = 0.0;
inline constexpr int kStep42ClampCount = 0;
inline constexpr double kStep42MinT = 0.9417736512487754;
inline constexpr double kStep42MaxT = 8.585977232292226;
inline constexpr int kStep42RequiredNsub = 1;

const std::vector<double> kCfl1T0 = {5.118216247002567, 9.504636963259353, 1.4415961271963373, 9.486494471372438, 3.1183145201048545};
const std::vector<double> kCfl1Flux = {3455.84192064786, 8216.181435011584, 3304.3707618338713, -13031.57231604361, 9053.558666731178, 4463.745723640113, -5369.532353602852, 5811.181041963531, 3645.7239618607573, 2941.32496655526};
inline constexpr int kCfl1Nsub = 1;
inline constexpr double kCfl1MaxRate = 7.137527250664854e-10;
inline constexpr double kCfl1CflMacro = 2.5695098102393477e-06;
inline constexpr double kCfl1CflMax = 2.5695098102393477e-06;
inline constexpr double kCfl1DtSub = 3600.0;

const std::vector<double> kDiffRed0T = {50.0, 40.0, 0.0, 0.0, 0.0};
const std::vector<double> kDiffRed1T = {49.9999998348722, 39.99999796807924, 7.216379759632638e-07, 1.340563073293915e-06, 6.739766656775084e-07};
inline constexpr double kDiffRed0Std = 22.271057451320086;
inline constexpr double kDiffRed1Std = 22.271056560140636;

const std::vector<double> kClamp99T0 = {5.0603067454839445, 5.650916317844883, 5.119159596920518, 9.72186372136213, 6.149031419691237};
const std::vector<double> kClamp99T = {8.660306758487945, 9.250916544639876, 8.719159860950882, 13.321862674818593, 9.749031832207214};
inline constexpr int kClamp99Nsub = 1;
inline constexpr double kClamp99CflMax = 2.6596689194338717e-07;

const std::vector<double> kZero4T0 = {4.715280527861838, 2.556637764071808, 4.881218528538521, 0.4041801194780109, 3.036779159975148};
const std::vector<double> kZero4T = {4.715280527861838, 2.556637764071808, 4.881218528538521, 0.4041801194780109, 3.036779159975148};

const std::vector<double> kSrc41T0 = {4.816604411848019, 4.071728362542397, 1.5038829871528083, 4.307952343722979, 4.396288293724782};
const std::vector<double> kSrc41Flux = {-1231.6649689147773, 267.1189477208684, -6.926123563646536, 501.53529515478846, -1326.7282928093848, 1107.768166657506, 93.7548811679036, -1170.8180763562223, -1358.2403949601035, -1306.5640246645708};
const std::vector<double> kSrc41T = {4.8226044119275855, 4.077728360424935, 1.5098829890180494, 4.313952345506377, 4.402288290931657};
inline constexpr double kSrc41SourcesNet = 3060386831458.73;
inline constexpr double kSrc41TransportNet = -0.03207741156802513;
inline constexpr double kSrc41EnergyBefore = 2232187376061227.2;
inline constexpr double kSrc41EnergyAfter = 2235247762892685.8;

const std::vector<double> kForce51T0 = {4.769764785081668, 2.2285534431549605, 2.0196265376574316, 1.8904740999608838, 4.144816882743502};
const std::vector<double> kForce51T = {4.769765285081667, 2.2285539431549606, 2.0196465376574317, 1.8904940999608837, 4.144836882743502};
inline constexpr double kForce51EnergyBefore = 2073038846025239.0;
inline constexpr double kForce51EnergyAfter = 2073041726666134.2;
inline constexpr double kForce51SourcesNet = 2880640895.3224688;

const std::vector<double> kOvr71T0 = {2.534136774373027, 5.275388356464258, 7.609865587504373, 6.34761062540972, 2.041724297791765};
const std::vector<double> kOvr71Flux = {48720923607.939926, 518163511364.593, -110099400977.47318, -89033762823.16156, 502503648800.2448, 510573862258.0861, 345075673210.47217, -1420837231079.2417, -569772696403.6604, -306575498617.3485};
const std::vector<double> kOvr71T = {-2.847276278714113, -100.0, 100.0, -61.61598949604324, -48.80027753019022};
inline constexpr int kOvr71AutoNsub = 278;
inline constexpr int kOvr71RequiredNsub = 278;
inline constexpr int kOvr71ClampedNsub = 278;
inline constexpr double kOvr71CflMax = 222.2916965670971;

const std::vector<double> kMb2T0 = {1.308060671246582, 1.4924557170706165, 4.071128702971402, 0.45957971067548453, 3.00050262982827};
const std::vector<double> kMb2Flux = {189.05338179353308, -522.7484414807474, -413.06354339189346, -2441.4673826398557, 1799.707382720902, 1144.1658720372288, -325.42283686782434, 773.8065867276614, 281.21066979764925, -553.8228364240524};
const std::vector<double> kMb2T = {1.308060704686713, 1.4924554379329864, 4.071128716377867, 0.4595798976383363, 3.0005023823827637};
inline constexpr double kMb2MassBefore = 848786298563935.0;
inline constexpr double kMb2MassAfter = 848786298563935.0;
inline constexpr double kMb2MinAfter = 0.4595798976383363;
inline constexpr double kMb2MaxAfter = 4.071128716377867;

const std::vector<double> kDet5T0 = {8.050029237453803, 8.079407897364938, 5.15325561042142, 2.858013800881416, 0.5393070238165643};
const std::vector<double> kDet5T = {8.05002923499639, 8.079407832670553, 5.153255590048486, 2.8580138127752948, 0.5393070991090358};

const std::vector<double> kAlias3T0 = {0.4282458357181218, 1.1840525329804985, 4.006372326031984, 2.910810180321839, 0.4706432112019959};
const std::vector<double> kAlias3Flux = {2040.9191213851825, -2555.6650313141818, 418.09884672577886, -567.7696061279298, -452.64929211044586, -215.5971630897659, -2019.986129147251, -231.93237764418947, -865.2130762749417, 3322.9995166448825};
const std::vector<double> kAlias3T = {0.428245838093188, 1.1840527146218545, 4.006372278006446, 2.9108100808998056, 0.4706432093940247};

const std::vector<double> kEbmAf = {200.0, 200.0, 200.0, 200.0, 200.0};
const std::vector<double> kEbmAlpha = {0.3, 0.3, 0.3, 0.3, 0.3};
const std::vector<double> kEbmTann = {-0.002130878996030477, -0.002130878996030477, -0.002130878996030477, -0.002130878996030477, -0.002130878996030477};

const std::vector<double> kEbmVarAf = {213.14704392982588, 241.14096001150494, 328.4729641159271, 172.80849545039794, 198.4041637466022};
const std::vector<double> kEbmVarAlpha = {0.3163354733936893, 0.3270414495420012, 0.3496809634158854, 0.2861985085589829, 0.3090091185701559};
const std::vector<double> kEbmVarTann = {-0.41464507378262194, -0.4627960830232549, 0.0723971729404066, -0.4627960830232549, -0.4627960830232549};
const std::vector<double> kEbmWaterTann = {-0.0016484620206372064, -0.0016484620206372064, -0.0016484620206372064, -0.0016484620206372064, -0.0016484620206372064};

const std::vector<double> kSeasonalVarFm = {263.1261792154455, 146.83162971060847, 193.481336507385, 118.16054436423316, 131.30740920251964, 254.66887484442503, 153.95484065156916, 194.35467181667323, 129.12495238753638, 140.51047131761283, 231.56308960772276, 173.41581485530423, 196.7406682536925, 159.08027218211657, 165.6537046012598, 200.0, 200.0, 200.0, 200.0, 200.0, 168.43691039227727, 226.58418514469574, 203.25933174630748, 240.9197278178834, 234.34629539874018, 145.33112515557497, 246.04515934843084, 205.64532818332677, 270.8750476124636, 259.4895286823872, 136.8738207845545, 253.16837028939153, 206.518663492615, 281.83945563576685, 268.69259079748036, 145.33112515557497, 246.04515934843084, 205.64532818332677, 270.8750476124636, 259.4895286823872, 168.43691039227724, 226.5841851446958, 203.2593317463075, 240.91972781788346, 234.3462953987402, 200.0, 200.0, 200.0, 200.00000000000003, 200.0, 231.56308960772276, 173.41581485530423, 196.7406682536925, 159.08027218211657, 165.6537046012598, 254.668874844425, 153.95484065156916, 194.35467181667323, 129.12495238753638, 140.51047131761285};
const std::vector<double> kSeasonalVarAm = {0.3, 0.3, 0.3, 0.3, 0.3};
const std::vector<double> kSeasonalVarTMonth = {0.07281324400064743, -2.395225971883975, -1.2509803524443042, -2.395225971883975, -2.395225971883975, 0.4978707188452517, -3.8325760646791664, -1.457514212115842, -3.8325760646791664, -3.8325760646791664, 0.6990173349365312, -4.362222005208448, -1.2493927026266873, -4.362222005208448, -4.362222005208448, 0.6215722299203803, -3.842288833537275, -0.6825343486480588, -3.842288833537275, -3.842288833537275, 0.28553388896875886, -2.4121514373405146, 0.09102188753191283, -2.4121514373405146, -2.4121514373405146, -0.21977979215827612, -0.4550862814012453, 0.8638554459862398, -0.4550862814012453, -0.4550862814012453, -0.7596654476757259, 1.504429687846969, 1.4287425236232276, 1.504429687846969, 1.504429687846969, -1.190129111818484, 2.941254341976265, 1.6341816974558756, 2.941254341976265, 2.941254341976265, -1.3964704325494688, 3.4702936013480676, 1.4249887497294145, 3.4702936013480676, 3.4702936013480676, -1.32401762498208, 2.9496886410634824, 0.8570833407166571, 2.9496886410634824, 2.9496886410634824, -0.9927777630341635, 1.5188281787735969, 0.08250545438733917, 1.5188281787735969, 1.5188281787735969, -0.49207687951634943, -0.438999486910052, -0.6913235478777932, -0.438999486910052, -0.438999486910052};
const std::vector<double> kSeasonalVarTAnom = {0.48745831778326937, -1.93242988886072, -1.3233775253847107, -1.93242988886072, -1.93242988886072, 0.9125157926278736, -3.3697799816559115, -1.5299113850562485, -3.3697799816559115, -3.3697799816559115, 1.1136624087191531, -3.899425922185193, -1.3217898755670938, -3.899425922185193, -3.899425922185193, 1.0362173037030022, -3.37949275051402, -0.7549315215884654, -3.37949275051402, -3.37949275051402, 0.7001789627513808, -1.9493553543172597, 0.018624714591506233, -1.9493553543172597, -1.9493553543172597, 0.19486528162434583, 0.007709801622009627, 0.7914582730458332, 0.007709801622009627, 0.007709801622009627, -0.3450203738931039, 1.9672257708702239, 1.3563453506828211, 1.9672257708702239, 1.9672257708702239, -0.7754840380358621, 3.40405042499952, 1.5617845245154691, 3.40405042499952, 3.40405042499952, -0.9818253587668468, 3.9330896843713226, 1.352591576789008, 3.9330896843713226, 3.9330896843713226, -0.9093725511994581, 3.4124847240867373, 0.7846861677762506, 3.4124847240867373, 3.4124847240867373, -0.5781326892515416, 1.9816242617968518, 0.010108281446932571, 1.9816242617968518, 1.9816242617968518, -0.07743180573372749, 0.02379659611320295, -0.7637207208181997, 0.02379659611320295, 0.02379659611320295};
const std::vector<double> kSeasonalVarASeason = {1.047743883743, 3.916257803278258, 1.5458479547858588, 3.916257803278258, 3.916257803278258};

const std::vector<double> kSynHeatFluxD2 = {2.0, 1.0, -0.4, 0.6000000000000001};
const std::vector<double> kSynCondD2 = {0.2, 0.2, 0.2, 0.2};
const std::vector<double> kSynStepT = {9.99985, 0.00012, 5.00002, 2.00001};
inline constexpr double kSynStepEnergyBefore = 17000000.0;
inline constexpr double kSynStepEnergyAfter = 17000000.0;
inline constexpr double kSynStepMassResidual = 0.0;

const std::vector<double> kDDefault = {1.8544845087863815, 0.5900015148026022, 0.39799093269843155, 0.3521439962925411, 0.5871273489536537, 1.573216574935803, 0.6973602175875904, 1.7067168203904015, 1.5147666840393708, 4.538608679640311};
const std::vector<double> kDTransport = {20.528961941372884, 6.531259002352858, 4.4057206580412265, 3.898199560859884, 6.499442267811962, 17.415353452334685, 7.719709330789684, 18.893188098629416, 16.76831888288686, 50.24195371256843};
const std::vector<double> kDDefaultSyn = {0.02710051069434194, 0.02710051069434194, 0.02710051069434194, 0.02710051069434194};

const std::vector<double> kClampHitT = {100.0, 100.0, 100.0, 100.0, 100.0};
inline constexpr int kClampHitCount = 5;
inline constexpr double kClampHitSourcesNet = 5.100644719097883e+16;

const std::vector<double> kHeatExtExternal = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0};
const std::vector<double> kHeatExtQ = {23.929318261805733, 0.15727338577975591, 4.124751398848775, 12.833043441423746, -4.093141766572048, -9.005625205118877, 15.869974117330075, 18.15382218329559, 51.726826374442446, 111.01826094427298};

inline constexpr int kCflTNsub = 1;
inline constexpr double kCflTMaxRate = 3.600443768574513e-12;
inline constexpr double kCflTCflMax = 1.2961597566868246e-08;
inline constexpr int kCflCondNsub = 1;
inline constexpr double kCflCondMaxRate = 2.0021773887368473e-13;
inline constexpr double kCflCondCflMax = 7.20783859945265e-10;

const std::vector<double> kForceStepsT = {4.769767285081666, 2.228555943154961, 2.0197265376574323, 1.8905740999608833, 4.144916882743503};
inline constexpr int kForceStepsNsub = 1;

const std::vector<double> kTermsT0 = {5.118216247002567, 9.504636963259353, 1.4415961271963373, 9.486494471372438, 3.1183145201048545};
const std::vector<double> kTermsT = {5.118220822002567, 9.504641538259353, 1.4416007021963373, 9.486677471372438, 3.1183190951048547};
inline constexpr double kTermsSourcesNet = 9655747827.423052;

const std::vector<double> kSrScalarT = {10.118216247002568, 14.504636963259353, 6.441596127196338, 14.486494471372438, 8.118314520104855};
inline constexpr double kSrScalarSourcesNet = 2550322359548941.5;


// ===========================================================================
// Part 1: transport bridge goldens (test_vector_transport_bridge.py)
// ===========================================================================
TEST_CASE("transport: graph geometry + local operators") {
    const DomainGraph g = makeG5();
    CHECK(g.n_domains() == 5);
    CHECK(g.n_edges() == 10);
    CHECK(isFiniteGraph(g));
    CHECK(is_finite_graph(g));

    // conductance (S/L), lengths, areas
    expectVec(conductance(g), kTrConductance, 1e-12, 1e-15);
    expectVec(edge_lengths(g), kTrEdgeLengths, 1e-12, 1e-9);
    expectVec(shared_lengths(g), kTrSharedLengths, 1e-12, 1e-9);
    expectVec(normal_azimuths(g), kTrNormals, 1e-12, 1e-12);
    expectVecInt(edge_a(g), kTrEdgeA);
    expectVecInt(edge_b(g), kTrEdgeB);
    expectVec(areas(g), kTrAreas, 1e-12, 1e-9);

    // zero flux -> zero divergence
    const std::vector<double> zf = zeroFlux(g);
    REQUIRE(zf.size() == 10u);
    expectVec(divergence(g, zf), std::vector<double>(5, 0.0), 0.0, 0.0);
    const std::vector<double> of = onesFlux(g);
    REQUIRE(of.size() == 10u);
    // closed graph: sum area * divergence ~ 0
    CHECK(std::fabs(fluxResidualSum(g, of)) < 1e-10);

    // conservation linear operator
    const std::vector<double> phi = {0.0, 10.0, 20.0, 30.0, 40.0};
    const std::vector<double> flux_t = {0.5, -1.0, 2.0, 0.25, -0.75,
                                        1.5, -2.0, 0.3, -0.4, 0.9};
    expectVec(divergence(g, flux_t), kTrDiv, 1e-6, 1e-12);
    expectVec(edge_difference(g, phi), kTrEdgeDiff, 1e-12, 1e-12);
    expectVec(edge_gradient(g, phi), kTrEdgeGrad, 1e-9, 1e-18);
    expectVec(gradient(g, phi), kTrGrad, 1e-9, 1e-9);
    expectVec(weighted_laplacian(g, phi), kTrLap, 1e-6, 1e-12);
    expectVec(laplacian(g, phi), kTrLap, 1e-6, 1e-12);
    CHECK(antisymmetry_check(g, flux_t));
    CHECK(antisymmetryCheck(g, flux_t));

    // project_flux: divergence-free projection
    const climate::ProjectFluxResult pf = projectFlux(g, flux_t);
    CHECK(pf.converged);
    expectVec(pf.flux, kTrProjFlux, 1e-7, 1e-8);
    const std::vector<double> pdiv = divergence(g, pf.flux);
    for (double d : pdiv) CHECK(std::fabs(d) < 1e-10);
    const climate::ProjectFluxResult pf2 = project_flux(
        g, flux_t, climate::kSolverDefaultTol, climate::kSolverDefaultMaxIter, "jacobi");
    CHECK(pf2.converged);

    // velocity <-> flux roundtrip
    const climate::Vec3Field vel = fluxToVelocity(g, flux_t);
    REQUIRE(vel.size() == 5u);
    std::vector<double> vel_flat;
    vel_flat.reserve(15u);
    for (const auto& v : vel) {
        vel_flat.push_back(v[0]);
        vel_flat.push_back(v[1]);
        vel_flat.push_back(v[2]);
    }
    expectVec(vel_flat, kTrFluxToVel, 1e-7, 1e-15);
    const std::vector<double> back = velocityToFlux(g, vel);
    expectVec(back, kTrVelToFlux, 1e-8, 1e-9);
}

TEST_CASE("transport: velocity roundtrip + project_velocity") {
    const DomainGraph g = makeG5();
    const std::vector<double> flux_t = {0.5, -1.0, 2.0, 0.25, -0.75,
                                        1.5, -2.0, 0.3, -0.4, 0.9};
    const climate::Vec3Field v1 = fluxToVelocity(g, flux_t);
    const std::vector<double> f1 = velocityToFlux(g, v1);
    const climate::Vec3Field v2 = fluxToVelocity(g, f1);
    std::vector<double> v2_flat;
    v2_flat.reserve(15u);
    for (const auto& v : v2) {
        v2_flat.push_back(v[0]);
        v2_flat.push_back(v[1]);
        v2_flat.push_back(v[2]);
    }
    expectVec(v2_flat, kTrVelRound, 1e-6, 1e-14);
    const climate::ProjectVelocityResult pv = projectVelocity(g, v1);
    CHECK(pv.converged);
    CHECK(pv.velocity.size() == 5u);
}

TEST_CASE("transport: operators from toGraphOperators") {
    const DomainGraph g = makeG5();
    const climate::GraphOperators ops = toGraphOperators(g);
    CHECK(ops.edge_a.size() == 10u);
    CHECK(ops.edge_b.size() == 10u);
    CHECK(ops.area.size() == 5u);
    CHECK(ops.length_m.size() == 10u);
    CHECK(ops.shared_length_m.size() == 10u);
    CHECK(ops.conductance.size() == 10u);
    CHECK(to_graph_operators(g).area.size() == 5u);
    const auto res = poissonSolve(g, std::vector<double>(5, 1.0));
    CHECK(res.converged);
    CHECK(res.phi.size() == 5u);
    const auto res2 = poisson_solve(g, std::vector<double>(5, 0.0));
    CHECK(res2.converged);
}

TEST_CASE("transport: enrich normals and shared lengths (G4)") {
    DomainGraph raw = makeG4();
    // missing normals -> NaN in normal_azimuths, no throw
    const std::vector<double> before = normalAzimuths(raw);
    for (double v : before) CHECK(std::isnan(v));
    CHECK(isFiniteGraph(raw)); // normal None is allowed

    const DomainGraph e1 = enrichBoundaryEdges(raw);
    REQUIRE(e1.edges.size() == 4u);
    const std::vector<double> n1 = normalAzimuths(e1);
    for (double v : n1) CHECK(closeVal(v, 90.0, 1e-9, 1e-9));
    expectVec(shared_lengths(e1), std::vector<double>(4, 1.0e4), 0.0, 0.0);
    expectVec(edge_lengths(e1), std::vector<double>(4, 1.0e5), 0.0, 0.0);
    // input not mutated
    for (double v : normalAzimuths(raw)) CHECK(std::isnan(v));

    // idempotent / keeps existing normals
    const DomainGraph e2 = enrichBoundaryEdges(e1);
    expectVec(normalAzimuths(e2), n1, 0.0, 0.0);
    // recompute shared with empty polygons keeps stored positive value
    const DomainGraph e3 = enrichSharedLengths(e1);
    expectVec(shared_lengths(e3), std::vector<double>(4, 1.0e4), 0.0, 0.0);

    // G5 enriched fixture round-trips exactly
    const DomainGraph g = makeG5();
    const DomainGraph g2 = enrichBoundaryEdges(g);
    expectVec(normalAzimuths(g2), kTrNormals, 0.0, 0.0);
    CHECK(computeSharedBoundaryLength(g.domains[0], g.domains[1], g.radius_m) == 0.0);
}

TEST_CASE("transport: enrich length fallback to haversine") {
    DomainGraph g = makeG4();
    g.edges[0].length_m = std::numeric_limits<double>::quiet_NaN();
    g.edges[0].shared_length_m = 0.0;
    const DomainGraph e = enrichBoundaryEdges(g);
    const double hav = climate::haversineM(0.0, 0.0, 10.0, 0.0, g.radius_m);
    CHECK(std::isfinite(e.edges[0].length_m));
    CHECK(closeVal(e.edges[0].length_m, hav, 1e-12, 1e-9));
    CHECK(e.edges[0].shared_length_m == 0.0); // no candidate > 0 -> stored kept
    CHECK(!isFiniteGraph(e));                 // shared_length_m <= 0 fails
}

TEST_CASE("transport: isFiniteGraph rejects invalid geometry") {
    {
        DomainGraph g = makeG5();
        g.radius_m = 0.0;
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.radius_m = std::numeric_limits<double>::infinity();
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.domains[2].area_m2 = std::numeric_limits<double>::quiet_NaN();
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.domains[1].centroid_lon = std::numeric_limits<double>::quiet_NaN();
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.edges[3].length_m = 0.0;
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.edges[3].shared_length_m = 0.0;
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.edges[0].normal_azimuth_deg_a_to_b =
            std::numeric_limits<double>::quiet_NaN();
        CHECK(!isFiniteGraph(g));
    }
    {
        DomainGraph g = makeG5();
        g.domains[0].representative_xyz = climate::Vec3{1.0, 0.0, 0.0};
        CHECK(isFiniteGraph(g));
        g.domains[0].representative_xyz = climate::Vec3{1.0, 0.0,
                                                        std::numeric_limits<double>::infinity()};
        CHECK(!isFiniteGraph(g));
    }
}

TEST_CASE("transport: errors are std::invalid_argument") {
    const DomainGraph g = makeG5();
    CHECK_THROWS_AS(divergence(g, std::vector<double>(3, 0.0)), std::invalid_argument);
    CHECK_THROWS_AS(gradient(g, std::vector<double>(2, 0.0)), std::invalid_argument);
    CHECK_THROWS_AS(poissonSolve(g, std::vector<double>(2, 0.0)), std::invalid_argument);
    CHECK_THROWS_AS(fluxToVelocity(g, std::vector<double>(2, 0.0)), std::invalid_argument);
    DomainGraph bad = makeG5();
    bad.edges[0].a = 99;
    CHECK_THROWS_AS(enrichBoundaryEdges(bad), std::invalid_argument);
}

// ===========================================================================
// Part 2: domain_energy goldens (test_vector_energy_transport.py)
// ===========================================================================
TEST_CASE("domain_energy: conductance D resolution + heat flux") {
    const DomainGraph g = makeG5();
    // explicit D = 1.0
    const std::vector<double> c1 = conductance(g, 1.0);
    expectVec(c1, kStep42CondD1, 1e-12, 1e-15);
    // D default = D_H / radius^2
    const std::vector<double> cd = conductance(g, std::nullopt);
    expectVec(cd, kDDefault, 1e-12, 1e-15);
    expectVec(conductance(g, std::nullopt, std::nullopt), kDDefault, 1e-12, 1e-15);
    // transport_d takes precedence over d when both finite >= 0
    const std::vector<double> ct = conductance(g, 2.0, 3.0);
    expectVec(ct, kDTransport, 1e-12, 1e-15);
    // non-finite transport_d ignored -> falls back to d
    const double nan_v = std::numeric_limits<double>::quiet_NaN();
    expectVec(conductance(g, 1.0, nan_v), c1, 1e-12, 1e-15);
    expectVec(conductance(g, -1.0, -2.0), cd, 1e-12, 1e-15); // negative -> default

    // heat flux: cond * (T_a - T_b)
    HeatFluxOptions ho;
    ho.d_w_m2_k = 1.0;
    expectVec(heatFlux(g, kStep42T0, ho), kStep42HeatFlux, 1e-10, 1e-10);
    expectVec(heat_flux(g, kStep42T0, ho), kStep42HeatFlux, 1e-10, 1e-10);
    expectVec(diffusion_flux(g, kStep42T0, ho), kStep42HeatFlux, 1e-10, 1e-10);
    expectVec(edge_heat_flux(g, kStep42T0, ho), kStep42HeatFlux, 1e-10, 1e-10);

    // external flux is added on top
    HeatFluxOptions he;
    he.d_w_m2_k = 1.0;
    he.external_flux = std::vector<double>{1.0, 2.0, 3.0, 4.0, 5.0,
                                           6.0, 7.0, 8.0, 9.0, 10.0};
    expectVec(heatFlux(g, kStep42T0, he), kHeatExtQ, 1e-10, 1e-10);

    // default D heat flux (transport_d/heat flux default rule)
    HeatFluxOptions hd;
    hd.d_w_m2_k = std::nullopt;
    const std::vector<double> qd = heatFlux(g, std::vector<double>(5, 0.0), hd);
    for (double q : qd) CHECK(q == 0.0);

    // G4 synthetic: conductance(sg, 2.0) and heat flux donor sign
    const DomainGraph sg = enrichBoundaryEdges(makeG4());
    expectVec(conductance(sg, 2.0), kSynCondD2, 1e-12, 1e-15);
    expectVec(conductance(sg, std::nullopt), kDDefaultSyn, 1e-12, 1e-18);
    HeatFluxOptions hs;
    hs.d_w_m2_k = 2.0;
    const std::vector<double> qsyn =
        heatFlux(sg, std::vector<double>{10.0, 0.0, 5.0, 2.0}, hs);
    expectVec(qsyn, kSynHeatFluxD2, 1e-12, 1e-12);
    // donor domain 0 is hotter than 1 and 2 -> positive flux out of 0
    CHECK(qsyn[0] > 0.0);
    CHECK(qsyn[1] > 0.0);
    // edge (1,3): T1=0 < T3=2 -> negative (flows 3 -> 1)
    CHECK(qsyn[2] < 0.0);
    // edge (2,3): T2=5 > T3=2 -> positive
    CHECK(qsyn[3] > 0.0);

    // errors
    CHECK_THROWS_AS(heatFlux(g, std::vector<double>(4, 0.0)),
                    std::invalid_argument);
    HeatFluxOptions badx;
    badx.external_flux = std::vector<double>(3, 0.0);
    CHECK_THROWS_AS(heatFlux(g, kStep42T0, badx), std::invalid_argument);
}

TEST_CASE("domain_energy: cfl_substep_count") {
    const DomainGraph g = makeG5();
    const CflSubstepResult c1 =
        cflSubstepCount(g, &kCfl1Flux, CflSubstepOptions{3600.0, 0.8});
    CHECK(c1.n_sub == kCfl1Nsub);
    CHECK(closeVal(c1.max_rate, kCfl1MaxRate, 1e-12, 1e-18));
    CHECK(closeVal(c1.cfl_macro, kCfl1CflMacro, 1e-12, 1e-18));
    CHECK(closeVal(c1.cfl_max, kCfl1CflMax, 1e-12, 1e-18));
    CHECK(closeVal(c1.dt_sub, kCfl1DtSub, 1e-12, 1e-12));
    // alias
    const CflSubstepResult c1s =
        cfl_substep_count(g, &kCfl1Flux, CflSubstepOptions{3600.0, 0.8});
    CHECK(c1s.n_sub == c1.n_sub);

    // flux derived from T/D
    CflSubstepOptions ct;
    ct.dt_seconds = 3600.0;
    ct.cfl_limit = 0.8;
    ct.T = kStep42T0;
    ct.d_w_m2_k = 1.0;
    const CflSubstepResult rt = cflSubstepCount(g, nullptr, ct);
    CHECK(rt.n_sub == kCflTNsub);
    CHECK(closeVal(rt.max_rate, kCflTMaxRate, 1e-12, 1e-18));
    CHECK(closeVal(rt.cfl_max, kCflTCflMax, 1e-12, 1e-18));

    // flux derived from conductance (no T)
    CflSubstepOptions cc;
    cc.dt_seconds = 3600.0;
    cc.cfl_limit = 0.8;
    const CflSubstepResult rc = cflSubstepCount(g, nullptr, cc);
    CHECK(rc.n_sub == kCflCondNsub);
    CHECK(closeVal(rc.max_rate, kCflCondMaxRate, 1e-12, 1e-18));
    CHECK(closeVal(rc.cfl_max, kCflCondCflMax, 1e-12, 1e-18));

    // conservative single edge: both sides counted; small receiver sets rate
    const DomainGraph se = makeSingleEdge();
    const std::vector<double> f1 = {1.0};
    const CflSubstepResult rs = cflSubstepCount(se, &f1, CflSubstepOptions{3600.0, 0.8});
    CHECK(rs.n_sub == 4500);
    CHECK(closeVal(rs.max_rate, 1.0, 1e-12, 1e-15));
    CHECK(closeVal(rs.cfl_macro, 3600.0, 1e-12, 1e-9));
    CHECK(closeVal(rs.cfl_max, 0.8, 1e-12, 1e-12));
    CHECK(closeVal(rs.dt_sub, 0.8, 1e-12, 1e-12));
}

TEST_CASE("domain_energy: cfl errors") {
    const DomainGraph g = makeG5();
    const DomainGraph se = makeSingleEdge();
    const std::vector<double> f1 = {1.0};
    const std::vector<double> fnan = {std::numeric_limits<double>::quiet_NaN()};
    CHECK_THROWS_AS(cflSubstepCount(se, &fnan), std::invalid_argument);
    const std::vector<double> f2 = {1.0, 2.0};
    CHECK_THROWS_AS(cflSubstepCount(g, &f2), std::invalid_argument);
    CHECK_THROWS_AS(cflSubstepCount(se, &f1, CflSubstepOptions{0.0, 0.8}),
                    std::invalid_argument);
    CHECK_THROWS_AS(cflSubstepCount(se, &f1, CflSubstepOptions{3600.0, 0.0}),
                    std::invalid_argument);
    {
        CflSubstepOptions o;
        o.max_substeps = 10;
        CHECK_THROWS_AS(cflSubstepCount(se, &f1, o), std::invalid_argument);
    }
    {
        CflSubstepOptions o;
        o.area = std::vector<double>{1.0, 0.0};
        CHECK_THROWS_AS(cflSubstepCount(se, &f1, o), std::invalid_argument);
    }
    {
        CflSubstepOptions o;
        o.area = std::vector<double>{1.0, -1.0};
        CHECK_THROWS_AS(cflSubstepCount(se, &f1, o), std::invalid_argument);
    }
    {
        CflSubstepOptions o;
        o.area = std::vector<double>{1.0};
        CHECK_THROWS_AS(cflSubstepCount(se, &f1, o), std::invalid_argument);
    }
    {
        DomainGraph bad = makeSingleEdge();
        bad.edges[0].length_m = 0.0;
        CHECK_THROWS_AS(cflSubstepCount(bad, &f1), std::invalid_argument);
        DomainGraph bad2 = makeSingleEdge();
        bad2.edges[0].shared_length_m = std::numeric_limits<double>::infinity();
        CHECK_THROWS_AS(cflSubstepCount(bad2, &f1), std::invalid_argument);
    }
}

TEST_CASE("domain_energy: single macro step golden (rng 42 + flux)") {
    const DomainGraph g = makeG5();
    EnergyStepOptions o;
    o.dt_seconds = 3600.0;
    o.cfl_limit = 0.8;
    o.d_w_m2_k = 1.0;
    const EnergyStepResult info = energyTransportStep(g, kStep42T0, kStep42Flux, o);
    expectVec(info.T, kStep42T, 1e-11, 1e-12);
    CHECK(info.n_sub == kStep42Nsub);
    CHECK(closeVal(info.cfl_max, kStep42CflMax, 1e-9, 1e-15));
    CHECK(closeVal(info.max_rate, kStep42MaxRate, 1e-9, 1e-18));
    CHECK(closeVal(info.cfl_macro, kStep42CflMacro, 1e-9, 1e-15));
    CHECK(closeVal(info.dt_sub, kStep42DtSub, 1e-12, 1e-12));
    CHECK(info.dt_seconds == 3600.0);
    CHECK(info.cfl_limit == 0.8);
    CHECK(closeVal(info.energy_before, kStep42EnergyBefore, 1e-12, 8.0));
    CHECK(closeVal(info.energy_after, kStep42EnergyAfter, 1e-12, 8.0));
    CHECK(closeVal(info.mass_before, kStep42EnergyBefore, 1e-12, 8.0));
    CHECK(closeVal(info.energy_residual, kStep42EnergyResidual, 1e-6, 8.0));
    CHECK(info.energy_residual_rel <= 1e-14);
    CHECK(closeVal(info.mass_residual_rel, kStep42EnergyResidualRel, 1e-3, 1e-14));
    CHECK(closeVal(info.transport_net, kStep42TransportNet, 1e-8, 1e-10));
    CHECK(closeVal(info.source_energy, 0.0, 0.0, 1e-9));
    CHECK(closeVal(info.sources_net, 0.0, 0.0, 1e-9));
    CHECK(info.clamp_count == kStep42ClampCount);
    CHECK(!info.clamped);
    CHECK(closeVal(info.min_T, kStep42MinT, 1e-10, 1e-12));
    CHECK(closeVal(info.max_T, kStep42MaxT, 1e-10, 1e-12));
    CHECK(!info.cfl_warning.has_value());
    CHECK(!info.cfl_violated);
    CHECK(info.required_n_sub == kStep42RequiredNsub);
    // alias accessors
    CHECK(info.t().size() == 5u);
    CHECK(info.temperature() == info.T);
    CHECK(info.w() == info.T);

    // alias entry points match
    const EnergyStepResult a = energy_transport_step(g, kStep42T0, &kStep42Flux, o);
    CHECK(a.T == info.T);
    const EnergyStepResult b = energy_step(g, kStep42T0, &kStep42Flux, o);
    CHECK(b.T == info.T);

    // rng(3) alias step
    EnergyStepOptions o3;
    o3.dt_seconds = 1200.0;
    o3.d_w_m2_k = 1.0;
    const EnergyStepResult s3 = energy_transport_step(g, kAlias3T0, &kAlias3Flux, o3);
    expectVec(s3.T, kAlias3T, 1e-11, 1e-12);
}

TEST_CASE("domain_energy: transport_energy multi-step conservation") {
    const DomainGraph g = makeG5();
    // rng(123): pure diffusion, 3 steps
    TransportEnergyOptions o;
    o.steps = 3;
    o.step.dt_seconds = 3600.0;
    o.step.d_w_m2_k = 1.0;
    const std::vector<double> zf(g.n_edges(), 0.0);
    const TransportEnergyResult r = transportEnergy(g, kDiff123T0, zf, o);
    expectVec(r.T, kDiff123T, 1e-9, 1e-12);
    CHECK(r.steps == 3);
    CHECK(r.history.size() == 3u);
    CHECK(r.n_sub == kDiff123Nsub);
    CHECK(r.max_energy_residual <= 8.0);
    CHECK(closeVal(r.max_energy_residual, kDiff123MaxRes, 1e-3, 8.0));
    CHECK(closeVal(r.max_mass_residual, r.max_energy_residual, 0.0, 0.0));
    CHECK(r.energy_residual == r.max_energy_residual);
    CHECK(closeVal(r.history[0].mass_before, kDiff123MassBefore, 1e-12, 8.0));
    CHECK(closeVal(r.min_T, kDiff123MinT, 1e-9, 1e-12));
    CHECK(closeVal(r.max_T, kDiff123MaxT, 1e-9, 1e-12));
    for (const EnergyStepResult& h : r.history) {
        CHECK(h.n_sub == 1);
        CHECK(!h.clamped);
        CHECK(!h.cfl_violated);
    }
    CHECK(r.dt_seconds == 3600.0);
    CHECK(r.cfl_limit == 0.8);
    // aliases
    const TransportEnergyResult r_alt =
        transport_energy(g, kDiff123T0, &zf, o);
    CHECK(r_alt.T == r.T);
    CHECK(r_alt.history.size() == r.history.size());

    // zero diffusion -> no change
    TransportEnergyOptions oz;
    oz.steps = 3;
    oz.step.dt_seconds = 3600.0;
    oz.step.d_w_m2_k = 0.0;
    const TransportEnergyResult r4 = transportEnergy(g, kZero4T0, zf, oz);
    expectVec(r4.T, kZero4T, 0.0, 0.0);
    for (const EnergyStepResult& h : r4.history) CHECK(h.transport_net == 0.0);
}

TEST_CASE("domain_energy: diffusion reduces gradient") {
    const DomainGraph g = makeG5();
    const std::vector<double> zf(g.n_edges(), 0.0);
    std::vector<double> T0(5, 0.0);
    T0[0] = 50.0;
    T0[1] = 40.0;
    TransportEnergyOptions o0;
    o0.steps = 1;
    o0.step.dt_seconds = 3600.0;
    o0.step.d_w_m2_k = 0.0;
    TransportEnergyOptions o1 = o0;
    o1.step.d_w_m2_k = 50.0;
    const TransportEnergyResult r0 = transportEnergy(g, T0, zf, o0);
    const TransportEnergyResult r1 = transportEnergy(g, T0, zf, o1);
    expectVec(r0.T, kDiffRed0T, 0.0, 0.0);
    expectVec(r1.T, kDiffRed1T, 1e-9, 1e-12);
    const double s0 = stdDev(r0.T);
    const double s1 = stdDev(r1.T);
    CHECK(closeVal(s0, kDiffRed0Std, 1e-9, 1e-9));
    CHECK(closeVal(s1, kDiffRed1Std, 1e-9, 1e-9));
    CHECK(s1 < s0);
}

TEST_CASE("domain_energy: clamp_temperature in step") {
    const DomainGraph g = makeG5();
    const std::vector<double> zf(g.n_edges(), 0.0);
    // rng(99): source 1e-3 K/s, clip +/-50 -> stays in bounds, no clamp hit
    EnergyStepOptions o;
    o.dt_seconds = 3600.0;
    o.d_w_m2_k = 100.0;
    o.source_rate = std::vector<double>(5, 1e-3);
    o.clamp_temperature = true;
    o.clip_min = -50.0;
    o.clip_max = 50.0;
    const EnergyStepResult info = energyTransportStep(g, kClamp99T0, o);
    expectVec(info.T, kClamp99T, 1e-11, 1e-12);
    CHECK(info.n_sub == kClamp99Nsub);
    CHECK(closeVal(info.cfl_max, kClamp99CflMax, 1e-9, 1e-15));
    CHECK(info.clamp_count == 0);
    CHECK(!info.clamped);
    for (double t : info.T) {
        CHECK(t >= -50.0);
        CHECK(t <= 50.0);
    }

    // clamp hit: T0=99 + source_rate 1.0 * dt 100 -> all clamped to 100
    EnergyStepOptions oh;
    oh.dt_seconds = 100.0;
    oh.d_w_m2_k = 0.0;
    oh.source_rate = std::vector<double>(5, 1.0);
    const EnergyStepResult hit =
        energyTransportStep(g, std::vector<double>(5, 99.0), zf, oh);
    expectVec(hit.T, kClampHitT, 0.0, 0.0);
    CHECK(hit.clamp_count == kClampHitCount);
    CHECK(hit.clamped);
    CHECK(closeVal(hit.sources_net, kClampHitSourcesNet, 1e-12, 30.0));

    // clampTemperature helper
    const std::vector<double> clipped =
        clampTemperature(std::vector<double>{-200.0, 0.0, 200.0});
    expectVec(clipped, std::vector<double>{-100.0, 0.0, 100.0}, 0.0, 0.0);
    expectVec(clamp_temperature(std::vector<double>{-3.0, 3.0}, -1.0, 1.0),
              std::vector<double>{-1.0, 1.0}, 0.0, 0.0);
}

TEST_CASE("domain_energy: source / sink budget and forcing") {
    const DomainGraph g = makeG5();
    // rng(41): flux + source_rate 1e-4, dt 60
    EnergyStepOptions o;
    o.dt_seconds = 60.0;
    o.d_w_m2_k = 1.0;
    o.source_rate = std::vector<double>(5, 1e-4);
    const EnergyStepResult info = energyTransportStep(g, kSrc41T0, kSrc41Flux, o);
    expectVec(info.T, kSrc41T, 1e-10, 1e-12);
    CHECK(closeVal(info.sources_net, kSrc41SourcesNet, 1e-12, 10.0));
    CHECK(closeVal(info.transport_net, kSrc41TransportNet, 1e-6, 1e-6));
    CHECK(closeVal(info.energy_before, kSrc41EnergyBefore, 1e-12, 8.0));
    CHECK(closeVal(info.energy_after, kSrc41EnergyAfter, 1e-12, 8.0));
    CHECK(closeVal(info.energy_after - info.energy_before, kSrc41SourcesNet,
                   1e-12, 20.0));
    CHECK(info.n_sub == 1);
    CHECK(info.energy_residual_rel < 1e-14);

    // rng(51): forcing_wm2 = 10 W/m^2, dt 10, d = 0
    EnergyStepOptions of;
    of.dt_seconds = 10.0;
    of.d_w_m2_k = 0.0;
    of.forcing_wm2 = std::vector<double>(5, 10.0);
    const std::vector<double> zf(g.n_edges(), 0.0);
    const EnergyStepResult finfo = energyTransportStep(g, kForce51T0, zf, of);
    expectVec(finfo.T, kForce51T, 1e-11, 1e-13);
    CHECK(closeVal(finfo.energy_before, kForce51EnergyBefore, 1e-12, 8.0));
    CHECK(closeVal(finfo.energy_after, kForce51EnergyAfter, 1e-12, 8.0));
    CHECK(closeVal(finfo.sources_net, kForce51SourcesNet, 1e-12, 10.0));
    // ocean cells (0,1) heat 5x slower than land (C_OCEAN vs C_LAND)
    CHECK(closeVal(finfo.T[0] - kForce51T0[0], 10.0 * 10.0 / C_OCEAN, 1e-9, 1e-15));
    CHECK(closeVal(finfo.T[2] - kForce51T0[2], 10.0 * 10.0 / C_LAND, 1e-9, 1e-15));

    // 5 steps of forcing: linear accumulation
    TransportEnergyOptions fo;
    fo.steps = 5;
    fo.step = of;
    const TransportEnergyResult fr = transportEnergy(g, kForce51T0, zf, fo);
    expectVec(fr.T, kForceStepsT, 1e-11, 1e-13);
    CHECK(fr.n_sub == kForceStepsNsub);

    // scalar source_rate 0.5 K/s, dt 10
    EnergyStepOptions os;
    os.dt_seconds = 10.0;
    os.d_w_m2_k = 0.0;
    os.source_rate = 0.5;
    const EnergyStepResult sr = energyTransportStep(g, kCfl1T0, zf, os);
    expectVec(sr.T, kSrScalarT, 1e-11, 1e-12);
    CHECK(closeVal(sr.sources_net, kSrScalarSourcesNet, 1e-12, 30.0));

    // all terms combined (forcing + forcing_wm2 + shortwave - longwave - latent
    // + sensible + greenhouse + ocean_flux), is_water list overrides c
    EnergyStepOptions ot;
    ot.dt_seconds = 100.0;
    ot.d_w_m2_k = 0.0;
    ot.forcing = std::vector<double>(5, 2.0);
    ot.forcing_wm2 = std::vector<double>(5, 3.0);
    ot.shortwave = std::vector<double>(5, 5.0);
    ot.longwave = std::vector<double>(5, 1.0);
    ot.latent = std::vector<double>(5, 0.5);
    ot.sensible = std::vector<double>(5, 0.25);
    ot.greenhouse_forcing = std::vector<double>(5, 0.1);
    ot.ocean_flux = std::vector<double>(5, 0.3);
    ot.is_water = climate::ScalarOrMask(std::vector<std::uint8_t>{1, 0, 1, 0, 1});
    const EnergyStepResult tr = energyTransportStep(g, kTermsT0, zf, ot);
    expectVec(tr.T, kTermsT, 1e-11, 1e-12);
    CHECK(closeVal(tr.sources_net, kTermsSourcesNet, 1e-12, 20.0));

    // heat_capacity array overrides c_ocean/c_land
    EnergyStepOptions ohc;
    ohc.dt_seconds = 10.0;
    ohc.d_w_m2_k = 0.0;
    ohc.forcing_wm2 = 10.0;
    ohc.heat_capacity = std::vector<double>(5, 1.0e8);
    const EnergyStepResult hcr = energyTransportStep(g, kForce51T0, zf, ohc);
    for (double d : hcr.T) CHECK(std::isfinite(d));
    CHECK(closeVal(hcr.T[0] - kForce51T0[0], 10.0 * 10.0 / 1.0e8, 1e-9, 1e-16));
}

TEST_CASE("domain_energy: CFL override warn and auto-clamp") {
    const DomainGraph g = makeG5();
    const CflSubstepResult aut =
        cflSubstepCount(g, &kOvr71Flux, CflSubstepOptions{3600.0, 0.8});
    CHECK(aut.n_sub == kOvr71AutoNsub);
    CHECK(aut.n_sub == 278);

    // forced n_sub=1: violates CFL, warning, no clamp to required
    EnergyStepOptions of;
    of.dt_seconds = 3600.0;
    of.d_w_m2_k = 1.0;
    of.n_sub = 1;
    of.force_n_sub = true;
    const std::vector<double> ones(5, 1.0);
    const EnergyStepResult ovr = energyTransportStep(g, ones, kOvr71Flux, of);
    CHECK(ovr.n_sub == 1);
    CHECK(ovr.required_n_sub == kOvr71RequiredNsub);
    CHECK(ovr.cfl_violated);
    CHECK(ovr.cfl_warning.has_value());
    CHECK(closeVal(ovr.cfl_max, kOvr71CflMax, 1e-9, 1e-9));
    expectVec(ovr.T, kOvr71T, 1e-5, 1e-5);
    for (double t : ovr.T) {
        CHECK(t >= -100.0);
        CHECK(t <= 100.0);
    }

    // n_sub=1 without force: clamped to required n_sub with warning
    EnergyStepOptions oc = of;
    oc.force_n_sub = false;
    const EnergyStepResult cl = energyTransportStep(g, ones, kOvr71Flux, oc);
    CHECK(cl.n_sub == kOvr71ClampedNsub);
    CHECK(cl.n_sub == 278);
    CHECK(!cl.cfl_violated);
    CHECK(cl.cfl_warning.has_value());
    expectVec(cl.T, kOvr71T, 1e-5, 1e-5);
}

TEST_CASE("domain_energy: mass_balance helper") {
    const DomainGraph g = makeG5();
    TransportEnergyOptions o;
    o.steps = 1;
    o.step.dt_seconds = 3600.0;
    o.step.d_w_m2_k = 1.0;
    const TransportEnergyResult r = transportEnergy(g, kMb2T0, kMb2Flux, o);
    expectVec(r.T, kMb2T, 1e-10, 1e-12);
    const MassBalanceResult mb =
        massBalance(g, kMb2T0, r.T, &kMb2Flux, 3600.0);
    CHECK(closeVal(mb.mass_before, kMb2MassBefore, 1e-12, 8.0));
    CHECK(closeVal(mb.mass_after, kMb2MassAfter, 1e-12, 8.0));
    CHECK(closeVal(mb.energy_before, mb.mass_before, 0.0, 0.0));
    CHECK(closeVal(mb.energy_after, mb.mass_after, 0.0, 0.0));
    CHECK(closeVal(mb.mass_residual, kMb2MassAfter - kMb2MassBefore, 1e-6, 16.0));
    CHECK(mb.rel_residual < 1e-14);
    CHECK(closeVal(mb.min_after, kMb2MinAfter, 1e-9, 1e-12));
    CHECK(closeVal(mb.max_after, kMb2MaxAfter, 1e-9, 1e-12));
    CHECK(closeVal(mb.min_before, kMb2T0[3], 1e-9, 1e-12));
    CHECK(closeVal(mb.max_before, kMb2T0[2], 1e-9, 1e-12));
    // aliases
    const MassBalanceResult mb2 = mass_balance(g, kMb2T0, r.T, &kMb2Flux);
    CHECK(mb2.mass_before == mb.mass_before);
    const MassBalanceResult mb3 = energy_mass_balance(g, kMb2T0, r.T);
    CHECK(mb3.mass_after == mb.mass_after);
    // same before/after -> zero residual
    const MassBalanceResult mbeq = massBalance(g, kMb2T0, kMb2T0);
    CHECK(mbeq.mass_residual == 0.0);
    CHECK(mbeq.rel_residual == 0.0);
    CHECK_THROWS_AS(massBalance(g, kMb2T0, std::vector<double>(4, 0.0)),
                    std::invalid_argument);
}

TEST_CASE("domain_energy: determinism") {
    const DomainGraph g = makeG5();
    const std::vector<double> zf(g.n_edges(), 0.0);
    TransportEnergyOptions o;
    o.steps = 4;
    o.step.dt_seconds = 1800.0;
    o.step.d_w_m2_k = 5.0;
    const TransportEnergyResult a = transportEnergy(g, kDet5T0, zf, o);
    const TransportEnergyResult b = transport_energy(g, kDet5T0, &zf, o);
    expectVec(a.T, kDet5T, 1e-10, 1e-13);
    REQUIRE(a.T.size() == b.T.size());
    for (std::size_t i = 0; i < a.T.size(); ++i) CHECK(a.T[i] == b.T[i]);
    CHECK(a.n_sub == b.n_sub);
    CHECK(a.max_energy_residual == b.max_energy_residual);
    CHECK(a.history.size() == 4u);
}

TEST_CASE("domain_energy: synthetic G4 step + donor diffusion") {
    const DomainGraph sg = enrichBoundaryEdges(makeG4());
    EnergyStepOptions o;
    o.dt_seconds = 100.0;
    o.d_w_m2_k = 1.0;
    const EnergyStepResult info =
        energyTransportStep(sg, std::vector<double>{10.0, 0.0, 5.0, 2.0}, o);
    expectVec(info.T, kSynStepT, 1e-9, 1e-12);
    CHECK(info.n_sub == 1);
    CHECK(closeVal(info.energy_before, kSynStepEnergyBefore, 1e-12, 1e-6));
    CHECK(closeVal(info.energy_after, kSynStepEnergyAfter, 1e-12, 1e-6));
    CHECK(closeVal(info.energy_residual, kSynStepMassResidual, 1e-6, 1e-6));
    CHECK(info.transport_net <= 1e-6);
    // periodic 4-cell cycle conserves energy (uniform areas)
    CHECK(info.T[0] < 10.0);
    CHECK(info.T[1] > 0.0);
    CHECK(info.T[2] > 5.0);
    CHECK(info.T[3] > 2.0);
}

TEST_CASE("domain_energy: annual energy_balance_domains") {
    const DomainGraph g = makeG5();
    // uniform forcing, 5 steps
    const std::vector<double> af(5, 200.0);
    const std::vector<double> alpha(5, 0.3);
    EnergyBalanceDomainsOptions o;
    o.steps = 5;
    o.dt_s = 1000.0;
    const std::vector<double> t =
        energyBalanceDomains(g, climate::ScalarOrField(af),
                             climate::ScalarOrField(alpha), std::nullopt, o);
    REQUIRE(t.size() == 5u);
    expectVec(t, kEbmTann, 1e-6, 1e-9);
    CHECK(t[0] < 0.0);

    // is_water vector: all-water (C_OCEAN) warms slower than land
    const climate::ScalarOrMask water(std::vector<std::uint8_t>{1, 0, 1, 0, 1});
    EnergyBalanceDomainsOptions ow;
    ow.steps = 4;
    ow.dt_s = 1200.0;
    const std::vector<double> tw = energy_balance_domains(g, af, alpha, water, ow);
    expectVec(tw, kEbmWaterTann, 1e-6, 1e-9);

    // variable forcing and albedo
    const climate::ScalarOrField afv(kEbmVarAf);
    const climate::ScalarOrField alv(kEbmVarAlpha);
    EnergyBalanceDomainsOptions ov;
    ov.steps = 300;
    ov.dt_s = 3600.0;
    const std::vector<double> tv = energyBalanceDomains(g, afv, alv, std::nullopt, ov);
    expectVec(tv, kEbmVarTann, 1e-6, 1e-6);

    // aliases + clamp
    EnergyBalanceDomainsOptions ocl;
    ocl.steps = 5;
    ocl.dt_s = 1000.0;
    ocl.clamp_min = 0.0;
    const std::vector<double> tc = energy_balance(g, afv, alv, std::nullopt, ocl);
    for (double v : tc) CHECK(v >= 0.0);
    const std::vector<double> td = domain_energy_balance(g, af, alpha, std::nullopt, o);
    expectVec(td, kEbmTann, 1e-6, 1e-9);
    const std::vector<double> te = domains_energy_balance(g, af, alpha, std::nullopt, o);
    expectVec(te, kEbmTann, 1e-6, 1e-9);
}

TEST_CASE("domain_energy: seasonal_energy_balance_domains") {
    const DomainGraph g = makeG5();
    // constant seasonal forcing: exact length checks only (golden in Python test)
    const std::vector<double> t_ann(kEbmTann);
    const std::vector<double> fm_const(12u * 5u, 200.0);
    SeasonalDomainsOptions od;
    const SeasonalDomainsResult r0 = seasonalEnergyBalanceDomains(
        g, t_ann, fm_const, climate::ScalarOrField(0.3), std::nullopt, od);
    CHECK(r0.t_month.size() == 60u);
    CHECK(r0.t_anomaly_month.size() == 60u);
    CHECK(r0.a_season.size() == 5u);
    for (double v : r0.t_month) CHECK(std::isfinite(v));
    for (double v : r0.t_anomaly_month) CHECK(std::isfinite(v));
    for (double v : r0.a_season) CHECK(v >= 0.0);

    // variable seasonal goldens
    const std::vector<double> t_var(kEbmVarTann);
    SeasonalDomainsOptions ov;
    ov.transport_d_w_m2_k = 0.3;
    const SeasonalDomainsResult rv = seasonalEnergyBalanceDomains(
        g, t_var, kSeasonalVarFm, climate::ScalarOrField(kSeasonalVarAm),
        std::nullopt, ov);
    expectVec(rv.t_month, kSeasonalVarTMonth, 1e-6, 1e-6);
    expectVec(rv.t_anomaly_month, kSeasonalVarTAnom, 1e-6, 1e-6);
    expectVec(rv.a_season, kSeasonalVarASeason, 1e-6, 1e-6);

    // alias
    const SeasonalDomainsResult ra = seasonal_energy_balance(
        g, t_var, kSeasonalVarFm, climate::ScalarOrField(kSeasonalVarAm),
        std::nullopt, ov);
    expectVec(ra.a_season, rv.a_season, 0.0, 0.0);
}

TEST_CASE("domain_energy: diagnostics (non_negative, step errors)") {
    CHECK(nonNegative(std::vector<double>{0.0, 1.0}));
    CHECK(!nonNegative(std::vector<double>{0.0, -1e-10}));
    CHECK(nonNegative(std::vector<double>{0.0, -1e-10}, 1e-9));
    CHECK(non_negative(std::vector<double>{0.0, 1e-12}));
    // divergence / antisymmetry re-exported by domain_energy usage
    const DomainGraph g = makeG5();
    const std::vector<double> f = {0.5, -1.0, 2.0, 0.25, -0.75,
                                   1.5, -2.0, 0.3, -0.4, 0.9};
    expectVec(divergence(g, f), kTrDiv, 1e-6, 1e-12);
    CHECK(antisymmetryCheck(g, f));

    // step errors
    const std::vector<double> zf(g.n_edges(), 0.0);
    CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(4, 1.0)),
                    std::invalid_argument);
    std::vector<double> nanv(5, 1.0);
    nanv[2] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(energyTransportStep(g, nanv), std::invalid_argument);
    CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 2000.0)),
                    std::invalid_argument);
    {
        EnergyStepOptions o;
        o.area = std::vector<double>{1.0, 2.0};
        CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                            zf, o),
                        std::invalid_argument);
    }
    {
        EnergyStepOptions o;
        o.area = std::vector<double>(5, 0.0);
        CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                            zf, o),
                        std::invalid_argument);
    }
    {
        EnergyStepOptions o;
        o.n_sub = 0;
        CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                            zf, o),
                        std::invalid_argument);
    }
    {
        EnergyStepOptions o;
        o.dt_seconds = 0.0;
        CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                            zf, o),
                        std::invalid_argument);
    }
    {
        EnergyStepOptions o;
        o.cfl_limit = 0.0;
        CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                            zf, o),
                        std::invalid_argument);
    }
    CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0),
                                        std::vector<double>(3, 0.0)),
                    std::invalid_argument);
    std::vector<double> fnan(10, 0.0);
    fnan[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(energyTransportStep(g, std::vector<double>(5, 1.0), fnan),
                    std::invalid_argument);
    // transport_energy errors
    {
        TransportEnergyOptions o;
        o.steps = 0;
        CHECK_THROWS_AS(transportEnergy(g, std::vector<double>(5, 1.0), zf, o),
                        std::invalid_argument);
    }
    CHECK_THROWS_AS(transportEnergy(g, std::vector<double>(4, 1.0), zf),
                    std::invalid_argument);
}
