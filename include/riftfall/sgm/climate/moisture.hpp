#pragma once

// W28b: PORT of tools/planet-gen/planetgen/climate/moisture.py to C++20.
//
// HEADER-ONLY / std-only. All routines are deterministic pure functions of
// their arguments; no RNG, no mutable global state, no file access.
//
// Scalar formulas (exact Python port):
//   e_s(T)      = 611.2 * exp(17.625 * T / (243.04 + T)) [Pa], T < -240 C -> 0
//   q_s(e_s, p) = 0.622 * e_s / (p - 0.378 * e_s)         [kg/kg]
//   W_sat(T)    = 0.35 * 0.622 * e_s / g                  [mm]
//   P_ls        = max(0, W - W_sat) / TAU_CLOUD_S
//   P_conv      = max(0, W - 0.8 * W_sat) / TAU_CONV_S
//   E           = is_water ? max(0, W_sat - W) / EVAP_TIMESCALE_S : 0
//   RH          = min(1, W / W_sat) (0 if W_sat <= 1e-9)
//   cloud       = clamp((RH - 0.4) / 0.5, 0, 1)
//   P_oro       = RHO_AIR * q_sat / 100 * max(0, V . grad h)
//
// Cell mode (`moistureBudgetCells`) reproduces Python
// `moisture_budget_cells` / `_moisture_slice_mesh`: conservative upwind edge
// transport with local CFL substepping, rain-shadow relaxation, condensation
// (large-scale + convective + convergence), evaporation, orographic
// precipitation, clip to [0, W_max], total precipitation/evaporation
// normalisation (sum P == sum E), and the area-weighted water budget.
//
// [G] Notes / deliberate C++ choices:
//   - Python accepts a Mesh or cached GraphOperators; C++ uses CellGraph from
//     climate/common.hpp and reuses climate/solver.hpp for gradient,
//     fluxToVelocity and velocityToFlux (the same finite-volume operators as
//     the Python solver).
//   - Python raises ValueError; C++ throws std::invalid_argument.
//   - Scalar/vector overloads mirror Python broadcasting for the scalar
//     formulas. `condensationRates` returns std::pair<P_ls, P_conv> and keeps
//     the element-wise semantics.
//   - `orographicRate` takes flattened row-major grids plus (ny, nx) because
//     C++ has no implicit N-D array shape; a nested-vector overload is also
//     provided. Row 0 is the northernmost row, matching Python.
//   - `moistureBudgetCells` accepts scalar or vector height/is_water via
//     template deduction (double / std::vector<double>, bool /
//     std::vector<std::uint8_t> / std::vector<bool> / std::vector<char> /
//     std::vector<int>). Optional flux/ice arguments are pointers (nullptr =
//     absent) and `ice_fraction_scalar` provides the scalar ice form; the
//     Python checkpoint callbacks/monthly wrapper are not part of this port.
//   - The returned struct mirrors the Python dict fields (arrays and budget).
//   - The cell budget only receives u/v/lat/lon/height/water as in Python's
//     `moisture_budget_cells`; `moisture_budget_mesh` monthly fields are not
//     duplicated here (call the function once per slice).

#include "riftfall/sgm/climate/common.hpp"
#include "riftfall/sgm/climate/solver.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::climate {

// ── constants (same values as planetgen.climate.moisture) ───────────────────
inline constexpr double kMagnusAPa = 611.2;
inline constexpr double kMagnusB = 17.625;
inline constexpr double kMagnusCDeg = 243.04;
inline constexpr double kEpsRatio = 0.622;
inline constexpr double kColumnFraction = 0.35;
inline constexpr double kRhoAir = 1.2;
inline constexpr double kTauCloudS = 6.0e3;
inline constexpr double kTauConvS = 6.0 * 3600.0;
inline constexpr double kWCritFraction = 0.8;
inline constexpr double kEvapTimescaleS = 12.0 * 3600.0;
inline constexpr double kOroColumnM = 1.0 / 100.0;
inline constexpr double kShadowLandM = 300.0e3;
inline constexpr double kShadowOceanM = 1500.0e3;
inline constexpr double kConvergenceK = 0.1;
inline constexpr double kDtDefaultS = 6.0 * 3600.0;
inline constexpr int kStepsDefault = 400;
inline constexpr double kWMaxMm = 300.0;
inline constexpr double kPressureDefault = 101325.0;
inline constexpr double kYearS = 365.25 * 86400.0;
inline constexpr double kGravityDefault = 9.81;
inline constexpr double kWsatScale = kColumnFraction * kEpsRatio;
inline constexpr double kWsatTiny = 1.0e-9;
inline constexpr double kMassTiny = 1.0e-12;
inline constexpr int kMeshMonths = 12;
inline constexpr double kCflLimit = 0.8;
inline constexpr double kCflTiny = 1.0e-12;

// Python-compatible constant names (convenience aliases).
inline constexpr double MAGNUS_A_PA = kMagnusAPa;
inline constexpr double MAGNUS_B = kMagnusB;
inline constexpr double MAGNUS_C_DEG = kMagnusCDeg;
inline constexpr double EPS_RATIO = kEpsRatio;
inline constexpr double COLUMN_FRACTION = kColumnFraction;
inline constexpr double RHO_AIR = kRhoAir;
inline constexpr double TAU_CLOUD_S = kTauCloudS;
inline constexpr double TAU_CONV_S = kTauConvS;
inline constexpr double W_CRIT_FRACTION = kWCritFraction;
inline constexpr double EVAP_TIMESCALE_S = kEvapTimescaleS;
inline constexpr double ORO_COLUMN_M = kOroColumnM;
inline constexpr double SHADOW_LAND_M = kShadowLandM;
inline constexpr double SHADOW_OCEAN_M = kShadowOceanM;
inline constexpr double CONVERGENCE_K = kConvergenceK;
inline constexpr double DT_DEFAULT_S = kDtDefaultS;
inline constexpr int STEPS_DEFAULT = kStepsDefault;
inline constexpr double W_MAX_MM = kWMaxMm;
inline constexpr double PRESSURE_DEFAULT = kPressureDefault;
inline constexpr double YEAR_S = kYearS;
inline constexpr double GRAVITY_DEFAULT = kGravityDefault;
inline constexpr int MESH_MONTHS = kMeshMonths;
inline constexpr double CFL_LIMIT = kCflLimit;

