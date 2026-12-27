#pragma once

// Port of planetgen/climate/weather.py (W28w) — header-only, std-only.
// [G] simplifications:
//  - RNG ported literally from planetgen/rng.py (splitmix64/streamSeed/Pcg32/...).
//  - Cache format adapted to worldsim::JsonValue (no pickle); keys/types match Python cache_climate_fields_mesh.
//  - Mesh inputs use climate::Mesh from mesh.hpp; mesh->CellGraph conversion via vector_regions::toCellGraph.
//  - thermal wind for mesh computed per month via climate::thermalWindCells.
//  - nearest-center projection implemented directly via Mesh::nearestCenterIndex.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/mesh.hpp"
#include "riftfall/sgm/climate/sampling.hpp"
#include "riftfall/sgm/climate/solver.hpp"
#include "riftfall/sgm/climate/classify.hpp"
#include "riftfall/sgm/climate/wind.hpp"
#include "riftfall/sgm/vector_regions/domain_graph.hpp"
#include "riftfall/sgm/worldsim/json_lite.hpp"

namespace riftfall::sgm::climate {

// ---- constants (from weather.py) ----
inline constexpr double WEATHER_YEAR_S = 365.25 * 86400.0;
inline constexpr double WEATHER_EARTH_RADIUS_M = 6.371e6;
inline constexpr double WEATHER_RHO_AIR = 1.2;
inline constexpr double PERIOD_DEFAULT_S = 86400.0;
inline constexpr double PRESSURE_DEFAULT_PA = 101325.0;

inline constexpr double DIURNAL_LAND_MIN_K = 10.0;
inline constexpr double DIURNAL_LAND_MAX_K = 18.0;
inline constexpr double DIURNAL_OCEAN_MIN_K = 0.5;
inline constexpr double DIURNAL_OCEAN_MAX_K = 2.0;
inline constexpr double DIURNAL_CLOUD_DAMP = 0.4;

inline constexpr double WET_DAY_MEAN_MM = 12.0;
inline constexpr double GAMMA_SHAPE = 1.2;
inline constexpr double P10_REF = 0.45;
inline constexpr int CHAIN_LOOKBACK_DAYS = 64;
inline constexpr double DAY_BLEND_FRACTION = 1.0 / 48.0;

inline constexpr int CENTER_COUNT = 32;
inline constexpr double CENTER_RADIUS_MIN_M = 500.0e3;
inline constexpr double CENTER_RADIUS_MAX_M = 1500.0e3;
inline constexpr double CENTER_SPEED_MIN_MS = 10.0;
inline constexpr double CENTER_SPEED_MAX_MS = 20.0;
inline constexpr double CENTER_AMPLITUDE_PA = 1500.0;
inline constexpr double CENTER_AMP_CLIP = 2.5;
inline constexpr double CENTER_DIR_MIN_MS = 0.5;

inline constexpr double WIND_LIMIT_MS = 100.0;
inline constexpr double WIND_FLOOR_DEG = 15.0;
inline constexpr double EKMAN_OCEAN_DEG = 15.0;
inline constexpr double EKMAN_LAND_DEG = 25.0;
inline constexpr double PRECIP_HOURLY_MAX = 200.0;
inline constexpr double DRIZZLE_FRACTION = 0.05;
inline constexpr double FRONT_WEIGHT = 2.0;
inline constexpr double CONV_WEIGHT = 1.5;
inline constexpr double GRAD_T_REF_KM = 5.0e-6;
inline constexpr double DPDT_REF_PA_S = 3.0e-3;
inline constexpr double DIV_REF_INV_S = 1.0e-5;
inline constexpr double CONV_HOUR_AMPLITUDE = 0.4;
inline constexpr double CLOUD_PRESSURE_K = 0.03;
inline constexpr double CLOUD_WET_K = 0.15;

inline constexpr int WIND_KIND_MONSOON = 4;
inline constexpr double MONSOON_MIN_SPEED_MS = 1.0;

inline constexpr int WEATHER_MESH_MONTHS = 12;
inline constexpr int CACHE_CNX_DEFAULT = 360;
inline constexpr int CACHE_CNY_DEFAULT = 180;

// temperature.py constants
inline constexpr double LAT_MIN_ART = -90.0;
inline constexpr double LAT_STEP_ART = 5.0;
inline constexpr int LAT_COUNT_ART = 37;
inline constexpr double LON_MIN_ART = -180.0;
inline constexpr double LON_STEP_ART = 5.0;
inline constexpr int LON_COUNT_ART = 72;

// ---- RNG (ported from planetgen/rng.py) ----
namespace detail {

// MASK64 computed safely:
} // namespace detail

// redefine MASK64 safely
namespace detail {
inline constexpr std::uint64_t MASK64_V = ~0ULL;
inline constexpr std::uint32_t MASK32 = (1u << 31) * 2u - 1u; // 2^32-1
inline constexpr double TWO32 = 4294967296.0;

inline std::uint64_t splitmix64(std::uint64_t x) {
    x = (x + 0x9E3779B97F4A7C15ULL) & MASK64_V;
    std::uint64_t z = x;
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL) & MASK64_V;
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EBULL) & MASK64_V;
    return z ^ (z >> 31);
}

inline std::uint64_t streamSeed(std::uint64_t seed, const std::string& stage) {
    std::uint64_t h = seed & MASK64_V;
    for (unsigned char byte : stage) {
        h = splitmix64(h ^ byte);
    }
    return splitmix64(h);
}

struct Stream {
    virtual ~Stream() = default;
    virtual std::uint32_t nextU32() = 0;
    std::uint32_t next_u32() { return nextU32(); }
    double uniform() { return static_cast<double>(nextU32()) / TWO32; }
    double uniform_range(double lo, double hi) { return lo + (hi - lo) * uniform(); }
    int randint(int lo, int hi) {
        int span = hi - lo + 1;
        if (span <= 0) throw std::invalid_argument("bad span");
        std::uint64_t limit = 4294967296ULL - (4294967296ULL % static_cast<std::uint64_t>(span));
        while (true) {
            std::uint32_t value = nextU32();
            if (static_cast<std::uint64_t>(value) < limit) {
                return lo + static_cast<int>(static_cast<std::uint64_t>(value) % static_cast<std::uint64_t>(span));
            }
        }
    }
    template <typename T>
    std::vector<T> shuffled(std::vector<T> items) {
        for (int i = static_cast<int>(items.size()) - 1; i > 0; --i) {
            int j = randint(1, i + 1) - 1;
            std::swap(items[static_cast<std::size_t>(i)], items[static_cast<std::size_t>(j)]);
        }
        return items;
    }
};

struct Pcg32 : Stream {
    static constexpr std::uint64_t MULT = 6364136223846793005ULL;
    std::uint64_t state = 0;
    std::uint64_t inc = 0;
    Pcg32(std::uint64_t seed, const std::string& stage) {
        std::uint64_t base = streamSeed(seed, stage);
        state = 0;
        inc = ((splitmix64(base ^ 0x9E3779B97F4A7C15ULL) << 1) | 1ULL) & MASK64_V;
        nextU32();
        state = (state + base) & MASK64_V;
        nextU32();
    }
    std::uint32_t nextU32() override {
        std::uint64_t old = state;
        state = (old * MULT + inc) & MASK64_V;
        std::uint32_t xorshifted = static_cast<std::uint32_t>(((old >> 18) ^ old) >> 27);
        std::uint32_t rot = static_cast<std::uint32_t>(old >> 59);
        return (xorshifted >> rot) | (xorshifted << ((-rot) & 31));
    }
};

struct SplitMix64Stream : Stream {
    std::uint64_t state = 0;
    SplitMix64Stream(std::uint64_t seed, const std::string& stage) {
        state = streamSeed(seed, stage);
    }
    std::uint32_t nextU32() override {
        state = (state + 0x9E3779B97F4A7C15ULL) & MASK64_V;
        return static_cast<std::uint32_t>(splitmix64(state) >> 32);
    }
};

inline std::vector<std::string> algorithms() {
    return {"pcg32", "splitmix64"};
}

inline std::unique_ptr<Stream> create(std::uint64_t seed, const std::string& stage, const std::string& algorithm = "pcg32") {
    if (algorithm == "pcg32") return std::make_unique<Pcg32>(seed, stage);
    if (algorithm == "splitmix64") return std::make_unique<SplitMix64Stream>(seed, stage);
    throw std::invalid_argument("unknown rng algorithm: " + algorithm);
}

} // namespace detail

// bring RNG into climate namespace
inline std::uint64_t splitmix64(std::uint64_t x) { return detail::splitmix64(x); }
inline std::uint64_t streamSeed(std::uint64_t seed, const std::string& stage) { return detail::streamSeed(seed, stage); }
inline std::uint64_t stream_seed(std::uint64_t seed, const std::string& stage) { return detail::streamSeed(seed, stage); }
inline std::unique_ptr<detail::Stream> createRng(std::uint64_t seed, const std::string& stage, const std::string& algorithm = "pcg32") { return detail::create(seed, stage, algorithm); }
// MASK64 alias
inline constexpr std::uint64_t MASK64 = detail::MASK64_V;
inline constexpr std::uint32_t MASK32 = detail::MASK32;
inline constexpr double TWO32 = detail::TWO32;

