#pragma once

// Climate/orbit - orbital configuration and astronomy (PORT of
// tools/planet-gen/planetgen/orbit.py, model spec 55.1).
//
// OrbitConfig is a planet-parameter-independent orbit description: eccentricity
// e, obliquity eps, perihelion longitude varpi, period P and solar constant S0.
// It solves Kepler's equation (Newton) and provides time-weighted monthly mean
// top-of-atmosphere flux by latitude.
//
// Math (from the Python reference):
//   M   = 2*pi*t/P                         mean anomaly (uniform in time)
//   M   = E - e*sin E                      Kepler's equation (Newton)
//   nu  = 2*atan2(sqrt(1+e)*sin(E/2), sqrt(1-e)*cos(E/2))
//   lam_s = nu + varpi                     solar longitude from vernal equinox
//   r/a = (1 - e^2) / (1 + e*cos nu)      S(t) = S0 / (r/a)^2
//   delta = asin(sin eps * sin lam_s)
//   H0  = acos(clamp(-tan phi * tan delta, -1, 1))
//   Sbar = (S/pi)*(H0*sin phi*sin delta + cos phi*cos delta*sin H0)
//
// Month m is the equal-time interval [m*P/12, (m+1)*P/12]; the monthly mean is
// the average over `samples_per_month` mid-interval points. For e=0, eps=0 the
// daily mean equals S0*cos(phi)/pi and the global annual mean is S0/4; the
// e>0 global annual mean is S0/(4*sqrt(1-e^2)) (time-average of (1-e*cosE)^-2).
//
// [G] Decisions / gaps:
// - C++ std-only port, header-only inline, no Python/numpy dependency.
// - monthlyMeanFlux returns month-major flat 12*N (index m*N + i), matching the
//   climate/* vector-first layout (insolation.hpp). Python returns (12, N).
// - dailyMean uses the same NaN guard as insolation::detail::dailyMeanRad
//   (tan(phi)*tan(delta) -> NaN at pole with delta==0 => H0=pi/2). Defensive on
//   this build; does not change finite results.
// - Validation errors throw std::invalid_argument (Python: ValueError).
// - samplesPerMonth validated as integer >= 1 (Python rejects bool/non-int).
// - Deterministic: pure functions, no RNG, no global state; month/sample/cell
//   iteration follows fixed index order.

#include "riftfall/sgm/climate/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace riftfall::sgm::climate {

namespace orbit {

inline constexpr int MONTH_COUNT = 12;               // calendar months
inline constexpr double SOLAR_CONSTANT_WM2 = 1361.0; // W/m^2 at 1 AU [A]
inline constexpr double KEPLER_TOL = 1e-12;          // Kepler eq residual, rad
inline constexpr int KEPLER_MAX_ITER = 60;            // Newton iterations

namespace detail {

inline double finiteOrThrow(const std::string& name, double value) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument("OrbitConfig." + name +
                                    ": expected finite number");
    }
    return value;
}

inline int samplesOrThrow(int samplesPerMonth) {
    if (samplesPerMonth < 1) {
        throw std::invalid_argument(
            "samples_per_month: expected integer >= 1");
    }
    return samplesPerMonth;
}

// Scalar daily mean from already-radian lat/delta and modulated flux.
// (Same formula as insolation::detail::dailyMeanRad; duplicated to keep
// orbit.hpp independent of insolation.hpp.)
inline double dailyMeanRad(double latRad, double deltaRad, double flux) {
    double cosH0 = -std::tan(latRad) * std::tan(deltaRad);
    if (std::isnan(cosH0)) cosH0 = 0.0; // pole delta=0: inf*0 -> NaN guard
    cosH0 = clampValue(cosH0, -1.0, 1.0);
    const double h0 = std::acos(cosH0);
    return (flux / kPi) *
           (h0 * std::sin(latRad) * std::sin(deltaRad) +
            std::cos(latRad) * std::cos(deltaRad) * std::sin(h0));
}

} // namespace detail

