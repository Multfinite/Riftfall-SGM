#pragma once

// W28b: PORT of tools/planet-gen/planetgen/climate/ebalance.py to C++20.
//
// HEADER-ONLY / std-only. Deterministic: no RNG, no global mutable state,
// arithmetic is accumulated in Python/numpy array order.
//
// Implemented stages:
//   - effectiveHeatCapacity: cos(lat) area mean of {C_OCEAN, C_LAND};
//   - wavenumberSquared(ny, nx, radius): rfft2-mode k^2 on the torus metric
//     L_x = 2*pi*a, L_y = sqrt(2/3)*pi*a (Python fftfreq conventions);
//   - beltIndex / beltCentersDeg: equal-latitude belts, north -> south;
//   - energyBalanceCells: spectral belt EBM with implicit Euler step
//     T_hat <- (C/dt*T_hat + F_hat) / (C/dt + B + D_h*k^2), exactly `steps`
//     iterations (or steps-start_step from an optional checkpoint state);
//   - seasonalEnergyBalanceCells: 12-month linear anomaly, legacy no-D path
//     (per-cell implicit Euler, anomaly clamped to +/-120 C) and D-transport
//     path (belt means, FFT step for constant C_belt, dense linear solve with
//     the pseudo-spectral Laplacian for variable C_belt, t_month clamped to
//     +/-200 C, no anomaly clamp);
//   - energyBalanceMesh / seasonalEnergyBalanceMesh: CellGraph wrappers using
//     centre latitudes and cell areas, radius defaulting to graph.radius_m
//     (energyBalanceMesh) / kEarthRadiusM and only passed when D is requested
//     (seasonalEnergyBalanceMesh), matching the Python wrappers.
//
// [G] Notes / deliberate C++ choices:
//   - Python raises ValueError; C++ throws std::invalid_argument.
//   - Python accepts `Mesh` or cached graph operators; C++ uses CellGraph
//     from climate/common.hpp.
//   - Scalar-or-field inputs use small implicit wrapper types ScalarOrField
//     (double or std::vector<double>) and ScalarOrMask (bool or vector mask),
//     so calls look like the Python API and broadcast scalars per cell.
//   - Real 1D FFT is a direct O(n^2) DFT with numpy `rfft`/`irfft`
//     normalisation (forward unnormalised, inverse divided by n). The belt
//     count is small (default 36), so this matches numpy within rounding and
//     keeps the header std-only.
//   - The raster `energy_balance` (2D FFT) and Python checkpoint callbacks
//     are not ported; energyBalanceCells exposes the equivalent
//     start_step/initial_t_hat checkpoint state without callbacks.
//   - seasonalEnergyBalanceCells returns a typed struct with flattened
//     row-major arrays: t_month[(m*N)+i], t_anomaly_month[(m*N)+i],
//     a_season[i]. alpha_month accepts scalar, length-N or length-12*N
//     (shape (N,) takes precedence when N == 12, matching Python).
//   - Python np.linalg.solve in the variable-C seasonal path is replaced by
//     Gaussian elimination with partial pivoting (dense small belt system).

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::climate {

// ── constants (same values as planetgen.climate.ebalance) ───────────────────
inline constexpr double kAConstant = 203.3;
inline constexpr double kBConstant = 2.09;
inline constexpr double kDH = 1.1e13;
inline constexpr double kCOcean = 2.0e8;
inline constexpr double kCLand = 5.0e6;
inline constexpr int kDefaultSteps = 600;
inline constexpr double kDefaultDtS = 30.0 * 86400.0;
inline constexpr int kDefaultBelts = 36;
inline constexpr double kEbmEarthRadiusM = 6.371e6;
inline constexpr double kMeridianScale = 0.81649658092772603273; // sqrt(2/3)
inline constexpr double kSeasonalAnomalyLimitC = 120.0;
inline constexpr double kSeasonalTMonthAbsLimitC = 200.0;

// Python-compatible constant names (convenience aliases).
inline constexpr double A_CONSTANT = kAConstant;
inline constexpr double B_CONSTANT = kBConstant;
inline constexpr double D_H = kDH;
inline constexpr double C_OCEAN = kCOcean;
inline constexpr double C_LAND = kCLand;
inline constexpr int DEFAULT_STEPS = kDefaultSteps;
inline constexpr double DEFAULT_DT_S = kDefaultDtS;
inline constexpr int DEFAULT_BELTS = kDefaultBelts;
inline constexpr double EARTH_RADIUS_M = kEbmEarthRadiusM;
inline constexpr double MERIDIAN_SCALE = kMeridianScale;
inline constexpr double SEASONAL_ANOMALY_LIMIT_C = kSeasonalAnomalyLimitC;
inline constexpr double SEASONAL_T_MONTH_ABS_LIMIT_C = kSeasonalTMonthAbsLimitC;

// Scalar-or-cell-field wrapper (implicit conversion from double/vector).
struct ScalarOrField {
    bool is_scalar = true;
    double scalar = 0.0;
    std::vector<double> values;

    ScalarOrField() = default;
    ScalarOrField(double value) : is_scalar(true), scalar(value) {}
    ScalarOrField(const std::vector<double>& field)
        : is_scalar(false), scalar(0.0), values(field) {}
};

// Scalar-or-cell-mask wrapper (bool or vector of truthy entries).
struct ScalarOrMask {
    bool is_scalar = true;
    bool scalar = false;
    std::vector<std::uint8_t> values;

    ScalarOrMask() = default;
    ScalarOrMask(bool value) : is_scalar(true), scalar(value) {}
    ScalarOrMask(const std::vector<std::uint8_t>& field)
        : is_scalar(false), scalar(false), values(field) {}
    ScalarOrMask(const std::vector<bool>& field)
        : is_scalar(false), scalar(false), values(field.size()) {
        for (std::size_t i = 0; i < field.size(); ++i) {
            values[i] = static_cast<std::uint8_t>(field[i] ? 1 : 0);
        }
    }
    ScalarOrMask(const std::vector<char>& field)
        : is_scalar(false), scalar(false), values(field.size()) {
        for (std::size_t i = 0; i < field.size(); ++i) {
            values[i] = static_cast<std::uint8_t>(field[i] != 0 ? 1 : 0);
        }
    }
    ScalarOrMask(const std::vector<int>& field)
        : is_scalar(false), scalar(false), values(field.size()) {
        for (std::size_t i = 0; i < field.size(); ++i) {
            values[i] = static_cast<std::uint8_t>(field[i] != 0 ? 1 : 0);
        }
    }
};

inline std::vector<int> beltIndex(const std::vector<double>& lat_deg, int belts);

struct SeasonalEnergyBalanceResult {
    std::vector<double> t_month;          // 12*N, month-major
    std::vector<double> t_anomaly_month;  // 12*N, month-major
    std::vector<double> a_season;         // N
};

namespace ebalance_detail {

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

inline int beltCount(int belts) {
    if (belts < 2) {
        throw std::invalid_argument("belts: expected integer >= 2");
    }
    return belts;
}

inline std::vector<double> resolveField(const ScalarOrField& field, int n,
                                        const char* name) {
    if (field.is_scalar) {
        requireFinite(field.scalar, name);
        return std::vector<double>(static_cast<std::size_t>(n), field.scalar);
    }
    if (static_cast<int>(field.values.size()) != n) {
        throw std::invalid_argument(std::string(name) + ": wrong shape, expected (n_cells,)");
    }
    requireFiniteVector(field.values, name);
    return field.values;
}

inline std::vector<std::uint8_t> resolveMask(const ScalarOrMask& mask, int n,
                                             const char* name) {
    if (mask.is_scalar) {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(n),
                                         static_cast<std::uint8_t>(mask.scalar ? 1 : 0));
    }
    if (static_cast<int>(mask.values.size()) != n) {
        throw std::invalid_argument(std::string(name) + ": wrong shape, expected (n_cells,)");
    }
    return mask.values;
}

inline void validateLat(const std::vector<double>& lat_deg) {
    if (lat_deg.empty()) {
        throw std::invalid_argument("lat_deg: expected non-empty 1-D array (N,)");
    }
    requireFiniteVector(lat_deg, "lat_deg");
    for (double lat : lat_deg) {
        if (lat < -90.0 || lat > 90.0) {
            throw std::invalid_argument("lat_deg: latitude outside [-90, 90]");
        }
    }
}

// numpy.fft.rfftfreq(n, d): [0, 1, ..., n//2] / (n*d)
inline std::vector<double> rfftfreqValues(int n, double d) {
    const int m = n / 2 + 1;
    std::vector<double> out(static_cast<std::size_t>(m));
    const double denom = static_cast<double>(n) * d;
    for (int k = 0; k < m; ++k) {
        out[static_cast<std::size_t>(k)] = static_cast<double>(k) / denom;
    }
    return out;
}

// numpy.fft.fftfreq(n, d): [0, 1, ..., n/2-1, -n/2, ..., -1] / (n*d)
inline std::vector<double> fftfreqValues(int n, double d) {
    std::vector<double> out(static_cast<std::size_t>(n));
    const double denom = static_cast<double>(n) * d;
    for (int k = 0; k < n; ++k) {
        const int val = (2 * k < n ? k : k - n);
        out[static_cast<std::size_t>(k)] = static_cast<double>(val) / denom;
    }
    return out;
}

// Direct real FFT matching numpy.fft.rfft (unnormalised forward).
inline std::vector<std::complex<double>> rfft(const std::vector<double>& x) {
    const int n = static_cast<int>(x.size());
    const int m = n / 2 + 1;
    std::vector<std::complex<double>> out(static_cast<std::size_t>(m));
    const double step = kTwoPi / static_cast<double>(n);
    for (int k = 0; k < m; ++k) {
        double re = 0.0;
        double im = 0.0;
        for (int j = 0; j < n; ++j) {
            const double angle = -step * static_cast<double>(k) * static_cast<double>(j);
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            const double xj = x[static_cast<std::size_t>(j)];
            re += xj * c;
            im += xj * s;
        }
        out[static_cast<std::size_t>(k)] = std::complex<double>(re, im);
    }
    return out;
}

// Direct inverse real FFT matching numpy.fft.irfft(X, n) (divides by n).
inline std::vector<double> irfft(const std::vector<std::complex<double>>& X, int n) {
    const int m = n / 2 + 1;
    if (static_cast<int>(X.size()) != m) {
        throw std::invalid_argument("irfft: spectrum length does not match n");
    }
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    const double step = kTwoPi / static_cast<double>(n);
    const int half = n / 2;
    const bool even = (n % 2 == 0);
    for (int j = 0; j < n; ++j) {
        double sum = X[0].real();
        const int pair_end = even ? half - 1 : half;
        for (int k = 1; k <= pair_end; ++k) {
            const double angle = step * static_cast<double>(k) * static_cast<double>(j);
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            const std::complex<double>& xk = X[static_cast<std::size_t>(k)];
            sum += 2.0 * (xk.real() * c - xk.imag() * s);
        }
        if (even) {
            const double sign = (j % 2 == 0) ? 1.0 : -1.0;
            sum += sign * X[static_cast<std::size_t>(half)].real();
        }
        out[static_cast<std::size_t>(j)] = sum / static_cast<double>(n);
    }
    return out;
}

// Dense Gaussian elimination with partial pivoting (small belt system).
inline std::vector<double> solveLinear(std::vector<double> matrix,
                                       std::vector<double> rhs, int n) {
    const std::size_t un = static_cast<std::size_t>(n);
    for (int col = 0; col < n; ++col) {
        const std::size_t uc = static_cast<std::size_t>(col);
        int pivot = col;
        double best = std::fabs(matrix[uc * un + uc]);
        for (int r = col + 1; r < n; ++r) {
            const std::size_t ur = static_cast<std::size_t>(r);
            const double v = std::fabs(matrix[ur * un + uc]);
            if (v > best) {
                best = v;
                pivot = r;
            }
        }
        if (best <= 0.0 || !std::isfinite(best)) {
            throw std::invalid_argument("seasonalEnergyBalanceCells: singular linear system");
        }
        if (pivot != col) {
            const std::size_t up = static_cast<std::size_t>(pivot);
            for (int c = 0; c < n; ++c) {
                const std::size_t ucc = static_cast<std::size_t>(c);
                std::swap(matrix[uc * un + ucc], matrix[up * un + ucc]);
            }
            std::swap(rhs[uc], rhs[up]);
        }
        const double diag = matrix[uc * un + uc];
        for (int r = col + 1; r < n; ++r) {
            const std::size_t ur = static_cast<std::size_t>(r);
            const double factor = matrix[ur * un + uc] / diag;
            if (factor == 0.0) continue;
            matrix[ur * un + uc] = 0.0;
            for (int c = col + 1; c < n; ++c) {
                const std::size_t ucc = static_cast<std::size_t>(c);
                matrix[ur * un + ucc] -= factor * matrix[uc * un + ucc];
            }
            rhs[ur] -= factor * rhs[uc];
        }
    }
    std::vector<double> x(un, 0.0);
    for (int r = n - 1; r >= 0; --r) {
        const std::size_t ur = static_cast<std::size_t>(r);
        double sum = rhs[ur];
        for (int c = r + 1; c < n; ++c) {
            const std::size_t ucc = static_cast<std::size_t>(c);
            sum -= matrix[ur * un + ucc] * x[ucc];
        }
        x[ur] = sum / matrix[ur * un + ur];
    }
    return x;
}

// Dense pseudo-spectral Laplacian on the belt lattice:
//   lap = irfft(rfft(eye, axis=0) * (-k2)[:, None], n=belts, axis=0)
inline std::vector<double> pseudoSpectralLaplacian(int belts,
                                                   const std::vector<double>& k2) {
    const std::size_t ub = static_cast<std::size_t>(belts);
    std::vector<double> lap(ub * ub, 0.0);
    std::vector<double> column(ub, 0.0);
    for (int j = 0; j < belts; ++j) {
        std::fill(column.begin(), column.end(), 0.0);
        column[static_cast<std::size_t>(j)] = 1.0;
        std::vector<std::complex<double>> transformed = rfft(column);
        for (int k = 0; k <= belts / 2; ++k) {
            transformed[static_cast<std::size_t>(k)] *=
                -k2[static_cast<std::size_t>(k)];
        }
        const std::vector<double> back = irfft(transformed, belts);
        for (int i = 0; i < belts; ++i) {
            lap[static_cast<std::size_t>(i) * ub + static_cast<std::size_t>(j)] =
                back[static_cast<std::size_t>(i)];
        }
    }
    return lap;
}

inline int effectiveSeasonalBelts(const std::vector<double>& lat, int requested) {
    const int req = beltCount(requested);
    std::vector<int> candidates;
    candidates.push_back(req);
    const int fixed[6] = {kDefaultBelts, 24, 18, 12, 6, 4};
    for (int c : fixed) {
        if (c >= 2 && c < req) candidates.push_back(c);
    }
    for (int b : candidates) {
        const std::vector<int> idx = beltIndex(lat, b);
        std::vector<int> counts(static_cast<std::size_t>(b), 0);
        for (int id : idx) counts[static_cast<std::size_t>(id)] += 1;
        bool all = true;
        for (int count : counts) {
            if (count == 0) {
                all = false;
                break;
            }
        }
        if (all) return b;
    }
    throw std::invalid_argument(
        "seasonalEnergyBalanceCells: belts have empty bands for every candidate; "
        "reduce belts or provide a more uniform latitude grid");
}

} // namespace ebalance_detail