namespace moisture_detail {

inline void requireFinite(double value, const char* name) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
    }
}

template <class T>
inline void requireFiniteVector(const std::vector<T>& values, const char* name) {
    for (const T& value : values) {
        if (!std::isfinite(static_cast<double>(value))) {
            throw std::invalid_argument(std::string(name) + ": contains NaN/inf");
        }
    }
}

inline void requireSameSize(std::size_t a, std::size_t b, const char* name) {
    if (a != b) {
        throw std::invalid_argument(std::string(name) + ": shapes must match");
    }
}

inline double saturationVaporPressureCell(double t_c) {
    if (t_c < -240.0) return 0.0;
    double denom = kMagnusCDeg + t_c;
    if (denom <= 0.0) denom = 1.0;
    return kMagnusAPa * std::exp(kMagnusB * t_c / denom);
}

inline double saturationMixingRatioCell(double e_s_pa, double pressure_pa) {
    const double denom = pressure_pa - 0.378 * e_s_pa;
    if (denom <= 0.0) {
        throw std::invalid_argument(
            "saturationMixingRatio: e_s >= p/0.378 (air overheated relative to boiling point)");
    }
    return kEpsRatio * e_s_pa / denom;
}

inline double evaporationCell(double w_mm, double w_sat_mm, bool is_water) {
    if (!is_water) return 0.0;
    return std::max(0.0, w_sat_mm - w_mm) / kEvapTimescaleS;
}

inline double relativeHumidityCell(double w_mm, double w_sat_mm) {
    if (w_sat_mm > kWsatTiny) {
        return std::min(1.0, w_mm / w_sat_mm);
    }
    return 0.0;
}

// Tangent velocity (east/north) -> 3D vector in the sphere tangent plane,
// same construction as wind.cells_velocity / wind._tangent_basis.
inline Vec3Field cellsVelocity(const std::vector<double>& lon_deg,
                               const std::vector<double>& lat_deg,
                               const std::vector<double>& u,
                               const std::vector<double>& v) {
    const std::size_t n = u.size();
    Vec3Field out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double lon = lon_deg[i] * kDegToRad;
        const double lat = lat_deg[i] * kDegToRad;
        const double cl = std::cos(lat);
        const double sl = std::sin(lat);
        const double co = std::cos(lon);
        const double so = std::sin(lon);
        const double east[3] = {-so, co, 0.0};
        const double north[3] = {-sl * co, -sl * so, cl};
        out[i] = {u[i] * east[0] + v[i] * north[0],
                  u[i] * east[1] + v[i] * north[1],
                  u[i] * east[2] + v[i] * north[2]};
    }
    return out;
}

inline std::vector<double> resolveHeightField(double height_m, int n) {
    requireFinite(height_m, "height_m");
    return std::vector<double>(static_cast<std::size_t>(n), height_m);
}

inline std::vector<double> resolveHeightField(const std::vector<double>& height_m, int n) {
    if (static_cast<int>(height_m.size()) != n) {
        throw std::invalid_argument("height_m: wrong shape, expected (n_cells,)");
    }
    requireFiniteVector(height_m, "height_m");
    return height_m;
}

inline std::vector<std::uint8_t> resolveMaskField(bool is_water, int n) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(n),
                                     static_cast<std::uint8_t>(is_water ? 1 : 0));
}

inline std::vector<std::uint8_t> resolveMaskField(
    const std::vector<std::uint8_t>& is_water, int n) {
    if (static_cast<int>(is_water.size()) != n) {
        throw std::invalid_argument("is_water: wrong shape, expected (n_cells,)");
    }
    return is_water;
}

inline std::vector<std::uint8_t> resolveMaskField(
    const std::vector<bool>& is_water, int n) {
    if (static_cast<int>(is_water.size()) != n) {
        throw std::invalid_argument("is_water: wrong shape, expected (n_cells,)");
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(is_water[static_cast<std::size_t>(i)] ? 1 : 0);
    }
    return out;
}

inline std::vector<std::uint8_t> resolveMaskField(
    const std::vector<char>& is_water, int n) {
    if (static_cast<int>(is_water.size()) != n) {
        throw std::invalid_argument("is_water: wrong shape, expected (n_cells,)");
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(is_water[static_cast<std::size_t>(i)] != 0 ? 1 : 0);
    }
    return out;
}

inline std::vector<std::uint8_t> resolveMaskField(
    const std::vector<int>& is_water, int n) {
    if (static_cast<int>(is_water.size()) != n) {
        throw std::invalid_argument("is_water: wrong shape, expected (n_cells,)");
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(is_water[static_cast<std::size_t>(i)] != 0 ? 1 : 0);
    }
    return out;
}

} // namespace moisture_detail

// ── scalar and vector formulas ──────────────────────────────────────────────

inline double saturationVaporPressure(double t_c) {
    moisture_detail::requireFinite(t_c, "t_c");
    return moisture_detail::saturationVaporPressureCell(t_c);
}

inline std::vector<double> saturationVaporPressure(const std::vector<double>& t_c) {
    moisture_detail::requireFiniteVector(t_c, "t_c");
    std::vector<double> out(t_c.size());
    for (std::size_t i = 0; i < t_c.size(); ++i) {
        out[i] = moisture_detail::saturationVaporPressureCell(t_c[i]);
    }
    return out;
}

inline double saturationMixingRatio(double e_s_pa, double pressure_pa) {
    moisture_detail::requireFinite(e_s_pa, "e_s_pa");
    moisture_detail::requireFinite(pressure_pa, "pressure_pa");
    if (pressure_pa <= 0.0) {
        throw std::invalid_argument("pressure_pa <= 0");
    }
    return moisture_detail::saturationMixingRatioCell(e_s_pa, pressure_pa);
}