// ---- helper free functions ----
inline double _norm_ppf(double u) {
    const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02,
         -2.759285104469687e+02, 1.383577518672690e+02,
         -3.066479806614716e+01, 2.506628277459239e+00};
    const double b[] = {-5.447609898823091e+01, 1.615858368580409e+02,
         -1.556989798598866e+02, 6.680131188771972e+01,
         -1.328068155288572e+01};
    const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01,
         -2.400758277161838e+00, -2.549732539343734e+00,
         4.374663982698783e+00, 2.938163982698783e+00};
    const double d[] = {7.784695709041462e-03, 3.224671290700398e-01,
         2.445134137142996e+00, 3.754408661907416e+00};
    const double p_low = 0.02425, p_high = 1.0 - 0.02425;
    if (u < p_low) {
        double q = std::sqrt(-2.0 * std::log(u));
        return (((((c[0]*q+c[1])*q+c[2])*q+c[3])*q+c[4])*q+c[5]) /
               ((((d[0]*q+d[1])*q+d[2])*q+d[3])*q+1.0);
    }
    if (u <= p_high) {
        double q = u - 0.5;
        double r = q*q;
        return (((((a[0]*r+a[1])*r+a[2])*r+a[3])*r+a[4])*r+a[5])*q /
               (((((b[0]*r+b[1])*r+b[2])*r+b[3])*r+b[4])*r+1.0);
    }
    double q = std::sqrt(-2.0 * std::log(1.0 - u));
    return -(((((c[0]*q+c[1])*q+c[2])*q+c[3])*q+c[4])*q+c[5]) /
            ((((d[0]*q+d[1])*q+d[2])*q+d[3])*q+1.0);
}

inline double _gamma_ppf(double u, double shape, double scale) {
    u = std::min(std::max(u, 1.0e-9), 1.0 - 1.0e-9);
    double z = _norm_ppf(u);
    double x = std::pow(1.0 - 1.0/(9.0*shape) + z/(3.0*std::sqrt(shape)), 3);
    return std::max(x, 0.0) * shape * scale;
}

template <typename... Args>
double _hash_uniform(std::uint64_t base, Args... parts) {
    std::uint64_t h = base & MASK64;
    std::uint64_t arr[] = { (std::uint64_t)parts... };
    for (std::size_t idx = 0; idx < sizeof...(parts); ++idx) {
        h = detail::splitmix64(h ^ (arr[idx] & MASK64));
    }
    return (detail::splitmix64(h) >> 32) / TWO32;
}

inline double _bilinear(const std::vector<double>& field, int ny, int nx, double fy, double fx) {
    double fyy = std::fmod(fy, (double)ny);
    if (fyy < 0) fyy += ny;
    double fxx = std::fmod(fx, (double)nx);
    if (fxx < 0) fxx += nx;
    int j0 = (int)std::floor(fyy) % ny;
    if (j0 < 0) j0 += ny;
    int i0 = (int)std::floor(fxx) % nx;
    if (i0 < 0) i0 += nx;
    double aj = fyy - std::floor(fyy);
    double ai = fxx - std::floor(fxx);
    int j1 = (j0 + 1) % ny;
    int i1 = (i0 + 1) % nx;
    auto at = [&](int j, int i) { return field[(size_t)j * (size_t)nx + (size_t)i]; };
    return (1.0 - aj) * (1.0 - ai) * at(j0, i0)
         + aj * (1.0 - ai) * at(j1, i0)
         + (1.0 - aj) * ai * at(j0, i1)
         + aj * ai * at(j1, i1);
}

inline double _coriolis(double lat_deg, double period_seconds) {
    double omega = 2.0 * kPi / period_seconds;
    double f_cor = 2.0 * omega * std::sin(lat_deg * kDegToRad);
    double floor = 2.0 * omega * std::sin(WIND_FLOOR_DEG * kDegToRad);
    if (std::fabs(f_cor) < floor) {
        return std::copysign(floor, f_cor == 0.0 ? 1.0 : f_cor);
    }
    return f_cor;
}

inline double _smoothstep(double x) {
    x = std::min(std::max(x, 0.0), 1.0);
    return x * x * (3.0 - 2.0 * x);
}

// ---- structs for build inputs ----
struct SurfaceFields {
    std::vector<std::vector<double>> t_month; // (12, n) flattened per month
    std::vector<double> f_c; // (n)
};

struct MoistureFields {
    std::vector<double> precip_mm_year; // (n)
    std::vector<double> cloudiness; // (n)
    std::vector<double> w; // (n)
};

// ---- WeatherSample ----
struct WeatherSample {
    double temperatureC = 0.0;
    double precipitationMmPerHour = 0.0;
    double windU = 0.0;
    double windV = 0.0;
    double cloudPercent = 0.0;
    double pressureHpa = 0.0;
};

// ---- classify_monsoon ----
inline std::vector<std::uint8_t> classify_monsoon(
    const std::vector<std::vector<std::vector<double>>>& u_month,
    const std::vector<double>& lat_deg,
    double min_speed_ms = MONSOON_MIN_SPEED_MS) {
    // u_month: (12, ny, nx)
    int months = (int)u_month.size();
    if (months == 0) throw std::invalid_argument("u_month empty");
    int ny = (int)lat_deg.size();
    int nx = (int)u_month[0][0].size();
    // u_zonal (months, ny)
    std::vector<std::vector<double>> u_zonal(months, std::vector<double>(ny, 0.0));
    for (int m = 0; m < months; ++m)
        for (int j = 0; j < ny; ++j) {
            double s = 0.0;
            for (int i = 0; i < nx; ++i) s += u_month[m][j][i];
            u_zonal[m][j] = s / (double)nx;
        }
    std::vector<double> m0(ny);
    for (int j = 0; j < ny; ++j) {
        m0[j] = (wind::hemisphereSign(lat_deg[j]) >= 0) ? MONTH0_NORTH : MONTH0_SOUTH;
    }
    std::vector<double> u_summer(ny, 0.0), u_winter(ny, 0.0);
    std::vector<int> cnt_s(ny, 0), cnt_w(ny, 0);
    for (int m = 0; m < months; ++m) {
        for (int j = 0; j < ny; ++j) {
            double diff = std::fmod((double)m - m0[j] + 6.0, 12.0);
            if (diff < 0) diff += 12.0;
            diff = std::fabs(diff - 6.0);
            bool summer = diff < 3.0;
            if (summer) { u_summer[j] += u_zonal[m][j]; ++cnt_s[j]; }
            else { u_winter[j] += u_zonal[m][j]; ++cnt_w[j]; }
        }
    }
    for (int j = 0; j < ny; ++j) {
        if (cnt_s[j] > 0) u_summer[j] /= cnt_s[j];
        if (cnt_w[j] > 0) u_winter[j] /= cnt_w[j];
    }
    std::vector<double> annual(ny, 0.0);
    for (int j = 0; j < ny; ++j)
        for (int m = 0; m < months; ++m) annual[j] += u_zonal[m][j];
    for (int j = 0; j < ny; ++j) annual[j] /= months;

    std::vector<std::uint8_t> base = wind::classifyWindKind(
        std::vector<double>(lat_deg.begin(), lat_deg.end()),
        annual);

    std::vector<std::uint8_t> out(ny);
    for (int j = 0; j < ny; ++j) {
        bool flip = (std::copysign(1.0, u_summer[j]) * std::copysign(1.0, u_winter[j]) < 0.0)
                 && (std::min(std::fabs(u_summer[j]), std::fabs(u_winter[j])) > min_speed_ms);
        out[j] = flip ? (std::uint8_t)WIND_KIND_MONSOON : base[j];
    }
    return out;
}

inline std::uint8_t classifyMonsoonScalar() { return 0; }

inline std::vector<std::uint8_t> classify_monsoon_cells(
    const std::vector<std::vector<double>>& u_month,
    const std::vector<double>& lat_deg,
    double min_speed_ms = MONSOON_MIN_SPEED_MS) {
    // u_month: (12, n)
    int months = (int)u_month.size();
    if (months != WEATHER_MESH_MONTHS) throw std::invalid_argument("u_month: need 12 months");
    int n = (int)lat_deg.size();
    if ((int)u_month[0].size() != n) throw std::invalid_argument("u_month shape mismatch");
    std::vector<double> m0(n);
    for (int i = 0; i < n; ++i) {
        m0[i] = (wind::hemisphereSign(lat_deg[i]) >= 0) ? MONTH0_NORTH : MONTH0_SOUTH;
    }
    std::vector<double> u_summer(n, 0.0), u_winter(n, 0.0);
    std::vector<int> cnt_s(n, 0), cnt_w(n, 0);
    for (int m = 0; m < months; ++m) {
        for (int i = 0; i < n; ++i) {
            double diff = std::fmod((double)m - m0[i] + 6.0, 12.0);
            if (diff < 0) diff += 12.0;
            diff = std::fabs(diff - 6.0);
            bool summer = diff < 3.0;
            if (summer) { u_summer[i] += u_month[m][i]; ++cnt_s[i]; }
            else { u_winter[i] += u_month[m][i]; ++cnt_w[i]; }
        }
    }
    for (int i = 0; i < n; ++i) {
        if (cnt_s[i] > 0) u_summer[i] /= cnt_s[i];
        if (cnt_w[i] > 0) u_winter[i] /= cnt_w[i];
    }
    std::vector<double> annual(n, 0.0);
    for (int i = 0; i < n; ++i)
        for (int m = 0; m < months; ++m) annual[i] += u_month[m][i];
    for (int i = 0; i < n; ++i) annual[i] /= months;

    std::vector<std::uint8_t> base = wind::classifyWindKind(
        std::vector<double>(lat_deg.begin(), lat_deg.end()), annual);

    std::vector<std::uint8_t> out(n);
    for (int i = 0; i < n; ++i) {
        bool flip = (std::copysign(1.0, u_summer[i]) * std::copysign(1.0, u_winter[i]) < 0.0)
                 && (std::min(std::fabs(u_summer[i]), std::fabs(u_winter[i])) > min_speed_ms);
        out[i] = flip ? (std::uint8_t)WIND_KIND_MONSOON : base[i];
    }
    return out;
}