// ── geometry / capacity helpers ─────────────────────────────────────────────

template <class MaskT>
inline double effectiveHeatCapacity(const std::vector<MaskT>& is_water,
                                    int ny, int nx,
                                    const std::vector<double>& lat_deg) {
    if (ny < 1 || nx < 1) {
        throw std::invalid_argument("effectiveHeatCapacity: grid dimensions must be >= 1");
    }
    const std::size_t total = static_cast<std::size_t>(ny) * static_cast<std::size_t>(nx);
    if (is_water.size() != total) {
        throw std::invalid_argument("effectiveHeatCapacity: is_water shape mismatch");
    }
    if (static_cast<int>(lat_deg.size()) != ny) {
        throw std::invalid_argument("effectiveHeatCapacity: lat_deg length mismatch");
    }
    ebalance_detail::requireFiniteVector(lat_deg, "lat_deg");
    double weighted = 0.0;
    double wsum = 0.0;
    for (int i = 0; i < ny; ++i) {
        const double w = std::cos(lat_deg[static_cast<std::size_t>(i)] * kDegToRad);
        for (int j = 0; j < nx; ++j) {
            const std::size_t idx = static_cast<std::size_t>(i) *
                                        static_cast<std::size_t>(nx) +
                                    static_cast<std::size_t>(j);
            const double c = static_cast<bool>(is_water[idx]) ? kCOcean : kCLand;
            weighted += c * w;
            wsum += w;
        }
    }
    if (!(wsum > 0.0)) {
        throw std::invalid_argument("effectiveHeatCapacity: sum of cos(lat) weights is zero");
    }
    return weighted / wsum;
}