inline std::vector<double> saturationMixingRatio(const std::vector<double>& e_s_pa,
                                                 double pressure_pa) {
    moisture_detail::requireFiniteVector(e_s_pa, "e_s_pa");
    moisture_detail::requireFinite(pressure_pa, "pressure_pa");
    if (pressure_pa <= 0.0) {
        throw std::invalid_argument("pressure_pa <= 0");
    }
    std::vector<double> out(e_s_pa.size());
    for (std::size_t i = 0; i < e_s_pa.size(); ++i) {
        out[i] = moisture_detail::saturationMixingRatioCell(e_s_pa[i], pressure_pa);
    }
    return out;
}

inline double saturationWaterMm(double t_c,
                                double pressure_pa = kPressureDefault,
                                double gravity = kGravityDefault) {
    (void)pressure_pa; // kept for signature parity with Python
    moisture_detail::requireFinite(gravity, "gravity");
    if (gravity <= 0.0) {
        throw std::invalid_argument("gravity <= 0");
    }
    return kWsatScale * saturationVaporPressure(t_c) / gravity;
}

inline std::vector<double> saturationWaterMm(const std::vector<double>& t_c,
                                             double pressure_pa = kPressureDefault,
                                             double gravity = kGravityDefault) {
    (void)pressure_pa;
    moisture_detail::requireFinite(gravity, "gravity");
    if (gravity <= 0.0) {
        throw std::invalid_argument("gravity <= 0");
    }
    const std::vector<double> e_s = saturationVaporPressure(t_c);
    std::vector<double> out(e_s.size());
    for (std::size_t i = 0; i < e_s.size(); ++i) {
        out[i] = kWsatScale * e_s[i] / gravity;
    }
    return out;
}

inline std::pair<double, double> condensationRates(double w_mm, double w_sat_mm) {
    moisture_detail::requireFinite(w_mm, "w_mm");
    moisture_detail::requireFinite(w_sat_mm, "w_sat_mm");
    const double p_ls = std::max(0.0, w_mm - w_sat_mm) / kTauCloudS;
    const double p_conv =
        std::max(0.0, w_mm - kWCritFraction * w_sat_mm) / kTauConvS;
    return {p_ls, p_conv};
}

inline std::pair<std::vector<double>, std::vector<double>> condensationRates(
    const std::vector<double>& w_mm, const std::vector<double>& w_sat_mm) {
    moisture_detail::requireSameSize(w_mm.size(), w_sat_mm.size(), "w/w_sat");
    moisture_detail::requireFiniteVector(w_mm, "w_mm");
    moisture_detail::requireFiniteVector(w_sat_mm, "w_sat_mm");
    std::vector<double> p_ls(w_mm.size());
    std::vector<double> p_conv(w_mm.size());
    for (std::size_t i = 0; i < w_mm.size(); ++i) {
        p_ls[i] = std::max(0.0, w_mm[i] - w_sat_mm[i]) / kTauCloudS;
        p_conv[i] = std::max(0.0, w_mm[i] - kWCritFraction * w_sat_mm[i]) / kTauConvS;
    }
    return {p_ls, p_conv};
}

inline double evaporationRate(double w_mm, double w_sat_mm, bool is_water) {
    moisture_detail::requireFinite(w_mm, "w_mm");
    moisture_detail::requireFinite(w_sat_mm, "w_sat_mm");
    return moisture_detail::evaporationCell(w_mm, w_sat_mm, is_water);
}

template <class MaskT>
inline std::vector<double> evaporationRate(const std::vector<double>& w_mm,
                                           const std::vector<double>& w_sat_mm,
                                           const std::vector<MaskT>& is_water) {
    moisture_detail::requireSameSize(w_mm.size(), w_sat_mm.size(), "w/w_sat");
    moisture_detail::requireSameSize(w_mm.size(), is_water.size(), "is_water/w");
    moisture_detail::requireFiniteVector(w_mm, "w_mm");
    moisture_detail::requireFiniteVector(w_sat_mm, "w_sat_mm");
    std::vector<double> out(w_mm.size());
    for (std::size_t i = 0; i < w_mm.size(); ++i) {
        out[i] = moisture_detail::evaporationCell(
            w_mm[i], w_sat_mm[i], static_cast<bool>(is_water[i]));
    }
    return out;
}

inline double relativeHumidity(double w_mm, double w_sat_mm) {
    moisture_detail::requireFinite(w_mm, "w_mm");
    moisture_detail::requireFinite(w_sat_mm, "w_sat_mm");
    return moisture_detail::relativeHumidityCell(w_mm, w_sat_mm);
}

inline std::vector<double> relativeHumidity(const std::vector<double>& w_mm,
                                            const std::vector<double>& w_sat_mm) {
    moisture_detail::requireSameSize(w_mm.size(), w_sat_mm.size(), "w/w_sat");
    moisture_detail::requireFiniteVector(w_mm, "w_mm");
    moisture_detail::requireFiniteVector(w_sat_mm, "w_sat_mm");
    std::vector<double> out(w_mm.size());
    for (std::size_t i = 0; i < w_mm.size(); ++i) {
        out[i] = moisture_detail::relativeHumidityCell(w_mm[i], w_sat_mm[i]);
    }
    return out;
}

inline double cloudiness(double rh) {
    moisture_detail::requireFinite(rh, "rh");
    return clampValue((rh - 0.4) / 0.5, 0.0, 1.0);
}

inline std::vector<double> cloudiness(const std::vector<double>& rh) {
    moisture_detail::requireFiniteVector(rh, "rh");
    std::vector<double> out(rh.size());
    for (std::size_t i = 0; i < rh.size(); ++i) {
        out[i] = clampValue((rh[i] - 0.4) / 0.5, 0.0, 1.0);
    }
    return out;
}