// camelCase aliases
inline std::vector<std::uint8_t> classifyMonsoon(const std::vector<std::vector<std::vector<double>>>& u, const std::vector<double>& lat, double ms = MONSOON_MIN_SPEED_MS) {
    return classify_monsoon(u, lat, ms);
}
inline std::vector<std::uint8_t> classifyMonsoonCells(const std::vector<std::vector<double>>& u, const std::vector<double>& lat, double ms = MONSOON_MIN_SPEED_MS) {
    return classify_monsoon_cells(u, lat, ms);
}


// forward declarations
class WeatherModel;
WeatherModel build_weather_model(
    const std::vector<double>& lat_deg,
    const std::vector<char>& is_water,
    const SurfaceFields& surface_out,
    const MoistureFields& moisture_out,
    std::uint64_t seed,
    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month,
    double period_seconds,
    double year_seconds,
    double pressure_pa,
    double radius,
    const std::string& rng_algorithm,
    int n_centers);

WeatherModel build_weather_model_mesh(
    const Mesh& mesh,
    const std::vector<char>& is_water,
    const SurfaceFields& surface_out,
    const MoistureFields& moisture_out,
    std::uint64_t seed,
    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month,
    double period_seconds,
    double year_seconds,
    double pressure_pa,
    double radius,
    double gravity,
    const std::string& rng_algorithm,
    int n_centers);

// ---- WeatherModel ----
class WeatherModel {
public:
    bool is_mesh = false;
    std::optional<Mesh> mesh;
    std::vector<double> lat_deg;
    int ny = 0;
    int nx = 0;
    int n_cells = 0;

    std::vector<std::vector<double>> t_month;
    std::vector<std::vector<double>> p_month;
    std::vector<std::vector<double>> u_month;
    std::vector<std::vector<double>> v_month;

    std::vector<char> is_water;
    std::vector<double> water_f;
    std::vector<double> f_c;
    std::vector<double> cloudiness;
    std::vector<double> w_mm;

    std::uint64_t seed = 0;
    double period_seconds = PERIOD_DEFAULT_S;
    double year_seconds = WEATHER_YEAR_S;
    double pressure_pa = PRESSURE_DEFAULT_PA;
    double radius = WEATHER_EARTH_RADIUS_M;
    int lookback = CHAIN_LOOKBACK_DAYS;

    double dx_m = 0.0;
    double dy_m = 0.0;
    double width_m = 0.0;
    double height_m = 0.0;
    double month_hours = 0.0;
    double day_blend = DAY_BLEND_FRACTION;

    std::uint64_t hash_base = 0;

    // chain params (12, n)
    std::vector<std::vector<double>> rho_m;
    std::vector<std::vector<double>> p01_m;
    std::vector<std::vector<double>> p11_m;
    std::vector<std::vector<double>> theta_m;
    std::vector<std::vector<double>> grad_t;

    struct Center { double x0=0,y0=0,vx=0,vy=0,r_m=0,amp=0; };
    std::vector<Center> centers;

    // mesh geometry
    std::vector<double> mesh_lat;
    std::vector<double> mesh_lon;
    CellGraph cg;
    bool has_cg = false;

    WeatherModel() = default;

    WeatherModel(const std::vector<double>& lat_deg_in,
                const std::vector<char>& is_water_in,
                const std::vector<std::vector<double>>& t_month_in,
                const std::vector<std::vector<double>>& p_month_in,
                const std::vector<std::vector<double>>& u_month_in,
                const std::vector<std::vector<double>>& v_month_in,
                const std::vector<double>& f_c_in,
                const std::vector<double>& cloudiness_in,
                const std::vector<double>& w_mm_in,
                std::uint64_t seed_in,
                double period_seconds_in = PERIOD_DEFAULT_S,
                double year_seconds_in = WEATHER_YEAR_S,
                double pressure_pa_in = PRESSURE_DEFAULT_PA,
                double radius_in = WEATHER_EARTH_RADIUS_M,
                const std::string& rng_algorithm = "pcg32",
                int n_centers = CENTER_COUNT,
                int chain_lookback_in = CHAIN_LOOKBACK_DAYS,
                std::optional<Mesh> mesh_in = std::nullopt);

    static WeatherModel from_stages(const std::vector<double>& lat_deg,
                                    const std::vector<char>& is_water,
                                    const SurfaceFields& surface_out,
                                    const MoistureFields& moisture_out,
                                    std::uint64_t seed,
                                    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month = std::nullopt,
                                    double period_seconds = PERIOD_DEFAULT_S,
                                    double year_seconds = WEATHER_YEAR_S,
                                    double pressure_pa = PRESSURE_DEFAULT_PA,
                                    double radius = WEATHER_EARTH_RADIUS_M,
                                    const std::string& rng_algorithm = "pcg32",
                                    int n_centers = CENTER_COUNT) {
        return build_weather_model(lat_deg, is_water, surface_out, moisture_out, seed, wind_month,
                                   period_seconds, year_seconds, pressure_pa, radius, rng_algorithm, n_centers);
    }

    WeatherSample sample(double lat, double lon, double t);
    std::vector<std::uint8_t> wind_kind();

    // helpers (public for tests)
    void _build_chain_params();
    void _build_grad_t();
    void _build_centers(const std::string& rng_algorithm, int n_centers);
    int _month_of_day(int day);
    std::pair<int, double> _chain_cell(int day, int j, int i);
    std::pair<double, double> _day_state(int day, double fy, double fx);
    std::pair<int, double> _chain_cell_mesh(int day, int cell);
    std::pair<double, double> _centers_grad(double px, double py, double t);
    std::pair<double, double> _centers_pressure(double px, double py, double t);
    std::pair<double, double> _synoptic_wind(double px, double py, double lat_deg, double beta_deg, double t);
    WeatherSample _assemble_weather(double t, double lat, double lon,
        double t_clim, double rate_clim, double u_clim, double v_clim,
        double cloud, double water_frac, double f_c, double grad_t,
        double wet, double amount);
    WeatherSample _sample_mesh(double lat, double lon, double t);

    // camelCase aliases
    WeatherSample Sample(double lat, double lon, double t ) { return sample(lat, lon, t); }
};

// ---- WeatherModel constructor impl ----
inline WeatherModel::WeatherModel(const std::vector<double>& lat_deg_in,
                const std::vector<char>& is_water_in,
                const std::vector<std::vector<double>>& t_month_in,
                const std::vector<std::vector<double>>& p_month_in,
                const std::vector<std::vector<double>>& u_month_in,
                const std::vector<std::vector<double>>& v_month_in,
                const std::vector<double>& f_c_in,
                const std::vector<double>& cloudiness_in,
                const std::vector<double>& w_mm_in,
                std::uint64_t seed_in,
                double period_seconds_in,
                double year_seconds_in,
                double pressure_pa_in,
                double radius_in,
                const std::string& rng_algorithm,
                int n_centers,
                int chain_lookback_in,
                std::optional<Mesh> mesh_in) {
    mesh = mesh_in;
    is_mesh = mesh.has_value();
    lat_deg = lat_deg_in;
    seed = seed_in & MASK64;
    period_seconds = period_seconds_in;
    year_seconds = year_seconds_in;
    pressure_pa = pressure_pa_in;
    radius = radius_in;
    lookback = chain_lookback_in;

    if (t_month_in.size() != 12) throw std::invalid_argument("t_month: need 12 months");
    for (auto& m : t_month_in) if (m.empty()) throw std::invalid_argument("t_month empty month");

    if (is_mesh) {
        Mesh& msh = *mesh;
        n_cells = msh.nCells();
        ny = 0; nx = 0;
        if ((int)lat_deg.size() != n_cells) throw std::invalid_argument("lat_deg: shape mismatch for mesh");
        for (double x : lat_deg) if (!std::isfinite(x)) throw std::invalid_argument("lat_deg: NaN/inf");
        if (lat_deg.size() && (lat_deg.front() < -90 || lat_deg.back() > 90)) {
            // loose check
        }
        t_month = t_month_in;
        p_month = p_month_in;
        u_month = u_month_in;
        v_month = v_month_in;
        // validate shapes
        for (const auto& arr : {t_month, p_month, u_month, v_month}) {
            if (arr.size() != 12) throw std::invalid_argument("month field: need 12");
            for (const auto& mm : arr) if ((int)mm.size() != n_cells) throw std::invalid_argument("month field shape mismatch");
        }
        if (is_water_in.size() == 1) {
            is_water.assign(n_cells, is_water_in[0]);
        } else {
            if ((int)is_water_in.size() != n_cells) throw std::invalid_argument("is_water shape mismatch");
            is_water = is_water_in;
        }
        water_f.resize(n_cells);
        for (int i = 0; i < n_cells; ++i) water_f[i] = is_water[i] ? 1.0 : 0.0;
        f_c.resize(n_cells);
        for (int i = 0; i < n_cells; ++i) f_c[i] = std::min(std::max(f_c_in[i], 0.0), 1.0);
        cloudiness.resize(n_cells);
        for (int i = 0; i < n_cells; ++i) cloudiness[i] = std::min(std::max(cloudiness_in[i], 0.0), 1.0);
        if ((int)w_mm_in.size() != n_cells) throw std::invalid_argument("w_mm shape mismatch");
        w_mm = w_mm_in;
        if (radius <= 0) radius = msh.radius_m;
        double cell_size = std::sqrt(4.0 * kPi * radius * radius / (double)n_cells);
        dx_m = cell_size;
        dy_m = cell_size;
        // mesh geometry
        CellGraph cg_ = vector_regions::toCellGraph(msh.toCellGraph());
        cg = cg_;
        has_cg = true;
        auto ll = meshCenterLatlon(cg);
        mesh_lat = ll.first;
        mesh_lon = ll.second;
    } else {
        if (lat_deg_in.empty()) throw std::invalid_argument("lat_deg empty");
        ny = (int)lat_deg_in.size();
        int n = (int)t_month_in[0].size();
        if (n % ny != 0) throw std::invalid_argument("t_month size not divisible by ny");
        nx = n / ny;
        t_month = t_month_in;
        p_month = p_month_in;
        u_month = u_month_in;
        v_month = v_month_in;
        for (const auto& arr : {t_month, p_month, u_month, v_month}) {
            if (arr.size() != 12) throw std::invalid_argument("month field: need 12");
            for (const auto& mm : arr) if ((int)mm.size() != n) throw std::invalid_argument("month field shape mismatch");
        }
        if ((int)is_water_in.size() != n) throw std::invalid_argument("is_water shape mismatch");
        is_water = is_water_in;
        water_f.resize(n);
        for (int i = 0; i < n; ++i) water_f[i] = is_water[i] ? 1.0 : 0.0;
        f_c.resize(n);
        for (int i = 0; i < n; ++i) f_c[i] = std::min(std::max(f_c_in[i], 0.0), 1.0);
        cloudiness.resize(n);
        for (int i = 0; i < n; ++i) cloudiness[i] = std::min(std::max(cloudiness_in[i], 0.0), 1.0);
        if ((int)w_mm_in.size() != n) throw std::invalid_argument("w_mm shape mismatch");
        w_mm = w_mm_in;
        dx_m = 2.0 * kPi * radius / (double)nx;
        dy_m = kPi * radius / (double)ny;
    }
    width_m = 2.0 * kPi * radius;
    height_m = kPi * radius;
    month_hours = year_seconds / 12.0 / 3600.0;
    day_blend = DAY_BLEND_FRACTION;
    hash_base = detail::streamSeed(seed, "weather.fields");

    _build_chain_params();
    _build_grad_t();
    _build_centers(rng_algorithm, n_centers);
}