inline double effectiveHeatCapacity(bool is_water,
                                    const std::vector<double>& lat_deg) {
    if (lat_deg.empty()) {
        throw std::invalid_argument("effectiveHeatCapacity: lat_deg is empty");
    }
    ebalance_detail::requireFiniteVector(lat_deg, "lat_deg");
    double wsum = 0.0;
    for (double lat : lat_deg) wsum += std::cos(lat * kDegToRad);
    if (!(wsum > 0.0)) {
        throw std::invalid_argument("effectiveHeatCapacity: sum of cos(lat) weights is zero");
    }
    return is_water ? kCOcean : kCLand;
}

// Flattened row-major k^2 array of shape (ny, nx//2+1) for rfft2 modes.
inline std::vector<double> wavenumberSquared(int ny, int nx, double radius) {
    if (ny < 1 || nx < 1) {
        throw std::invalid_argument("wavenumberSquared: grid dimensions must be >= 1");
    }
    ebalance_detail::requireFinite(radius, "radius");
    if (radius <= 0.0) {
        throw std::invalid_argument("wavenumberSquared: radius must be finite > 0");
    }
    const int nxr = nx / 2 + 1;
    const double dx = kTwoPi * radius / static_cast<double>(nx);
    const double dy = kMeridianScale * kPi * radius / static_cast<double>(ny);
    const std::vector<double> kx_raw = ebalance_detail::rfftfreqValues(nx, dx);
    const std::vector<double> ky_raw = ebalance_detail::fftfreqValues(ny, dy);
    std::vector<double> kx(kx_raw.size());
    std::vector<double> ky(ky_raw.size());
    for (std::size_t i = 0; i < kx_raw.size(); ++i) kx[i] = kTwoPi * kx_raw[i];
    for (std::size_t i = 0; i < ky_raw.size(); ++i) ky[i] = kTwoPi * ky_raw[i];
    std::vector<double> out(static_cast<std::size_t>(ny) * static_cast<std::size_t>(nxr), 0.0);
    for (int m = 0; m < ny; ++m) {
        const double ky2 = ky[static_cast<std::size_t>(m)] * ky[static_cast<std::size_t>(m)];
        for (int k = 0; k < nxr; ++k) {
            const double kx2 = kx[static_cast<std::size_t>(k)] * kx[static_cast<std::size_t>(k)];
            out[static_cast<std::size_t>(m) * static_cast<std::size_t>(nxr) +
                static_cast<std::size_t>(k)] = ky2 + kx2;
        }
    }
    return out;
}