// Flattened row-major grids; row 0 is the north row (lat decreasing with i).
inline std::vector<double> orographicRate(const std::vector<double>& u,
                                          const std::vector<double>& v,
                                          const std::vector<double>& height_m,
                                          const std::vector<double>& q_sat,
                                          int ny, int nx,
                                          double dx_m, double dy_m) {
    if (ny < 1 || nx < 1) {
        throw std::invalid_argument("orographicRate: grid dimensions must be >= 1");
    }
    const std::size_t total = static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx);
    if (u.size() != total || v.size() != total || height_m.size() != total ||
        q_sat.size() != total) {
        throw std::invalid_argument("u/v/height_m/q_sat: shapes must match");
    }
    moisture_detail::requireFiniteVector(u, "u");
    moisture_detail::requireFiniteVector(v, "v");
    moisture_detail::requireFiniteVector(height_m, "height_m");
    moisture_detail::requireFiniteVector(q_sat, "q_sat");
    moisture_detail::requireFinite(dx_m, "dx_m");
    moisture_detail::requireFinite(dy_m, "dy_m");
    if (dx_m <= 0.0 || dy_m <= 0.0) {
        throw std::invalid_argument("orographicRate: grid steps must be positive");
    }
    std::vector<double> out(total, 0.0);
    const int n_y = ny;
    const int n_x = nx;
    for (int i = 0; i < n_y; ++i) {
        const int ip = (i + 1) % n_y;
        const int im = (i + n_y - 1) % n_y;
        for (int j = 0; j < n_x; ++j) {
            const int jp = (j + 1) % n_x;
            const int jm = (j + n_x - 1) % n_x;
            const std::size_t idx = static_cast<std::size_t>(i) * static_cast<std::size_t>(n_x) +
                                    static_cast<std::size_t>(j);
            const double h_ip = height_m[static_cast<std::size_t>(ip) *
                                             static_cast<std::size_t>(n_x) +
                                         static_cast<std::size_t>(j)];
            const double h_im = height_m[static_cast<std::size_t>(im) *
                                             static_cast<std::size_t>(n_x) +
                                         static_cast<std::size_t>(j)];
            const double h_jp = height_m[static_cast<std::size_t>(i) *
                                             static_cast<std::size_t>(n_x) +
                                         static_cast<std::size_t>(jp)];
            const double h_jm = height_m[static_cast<std::size_t>(i) *
                                             static_cast<std::size_t>(n_x) +
                                         static_cast<std::size_t>(jm)];
            const double dh_dx = (h_jp - h_jm) / (2.0 * dx_m);
            const double dh_dy = -(h_ip - h_im) / (2.0 * dy_m);
            const double up_slope = std::max(0.0, u[idx] * dh_dx + v[idx] * dh_dy);
            out[idx] = kRhoAir * q_sat[idx] * kOroColumnM * up_slope;
        }
    }
    return out;
}

// Nested-grid convenience overload: rows [ny][nx], row 0 = north.
inline std::vector<std::vector<double>> orographicRate(
    const std::vector<std::vector<double>>& u,
    const std::vector<std::vector<double>>& v,
    const std::vector<std::vector<double>>& height_m,
    const std::vector<std::vector<double>>& q_sat,
    double dx_m, double dy_m) {
    const std::size_t ny = u.size();
    if (ny == 0 || v.size() != ny || height_m.size() != ny || q_sat.size() != ny) {
        throw std::invalid_argument("u/v/height_m/q_sat: shapes must match");
    }
    const std::size_t nx = u[0].size();
    if (nx == 0) {
        throw std::invalid_argument("orographicRate: grid is empty");
    }
    for (std::size_t i = 0; i < ny; ++i) {
        if (u[i].size() != nx || v[i].size() != nx ||
            height_m[i].size() != nx || q_sat[i].size() != nx) {
            throw std::invalid_argument("u/v/height_m/q_sat: rectangular grids required");
        }
    }
    std::vector<double> uf(ny * nx), vf(ny * nx), hf(ny * nx), qf(ny * nx);
    for (std::size_t i = 0; i < ny; ++i) {
        for (std::size_t j = 0; j < nx; ++j) {
            const std::size_t k = i * nx + j;
            uf[k] = u[i][j];
            vf[k] = v[i][j];
            hf[k] = height_m[i][j];
            qf[k] = q_sat[i][j];
        }
    }
    const std::vector<double> flat = orographicRate(
        uf, vf, hf, qf, static_cast<int>(ny), static_cast<int>(nx), dx_m, dy_m);
    std::vector<std::vector<double>> out(ny, std::vector<double>(nx, 0.0));
    for (std::size_t i = 0; i < ny; ++i) {
        for (std::size_t j = 0; j < nx; ++j) out[i][j] = flat[i * nx + j];
    }
    return out;
}

// ── cell-mode orographic precipitation ──────────────────────────────────────