// impl helpers
inline void WeatherModel::_build_chain_params() {
    int n = is_mesh ? n_cells : (ny * nx);
    int months = 12;
    rho_m.assign(months, std::vector<double>(n, 0.0));
    p01_m.assign(months, std::vector<double>(n, 0.0));
    p11_m.assign(months, std::vector<double>(n, 0.0));
    theta_m.assign(months, std::vector<double>(n, 0.0));
    double days_month = year_seconds / period_seconds / 12.0;
    for (int m = 0; m < months; ++m) {
        for (int c = 0; c < n; ++c) {
            double p_m = p_month[m][c];
            double rho = p_m / (WET_DAY_MEAN_MM * days_month);
            rho = std::min(std::max(rho, 0.02), 0.95);
            double p10 = P10_REF - 0.3 * (rho - 0.5);
            p10 = std::min(std::max(p10, 0.15), 0.7);
            double p01 = rho * p10 / std::max(1.0 - rho, 1.0e-6);
            p01 = std::min(std::max(p01, 0.01), 0.8);
            double p11 = 1.0 - p10;
            double mu_wet = p_m / std::max(rho * days_month, 1.0e-6);
            double theta = mu_wet / GAMMA_SHAPE;
            rho_m[m][c] = rho;
            p01_m[m][c] = p01;
            p11_m[m][c] = p11;
            theta_m[m][c] = theta;
        }
    }
}

inline void WeatherModel::_build_grad_t() {
    int n = is_mesh ? n_cells : (ny * nx);
    grad_t.assign(12, std::vector<double>(n, 0.0));
    if (is_mesh) {
        CellGraph& g = cg;
        for (int m = 0; m < 12; ++m) {
            auto gf = gradient(g, t_month[m]);
            auto g3 = fluxToVelocity(g, gf);
            for (int c = 0; c < n; ++c) {
                grad_t[m][c] = std::hypot(g3[c][0], std::hypot(g3[c][1], g3[c][2]));
            }
        }
    } else {
        for (int m = 0; m < 12; ++m) {
            auto res = wind::derivatives(t_month[m], ny, nx, dx_m, dy_m);
            const auto& gx = res.first;
            const auto& gy = res.second;
            for (int c = 0; c < n; ++c) {
                grad_t[m][c] = std::hypot(gx[c], gy[c]);
            }
        }
    }
}

inline void WeatherModel::_build_centers(const std::string& rng_algorithm, int n_centers) {
    auto stream = detail::create(seed, "weather.centers", rng_algorithm);
    int n = is_mesh ? n_cells : (ny * nx);
    // mean/std of w_mm
    double w_mean = 0.0;
    for (double x : w_mm) w_mean += x;
    w_mean /= (double)n;
    double var = 0.0;
    for (double x : w_mm) var += (x - w_mean) * (x - w_mean);
    var /= (double)n;
    double w_std = std::sqrt(var);
    double w_scale = w_std > 1.0e-9 ? w_std : 1.0;
    // annual u/v
    std::vector<double> u_ann(n, 0.0), v_ann(n, 0.0);
    for (int m = 0; m < 12; ++m)
        for (int c = 0; c < n; ++c) {
            u_ann[c] += u_month[m][c];
            v_ann[c] += v_month[m][c];
        }
    for (int c = 0; c < n; ++c) { u_ann[c] /= 12.0; v_ann[c] /= 12.0; }

    centers.clear();
    for (int ci = 0; ci < n_centers; ++ci) {
        double x0 = stream->uniform_range(0.0, width_m);
        double y0 = stream->uniform_range(0.0, height_m);
        double r_m = stream->uniform_range(CENTER_RADIUS_MIN_M, CENTER_RADIUS_MAX_M);
        double speed = stream->uniform_range(CENTER_SPEED_MIN_MS, CENTER_SPEED_MAX_MS);
        double uu, vv, w_at;
        if (is_mesh) {
            double lat_q = 90.0 - (y0 / height_m) * 180.0;
            double lon_q = (x0 / width_m) * 360.0 - 180.0;
            int cell = mesh->nearestCenterIndex(lat_q, lon_q);
            uu = u_ann[cell];
            vv = v_ann[cell];
            w_at = w_mm[cell];
        } else {
            double fy = y0 / height_m * (double)ny - 0.5;
            double fx = x0 / width_m * (double)nx - 0.5;
            uu = _bilinear(u_ann, ny, nx, fy, fx);
            vv = _bilinear(v_ann, ny, nx, fy, fx);
            w_at = _bilinear(w_mm, ny, nx, fy, fx);
        }
        double sp = std::hypot(uu, vv);
        double ux, vx;
        if (sp < CENTER_DIR_MIN_MS) { ux = 1.0; vx = 0.0; }
        else { ux = uu / sp; vx = vv / sp; }
        double amp = -CENTER_AMPLITUDE_PA * std::min(std::max((w_at - w_mean) / w_scale, 0.0), CENTER_AMP_CLIP);
        centers.push_back({x0, y0, ux * speed, vx * speed, r_m, amp});
    }
}

inline int WeatherModel::_month_of_day(int day ) {
    double x = std::fmod((day + 0.5) * period_seconds, year_seconds);
    if (x < 0) x += year_seconds;
    int m = (int)(x / year_seconds * 12.0);
    m %= 12;
    if (m < 0) m += 12;
    return m;
}

inline std::pair<int, double> WeatherModel::_chain_cell(int day, int j, int i ) {
    int ny_ = ny, nx_ = nx;
    int jj = ((j % ny_) + ny_) % ny_;
    int ii = ((i % nx_) + nx_) % nx_;
    int state = 0;
    for (int k = day - lookback; k <= day; ++k) {
        int m = _month_of_day(k);
        double u = _hash_uniform(hash_base, (std::uint64_t)jj, (std::uint64_t)ii, (std::uint64_t)k);
        double thr = state ? p11_m[m][jj * nx_ + ii] : p01_m[m][jj * nx_ + ii];
        state = (u < thr) ? 1 : 0;
    }
    int m = _month_of_day(day);
    double u2 = _hash_uniform(hash_base, (std::uint64_t)jj, (std::uint64_t)ii, (std::uint64_t)day, 0x5DEECE66DULL);
    double amount = _gamma_ppf(u2, GAMMA_SHAPE, theta_m[m][jj * nx_ + ii]);
    return {state, amount};
}

inline std::pair<double, double> WeatherModel::_day_state(int day, double fy, double fx ) {
    int j0 = (int)std::floor(fy);
    int i0 = (int)std::floor(fx);
    double aj = fy - std::floor(fy);
    double ai = fx - std::floor(fx);
    double wet = 0.0, amount = 0.0;
    struct T { int j; int i; double w; };
    T ts[4] = {{j0,i0,(1.0-aj)*(1.0-ai)},
               {j0+1,i0,aj*(1.0-ai)},
               {j0,i0+1,(1.0-aj)*ai},
               {j0+1,i0+1,aj*ai}};
    for (auto& t : ts) {
        int j = ((t.j % ny) + ny) % ny;
        int i = ((t.i % nx) + nx) % nx;
        auto [s, a] = _chain_cell(day, j, i);
        wet += t.w * (double)s;
        amount += t.w * a;
    }
    return {wet, amount};
}