inline std::vector<int> beltIndex(const std::vector<double>& lat_deg, int belts) {
    const int b = ebalance_detail::beltCount(belts);
    ebalance_detail::requireFiniteVector(lat_deg, "lat_deg");
    std::vector<int> out(lat_deg.size());
    for (std::size_t i = 0; i < lat_deg.size(); ++i) {
        const double lat = lat_deg[i];
        if (lat < -90.0 || lat > 90.0) {
            throw std::invalid_argument("lat_deg: latitude outside [-90, 90]");
        }
        const double raw = std::floor((90.0 - lat) * (static_cast<double>(b) / 180.0));
        if (raw < 0.0) {
            out[i] = 0;
        } else if (raw > static_cast<double>(b - 1)) {
            out[i] = b - 1;
        } else {
            out[i] = static_cast<int>(raw);
        }
    }
    return out;
}

inline std::vector<double> beltCentersDeg(int belts) {
    const int b = ebalance_detail::beltCount(belts);
    std::vector<double> out(static_cast<std::size_t>(b));
    for (int i = 0; i < b; ++i) {
        out[static_cast<std::size_t>(i)] =
            90.0 - (static_cast<double>(i) + 0.5) * (180.0 / static_cast<double>(b));
    }
    return out;
}

// ── belt energy balance on cells ────────────────────────────────────────────