inline std::vector<double> orographicRateCells(const CellGraph& mesh,
                                               const std::vector<double>& u,
                                               const std::vector<double>& v,
                                               const std::vector<double>& height_m,
                                               const std::vector<double>& q_sat,
                                               const std::vector<double>& lat_deg,
                                               const std::vector<double>& lon_deg) {
    const int n = mesh.nCells();
    if (n <= 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(lat_deg.size()) != n || static_cast<int>(lon_deg.size()) != n) {
        throw std::invalid_argument("lat_deg/lon_deg: wrong shape, expected (n_cells,)");
    }
    if (static_cast<int>(u.size()) != n || static_cast<int>(v.size()) != n) {
        throw std::invalid_argument("u/v: wrong shape, expected (n_cells,)");
    }
    if (static_cast<int>(q_sat.size()) != n) {
        throw std::invalid_argument("q_sat: wrong shape, expected (n_cells,)");
    }
    if (static_cast<int>(height_m.size()) != n) {
        throw std::invalid_argument("height_m: wrong shape, expected (n_cells,)");
    }
    moisture_detail::requireFiniteVector(u, "u");
    moisture_detail::requireFiniteVector(v, "v");
    moisture_detail::requireFiniteVector(q_sat, "q_sat");
    moisture_detail::requireFiniteVector(height_m, "height_m");
    moisture_detail::requireFiniteVector(lat_deg, "lat_deg");
    moisture_detail::requireFiniteVector(lon_deg, "lon_deg");
    for (int i = 0; i < n; ++i) {
        const double lat = lat_deg[static_cast<std::size_t>(i)];
        if (lat < -90.0 || lat > 90.0) {
            throw std::invalid_argument("lat_deg: latitude outside [-90, 90]");
        }
    }
    const Vec3Field velocity = moisture_detail::cellsVelocity(lon_deg, lat_deg, u, v);
    const std::vector<double> grad_flux = gradient(mesh, height_m);
    const Vec3Field grad3 = fluxToVelocity(mesh, grad_flux);
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double dot = velocity[ii][0] * grad3[ii][0] +
                           velocity[ii][1] * grad3[ii][1] +
                           velocity[ii][2] * grad3[ii][2];
        const double up_slope = std::max(0.0, dot);
        out[ii] = kRhoAir * q_sat[ii] * kOroColumnM * up_slope;
    }
    return out;
}

inline std::vector<double> orographicRateCells(const CellGraph& mesh,
                                               const std::vector<double>& u,
                                               const std::vector<double>& v,
                                               const std::vector<double>& height_m,
                                               const std::vector<double>& q_sat) {
    return orographicRateCells(mesh, u, v, height_m, q_sat,
                               mesh.center_lat_deg, mesh.center_lon_deg);
}

inline std::vector<double> orographicRateCells(const CellGraph& mesh,
                                               const std::vector<double>& u,
                                               const std::vector<double>& v,
                                               double height_m,
                                               const std::vector<double>& q_sat) {
    const int n = mesh.nCells();
    return orographicRateCells(mesh, u, v,
                               moisture_detail::resolveHeightField(height_m, n),
                               q_sat, mesh.center_lat_deg, mesh.center_lon_deg);
}

inline std::vector<double> orographicRateCells(const CellGraph& mesh,
                                               const std::vector<double>& u,
                                               const std::vector<double>& v,
                                               double height_m,
                                               const std::vector<double>& q_sat,
                                               const std::vector<double>& lat_deg,
                                               const std::vector<double>& lon_deg) {
    const int n = mesh.nCells();
    return orographicRateCells(mesh, u, v,
                               moisture_detail::resolveHeightField(height_m, n),
                               q_sat, lat_deg, lon_deg);
}

// ── cell-mode moisture budget ───────────────────────────────────────────────

struct MoistureBudget {
    double initial_w_mm = 0.0;
    double final_w_mm = 0.0;
    double transport_net_mm = 0.0;
    double shadow_net_mm = 0.0;
    double p_ls_mm = 0.0;
    double p_conv_mm = 0.0;
    double p_oro_mm = 0.0;
    double evap_mm = 0.0;
    double evap_raw_mm = 0.0;
    double clip_net_mm = 0.0;
    double transport_closure = 0.0;
    double step_closure = 0.0;
    double residual_mm = 0.0;
};

struct MoistureBudgetResult {
    std::vector<double> w;
    std::vector<double> precip_mm_year;
    std::vector<double> evap_mm_year;
    std::vector<double> p_ls_mm_year;
    std::vector<double> p_conv_mm_year;
    std::vector<double> p_oro_mm_year;
    double evap_scale = 1.0;
    double balance_ratio = 0.0;
    std::vector<double> w_sat;
    std::vector<double> q_sat;
    std::vector<double> e_s;
    std::vector<double> rh;
    std::vector<double> cloudiness;
    double cfl_limit = kCflLimit;
    double cfl_max = 0.0;
    int substeps = 1;
    int substeps_total = 0;
    MoistureBudget budget;
};