inline std::pair<int, double> WeatherModel::_chain_cell_mesh(int day, int cell ) {
    int state = 0;
    for (int k = day - lookback; k <= day; ++k) {
        int m = _month_of_day(k);
        double u = _hash_uniform(hash_base, (std::uint64_t)cell, (std::uint64_t)k);
        double thr = state ? p11_m[m][cell] : p01_m[m][cell];
        state = (u < thr) ? 1 : 0;
    }
    int m = _month_of_day(day);
    double u2 = _hash_uniform(hash_base, (std::uint64_t)cell, (std::uint64_t)day, 0x5DEECE66DULL);
    double amount = _gamma_ppf(u2, GAMMA_SHAPE, theta_m[m][cell]);
    return {state, amount};
}

inline std::pair<double, double> WeatherModel::_centers_grad(double px, double py, double t ) {
    double gx = 0.0, gy = 0.0;
    for (const auto& c : centers) {
        double cx = std::fmod(c.x0 + c.vx * t, width_m);
        if (cx < 0) cx += width_m;
        double cy = std::fmod(c.y0 + c.vy * t, height_m);
        if (cy < 0) cy += height_m;
        double dx = px - cx;
        dx -= width_m * std::round(dx / width_m);
        double dy = py - cy;
        dy -= height_m * std::round(dy / height_m);
        double e = std::exp(-(dx*dx + dy*dy) / (2.0 * c.r_m * c.r_m));
        gx -= c.amp * e * dx / (c.r_m * c.r_m);
        gy -= c.amp * e * dy / (c.r_m * c.r_m);
    }
    return {gx, gy};
}

inline std::pair<double, double> WeatherModel::_centers_pressure(double px, double py, double t ) {
    double p = 0.0, dpdt = 0.0;
    for (const auto& c : centers) {
        double cx = std::fmod(c.x0 + c.vx * t, width_m);
        if (cx < 0) cx += width_m;
        double cy = std::fmod(c.y0 + c.vy * t, height_m);
        if (cy < 0) cy += height_m;
        double dx = px - cx;
        dx -= width_m * std::round(dx / width_m);
        double dy = py - cy;
        dy -= height_m * std::round(dy / height_m);
        double e = std::exp(-(dx*dx + dy*dy) / (2.0 * c.r_m * c.r_m));
        p += c.amp * e;
        dpdt += c.amp * e * (dx * c.vx + dy * c.vy) / (c.r_m * c.r_m);
    }
    return {p, dpdt};
}

inline std::pair<double, double> WeatherModel::_synoptic_wind(double px, double py, double lat_deg, double beta_deg, double t ) {
    auto [gx, gy] = _centers_grad(px, py, t);
    double f_cor = _coriolis(lat_deg, period_seconds);
    double v0x = -gx / (WEATHER_RHO_AIR * f_cor);
    double v0y = -gy / (WEATHER_RHO_AIR * f_cor);
    double ang = (beta_deg - 90.0) * kDegToRad;
    double ca = std::cos(ang);
    double sa = std::sin(ang);
    return {v0x * ca - v0y * sa, v0x * sa + v0y * ca};
}

inline WeatherSample WeatherModel::_assemble_weather(double t, double lat, double lon,
        double t_clim, double rate_clim, double u_clim, double v_clim,
        double cloud, double water_frac, double f_c, double grad_t,
        double wet, double amount ) {
    double t_day = period_seconds;
    double t_loc = t + (lon / 360.0) * t_day;
    double hour = std::fmod(t_loc, t_day) / t_day * 24.0;
    if (hour < 0) hour += 24.0;

    double a_ocean = DIURNAL_OCEAN_MAX_K + (DIURNAL_OCEAN_MIN_K - DIURNAL_OCEAN_MAX_K) * cloud;
    double a_land = DIURNAL_LAND_MIN_K + (DIURNAL_LAND_MAX_K - DIURNAL_LAND_MIN_K) * f_c;
    double a_base = a_ocean * water_frac + a_land * (1.0 - water_frac);
    double a_diurnal = a_base * (1.0 - DIURNAL_CLOUD_DAMP * cloud);
    double temp = t_clim + a_diurnal * std::cos(2.0 * kPi * (hour - 15.0) / 24.0);

    double px = (lon + 180.0) / 360.0 * width_m;
    double py = (90.0 - lat) / 180.0 * height_m;
    auto [p_anom, dpdt] = _centers_pressure(px, py, t);
    double beta_deg = EKMAN_LAND_DEG - (EKMAN_LAND_DEG - EKMAN_OCEAN_DEG) * water_frac;
    auto [vsx, vsy] = _synoptic_wind(px, py, lat, beta_deg, t);

    // divergence
    auto w1 = _synoptic_wind(px + dx_m, py, lat, beta_deg, t);
    auto w2 = _synoptic_wind(px - dx_m, py, lat, beta_deg, t);
    auto w3 = _synoptic_wind(px, py + dy_m, lat, beta_deg, t);
    auto w4 = _synoptic_wind(px, py - dy_m, lat, beta_deg, t);
    double div = (w1.first - w2.first) / (2.0 * dx_m) + (w3.second - w4.second) / (2.0 * dy_m);
    double conv = std::min(std::max(-div / DIV_REF_INV_S, 0.0), 1.0);

    double front = std::min(std::max(grad_t / GRAD_T_REF_KM, 0.0), 1.0)
                 * std::min(std::max(-dpdt / DPDT_REF_PA_S, 0.0), 1.0);

    double a_conv = CONV_HOUR_AMPLITUDE * (1.0 - cloud);
    double w_hour = 1.0 + a_conv * std::cos(2.0 * kPi * (hour - 15.0) / 24.0);
    double drizzle = DRIZZLE_FRACTION * rate_clim;
    double precip = (1.0 - wet) * drizzle
                  + wet * std::max(amount, 0.0) * w_hour / 24.0
                  + rate_clim * (FRONT_WEIGHT * front + CONV_WEIGHT * conv);
    precip = std::min(std::max(precip, 0.0), PRECIP_HOURLY_MAX);

    double wx = u_clim + vsx;
    double wy = v_clim + vsy;
    double speed = std::hypot(wx, wy);
    if (speed > WIND_LIMIT_MS) { wx *= WIND_LIMIT_MS / speed; wy *= WIND_LIMIT_MS / speed; }

    double p_hpa = (pressure_pa + p_anom) / 100.0;
    double cloud_pct = std::min(std::max(100.0 * (cloud + CLOUD_PRESSURE_K * (-p_anom / 100.0) + CLOUD_WET_K * wet), 0.0), 100.0);

    WeatherSample s;
    s.temperatureC = temp;
    s.precipitationMmPerHour = precip;
    s.windU = wx;
    s.windV = wy;
    s.cloudPercent = cloud_pct;
    s.pressureHpa = p_hpa;
    return s;
}

inline WeatherSample WeatherModel::sample(double lat, double lon, double t ) {
    if (is_mesh) return _sample_mesh(lat, lon, t);
    double la = std::min(std::max(lat, -90.0), 90.0);
    double lo = std::fmod(lon + 180.0, 360.0);
    if (lo < 0) lo += 360.0;
    lo -= 180.0;
    double tt = t;
    double t_day = period_seconds;

    double phase = std::fmod(tt, year_seconds) / year_seconds;
    if (phase < 0) phase += 1.0;
    double mf = phase * 12.0;
    int m0 = (int)std::floor(mf) % 12;
    if (m0 < 0) m0 += 12;
    double fm = mf - std::floor(mf);
    int m1 = (m0 + 1) % 12;

    double t_loc = tt + (lo / 360.0) * t_day;
    double day_float = t_loc / t_day;
    int day = (int)std::floor(day_float);
    double f_day = day_float - day;

    double fy = ((90.0 - la) / 180.0) * (double)ny - 0.5;
    double fx = ((lo + 180.0) / 360.0) * (double)nx - 0.5;

    int n = ny * nx;
    std::vector<double> t_field(n), p_field(n), u_field(n), v_field(n), g_field(n);
    for (int c = 0; c < n; ++c) {
        t_field[c] = t_month[m0][c] + (t_month[m1][c] - t_month[m0][c]) * fm;
        p_field[c] = p_month[m0][c] + (p_month[m1][c] - p_month[m0][c]) * fm;
        u_field[c] = u_month[m0][c] + (u_month[m1][c] - u_month[m0][c]) * fm;
        v_field[c] = v_month[m0][c] + (v_month[m1][c] - v_month[m0][c]) * fm;
        g_field[c] = grad_t[m0][c] + (grad_t[m1][c] - grad_t[m0][c]) * fm;
    }
    double t_clim = _bilinear(t_field, ny, nx, fy, fx);
    double rate_clim = _bilinear(p_field, ny, nx, fy, fx) / std::max(month_hours, 1.0e-9);
    double u_clim = _bilinear(u_field, ny, nx, fy, fx);
    double v_clim = _bilinear(v_field, ny, nx, fy, fx);
    double cloud = _bilinear(cloudiness, ny, nx, fy, fx);
    double water_frac = _bilinear(water_f, ny, nx, fy, fx);
    double fc = _bilinear(this->f_c, ny, nx, fy, fx);
    double gt = _bilinear(g_field, ny, nx, fy, fx);

    double tau = day_blend;
    double wet, amount;
    if (f_day < tau) {
        double wgt = _smoothstep(f_day / tau);
        auto [wet_prev, amt_prev] = _day_state(day - 1, fy, fx);
        auto [wet_cur, amt_cur] = _day_state(day, fy, fx);
        wet = wet_prev + (wet_cur - wet_prev) * wgt;
        amount = amt_prev + (amt_cur - amt_prev) * wgt;
    } else {
        auto [w, a] = _day_state(day, fy, fx);
        wet = w; amount = a;
    }
    return _assemble_weather(tt, la, lo, t_clim, rate_clim, u_clim, v_clim, cloud, water_frac, fc, gt, wet, amount);
}