inline std::vector<double> energyBalanceCells(
    const ScalarOrField& annual_flux,
    const ScalarOrField& alpha,
    const ScalarOrMask& is_water,
    const std::vector<double>& lat_deg,
    double radius = kEbmEarthRadiusM,
    const ScalarOrField& greenhouse_forcing = ScalarOrField(0.0),
    const ScalarOrField& ocean_flux = ScalarOrField(0.0),
    int steps = kDefaultSteps,
    double dt_s = kDefaultDtS,
    const ScalarOrField& initial_c = ScalarOrField(0.0),
    int belts = kDefaultBelts,
    const std::vector<double>* areas = nullptr,
    std::optional<double> transport_b_w_m2_k = std::nullopt,
    std::optional<double> transport_d_w_m2_k = std::nullopt,
    int start_step = 0,
    const std::vector<std::complex<double>>* initial_t_hat = nullptr) {
    ebalance_detail::validateLat(lat_deg);
    const int n = static_cast<int>(lat_deg.size());
    const int b = ebalance_detail::beltCount(belts);
    if (steps < 1) throw std::invalid_argument("steps < 1");
    ebalance_detail::requireFinite(radius, "radius");
    if (radius <= 0.0) throw std::invalid_argument("radius must be finite > 0");
    ebalance_detail::requireFinite(dt_s, "dt_s");
    if (dt_s <= 0.0) throw std::invalid_argument("dt_s <= 0");

    const std::vector<double> flux = ebalance_detail::resolveField(annual_flux, n, "annual_flux");
    for (double f : flux) {
        if (f < 0.0) throw std::invalid_argument("annual_flux: negative flux");
    }
    const std::vector<double> alpha_arr = ebalance_detail::resolveField(alpha, n, "alpha");
    for (double a : alpha_arr) {
        if (a < 0.0 || a > 1.0) throw std::invalid_argument("alpha outside [0, 1]");
    }
    const std::vector<std::uint8_t> water = ebalance_detail::resolveMask(is_water, n, "is_water");
    const std::vector<double> gh = ebalance_detail::resolveField(greenhouse_forcing, n,
                                                                 "greenhouse_forcing");
    const std::vector<double> oc = ebalance_detail::resolveField(ocean_flux, n, "ocean_flux");
    const std::vector<double> init = ebalance_detail::resolveField(initial_c, n, "initial_c");

    std::vector<double> weights;
    if (areas == nullptr) {
        weights.assign(static_cast<std::size_t>(n), 1.0);
    } else {
        if (static_cast<int>(areas->size()) != n) {
            throw std::invalid_argument("areas: wrong shape, expected (n_cells,)");
        }
        ebalance_detail::requireFiniteVector(*areas, "areas");
        for (double a : *areas) {
            if (a <= 0.0) throw std::invalid_argument("areas: cell areas must be > 0");
        }
        weights = *areas;
    }

    const std::vector<int> idx = beltIndex(lat_deg, b);
    std::vector<int> counts(static_cast<std::size_t>(b), 0);
    std::vector<double> wsums(static_cast<std::size_t>(b), 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const int k = idx[ii];
        counts[static_cast<std::size_t>(k)] += 1;
        wsums[static_cast<std::size_t>(k)] += weights[ii];
    }
    for (int k = 0; k < b; ++k) {
        if (counts[static_cast<std::size_t>(k)] == 0) {
            throw std::invalid_argument("energyBalanceCells: latitude belt has no cells; reduce belts");
        }
    }

    std::vector<double> forcing_cells(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        forcing_cells[ii] = (1.0 - alpha_arr[ii]) * flux[ii] - kAConstant + gh[ii] + oc[ii];
    }
    std::vector<double> forcing_belt(static_cast<std::size_t>(b), 0.0);
    std::vector<double> init_belt(static_cast<std::size_t>(b), 0.0);
    double c_sum = 0.0;
    double w_total = 0.0;
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const std::size_t k = static_cast<std::size_t>(idx[ii]);
        const double w = weights[ii];
        forcing_belt[k] += w * forcing_cells[ii];
        init_belt[k] += w * init[ii];
        c_sum += w * (water[ii] != 0 ? kCOcean : kCLand);
        w_total += w;
    }
    for (int k = 0; k < b; ++k) {
        const std::size_t kk = static_cast<std::size_t>(k);
        forcing_belt[kk] /= wsums[kk];
        init_belt[kk] /= wsums[kk];
    }
    const double c_eff = c_sum / w_total;

    double b_coeff = kBConstant;
    if (transport_b_w_m2_k.has_value()) {
        ebalance_detail::requireFinite(*transport_b_w_m2_k, "transport_b_w_m2_k");
        b_coeff = *transport_b_w_m2_k;
    }
    double d_h = kDH;
    if (transport_d_w_m2_k.has_value()) {
        ebalance_detail::requireFinite(*transport_d_w_m2_k, "transport_d_w_m2_k");
        d_h = (*transport_d_w_m2_k) * radius * radius;
    }

    const std::vector<std::complex<double>> f_hat = ebalance_detail::rfft(forcing_belt);
    const double c_over_dt = c_eff / dt_s;
    const double dy = kMeridianScale * kPi * radius / static_cast<double>(b);
    const std::vector<double> ky_raw = ebalance_detail::rfftfreqValues(b, dy);
    const int m = b / 2 + 1;
    std::vector<double> denom(static_cast<std::size_t>(m));
    for (int k = 0; k < m; ++k) {
        const double ky = kTwoPi * ky_raw[static_cast<std::size_t>(k)];
        denom[static_cast<std::size_t>(k)] = c_over_dt + b_coeff + d_h * ky * ky;
    }

    if (start_step < 0 || start_step > steps) {
        throw std::invalid_argument("start_step out of range 0..steps");
    }
    std::vector<std::complex<double>> t_hat;
    if (initial_t_hat != nullptr && start_step > 0) {
        if (static_cast<int>(initial_t_hat->size()) != m) {
            throw std::invalid_argument("initial_state['t_hat']: wrong shape");
        }
        t_hat = *initial_t_hat;
    } else {
        t_hat = ebalance_detail::rfft(init_belt);
    }

    for (int step = start_step + 1; step <= steps; ++step) {
        (void)step;
        for (int k = 0; k < m; ++k) {
            const std::size_t kk = static_cast<std::size_t>(k);
            t_hat[kk] = (c_over_dt * t_hat[kk] + f_hat[kk]) / denom[kk];
        }
    }

    const std::vector<double> t_belts = ebalance_detail::irfft(t_hat, b);
    for (double value : t_belts) {
        if (!std::isfinite(value)) {
            throw std::invalid_argument("result contains NaN/inf: check inputs");
        }
    }
    std::vector<double> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] = t_belts[static_cast<std::size_t>(idx[static_cast<std::size_t>(i)])];
        if (!std::isfinite(out[static_cast<std::size_t>(i)])) {
            throw std::invalid_argument("result contains NaN/inf: check inputs");
        }
    }
    return out;
}

inline std::vector<double> energyBalanceMesh(
    const CellGraph& mesh,
    const ScalarOrField& annual_flux,
    const ScalarOrField& alpha,
    const ScalarOrMask& is_water,
    std::optional<double> radius = std::nullopt,
    const ScalarOrField& greenhouse_forcing = ScalarOrField(0.0),
    const ScalarOrField& ocean_flux = ScalarOrField(0.0),
    int steps = kDefaultSteps,
    double dt_s = kDefaultDtS,
    const ScalarOrField& initial_c = ScalarOrField(0.0),
    int belts = kDefaultBelts,
    std::optional<double> transport_b_w_m2_k = std::nullopt,
    std::optional<double> transport_d_w_m2_k = std::nullopt,
    int start_step = 0,
    const std::vector<std::complex<double>>* initial_t_hat = nullptr) {
    const int n = mesh.nCells();
    if (n <= 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(mesh.area_m2.size()) != n) {
        throw std::invalid_argument("mesh: area array length mismatch");
    }
    if (static_cast<int>(mesh.center_lat_deg.size()) != n) {
        throw std::invalid_argument("mesh: center_lat_deg array length mismatch");
    }
    if (!mesh.center_lon_deg.empty() &&
        static_cast<int>(mesh.center_lon_deg.size()) != n) {
        throw std::invalid_argument("mesh: center_lon_deg array length mismatch");
    }
    for (int i = 0; i < n; ++i) {
        const double area = mesh.area_m2[static_cast<std::size_t>(i)];
        if (!std::isfinite(area) || area <= 0.0) {
            throw std::invalid_argument("mesh.cells[i].area_m2 must be finite > 0");
        }
    }
    ebalance_detail::validateLat(mesh.center_lat_deg);
    ebalance_detail::requireFiniteVector(mesh.center_lon_deg, "mesh.center_lon_deg");
    const double r = radius.has_value() ? *radius : mesh.radius_m;
    return energyBalanceCells(
        annual_flux, alpha, is_water, mesh.center_lat_deg, r,
        greenhouse_forcing, ocean_flux, steps, dt_s, initial_c, belts,
        &mesh.area_m2, transport_b_w_m2_k, transport_d_w_m2_k, start_step,
        initial_t_hat);
}