namespace moisture_detail {

inline MoistureBudgetResult moistureBudgetCellsImpl(
    const CellGraph& mesh,
    const std::vector<double>& u_in,
    const std::vector<double>& v_in,
    const std::vector<double>& t_in,
    const std::vector<double>& height_m,
    const std::vector<std::uint8_t>& is_water,
    const std::vector<double>& lat,
    const std::vector<double>& lon,
    double pressure_pa,
    double gravity,
    int steps,
    double dt_seconds,
    double w_max_mm,
    double convergence_k,
    double cfl_limit,
    const std::vector<double>* flux_in,
    const std::vector<double>* ice_in) {
    const GraphOperators ops = meshGraph(mesh);
    const int n = ops.n_cells;
    if (static_cast<int>(lat.size()) != n || static_cast<int>(lon.size()) != n) {
        throw std::invalid_argument("lat_deg/lon_deg: wrong shape, expected (n_cells,)");
    }
    requireFiniteVector(lat, "lat_deg");
    requireFiniteVector(lon, "lon_deg");
    for (int i = 0; i < n; ++i) {
        const double la = lat[static_cast<std::size_t>(i)];
        if (la < -90.0 || la > 90.0) {
            throw std::invalid_argument("lat_deg: latitude outside [-90, 90]");
        }
    }
    if (static_cast<int>(t_in.size()) != n || static_cast<int>(u_in.size()) != n ||
        static_cast<int>(v_in.size()) != n) {
        throw std::invalid_argument("u/v/t_sfc: wrong shape, expected (n_cells,)");
    }
    requireFiniteVector(u_in, "u");
    requireFiniteVector(v_in, "v");
    requireFiniteVector(t_in, "t_sfc");
    if (static_cast<int>(height_m.size()) != n) {
        throw std::invalid_argument("height_m: wrong shape, expected (n_cells,)");
    }
    if (static_cast<int>(is_water.size()) != n) {
        throw std::invalid_argument("is_water: wrong shape, expected (n_cells,)");
    }
    if (static_cast<int>(height_m.size()) != n) {
        throw std::invalid_argument("height_m: wrong shape, expected (n_cells,)");
    }
    if (ice_in != nullptr && static_cast<int>(ice_in->size()) != n) {
        throw std::invalid_argument("ice_fraction: wrong shape, expected (n_cells,)");
    }

    const std::vector<double>& area = ops.area;
    double total_area = 0.0;
    for (int i = 0; i < n; ++i) total_area += area[static_cast<std::size_t>(i)];
    if (!std::isfinite(total_area) || total_area <= 0.0) {
        throw std::invalid_argument("mesh: total area must be finite > 0");
    }

    // Step 2: Magnus saturation (independent of W).
    const std::vector<double> e_s = saturationVaporPressure(t_in);
    const std::vector<double> q_sat = saturationMixingRatio(e_s, pressure_pa);
    std::vector<double> w_sat(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        w_sat[static_cast<std::size_t>(i)] =
            kWsatScale * e_s[static_cast<std::size_t>(i)] / gravity;
    }

    // Wind: tangent cell-centre velocity and edge flux (a -> b).
    const Vec3Field velocity = cellsVelocity(lon, lat, u_in, v_in);
    std::vector<double> flux;
    if (flux_in == nullptr) {
        flux = velocityToFlux(mesh, velocity);
    } else {
        if (static_cast<int>(flux_in->size()) != ops.n_edges) {
            throw std::invalid_argument("flux: wrong shape, expected (n_edges,)");
        }
        requireFiniteVector(*flux_in, "flux");
        flux = *flux_in;
    }

    // Step 5: orographic precipitation (independent of W).
    const std::vector<double> grad_flux = gradient(ops, height_m);
    const Vec3Field grad3 = solver_detail::fluxToVelocityWithOps(mesh, ops, grad_flux);
    std::vector<double> oro_rate(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double dot = velocity[ii][0] * grad3[ii][0] +
                           velocity[ii][1] * grad3[ii][1] +
                           velocity[ii][2] * grad3[ii][2];
        oro_rate[ii] = kRhoAir * q_sat[ii] * kOroColumnM * std::max(0.0, dot);
    }

    // Step 6: shadow / relaxation factors on path length s = |V| * dt.
    std::vector<double> land_f(static_cast<std::size_t>(n));
    std::vector<double> ocean_f(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double speed = std::hypot(u_in[ii], v_in[ii]);
        land_f[ii] = std::exp(-speed * dt_seconds / kShadowLandM);
        ocean_f[ii] = std::exp(-speed * dt_seconds / kShadowOceanM);
    }

    // Local CFL: cell outflow rate = outflow / A_i.
    std::vector<double> out_a(static_cast<std::size_t>(n), 0.0);
    std::vector<double> out_b(static_cast<std::size_t>(n), 0.0);
    for (int k = 0; k < ops.n_edges; ++k) {
        const std::size_t ki = static_cast<std::size_t>(k);
        if (flux[ki] > 0.0) out_a[static_cast<std::size_t>(ops.edge_a[ki])] += flux[ki];
        if (flux[ki] < 0.0) out_b[static_cast<std::size_t>(ops.edge_b[ki])] += -flux[ki];
    }
    double max_rate = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double rate = (out_a[ii] + out_b[ii]) / area[ii];
        if (rate > max_rate) max_rate = rate;
    }
    const double cfl_macro = max_rate * dt_seconds;
    int n_sub = 1;
    if (cfl_macro > 0.0) {
        const double raw = std::ceil(cfl_macro / cfl_limit - kCflTiny);
        const long long sub = static_cast<long long>(raw);
        n_sub = sub > 1 ? static_cast<int>(sub) : 1;
    }
    const double dt_sub = dt_seconds / static_cast<double>(n_sub);
    const double cfl_max = max_rate * dt_sub;

    std::vector<double> w(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) w[static_cast<std::size_t>(i)] = 0.5 * w_sat[static_cast<std::size_t>(i)];

    std::vector<double> p_ls_total(static_cast<std::size_t>(n), 0.0);
    std::vector<double> p_conv_total(static_cast<std::size_t>(n), 0.0);
    std::vector<double> p_oro_total(static_cast<std::size_t>(n), 0.0);
    std::vector<double> e_total(static_cast<std::size_t>(n), 0.0);
    std::vector<double> shadow_total(static_cast<std::size_t>(n), 0.0);
    std::vector<double> clip_total(static_cast<std::size_t>(n), 0.0);

    double mass_scale = 0.0;
    for (int i = 0; i < n; ++i) mass_scale += area[static_cast<std::size_t>(i)] * w[static_cast<std::size_t>(i)];
    mass_scale = std::max(mass_scale, kMassTiny);

    double transport_net = 0.0;
    double transport_closure = 0.0;
    double step_closure = 0.0;