inline WeatherSample WeatherModel::_sample_mesh(double lat, double lon, double t ) {
    double la = std::min(std::max(lat, -90.0), 90.0);
    double lo = std::fmod(lon + 180.0, 360.0);
    if (lo < 0) lo += 360.0;
    lo -= 180.0;
    double tt = t;
    double t_day = period_seconds;
    int cell = mesh->cellIndex(la, lo);

    double phase = std::fmod(tt, year_seconds) / year_seconds;
    if (phase < 0) phase += 1.0;
    double mf = phase * 12.0;
    int m0 = (int)std::floor(mf) % 12;
    if (m0 < 0) m0 += 12;
    double fm = mf - std::floor(mf);
    int m1 = (m0 + 1) % 12;

    double t_loc = tt + (lo / 360.0) * t_day;
    double day_float = t_loc / t_day;
    int day = (int)std::floor(day_float);
    double f_day = day_float - day;

    double t_clim = t_month[m0][cell] + (t_month[m1][cell] - t_month[m0][cell]) * fm;
    double p_m = p_month[m0][cell] + (p_month[m1][cell] - p_month[m0][cell]) * fm;
    double rate_clim = p_m / std::max(month_hours, 1.0e-9);
    double u_clim = u_month[m0][cell] + (u_month[m1][cell] - u_month[m0][cell]) * fm;
    double v_clim = v_month[m0][cell] + (v_month[m1][cell] - v_month[m0][cell]) * fm;
    double gt = grad_t[m0][cell] + (grad_t[m1][cell] - grad_t[m0][cell]) * fm;
    double cloud = cloudiness[cell];
    double water_frac = water_f[cell];
    double fc = f_c[cell];

    double tau = day_blend;
    double wet, amount;
    if (f_day < tau) {
        double wgt = _smoothstep(f_day / tau);
        auto [wet_prev, amt_prev] = _chain_cell_mesh(day - 1, cell);
        auto [wet_cur, amt_cur] = _chain_cell_mesh(day, cell);
        wet = wet_prev + (wet_cur - wet_prev) * wgt;
        amount = amt_prev + (amt_cur - amt_prev) * wgt;
    } else {
        auto [w, a] = _chain_cell_mesh(day, cell);
        wet = w; amount = a;
    }
    return _assemble_weather(tt, la, lo, t_clim, rate_clim, u_clim, v_clim, cloud, water_frac, fc, gt, wet, amount);
}

inline std::vector<std::uint8_t> WeatherModel::wind_kind( ) {
    if (is_mesh) {
        return classify_monsoon_cells(u_month, lat_deg);
    }
    // convert flattened u_month (12, ny*nx) to 3D
    std::vector<std::vector<std::vector<double>>> u3(12, std::vector<std::vector<double>>(ny, std::vector<double>(nx)));
    for (int m = 0; m < 12; ++m)
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                u3[m][j][i] = u_month[m][j * nx + i];
    std::vector<double> latv(lat_deg.begin(), lat_deg.end());
    // lat_deg for grid is (ny,); ok
    return classify_monsoon(u3, latv);
}

// ---- build functions ----
inline WeatherModel build_weather_model(
    const std::vector<double>& lat_deg,
    const std::vector<char>& is_water,
    const SurfaceFields& surface_out,
    const MoistureFields& moisture_out,
    std::uint64_t seed,
    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month = std::nullopt,
    double period_seconds = PERIOD_DEFAULT_S,
    double year_seconds = WEATHER_YEAR_S,
    double pressure_pa = PRESSURE_DEFAULT_PA,
    double radius = WEATHER_EARTH_RADIUS_M,
    const std::string& rng_algorithm = "pcg32",
    int n_centers = CENTER_COUNT) {
    int ny = (int)lat_deg.size();
    if (ny == 0) throw std::invalid_argument("lat_deg empty");
    int n = (int)surface_out.t_month[0].size();
    if (n % ny != 0) throw std::invalid_argument("t_month size not divisible");
    int nx = n / ny;

    std::vector<std::vector<double>> t_month = surface_out.t_month;
    std::vector<double> f_c = surface_out.f_c;

    std::vector<std::vector<double>> u_month, v_month;
    if (wind_month.has_value()) {
        u_month = wind_month->first;
        v_month = wind_month->second;
    } else {
        for (int m = 0; m < 12; ++m) {
            std::vector<double> t_sfc = t_month[m];
            std::vector<bool> wb(n);
            for (int i = 0; i < n; ++i) wb[i] = (is_water[i] != 0);
            auto r = wind::thermalWindGrid(t_sfc, wb, lat_deg, ny, nx, radius, period_seconds, 9.81);
            if (u_month.empty()) { u_month.assign(12, std::vector<double>()); v_month.assign(12, std::vector<double>()); }
            u_month[m] = r.u;
            v_month[m] = r.v;
        }
    }

    // p_month
    std::vector<std::vector<double>> precip2(ny, std::vector<double>(nx));
    std::vector<std::vector<std::vector<double>>> t3(12, std::vector<std::vector<double>>(ny, std::vector<double>(nx)));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            precip2[j][i] = moisture_out.precip_mm_year[j * nx + i];
            for (int m = 0; m < 12; ++m) t3[m][j][i] = t_month[m][j * nx + i];
        }
    auto p2d = monthlyPrecipClimatology(precip2, t3);
    std::vector<std::vector<double>> p_month(12, std::vector<double>(n));
    for (int m = 0; m < 12; ++m)
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                p_month[m][j * nx + i] = p2d[m][j][i];

    std::vector<char> isw(is_water.begin(), is_water.end());

    return WeatherModel(lat_deg, isw, t_month, p_month, u_month, v_month,
                       f_c, moisture_out.cloudiness, moisture_out.w,
                       seed, period_seconds, year_seconds, pressure_pa, radius,
                       rng_algorithm, n_centers, CHAIN_LOOKBACK_DAYS, std::nullopt);
}

// mesh helper: convert Mesh to CellGraph
inline CellGraph meshToCellGraph(const Mesh& mesh) {
    return vector_regions::toCellGraph(mesh.toCellGraph());
}

inline WeatherModel build_weather_model_mesh(
    const Mesh& mesh,
    const std::vector<char>& is_water,
    const SurfaceFields& surface_out,
    const MoistureFields& moisture_out,
    std::uint64_t seed,
    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month = std::nullopt,
    double period_seconds = PERIOD_DEFAULT_S,
    double year_seconds = WEATHER_YEAR_S,
    double pressure_pa = PRESSURE_DEFAULT_PA,
    double radius = 0.0,
    double gravity = 9.81,
    const std::string& rng_algorithm = "pcg32",
    int n_centers = CENTER_COUNT) {
    CellGraph cg = meshToCellGraph(mesh);
    int n = mesh.nCells();
    std::vector<double> lat, lon;
    auto ll = meshCenterLatlon(cg);
    lat = ll.first; lon = ll.second;

    std::vector<std::vector<double>> t_month = surface_out.t_month;
    std::vector<double> f_c = surface_out.f_c;

    std::vector<char> water = is_water;
    if (water.size() == 1) water.assign(n, water[0]);

    std::vector<std::vector<double>> u_month, v_month;
    if (wind_month.has_value()) {
        u_month = wind_month->first;
        v_month = wind_month->second;
    } else {
        u_month.assign(12, std::vector<double>(n));
        v_month.assign(12, std::vector<double>(n));
        for (int m = 0; m < 12; ++m) {
            std::vector<bool> wb(n);
            for (int i = 0; i < n; ++i) wb[i] = (water[i] != 0);
            auto r = wind::thermalWindCells(cg, t_month[m], wb, lat, lon,
                                            period_seconds, gravity, "SPHERICAL_PROXY",
                                            6.0, 25.0, 12, 1e-10, 2000, "jacobi",
                                            nullptr, true, {}, nullptr);
            u_month[m] = r.u;
            v_month[m] = r.v;
        }
    }

    std::vector<double> p_year = moisture_out.precip_mm_year;
    if (p_year.size() == 1) p_year.assign(n, p_year[0]);
    auto p_month = monthlyPrecipClimatologyCells(p_year, t_month);

    std::vector<double> cloud = moisture_out.cloudiness;
    if (cloud.size() == 1) cloud.assign(n, cloud[0]);
    std::vector<double> w = moisture_out.w;
    if (w.size() == 1) w.assign(n, w[0]);

    double r = radius;
    if (r <= 0.0) r = mesh.radius_m;

    std::vector<char> latv; // not used
    return WeatherModel(lat, water, t_month, p_month, u_month, v_month,
                       f_c, cloud, w, seed, period_seconds, year_seconds,
                       pressure_pa, r, rng_algorithm, n_centers, CHAIN_LOOKBACK_DAYS,
                       mesh);
}

// WeatherFieldsMesh struct
struct WeatherFieldsMesh {
    WeatherModel model;
    std::vector<std::vector<double>> t_month;
    std::vector<std::vector<double>> p_month;
    std::vector<std::vector<double>> u_month;
    std::vector<std::vector<double>> v_month;
    std::vector<double> t_annual;
    std::vector<double> p_annual;
    std::vector<double> u_annual;
    std::vector<double> v_annual;
    std::vector<double> precip_mm_year;
    std::vector<double> f_c;
    std::vector<double> cloudiness;
    std::vector<double> w_mm;
    std::vector<char> is_water;
    std::vector<std::vector<double>> grad_t_month;
    std::vector<double> grad_t;
    std::vector<std::uint8_t> wind_kind;
    std::vector<double> lat_deg;
    std::vector<double> lon_deg;
    std::vector<double> area_m2;
};