// ── seasonal linear energy-balance anomaly on cells ─────────────────────────

inline SeasonalEnergyBalanceResult seasonalEnergyBalanceCells(
    const ScalarOrField& t_annual,
    const std::vector<double>& flux_month,
    const ScalarOrField& alpha_month,
    const ScalarOrMask& is_water,
    const std::vector<double>& lat_deg,
    double c_ocean,
    double c_land,
    double transport_b_w_m2_k,
    std::optional<double> transport_d_w_m2_k = std::nullopt,
    double month_days = 365.25 / 12.0,
    int cycles = 2,
    int belts = kDefaultBelts,
    const std::vector<double>* areas = nullptr,
    double radius = kEbmEarthRadiusM) {
    ebalance_detail::validateLat(lat_deg);
    const int n = static_cast<int>(lat_deg.size());
    const int b_req = ebalance_detail::beltCount(belts);

    const std::vector<double> t_ann = ebalance_detail::resolveField(t_annual, n, "t_annual");
    const std::size_t un = static_cast<std::size_t>(n);
    if (flux_month.size() != 12u * un) {
        throw std::invalid_argument("flux_month: expected shape (12, N)");
    }
    ebalance_detail::requireFiniteVector(flux_month, "flux_month");

    std::vector<double> alpha(12u * un, 0.0);
    if (alpha_month.is_scalar) {
        ebalance_detail::requireFinite(alpha_month.scalar, "alpha_month");
        std::fill(alpha.begin(), alpha.end(), alpha_month.scalar);
    } else if (static_cast<int>(alpha_month.values.size()) == n) {
        ebalance_detail::requireFiniteVector(alpha_month.values, "alpha_month");
        for (int m = 0; m < 12; ++m) {
            for (int i = 0; i < n; ++i) {
                alpha[static_cast<std::size_t>(m) * un + static_cast<std::size_t>(i)] =
                    alpha_month.values[static_cast<std::size_t>(i)];
            }
        }
    } else if (alpha_month.values.size() == 12u * un) {
        ebalance_detail::requireFiniteVector(alpha_month.values, "alpha_month");
        alpha = alpha_month.values;
    } else {
        throw std::invalid_argument(
            "alpha_month: expected scalar, (N,) or (12, N)");
    }

    const std::vector<std::uint8_t> water = ebalance_detail::resolveMask(is_water, n, "is_water");

    ebalance_detail::requireFinite(c_ocean, "c_ocean");
    ebalance_detail::requireFinite(c_land, "c_land");
    ebalance_detail::requireFinite(transport_b_w_m2_k, "transport_b_w_m2_k");
    ebalance_detail::requireFinite(month_days, "month_days");
    if (!(c_ocean > 0.0)) throw std::invalid_argument("c_ocean: expected finite > 0");
    if (!(c_land > 0.0)) throw std::invalid_argument("c_land: expected finite > 0");
    if (!(transport_b_w_m2_k > 0.0)) {
        throw std::invalid_argument("transport_b_w_m2_k: expected finite > 0");
    }
    if (!(month_days > 0.0)) throw std::invalid_argument("month_days: expected finite > 0");
    if (cycles < 1) throw std::invalid_argument("cycles: expected integer >= 1");

    // Absorbed forcing, non-negative.
    std::vector<double> f_abs(12u * un, 0.0);
    for (std::size_t k = 0; k < 12u * un; ++k) {
        const double a = clampValue(alpha[k], 0.0, 1.0);
        f_abs[k] = std::max(0.0, flux_month[k] * (1.0 - a));
    }
    std::vector<double> f_mean(un, 0.0);
    for (int m = 0; m < 12; ++m) {
        for (int i = 0; i < n; ++i) {
            f_mean[static_cast<std::size_t>(i)] +=
                f_abs[static_cast<std::size_t>(m) * un + static_cast<std::size_t>(i)];
        }
    }
    for (int i = 0; i < n; ++i) f_mean[static_cast<std::size_t>(i)] /= 12.0;
    std::vector<double> d_f(12u * un, 0.0);
    for (int m = 0; m < 12; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t im = static_cast<std::size_t>(m) * un + static_cast<std::size_t>(i);
            d_f[im] = f_abs[im] - f_mean[static_cast<std::size_t>(i)];
        }
    }

    SeasonalEnergyBalanceResult out;
    out.t_month.assign(12u * un, 0.0);
    out.t_anomaly_month.assign(12u * un, 0.0);
    out.a_season.assign(un, 0.0);

    if (!transport_d_w_m2_k.has_value()) {
        // Legacy path: per-cell implicit Euler without D.
        const double dt_s = month_days * 86400.0;
        std::vector<double> c(static_cast<std::size_t>(n));
        std::vector<double> c_over_dt(static_cast<std::size_t>(n));
        std::vector<double> denom(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            c[ii] = water[ii] != 0 ? c_ocean : c_land;
            c_over_dt[ii] = c[ii] / dt_s;
            denom[ii] = c_over_dt[ii] + transport_b_w_m2_k;
        }
        std::vector<double> t_prev(static_cast<std::size_t>(n), 0.0);
        for (int cycle = 0; cycle < cycles; ++cycle) {
            for (int m = 0; m < 12; ++m) {
                for (int i = 0; i < n; ++i) {
                    const std::size_t ii = static_cast<std::size_t>(i);
                    const std::size_t im =
                        static_cast<std::size_t>(m) * un + ii;
                    t_prev[ii] = (c_over_dt[ii] * t_prev[ii] + d_f[im]) / denom[ii];
                    if (cycle == cycles - 1) {
                        out.t_anomaly_month[im] =
                            clampValue(t_prev[ii], -kSeasonalAnomalyLimitC,
                                       kSeasonalAnomalyLimitC);
                    }
                }
            }
        }
        for (int m = 0; m < 12; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t ii = static_cast<std::size_t>(i);
                const std::size_t im = static_cast<std::size_t>(m) * un + ii;
                out.t_month[im] = t_ann[ii] + out.t_anomaly_month[im];
            }
        }
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            double lo = out.t_month[ii];
            double hi = out.t_month[ii];
            for (int m = 1; m < 12; ++m) {
                const double value = out.t_month[static_cast<std::size_t>(m) * un + ii];
                if (value < lo) lo = value;
                if (value > hi) hi = value;
            }
            out.a_season[ii] = 0.5 * (hi - lo);
        }
        return out;
    }

    // D-transport path: belt means + implicit spectral/belt step.
    ebalance_detail::requireFinite(*transport_d_w_m2_k, "transport_d_w_m2_k");
    const double d_wm2k = *transport_d_w_m2_k;
    if (!(d_wm2k > 0.0)) {
        throw std::invalid_argument("transport_d_w_m2_k: expected finite > 0");
    }
    ebalance_detail::requireFinite(radius, "radius");
    if (!(radius > 0.0)) throw std::invalid_argument("radius must be finite > 0");

    std::vector<double> weights;
    if (areas == nullptr) {
        weights.assign(un, 1.0);
    } else {
        if (static_cast<int>(areas->size()) != n) {
            throw std::invalid_argument("areas: wrong shape, expected (n_cells,)");
        }
        ebalance_detail::requireFiniteVector(*areas, "areas");
        for (double a : *areas) {
            if (a <= 0.0) throw std::invalid_argument("areas: cell areas must be > 0");
        }
        weights = *areas;
    }

    const int b = ebalance_detail::effectiveSeasonalBelts(lat_deg, b_req);
    const std::vector<int> idx = beltIndex(lat_deg, b);
    const std::size_t ub = static_cast<std::size_t>(b);
    std::vector<double> wsums(ub, 0.0);
    std::vector<double> c_belt(ub, 0.0);
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        const std::size_t k = static_cast<std::size_t>(idx[ii]);
        const double w = weights[ii];
        const double c = water[ii] != 0 ? c_ocean : c_land;
        wsums[k] += w;
        c_belt[k] += w * c;
    }
    for (int k = 0; k < b; ++k) c_belt[static_cast<std::size_t>(k)] /= wsums[static_cast<std::size_t>(k)];
    std::vector<double> d_f_belt(12u * ub, 0.0);
    for (int m = 0; m < 12; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            const std::size_t k = static_cast<std::size_t>(idx[ii]);
            d_f_belt[static_cast<std::size_t>(m) * ub + k] +=
                weights[ii] * d_f[static_cast<std::size_t>(m) * un + ii];
        }
        for (int k = 0; k < b; ++k) {
            d_f_belt[static_cast<std::size_t>(m) * ub + static_cast<std::size_t>(k)] /=
                wsums[static_cast<std::size_t>(k)];
        }
    }

    const double dt_s = month_days * 86400.0;
    const double d_h = d_wm2k * radius * radius;
    const double dy = kMeridianScale * kPi * radius / static_cast<double>(b);
    const std::vector<double> kfreq = ebalance_detail::rfftfreqValues(b, dy);
    const int m_count = b / 2 + 1;
    std::vector<double> k2(static_cast<std::size_t>(m_count));
    for (int k = 0; k < m_count; ++k) {
        const double ky = kTwoPi * kfreq[static_cast<std::size_t>(k)];
        k2[static_cast<std::size_t>(k)] = ky * ky;
    }

    std::vector<double> t_anom_belt(12u * ub, 0.0);
    bool constant_c = true;
    const double c0 = c_belt[0];
    for (int k = 0; k < b; ++k) {
        if (std::fabs(c_belt[static_cast<std::size_t>(k)] - c0) >
            1.0e-12 * std::fabs(c0)) {
            constant_c = false;
            break;
        }
    }
    if (constant_c) {
        const double c_over_dt = c0 / dt_s;
        std::vector<double> denom(static_cast<std::size_t>(m_count));
        for (int k = 0; k < m_count; ++k) {
            denom[static_cast<std::size_t>(k)] =
                c_over_dt + transport_b_w_m2_k + d_h * k2[static_cast<std::size_t>(k)];
        }
        std::vector<std::vector<std::complex<double>>> df_hat(12);
        for (int m = 0; m < 12; ++m) {
            std::vector<double> row(ub);
            for (int k = 0; k < b; ++k) {
                row[static_cast<std::size_t>(k)] =
                    d_f_belt[static_cast<std::size_t>(m) * ub + static_cast<std::size_t>(k)];
            }
            df_hat[static_cast<std::size_t>(m)] = ebalance_detail::rfft(row);
        }
        std::vector<std::complex<double>> t_hat(static_cast<std::size_t>(m_count),
                                                 std::complex<double>(0.0, 0.0));
        for (int cycle = 0; cycle < cycles; ++cycle) {
            for (int m = 0; m < 12; ++m) {
                for (int k = 0; k < m_count; ++k) {
                    const std::size_t kk = static_cast<std::size_t>(k);
                    t_hat[kk] = (c_over_dt * t_hat[kk] +
                                 df_hat[static_cast<std::size_t>(m)][kk]) /
                                denom[kk];
                }
                if (cycle == cycles - 1) {
                    const std::vector<double> back =
                        ebalance_detail::irfft(t_hat, b);
                    for (int k = 0; k < b; ++k) {
                        t_anom_belt[static_cast<std::size_t>(m) * ub +
                                    static_cast<std::size_t>(k)] =
                            back[static_cast<std::size_t>(k)];
                    }
                }
            }
        }
    } else {
        const std::vector<double> lap =
            ebalance_detail::pseudoSpectralLaplacian(b, k2);
        std::vector<double> mat(ub * ub, 0.0);
        for (int i = 0; i < b; ++i) {
            const std::size_t ui = static_cast<std::size_t>(i);
            for (int j = 0; j < b; ++j) {
                const std::size_t uj = static_cast<std::size_t>(j);
                const double diag = (i == j) ? (c_belt[ui] / dt_s + transport_b_w_m2_k) : 0.0;
                mat[ui * ub + uj] = diag - d_h * lap[ui * ub + uj];
            }
        }
        std::vector<double> t_prev(ub, 0.0);
        for (int cycle = 0; cycle < cycles; ++cycle) {
            for (int m = 0; m < 12; ++m) {
                std::vector<double> rhs(ub, 0.0);
                for (int k = 0; k < b; ++k) {
                    const std::size_t kk = static_cast<std::size_t>(k);
                    rhs[kk] = (c_belt[kk] / dt_s) * t_prev[kk] +
                              d_f_belt[static_cast<std::size_t>(m) * ub + kk];
                }
                t_prev = ebalance_detail::solveLinear(mat, rhs, b);
                if (cycle == cycles - 1) {
                    for (int k = 0; k < b; ++k) {
                        t_anom_belt[static_cast<std::size_t>(m) * ub +
                                    static_cast<std::size_t>(k)] =
                            t_prev[static_cast<std::size_t>(k)];
                    }
                }
            }
        }
    }

    for (int m = 0; m < 12; ++m) {
        for (int i = 0; i < n; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            const std::size_t im = static_cast<std::size_t>(m) * un + ii;
            const double anom =
                t_anom_belt[static_cast<std::size_t>(m) * ub +
                            static_cast<std::size_t>(idx[ii])];
            double t_month = t_ann[ii] + anom;
            t_month = clampValue(t_month, -kSeasonalTMonthAbsLimitC,
                                 kSeasonalTMonthAbsLimitC);
            out.t_month[im] = t_month;
            out.t_anomaly_month[im] = t_month - t_ann[ii];
        }
    }
    for (int i = 0; i < n; ++i) {
        const std::size_t ii = static_cast<std::size_t>(i);
        double lo = out.t_month[ii];
        double hi = out.t_month[ii];
        for (int m = 1; m < 12; ++m) {
            const double value = out.t_month[static_cast<std::size_t>(m) * un + ii];
            if (value < lo) lo = value;
            if (value > hi) hi = value;
        }
        out.a_season[ii] = 0.5 * (hi - lo);
    }
    return out;
}