    for (int step = 0; step < steps; ++step) {
        const std::vector<double> w_before = w;
        double mass_before = 0.0;
        for (int i = 0; i < n; ++i) mass_before += area[static_cast<std::size_t>(i)] * w_before[static_cast<std::size_t>(i)];

        // Step 1: conservative upwind edge transport, n_sub substeps.
        for (int sub = 0; sub < n_sub; ++sub) {
            std::vector<double> in_b(static_cast<std::size_t>(n), 0.0);
            std::vector<double> in_a(static_cast<std::size_t>(n), 0.0);
            for (int k = 0; k < ops.n_edges; ++k) {
                const std::size_t ki = static_cast<std::size_t>(k);
                const int ia = ops.edge_a[ki];
                const int ib = ops.edge_b[ki];
                const double w_up = flux[ki] > 0.0 ? w[static_cast<std::size_t>(ia)]
                                                   : w[static_cast<std::size_t>(ib)];
                const double fm = flux[ki] * w_up;
                in_b[static_cast<std::size_t>(ib)] += fm;
                in_a[static_cast<std::size_t>(ia)] += fm;
            }
            for (int i = 0; i < n; ++i) {
                const std::size_t ii = static_cast<std::size_t>(i);
                w[ii] += (dt_sub / area[ii]) * (in_b[ii] - in_a[ii]);
            }
        }
        double mass_after_transport = 0.0;
        for (int i = 0; i < n; ++i) mass_after_transport += area[static_cast<std::size_t>(i)] * w[static_cast<std::size_t>(i)];
        transport_net += mass_after_transport - mass_before;
        transport_closure = std::max(
            transport_closure,
            std::fabs(mass_after_transport - mass_before) / mass_scale);

        // Step 6: shadow / relaxation.
        std::vector<double> w_sh(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            const double ws = w_sat[ii];
            if (is_water[ii] != 0) {
                w_sh[ii] = ws + (w[ii] - ws) * ocean_f[ii];
            } else {
                w_sh[ii] = w[ii] * land_f[ii];
            }
            shadow_total[ii] += w_sh[ii] - w[ii];
        }

        // Steps 3-5, 7: sources/sinks on W after transport and shadow.
        const auto rates = condensationRates(w_sh, w_sat);
        const std::vector<double>& p_ls = rates.first;
        const std::vector<double>& p_conv_th = rates.second;

        std::vector<double> in0_b(static_cast<std::size_t>(n), 0.0);
        std::vector<double> in0_a(static_cast<std::size_t>(n), 0.0);
        for (int k = 0; k < ops.n_edges; ++k) {
            const std::size_t ki = static_cast<std::size_t>(k);
            const int ia = ops.edge_a[ki];
            const int ib = ops.edge_b[ki];
            const double w_up = flux[ki] > 0.0 ? w_sh[static_cast<std::size_t>(ia)]
                                               : w_sh[static_cast<std::size_t>(ib)];
            const double fm0 = flux[ki] * w_up;
            in0_b[static_cast<std::size_t>(ib)] += fm0;
            in0_a[static_cast<std::size_t>(ia)] += fm0;
        }
        std::vector<double> p_conv(static_cast<std::size_t>(n));
        std::vector<double> e_rate(static_cast<std::size_t>(n));
        std::vector<double> source(static_cast<std::size_t>(n));
        std::vector<double> w_new(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            const double div0 = (in0_b[ii] - in0_a[ii]) / area[ii];
            const double conv = std::max(0.0, -div0);
            p_conv[ii] = p_conv_th[ii] + convergence_k * conv;
            e_rate[ii] = evaporationCell(w_sh[ii], w_sat[ii], is_water[ii] != 0);
            if (ice_in != nullptr) e_rate[ii] *= (1.0 - (*ice_in)[ii]);
            source[ii] = dt_seconds * (e_rate[ii] - p_ls[ii] - p_conv[ii] - oro_rate[ii]);
            const double w_raw = w_sh[ii] + source[ii];
            w_new[ii] = clampValue(w_raw, 0.0, w_max_mm);
            const double delta_clip = w_new[ii] - w_raw;
            clip_total[ii] += delta_clip;
            p_ls_total[ii] += dt_seconds * p_ls[ii];
            p_conv_total[ii] += dt_seconds * p_conv[ii];
            p_oro_total[ii] += dt_seconds * oro_rate[ii];
            e_total[ii] += dt_seconds * e_rate[ii];
        }

        double expected = 0.0;
        double actual = 0.0;
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            expected += area[ii] * ((w_sh[ii] - w[ii]) + source[ii] +
                                    (w_new[ii] - (w_sh[ii] + source[ii])));
            actual += area[ii] * (w_new[ii] - w_before[ii]);
        }
        step_closure = std::max(
            step_closure,
            std::fabs(actual - expected) / std::max(std::fabs(expected), mass_scale));
        w = w_new;
    }

    // Final state clip (W >= 0 on output, normally already applied).
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const double w_final = clampValue(w[ii], 0.0, w_max_mm);
        clip_total[ii] += w_final - w[ii];
        w[ii] = w_final;
    }

    // Step 9: normalise E so sum P == sum E.
    double evap_raw_mean = 0.0;
    double sum_p = 0.0;
    double sum_e = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        evap_raw_mean += area[ii] * e_total[ii];
        sum_p += area[ii] * (p_ls_total[ii] + p_conv_total[ii] + p_oro_total[ii]);
        sum_e += area[ii] * e_total[ii];
    }
    evap_raw_mean /= total_area;
    const double evap_scale = sum_e > kMassTiny ? sum_p / sum_e : 1.0;
    for (int i = 0; i < n; ++i) {
        e_total[static_cast<std::size_t>(i)] *= evap_scale;
    }
    double sum_e_scaled = 0.0;
    for (int i = 0; i < n; ++i) sum_e_scaled += area[static_cast<std::size_t>(i)] * e_total[static_cast<std::size_t>(i)];
    const double balance_ratio =
        sum_e_scaled > kMassTiny ? std::fabs(sum_p - sum_e_scaled) / sum_e_scaled : 0.0;

    const double to_year = kYearS / (static_cast<double>(steps) * dt_seconds);
    std::vector<double> p_ls_year(static_cast<std::size_t>(n));
    std::vector<double> p_conv_year(static_cast<std::size_t>(n));
    std::vector<double> p_oro_year(static_cast<std::size_t>(n));
    std::vector<double> e_year(static_cast<std::size_t>(n));
    std::vector<double> precip_year(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        p_ls_year[ii] = p_ls_total[ii] * to_year;
        p_conv_year[ii] = p_conv_total[ii] * to_year;
        p_oro_year[ii] = p_oro_total[ii] * to_year;
        e_year[ii] = e_total[ii] * to_year;
        precip_year[ii] = p_ls_year[ii] + p_conv_year[ii] + p_oro_year[ii];
    }

    const std::vector<double> rh = relativeHumidity(w, w_sat);
    const std::vector<double> clouds = cloudiness(rh);

    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        if (!std::isfinite(w[ii]) || !std::isfinite(precip_year[ii]) ||
            !std::isfinite(e_year[ii]) || !std::isfinite(w_sat[ii]) ||
            !std::isfinite(q_sat[ii])) {
            throw std::invalid_argument("result contains NaN/inf: check inputs");
        }
    }

    auto mean = [&area, total_area, n](const std::vector<double>& x) {
        double s = 0.0;
        for (int i = 0; i < n; ++i) s += area[static_cast<std::size_t>(i)] * x[static_cast<std::size_t>(i)];
        return s / total_area;
    };

    MoistureBudgetResult out;
    out.w = w;
    out.precip_mm_year = precip_year;
    out.evap_mm_year = e_year;
    out.p_ls_mm_year = p_ls_year;
    out.p_conv_mm_year = p_conv_year;
    out.p_oro_mm_year = p_oro_year;
    out.evap_scale = evap_scale;
    out.balance_ratio = balance_ratio;
    out.w_sat = w_sat;
    out.q_sat = q_sat;
    out.e_s = e_s;
    out.rh = rh;
    out.cloudiness = clouds;
    out.cfl_limit = cfl_limit;
    out.cfl_max = cfl_max;
    out.substeps = n_sub;
    out.substeps_total = n_sub * steps;

    std::vector<double> initial_mass(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) initial_mass[static_cast<std::size_t>(i)] = 0.5 * w_sat[static_cast<std::size_t>(i)];

    out.budget.initial_w_mm = mean(initial_mass);
    out.budget.final_w_mm = mean(w);
    out.budget.transport_net_mm = transport_net / total_area;
    out.budget.shadow_net_mm = mean(shadow_total);
    out.budget.p_ls_mm = mean(p_ls_total);
    out.budget.p_conv_mm = mean(p_conv_total);
    out.budget.p_oro_mm = mean(p_oro_total);
    out.budget.evap_mm = mean(e_total);
    out.budget.evap_raw_mm = evap_raw_mean;
    out.budget.clip_net_mm = mean(clip_total);
    out.budget.transport_closure = transport_closure;
    out.budget.step_closure = step_closure;
    out.budget.residual_mm =
        out.budget.final_w_mm - out.budget.initial_w_mm -
        (out.budget.transport_net_mm + out.budget.shadow_net_mm +
         out.budget.evap_raw_mm - out.budget.p_ls_mm - out.budget.p_conv_mm -
         out.budget.p_oro_mm + out.budget.clip_net_mm);
    return out;
}

} // namespace moisture_detail