inline WeatherFieldsMesh weather_fields_mesh(
    const Mesh& mesh,
    const std::vector<char>& is_water,
    const SurfaceFields& surface_out,
    const MoistureFields& moisture_out,
    std::uint64_t seed,
    const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wind_month = std::nullopt,
    double period_seconds = PERIOD_DEFAULT_S,
    double year_seconds = WEATHER_YEAR_S,
    double pressure_pa = PRESSURE_DEFAULT_PA,
    double radius = 0.0,
    double gravity = 9.81,
    const std::string& rng_algorithm = "pcg32",
    int n_centers = CENTER_COUNT) {
    CellGraph cg = meshToCellGraph(mesh);
    int n = mesh.nCells();
    auto ll = meshCenterLatlon(cg);
    std::vector<double> lat = ll.first, lon = ll.second;
    std::vector<double> areas = meshToCellGraph(mesh).area_m2;

    std::vector<char> water = is_water;
    if (water.size() == 1) water.assign(n, water[0]);

    std::vector<std::vector<double>> t_month = surface_out.t_month;
    std::vector<double> f_c = surface_out.f_c;
    std::vector<double> cloud = moisture_out.cloudiness;
    if (cloud.size() == 1) cloud.assign(n, cloud[0]);
    std::vector<double> w = moisture_out.w;
    if (w.size() == 1) w.assign(n, w[0]);
    std::vector<double> p_year = moisture_out.precip_mm_year;
    if (p_year.size() == 1) p_year.assign(n, p_year[0]);

    std::vector<std::vector<double>> u_month, v_month;
    if (wind_month.has_value()) {
        u_month = wind_month->first;
        v_month = wind_month->second;
    } else {
        u_month.assign(12, std::vector<double>(n));
        v_month.assign(12, std::vector<double>(n));
        for (int m = 0; m < 12; ++m) {
            std::vector<bool> wb(n);
            for (int i = 0; i < n; ++i) wb[i] = (water[i] != 0);
            auto r = wind::thermalWindCells(cg, t_month[m], wb, lat, lon,
                                            period_seconds, gravity, "SPHERICAL_PROXY",
                                            6.0, 25.0, 12, 1e-10, 2000, "jacobi",
                                            nullptr, true, {}, nullptr);
            u_month[m] = r.u;
            v_month[m] = r.v;
        }
    }
    auto p_month = monthlyPrecipClimatologyCells(p_year, t_month);

    // grad_t_month via model
    WeatherModel model = build_weather_model_mesh(mesh, water, surface_out, moisture_out, seed, wind_month, period_seconds, year_seconds, pressure_pa, (radius>0?radius:0), gravity, rng_algorithm, n_centers);


    // t_annual etc
    std::vector<double> t_annual(n,0), p_annual(n,0), u_annual(n,0), v_annual(n,0);
    for (int c=0;c<n;++c) {
        for (int m=0;m<12;++m) { t_annual[c]+=t_month[m][c]; p_annual[c]+=p_month[m][c]; u_annual[c]+=u_month[m][c]; v_annual[c]+=v_month[m][c]; }
        t_annual[c]/=12; u_annual[c]/=12; v_annual[c]/=12;
    }
    std::vector<std::uint8_t> wk = model.wind_kind();
    WeatherFieldsMesh out;
    std::vector<std::vector<double>> _gtm = model.grad_t;
    std::vector<double> _gt(n,0.0);
    for (int c=0;c<n;++c) for (int m=0;m<12;++m) _gt[c]+=model.grad_t[m][c];
    for (int c=0;c<n;++c) _gt[c]/=12.0;
    out.model = std::move(model);
    out.t_month = t_month;
    out.p_month = p_month;
    out.u_month = u_month;
    out.v_month = v_month;
    out.t_annual = t_annual;
    out.p_annual = p_annual;
    out.u_annual = u_annual;
    out.v_annual = v_annual;
    out.precip_mm_year = p_year;
    out.f_c = f_c;
    out.cloudiness = cloud;
    out.w_mm = w;
    out.is_water = water;
    out.grad_t_month = _gtm;
    out.grad_t = _gt;
    out.wind_kind = wk;
    out.lat_deg = lat;
    out.lon_deg = lon;
    out.area_m2 = areas;
    return out;
}

// camelCase aliases for build
inline WeatherModel buildWeatherModel(const std::vector<double>& lat, const std::vector<char>& isw, const SurfaceFields& s, const MoistureFields& m, std::uint64_t seed, const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wm = std::nullopt, double ps=PERIOD_DEFAULT_S, double ys=WEATHER_YEAR_S, double pp=PRESSURE_DEFAULT_PA, double r=WEATHER_EARTH_RADIUS_M, const std::string& ra="pcg32", int nc=CENTER_COUNT) {
    return build_weather_model(lat, isw, s, m, seed, wm, ps, ys, pp, r, ra, nc);
}
inline WeatherModel buildWeatherModelMesh(const Mesh& mesh, const std::vector<char>& isw, const SurfaceFields& s, const MoistureFields& m, std::uint64_t seed, const std::optional<std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>>>& wm = std::nullopt, double ps=PERIOD_DEFAULT_S, double ys=WEATHER_YEAR_S, double pp=PRESSURE_DEFAULT_PA, double r=0.0, double g=9.81, const std::string& ra="pcg32", int nc=CENTER_COUNT) {
    return build_weather_model_mesh(mesh, isw, s, m, seed, wm, ps, ys, pp, r, g, ra, nc);
}

// ---- mesh cache grid ----
inline std::pair<std::vector<double>, std::vector<double>> mesh_cache_grid(int cnx = CACHE_CNX_DEFAULT, int cny = CACHE_CNY_DEFAULT) {
    if (cnx < 1 || cny < 1) throw std::invalid_argument("cnx/cny must be >=1");
    std::vector<double> lat(cny), lon(cnx);
    for (int j = 0; j < cny; ++j) lat[j] = 90.0 - (j + 0.5) * (180.0 / (double)cny);
    for (int i = 0; i < cnx; ++i) lon[i] = -180.0 + (i + 0.5) * (360.0 / (double)cnx);
    return {lat, lon};
}

inline std::pair<std::vector<double>, std::vector<double>> mesh_artifacts_grid() {
    std::vector<double> lat(LAT_COUNT_ART), lon(LON_COUNT_ART);
    for (int i = 0; i < LAT_COUNT_ART; ++i) lat[i] = LAT_MIN_ART + i * LAT_STEP_ART;
    for (int i = 0; i < LON_COUNT_ART; ++i) lon[i] = LON_MIN_ART + i * LON_STEP_ART;
    return {lat, lon};
}

inline std::vector<std::vector<int>> _nearest_cells_grid(Mesh& mesh, const std::vector<double>& lat_pts, const std::vector<double>& lon_pts) {
    int ny = (int)lat_pts.size();
    int nx = (int)lon_pts.size();
    std::vector<std::vector<int>> ids(ny, std::vector<int>(nx));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            ids[j][i] = mesh.nearestCenterIndex(lat_pts[j], lon_pts[i]);
    return ids;
}

inline std::vector<std::vector<double>> project_mesh_field_to_grid(Mesh& mesh, const std::vector<double>& values, const std::vector<double>& lat_pts, const std::vector<double>& lon_pts) {
    int ny = (int)lat_pts.size();
    int nx = (int)lon_pts.size();
    auto ids = _nearest_cells_grid(mesh, lat_pts, lon_pts);
    std::vector<std::vector<double>> out(ny, std::vector<double>(nx));
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            out[j][i] = values[ids[j][i]];
    return out;
}

// ---- MeshClimateOut for cache ----
struct MeshClimateOut {
    int version = 1;
    std::optional<std::vector<int>> grid;
    SurfaceFields surface;
    MoistureFields moisture;
    std::pair<std::vector<std::vector<double>>, std::vector<std::vector<double>>> wind_month;
    std::vector<char> is_water;
    struct Classify { std::vector<std::uint8_t> koppen, biome_id, aridity; } classify;
    std::optional<std::vector<std::vector<double>>> precip_month;
    struct Config {
        double periodSeconds = PERIOD_DEFAULT_S;
        double pressurePa = PRESSURE_DEFAULT_PA;
        double gravityMs2 = 9.81;
        std::optional<double> radiusKm;
    } config;
};