inline SeasonalEnergyBalanceResult seasonalEnergyBalanceMesh(
    const CellGraph& mesh,
    const ScalarOrField& t_annual,
    const std::vector<double>& flux_month,
    const ScalarOrField& alpha_month,
    const ScalarOrMask& is_water,
    double c_ocean,
    double c_land,
    double transport_b_w_m2_k,
    std::optional<double> transport_d_w_m2_k = std::nullopt,
    double month_days = 365.25 / 12.0,
    int cycles = 2,
    int belts = kDefaultBelts) {
    const int n = mesh.nCells();
    if (n <= 0) throw std::invalid_argument("mesh: cell list is empty");
    if (static_cast<int>(mesh.center_lat_deg.size()) != n) {
        throw std::invalid_argument("mesh: center_lat_deg array length mismatch");
    }
    ebalance_detail::validateLat(mesh.center_lat_deg);
    const std::size_t un = static_cast<std::size_t>(n);
    if (t_annual.is_scalar) {
        throw std::invalid_argument("t_annual: expected shape (N,)");
    }
    if (t_annual.values.size() != un) {
        throw std::invalid_argument("t_annual: expected shape (N,)");
    }
    ebalance_detail::requireFiniteVector(t_annual.values, "t_annual");
    if (flux_month.size() != 12u * un) {
        throw std::invalid_argument("flux_month: expected shape (12, N)");
    }
    std::vector<double> areas_vec;
    double radius = kEbmEarthRadiusM;
    if (transport_d_w_m2_k.has_value()) {
        if (static_cast<int>(mesh.area_m2.size()) != n) {
            throw std::invalid_argument("mesh: area array length mismatch");
        }
        for (int i = 0; i < n; ++i) {
            const double area = mesh.area_m2[static_cast<std::size_t>(i)];
            if (!std::isfinite(area) || area <= 0.0) {
                throw std::invalid_argument("mesh.cells[i].area_m2 must be finite > 0");
            }
        }
        areas_vec = mesh.area_m2;
        ebalance_detail::requireFinite(mesh.radius_m, "mesh.radius_m");
        radius = mesh.radius_m;
    }
    return seasonalEnergyBalanceCells(
        t_annual, flux_month, alpha_month, is_water, mesh.center_lat_deg,
        c_ocean, c_land, transport_b_w_m2_k, transport_d_w_m2_k, month_days,
        cycles, belts, areas_vec.empty() ? nullptr : &areas_vec, radius);
}

} // namespace riftfall::sgm::climate