// Solve Kepler's equation M = E - e*sin(E) by Newton's method.
// M in radians; 0 <= e < 1; returns E in radians or throws on non-convergence.
inline double solveEccentricAnomaly(double meanAnomalyRad, double eccentricity) {
    const double mIn = detail::finiteOrThrow("mean_anomaly_rad(orbit)", meanAnomalyRad);
    const double e = detail::finiteOrThrow("eccentricity(orbit)", eccentricity);
    if (!(e >= 0.0 && e < 1.0)) {
        throw std::invalid_argument(
            "Kepler equation eccentricity: expected 0 <= e < 1");
    }
    double m = std::fmod(mIn, 2.0 * kPi);
    if (m < 0.0) m += 2.0 * kPi;
    double ecc = (e >= 0.8) ? kPi : m;
    for (int i = 0; i < KEPLER_MAX_ITER; ++i) {
        const double residual = ecc - e * std::sin(ecc) - m;
        if (std::abs(residual) <= KEPLER_TOL) {
            return ecc;
        }
        ecc -= residual / (1.0 - e * std::cos(ecc));
    }
    throw std::invalid_argument(
        "Kepler equation did not converge within max iterations");
}
inline double solve_eccentric_anomaly(double meanAnomalyRad, double eccentricity) {
    return solveEccentricAnomaly(meanAnomalyRad, eccentricity);
}

} // namespace orbit

struct OrbitParams {
    double rotationAxisTiltDeg = 0.0;
    double orbitEccentricity = 0.0;
    double orbitPerihelionLongitudeDeg = 0.0;
    double orbitPeriodDays = 365.25;
    double starLuminosityLsun = 1.0;
    double starDistanceAu = 1.0;
    double s0Scale = 1.0;
};

struct OrbitConfig {
    double eccentricity = 0.0;
    double obliquityDeg = 0.0;
    double perihelionLongitudeDeg = 0.0;
    double periodDays = 365.25;
    double solarConstantWm2 = orbit::SOLAR_CONSTANT_WM2;

    OrbitConfig() = default;

    OrbitConfig(double eccentricityIn, double obliquityDegIn,
                double perihelionLongitudeDegIn, double periodDaysIn,
                double solarConstantWm2In) {
        eccentricity = orbit::detail::finiteOrThrow("eccentricity", eccentricityIn);
        obliquityDeg = orbit::detail::finiteOrThrow("obliquity_deg", obliquityDegIn);
        perihelionLongitudeDeg = orbit::detail::finiteOrThrow(
            "perihelion_longitude_deg", perihelionLongitudeDegIn);
        periodDays = orbit::detail::finiteOrThrow("period_days", periodDaysIn);
        solarConstantWm2 = orbit::detail::finiteOrThrow(
            "solar_constant_wm2", solarConstantWm2In);
        if (!(eccentricity >= 0.0 && eccentricity < 0.95)) {
            throw std::invalid_argument(
                "OrbitConfig.eccentricity: expected 0 <= e < 0.95");
        }
        if (!(obliquityDeg >= 0.0 && obliquityDeg <= 90.0)) {
            throw std::invalid_argument(
                "OrbitConfig.obliquity_deg: expected 0 <= eps <= 90");
        }
        if (!(perihelionLongitudeDeg >= 0.0 && perihelionLongitudeDeg < 360.0)) {
            throw std::invalid_argument(
                "OrbitConfig.perihelion_longitude_deg: expected [0, 360)");
        }
        if (!(periodDays > 0.0)) {
            throw std::invalid_argument(
                "OrbitConfig.period_days: expected > 0");
        }
        if (!(solarConstantWm2 > 0.0)) {
            throw std::invalid_argument(
                "OrbitConfig.solar_constant_wm2: expected > 0");
        }
    }

    static OrbitConfig fromParams(const OrbitParams& params) {
        const double solarConstant =
            orbit::SOLAR_CONSTANT_WM2 *
            static_cast<double>(params.starLuminosityLsun) /
            (static_cast<double>(params.starDistanceAu) *
             static_cast<double>(params.starDistanceAu)) *
            static_cast<double>(params.s0Scale);
        return OrbitConfig(static_cast<double>(params.orbitEccentricity),
                           static_cast<double>(params.rotationAxisTiltDeg),
                           static_cast<double>(params.orbitPerihelionLongitudeDeg),
                           static_cast<double>(params.orbitPeriodDays),
                           solarConstant);
    }
    static OrbitConfig from_params(const OrbitParams& params) { return fromParams(params); }

    // --- calendar ---------------------------------------------------------

    std::vector<double> monthBoundariesDays() const {
        std::vector<double> out;
        out.reserve(orbit::MONTH_COUNT + 1);
        for (int m = 0; m <= orbit::MONTH_COUNT; ++m) {
            out.push_back(periodDays * static_cast<double>(m) /
                          static_cast<double>(orbit::MONTH_COUNT));
        }
        return out;
    }
    std::vector<double> month_boundaries_days() const { return monthBoundariesDays(); }