// Public cell-mode entry point. Height and water parameters accept scalars or
// vectors (template overloads resolve them to length-N arrays).
template <class HeightT, class WaterT>
inline MoistureBudgetResult moistureBudgetCells(
    const CellGraph& mesh,
    const std::vector<double>& u,
    const std::vector<double>& v,
    const std::vector<double>& t_sfc,
    const HeightT& height_m,
    const WaterT& is_water,
    const std::vector<double>& lat_deg,
    const std::vector<double>& lon_deg,
    double pressure_pa = kPressureDefault,
    double gravity = kGravityDefault,
    int steps = kStepsDefault,
    double dt_seconds = kDtDefaultS,
    double w_max_mm = kWMaxMm,
    double convergence_k = kConvergenceK,
    double cfl_limit = kCflLimit,
    const std::vector<double>* flux = nullptr,
    const std::vector<double>* ice_fraction = nullptr,
    std::optional<double> ice_fraction_scalar = std::nullopt) {
    moisture_detail::requireFinite(pressure_pa, "pressure_pa");
    moisture_detail::requireFinite(gravity, "gravity");
    if (pressure_pa <= 0.0 || gravity <= 0.0) {
        throw std::invalid_argument("pressure_pa and gravity must be > 0");
    }
    if (steps < 1) throw std::invalid_argument("steps < 1");
    moisture_detail::requireFinite(dt_seconds, "dt_seconds");
    if (dt_seconds <= 0.0) throw std::invalid_argument("dt_seconds <= 0");
    moisture_detail::requireFinite(w_max_mm, "w_max_mm");
    if (w_max_mm <= 0.0) throw std::invalid_argument("w_max_mm <= 0");
    moisture_detail::requireFinite(convergence_k, "convergence_k");
    if (convergence_k < 0.0) throw std::invalid_argument("convergence_k < 0");
    moisture_detail::requireFinite(cfl_limit, "cfl_limit");
    if (!(cfl_limit > 0.0 && cfl_limit <= 1.0)) {
        throw std::invalid_argument("cfl_limit: expected 0 < cfl <= 1");
    }
    const int n = mesh.nCells();
    const std::vector<double> height_vec = moisture_detail::resolveHeightField(height_m, n);
    const std::vector<std::uint8_t> water_vec = moisture_detail::resolveMaskField(is_water, n);

    std::vector<double> ice_vec;
    const std::vector<double>* ice_ptr = nullptr;
    if (ice_fraction != nullptr) {
        if (static_cast<int>(ice_fraction->size()) != n) {
            throw std::invalid_argument("ice_fraction: wrong shape, expected (n_cells,)");
        }
        moisture_detail::requireFiniteVector(*ice_fraction, "ice_fraction");
        ice_vec.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            ice_vec[static_cast<std::size_t>(i)] =
                clampValue((*ice_fraction)[static_cast<std::size_t>(i)], 0.0, 1.0);
        }
        ice_ptr = &ice_vec;
    } else if (ice_fraction_scalar.has_value()) {
        moisture_detail::requireFinite(*ice_fraction_scalar, "ice_fraction");
        const double ice = clampValue(*ice_fraction_scalar, 0.0, 1.0);
        ice_vec.assign(static_cast<std::size_t>(n), ice);
        ice_ptr = &ice_vec;
    }

    return moisture_detail::moistureBudgetCellsImpl(
        mesh, u, v, t_sfc, height_vec, water_vec, lat_deg, lon_deg,
        pressure_pa, gravity, steps, dt_seconds, w_max_mm, convergence_k,
        cfl_limit, flux, ice_ptr);
}

} // namespace riftfall::sgm::climate