// ---- cache_climate_fields_mesh ----
inline worldsim::JsonValue cache_climate_fields_mesh(
    Mesh& mesh,
    const MeshClimateOut& out,
    std::uint64_t seed,
    const std::string& rng_algorithm,
    const std::pair<int,int>& cache_grid = {CACHE_CNX_DEFAULT, CACHE_CNY_DEFAULT}) {
    int cnx = cache_grid.first;
    int cny = cache_grid.second;
    if (cnx < 1 || cny < 1) throw std::invalid_argument("cache_grid invalid");
    CellGraph cg = meshToCellGraph(mesh);
    int n = mesh.nCells();
    // surface
    const SurfaceFields& surface_out = out.surface;
    const MoistureFields& moisture_out = out.moisture;
    std::vector<std::vector<double>> t_month = surface_out.t_month;
    std::vector<double> f_c = surface_out.f_c;
    std::vector<double> cloudiness = moisture_out.cloudiness;
    std::vector<double> w_mm = moisture_out.w;
    auto wind_month = out.wind_month;
    std::vector<std::vector<double>> u_month = wind_month.first;
    std::vector<std::vector<double>> v_month = wind_month.second;

    std::vector<char> water = out.is_water;
    if (water.size() == 1) water.assign(n, water[0]);
    if (cloudiness.size() == 1) cloudiness.assign(n, cloudiness[0]);
    if (w_mm.size() == 1) w_mm.assign(n, w_mm[0]);
    if (f_c.size() == 1) f_c.assign(n, f_c[0]);

    std::vector<std::vector<double>> p_month;
    if (out.precip_month.has_value()) {
        p_month = *out.precip_month;
    } else {
        std::vector<double> p_year = moisture_out.precip_mm_year;
        if (p_year.size() == 1) p_year.assign(n, p_year[0]);
        p_month = monthlyPrecipClimatologyCells(p_year, t_month);
    }

    const auto& classify_out = out.classify;
    std::vector<std::uint8_t> koppen = classify_out.koppen;
    std::vector<std::uint8_t> biome_id = classify_out.biome_id;
    std::vector<std::uint8_t> aridity = classify_out.aridity;
    if (koppen.size() == 1) koppen.assign(n, koppen[0]);
    if (biome_id.size() == 1) biome_id.assign(n, biome_id[0]);
    if (aridity.size() == 1) aridity.assign(n, aridity[0]);

    double period_seconds = out.config.periodSeconds;
    double pressure_pa = out.config.pressurePa;
    double gravity = out.config.gravityMs2;
    double radius_m;
    if (out.config.radiusKm.has_value()) radius_m = *out.config.radiusKm * 1000.0;
    else radius_m = mesh.radius_m;

    auto [lats, lons] = mesh_cache_grid(cnx, cny);
    auto ids = _nearest_cells_grid(mesh, lats, lons);

    worldsim::JsonValue cache(worldsim::JsonObject{});
    cache.set("version", (int)out.version);
    std::vector<int> gridv = out.grid.has_value() ? *out.grid : std::vector<int>{cnx, cny};
    worldsim::JsonValue garr(worldsim::JsonArray{});
    for (int x : gridv) garr.push_back(worldsim::JsonValue((double)x));
    cache.set("grid", garr);
    worldsim::JsonValue cgarr(worldsim::JsonArray{});
    cgarr.push_back((double)cnx); cgarr.push_back((double)cny);
    cache.set("cacheGrid", cgarr);
    worldsim::JsonValue latarr(worldsim::JsonArray{});
    for (double x : lats) latarr.push_back(worldsim::JsonValue((double)x));
    cache.set("lat", latarr);
    cache.set("periodSeconds", period_seconds);
    cache.set("radiusM", radius_m);
    cache.set("pressurePa", pressure_pa);
    cache.set("gravityMs2", gravity);
    cache.set("seed", (double)seed); // store as number; weather_model_from_cache reads int
    cache.set("rng", worldsim::JsonValue(rng_algorithm));

    // isWater (cny, cnx) bool
    worldsim::JsonValue isw(worldsim::JsonArray{});
    for (int j = 0; j < cny; ++j) {
        worldsim::JsonValue row(worldsim::JsonArray{});
        for (int i = 0; i < cnx; ++i) row.push_back(worldsim::JsonValue((bool)water[ids[j][i]]));
        isw.push_back(row);
    }
    cache.set("isWater", isw);

    auto projField = [&](const std::vector<double>& field) {
        worldsim::JsonValue arr(worldsim::JsonArray{});
        for (int j = 0; j < cny; ++j) {
            worldsim::JsonValue row(worldsim::JsonArray{});
            for (int i = 0; i < cnx; ++i) row.push_back(worldsim::JsonValue((double)field[ids[j][i]]));
            arr.push_back(row);
        }
        return arr;
    };
    cache.set("fC", projField(f_c));
    cache.set("cloudiness", projField(cloudiness));
    cache.set("wMm", projField(w_mm));

    // tMonth etc (12, cny, cnx)
    auto projMonth = [&](const std::vector<std::vector<double>>& fm) {
        worldsim::JsonValue arr(worldsim::JsonArray{});
        for (int m = 0; m < 12; ++m) {
            worldsim::JsonValue month(worldsim::JsonArray{});
            for (int j = 0; j < cny; ++j) {
                worldsim::JsonValue row(worldsim::JsonArray{});
                for (int i = 0; i < cnx; ++i) row.push_back(worldsim::JsonValue((double)fm[m][ids[j][i]]));
                month.push_back(row);
            }
            arr.push_back(month);
        }
        return arr;
    };
    cache.set("tMonth", projMonth(t_month));
    cache.set("pMonthMm", projMonth(p_month));
    cache.set("uMonth", projMonth(u_month));
    cache.set("vMonth", projMonth(v_month));

    // koppen/biomeId/aridity (cny,cnx) uint8
    auto projUint = [&](const std::vector<std::uint8_t>& field) {
        worldsim::JsonValue arr(worldsim::JsonArray{});
        for (int j = 0; j < cny; ++j) {
            worldsim::JsonValue row(worldsim::JsonArray{});
            for (int i = 0; i < cnx; ++i) row.push_back(worldsim::JsonValue((double)field[ids[j][i]]));
            arr.push_back(row);
        }
        return arr;
    };
    cache.set("koppen", projUint(koppen));
    cache.set("biomeId", projUint(biome_id));
    cache.set("aridity", projUint(aridity));

    int n_edges = mesh.nEdges();
    worldsim::JsonValue meshobj(worldsim::JsonObject{});
    meshobj.set("schema", worldsim::JsonValue("planet.climate-mesh/1"));
    meshobj.set("nCells", (double)n);
    meshobj.set("nEdges", (double)n_edges);
    meshobj.set("projection", worldsim::JsonValue("nearest-center"));
    cache.set("mesh", meshobj);

    return cache;
}

// ---- weather_model_from_cache ----
inline WeatherModel weather_model_from_cache(const worldsim::JsonValue& cache) {
    if (!cache.is_object()) throw std::invalid_argument("cache not object");
    for (const char* key : {"lat","isWater","tMonth","pMonthMm","uMonth","vMonth","fC","cloudiness","wMm","seed"}) {
        if (!cache.contains(key)) throw std::invalid_argument(std::string("cache: missing ") + key);
    }
    // lat
    const auto& latj = cache.get("lat");
    std::vector<double> lat;
    for (const auto& v : latj.as_array()) lat.push_back(v.as_number());
    int cny = (int)lat.size();
    // isWater
    const auto& iswj = cache.get("isWater");
    std::vector<char> isw;
    // flatten
    for (const auto& row : iswj.as_array())
        for (const auto& v : row.as_array()) isw.push_back(v.as_bool() ? 1 : 0);
    // tMonth etc: (12, cny, cnx)
    auto readMonth = [&](const char* key) {
        const auto& j = cache.get(key);
        int months = (int)j.as_array().size();
        int cnx = (months>0 && j.as_array()[0].as_array().size()>0) ? (int)j.as_array()[0].as_array()[0].as_array().size() : 0;
        std::vector<std::vector<double>> out(months, std::vector<double>(cny * cnx));
        for (int m = 0; m < months; ++m) {
            const auto& month = j.as_array()[m].as_array();
            for (int y = 0; y < cny; ++y) {
                const auto& row = month[y].as_array();
                for (int x = 0; x < cnx; ++x) {
                    out[m][y * cnx + x] = row[x].as_number();
                }
            }
        }
        return out;
    };
    auto tMonth = readMonth("tMonth");
    auto pMonth = readMonth("pMonthMm");
    auto uMonth = readMonth("uMonth");
    auto vMonth = readMonth("vMonth");
    int cnx = (int)(tMonth[0].size() / cny);
    (void)cnx;

    // fC, cloudiness, wMm flatten
    auto read2D = [&](const char* key) {
        const auto& j = cache.get(key);
        std::vector<double> out;
        for (const auto& row : j.as_array())
            for (const auto& v : row.as_array()) out.push_back(v.as_number());
        return out;
    };
    std::vector<double> fC = read2D("fC");
    std::vector<double> cloud = read2D("cloudiness");
    std::vector<double> wmm = read2D("wMm");

    std::uint64_t seed = (std::uint64_t)cache.get("seed").as_number();
    double period_seconds = cache.contains("periodSeconds") ? cache.get("periodSeconds").as_number() : PERIOD_DEFAULT_S;
    double pressure_pa = cache.contains("pressurePa") ? cache.get("pressurePa").as_number() : PRESSURE_DEFAULT_PA;
    double radius = cache.contains("radiusM") ? cache.get("radiusM").as_number() : WEATHER_EARTH_RADIUS_M;
    std::string rng = cache.contains("rng") ? cache.get("rng").as_string() : std::string("pcg32");
    if (rng.empty()) rng = "pcg32";

    return WeatherModel(lat, isw, tMonth, pMonth, uMonth, vMonth, fC, cloud, wmm,
                       seed, period_seconds, WEATHER_YEAR_S, pressure_pa, radius, rng,
                       CENTER_COUNT, CHAIN_LOOKBACK_DAYS, std::nullopt);
}

// camelCase aliases for cache/grid
inline std::pair<std::vector<double>, std::vector<double>> meshCacheGrid(int cnx = CACHE_CNX_DEFAULT, int cny = CACHE_CNY_DEFAULT) {
    return mesh_cache_grid(cnx, cny);
}
inline std::pair<std::vector<double>, std::vector<double>> meshArtifactsGrid() {
    return mesh_artifacts_grid();
}

} // namespace riftfall::sgm::climate