    std::vector<double> monthWeights() const {
        return std::vector<double>(orbit::MONTH_COUNT,
                                   1.0 / static_cast<double>(orbit::MONTH_COUNT));
    }
    std::vector<double> month_weights() const { return monthWeights(); }

    double meanAnomalyDeg(double tDays) const {
        const double t = orbit::detail::finiteOrThrow("t_days", tDays);
        const double deg = 360.0 * (t / periodDays);
        // wrap to [0, 360)
        double w = std::fmod(deg, 360.0);
        if (w < 0.0) w += 360.0;
        // fmod can return 360-eps in some cases? normalize
        if (w >= 360.0) w -= 360.0;
        return w;
    }
    double mean_anomaly_deg(double tDays) const { return meanAnomalyDeg(tDays); }

    // --- Kepler / geometry ------------------------------------------------

    static double solveEccentricAnomalyStatic(double meanAnomalyRad, double eccentricity) {
        return orbit::solveEccentricAnomaly(meanAnomalyRad, eccentricity);
    }
    static double solve_eccentric_anomaly(double meanAnomalyRad, double eccentricity) {
        return orbit::solveEccentricAnomaly(meanAnomalyRad, eccentricity);
    }

    double trueAnomalyDegFromMean(double meanAnomalyDegValue) const {
        const double mDeg = orbit::detail::finiteOrThrow("mean_anomaly_deg", meanAnomalyDegValue);
        const double e = eccentricity;
        const double eccA = orbit::solveEccentricAnomaly(mDeg * kDegToRad, e);
        const double nu = 2.0 * std::atan2(
            std::sqrt(1.0 + e) * std::sin(eccA / 2.0),
            std::sqrt(1.0 - e) * std::cos(eccA / 2.0));
        double deg = std::fmod(nu * kRadToDeg, 360.0);
        if (deg < 0.0) deg += 360.0;
        if (deg >= 360.0) deg -= 360.0;
        return deg;
    }
    double true_anomaly_deg_from_mean(double meanAnomalyDegValue) const {
        return trueAnomalyDegFromMean(meanAnomalyDegValue);
    }

    double solarLongitudeDeg(double meanAnomalyDegValue) const {
        double deg = trueAnomalyDegFromMean(meanAnomalyDegValue) + perihelionLongitudeDeg;
        deg = std::fmod(deg, 360.0);
        if (deg < 0.0) deg += 360.0;
        if (deg >= 360.0) deg -= 360.0;
        return deg;
    }
    double solar_longitude_deg(double meanAnomalyDegValue) const {
        return solarLongitudeDeg(meanAnomalyDegValue);
    }

    // --- distance, flux, declination -------------------------------------

    double rOverA(double trueAnomalyRad) const {
        const double nu = orbit::detail::finiteOrThrow("true_anomaly_rad", trueAnomalyRad);
        const double e = eccentricity;
        return (1.0 - e * e) / (1.0 + e * std::cos(nu));
    }
    double r_over_a(double trueAnomalyRad) const { return rOverA(trueAnomalyRad); }

    double fluxAtSolarLongitude(double solarLongitudeDegValue) const {
        const double lam = orbit::detail::finiteOrThrow(
            "solar_longitude_deg", solarLongitudeDegValue);
        const double ratio = rOverA((lam - perihelionLongitudeDeg) * kDegToRad);
        return solarConstantWm2 / (ratio * ratio);
    }
    double flux_at_solar_longitude(double solarLongitudeDegValue) const {
        return fluxAtSolarLongitude(solarLongitudeDegValue);
    }

    double declinationDeg(double solarLongitudeDegValue) const {
        const double lam = orbit::detail::finiteOrThrow(
            "solar_longitude_deg", solarLongitudeDegValue);
        const double sinDelta = std::sin(obliquityDeg * kDegToRad) *
                                std::sin(lam * kDegToRad);
        return std::asin(clampValue(sinDelta, -1.0, 1.0)) * kRadToDeg;
    }
    double declination_deg(double solarLongitudeDegValue) const {
        return declinationDeg(solarLongitudeDegValue);
    }

    // --- daily / monthly / annual means ----------------------------------

    double dailyMeanFlux(double latDeg, double solarLongitudeDegValue) const {
        const double latDegFinite = orbit::detail::finiteOrThrow("lat_deg", latDeg);
        if (!(latDegFinite >= -90.0 && latDegFinite <= 90.0)) {
            throw std::invalid_argument(
                "lat_deg: expected latitude in [-90, 90]");
        }
        const double delta = declinationDeg(solarLongitudeDegValue) * kDegToRad;
        const double flux = fluxAtSolarLongitude(solarLongitudeDegValue);
        return orbit::detail::dailyMeanRad(latDegFinite * kDegToRad, delta, flux);
    }
    double daily_mean_flux(double latDeg, double solarLongitudeDegValue) const {
        return dailyMeanFlux(latDeg, solarLongitudeDegValue);
    }

    // Monthly mean flux by latitude. Returns 12*N flat, month-major
    // (out[m*N + i]), matching climate/* layout.
    std::vector<double> monthlyMeanFlux(const std::vector<double>& latDeg,
                                        int samplesPerMonth = 8) const {
        const int n = static_cast<int>(latDeg.size());
        if (n <= 0) {
            throw std::invalid_argument(
                "lat_deg: expected non-empty 1D array (N,)");
        }
        double latMin = latDeg[0];
        double latMax = latDeg[0];
        for (int i = 0; i < n; ++i) {
            const double la = latDeg[static_cast<std::size_t>(i)];
            if (!std::isfinite(la)) {
                throw std::invalid_argument("lat_deg: contains NaN/inf");
            }
            latMin = std::min(latMin, la);
            latMax = std::max(latMax, la);
        }
        if (latMin < -90.0 || latMax > 90.0) {
            throw std::invalid_argument("lat_deg: latitudes outside [-90, 90]");
        }
        const int samples = orbit::detail::samplesOrThrow(samplesPerMonth);
        std::vector<double> latRad(static_cast<std::size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) {
            latRad[static_cast<std::size_t>(i)] =
                latDeg[static_cast<std::size_t>(i)] * kDegToRad;
        }
        std::vector<double> out(
            static_cast<std::size_t>(orbit::MONTH_COUNT) *
                static_cast<std::size_t>(n),
            0.0);
        const double invSamples = 1.0 / static_cast<double>(samples);
        for (int m = 0; m < orbit::MONTH_COUNT; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                double acc = 0.0;
                for (int k = 0; k < samples; ++k) {
                    const double t =
                        (static_cast<double>(m) +
                         (static_cast<double>(k) + 0.5) * invSamples) *
                        periodDays / static_cast<double>(orbit::MONTH_COUNT);
                    const double lam = solarLongitudeDeg(meanAnomalyDeg(t));
                    const double delta = declinationDeg(lam) * kDegToRad;
                    const double flux = fluxAtSolarLongitude(lam);
                    acc += orbit::detail::dailyMeanRad(latRad[si], delta, flux);
                }
                out[static_cast<std::size_t>(m) * static_cast<std::size_t>(n) + si] =
                    acc * invSamples;
            }
        }
        return out;
    }
    std::vector<double> monthly_mean_flux(const std::vector<double>& latDeg,
                                          int samplesPerMonth = 8) const {
        return monthlyMeanFlux(latDeg, samplesPerMonth);
    }

    std::vector<double> annualMeanFlux(const std::vector<double>& latDeg,
                                       int samplesPerMonth = 8) const {
        const int n = static_cast<int>(latDeg.size());
        const std::vector<double> monthly = monthlyMeanFlux(latDeg, samplesPerMonth);
        std::vector<double> annual(static_cast<std::size_t>(n), 0.0);
        for (int m = 0; m < orbit::MONTH_COUNT; ++m) {
            for (int i = 0; i < n; ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                annual[si] += monthly[static_cast<std::size_t>(m) *
                                          static_cast<std::size_t>(n) +
                                      si];
            }
        }
        const double invM = 1.0 / static_cast<double>(orbit::MONTH_COUNT);
        for (int i = 0; i < n; ++i) {
            annual[static_cast<std::size_t>(i)] *= invM;
        }
        return annual;
    }
    std::vector<double> annual_mean_flux(const std::vector<double>& latDeg,
                                         int samplesPerMonth = 8) const {
        return annualMeanFlux(latDeg, samplesPerMonth);
    }
};

} // namespace riftfall::sgm::climate
