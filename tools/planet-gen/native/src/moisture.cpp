#include "planetgen_kernels.h"

#include <cmath>
#include <cstdint>
#include <vector>

/*
 * CPU scalar reference: moisture step range, fixed-order row-major.
 *
 * Semantics match planetgen.climate.moisture.moisture_budget step loop:
 * - bilinear semi-lagrangian advection with periodic wrap (both axes)
 * - shadow (land/ocean) blending
 * - clip + mass rebalance (fixed-order reductions j outer, i inner)
 * - condensation (P_ls, P_conv threshold + convergence term), evaporation, orographic P
 * - w update and accumulator update
 *
 * The kernel performs steps [step_from, step_to) (0-based step indices into the
 * total run). Caller initializes w and accumulators before the first range:
 *   w = 0.5 * w_sat
 *   p_ls/p_conv/p_oro/evap = 0
 * Final post-processing (global evap rebalance, to-year scaling, rh/cloudiness,
 * final clip) stays in Python.
 */

namespace {

constexpr double MAGNUS_A_PA = 611.2;
constexpr double MAGNUS_B = 17.625;
constexpr double MAGNUS_C_DEG = 243.04;
constexpr double EPS_RATIO = 0.622;
constexpr double COLUMN_FRACTION = 0.35;
constexpr double RHO_AIR = 1.2;
constexpr double TAU_CLOUD_S = 6.0e3;
constexpr double TAU_CONV_S = 6.0 * 3600.0;
constexpr double W_CRIT_FRACTION = 0.8;
constexpr double EVAP_TIMESCALE_S = 12.0 * 3600.0;
constexpr double ORO_COLUMN_M = 1.0 / 100.0;
constexpr double SHADOW_LAND_M = 300.0e3;
constexpr double SHADOW_OCEAN_M = 1500.0e3;
constexpr double W_SAT_SCALE = COLUMN_FRACTION * EPS_RATIO;
constexpr double MASS_TINY = 1.0e-12;
constexpr double PI = 3.14159265358979323846;

inline int32_t wrap_index(int32_t v, int32_t n) {
    /* periodic wrap for v in [-n, 2*n) is enough, but handle generally */
    int32_t r = v % n;
    if (r < 0) r += n;
    return r;
}

inline double deg_to_rad(double d) {
    return d * (PI / 180.0);
}

struct BilinearSampler {
    /* per-cell indices and weights for source (j-dj, i-di) */
    std::vector<int32_t> j0m;
    std::vector<int32_t> j1m;
    std::vector<int32_t> i0m;
    std::vector<int32_t> i1m;
    std::vector<double> w00;
    std::vector<double> w10;
    std::vector<double> w01;
    std::vector<double> w11;
};

static void build_bilinear_sampler(
        int32_t ny,
        int32_t nx,
        const std::vector<double>& dj,
        const std::vector<double>& di,
        BilinearSampler& s) {
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    s.j0m.resize(n);
    s.j1m.resize(n);
    s.i0m.resize(n);
    s.i1m.resize(n);
    s.w00.resize(n);
    s.w10.resize(n);
    s.w01.resize(n);
    s.w11.resize(n);

    for (int32_t j = 0; j < ny; ++j) {
        for (int32_t i = 0; i < nx; ++i) {
            const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            const double sj = static_cast<double>(j) - dj[idx];
            const double si = static_cast<double>(i) - di[idx];
            const double fj0 = std::floor(sj);
            const double fi0 = std::floor(si);
            const double aj = sj - fj0;
            const double ai = si - fi0;
            const int32_t j0 = static_cast<int32_t>(fj0);
            const int32_t i0 = static_cast<int32_t>(fi0);
            s.j0m[idx] = wrap_index(j0, ny);
            s.j1m[idx] = wrap_index(j0 + 1, ny);
            s.i0m[idx] = wrap_index(i0, nx);
            s.i1m[idx] = wrap_index(i0 + 1, nx);
            s.w00[idx] = (1.0 - aj) * (1.0 - ai);
            s.w10[idx] = aj * (1.0 - ai);
            s.w01[idx] = (1.0 - aj) * ai;
            s.w11[idx] = aj * ai;
        }
    }
}

static void sample_bilinear(
        const std::vector<double>& field,
        int32_t nx,
        const BilinearSampler& s,
        std::vector<double>& out) {
    const size_t n = field.size();
    out.resize(n);
    for (size_t idx = 0; idx < n; ++idx) {
        const double f00 = field[static_cast<size_t>(s.j0m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[idx])];
        const double f10 = field[static_cast<size_t>(s.j1m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[idx])];
        const double f01 = field[static_cast<size_t>(s.j0m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[idx])];
        const double f11 = field[static_cast<size_t>(s.j1m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[idx])];
        out[idx] = s.w00[idx] * f00 + s.w10[idx] * f10 + s.w01[idx] * f01 + s.w11[idx] * f11;
    }
}

/*
 * Derivatives matching planetgen.climate.wind.derivatives:
 * df_dx = (roll(f,-1,axis=1) - roll(f,1,axis=1)) / (2*dx)
 * df_dy = -((roll(f,-1,axis=0) - roll(f,1,axis=0)) / (2*dy))
 * Periodic wrap on both axes (np.roll semantics).
 */
static void derivatives(
        const std::vector<double>& f,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        std::vector<double>& df_dx,
        std::vector<double>& df_dy) {
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    df_dx.assign(n, 0.0);
    df_dy.assign(n, 0.0);
    for (int32_t j = 0; j < ny; ++j) {
        const int32_t jp = wrap_index(j + 1, ny);
        const int32_t jm = wrap_index(j - 1, ny);
        for (int32_t i = 0; i < nx; ++i) {
            const int32_t ip = wrap_index(i + 1, nx);
            const int32_t im = wrap_index(i - 1, nx);
            const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            const size_t idx_ip = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(ip);
            const size_t idx_im = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(im);
            const size_t idx_jp = static_cast<size_t>(jp) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            const size_t idx_jm = static_cast<size_t>(jm) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            df_dx[idx] = (f[idx_ip] - f[idx_im]) / (2.0 * dx_m);
            df_dy[idx] = -((f[idx_jp] - f[idx_jm]) / (2.0 * dy_m));
        }
    }
}

static void divergence(
        const std::vector<double>& u,
        const std::vector<double>& v,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        std::vector<double>& out) {
    std::vector<double> du_dx;
    std::vector<double> du_dy_unused;
    std::vector<double> dv_dx_unused;
    std::vector<double> dv_dy;
    derivatives(u, ny, nx, dx_m, dy_m, du_dx, du_dy_unused);
    derivatives(v, ny, nx, dx_m, dy_m, dv_dx_unused, dv_dy);
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    out.assign(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        out[k] = du_dx[k] + dv_dy[k];
    }
}

static bool is_finite_double(double x) {
    return std::isfinite(x) != 0;
}

} // namespace

extern "C" PG_API int32_t pg_moisture_step_range(
        double* w,
        const double* u,
        const double* v,
        const double* t_sfc,
        const double* height_m,
        const uint8_t* is_water,
        const double* lat_deg,
        int32_t ny,
        int32_t nx,
        double dt_seconds,
        double pressure_pa,
        double gravity,
        double radius_m,
        double w_max_mm,
        double convergence_k,
        int32_t step_from,
        int32_t step_to,
        double* p_ls,
        double* p_conv,
        double* p_oro,
        double* evap) {
    if (ny < 2 || nx < 2) return PG_ERR_BAD_ARGUMENT;
    if (step_from < 0 || step_to < step_from) return PG_ERR_BAD_ARGUMENT;
    if (dt_seconds <= 0.0 || pressure_pa <= 0.0 || gravity <= 0.0 || radius_m <= 0.0) return PG_ERR_BAD_ARGUMENT;
    if (w_max_mm <= 0.0 || convergence_k < 0.0) return PG_ERR_BAD_ARGUMENT;
    if (!w || !u || !v || !t_sfc || !height_m || !is_water || !lat_deg || !p_ls || !p_conv || !p_oro || !evap) {
        return PG_ERR_BAD_ARGUMENT;
    }

    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    const double dx_m = 2.0 * PI * radius_m / static_cast<double>(nx);
    const double dy_m = PI * radius_m / static_cast<double>(ny);
    if (!(dx_m > 0.0) || !(dy_m > 0.0)) return PG_ERR_BAD_ARGUMENT;

    /* Validate inputs are finite. */
    for (int32_t j = 0; j < ny; ++j) {
        if (!is_finite_double(lat_deg[j])) return PG_ERR_BAD_ARGUMENT;
    }
    for (size_t k = 0; k < n; ++k) {
        if (!is_finite_double(w[k]) || !is_finite_double(u[k]) || !is_finite_double(v[k]) ||
            !is_finite_double(t_sfc[k]) || !is_finite_double(height_m[k]) ||
            !is_finite_double(p_ls[k]) || !is_finite_double(p_conv[k]) ||
            !is_finite_double(p_oro[k]) || !is_finite_double(evap[k])) {
            return PG_ERR_BAD_ARGUMENT;
        }
    }

    /* Precompute area(j) (cos(lat)), e_s, q_sat, w_sat, oro_rate, shadow, sampler. */
    std::vector<double> area(n, 0.0);
    std::vector<double> w_sat(n, 0.0);
    std::vector<double> q_sat(n, 0.0);
    std::vector<double> oro_rate(n, 0.0);
    std::vector<double> land_f(n, 0.0);
    std::vector<double> ocean_f(n, 0.0);
    std::vector<double> dj(n, 0.0);
    std::vector<double> di(n, 0.0);

    for (int32_t j = 0; j < ny; ++j) {
        const double a = std::cos(deg_to_rad(lat_deg[j]));
        for (int32_t i = 0; i < nx; ++i) {
            const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            area[idx] = a;
        }
    }

    for (size_t k = 0; k < n; ++k) {
        const double t = t_sfc[k];
        const double e_s = MAGNUS_A_PA * std::exp(MAGNUS_B * t / (MAGNUS_C_DEG + t));
        const double denom = pressure_pa - 0.378 * e_s;
        if (!(denom > 0.0) || !is_finite_double(e_s) || !is_finite_double(denom)) {
            return PG_ERR_BAD_ARGUMENT;
        }
        const double qs = EPS_RATIO * e_s / denom;
        q_sat[k] = qs;
        w_sat[k] = W_SAT_SCALE * e_s / gravity;

        const double speed = std::hypot(u[k], v[k]);
        land_f[k] = std::exp(-speed * dt_seconds / SHADOW_LAND_M);
        ocean_f[k] = std::exp(-speed * dt_seconds / SHADOW_OCEAN_M);

        dj[k] = -v[k] * dt_seconds / dy_m;
        di[k] = u[k] * dt_seconds / dx_m;
    }

    /* Orographic rate: P_oro = (RHO_AIR*q_sat/ORO_COLUMN_M_inv?) = RHO_AIR*q_sat*ORO_COLUMN_M*max(0,u*dh_dx+v*dh_dy) */
    /* Compute derivatives of height_m. */
    {
        std::vector<double> h(height_m, height_m + n);
        std::vector<double> dh_dx;
        std::vector<double> dh_dy;
        derivatives(h, ny, nx, dx_m, dy_m, dh_dx, dh_dy);
        for (size_t k = 0; k < n; ++k) {
            const double up_slope = u[k] * dh_dx[k] + v[k] * dh_dy[k];
            const double up = up_slope > 0.0 ? up_slope : 0.0;
            oro_rate[k] = RHO_AIR * q_sat[k] * ORO_COLUMN_M * up;
        }
    }

    BilinearSampler sampler;
    build_bilinear_sampler(ny, nx, dj, di, sampler);

    std::vector<double> w_cur(w, w + n);
    std::vector<double> w_dep;
    std::vector<double> w_adv(n, 0.0);
    std::vector<double> flux_u(n, 0.0);
    std::vector<double> flux_v(n, 0.0);
    std::vector<double> div_out;

    for (int32_t step = step_from; step < step_to; ++step) {
        (void)step;
        /* 1) Semi-lagrangian advection sample. */
        sample_bilinear(w_cur, nx, sampler, w_dep);

        /* 2) Shadow (land/ocean) + clip. */
        for (size_t k = 0; k < n; ++k) {
            double wa;
            if (is_water[k]) {
                wa = w_sat[k] + (w_dep[k] - w_sat[k]) * ocean_f[k];
            } else {
                wa = w_dep[k] * land_f[k];
            }
            if (wa < 0.0) wa = 0.0;
            if (wa > w_max_mm) wa = w_max_mm;
            w_adv[k] = wa;
        }

        /* 3) Mass rebalance (fixed-order row-major reductions). */
        double mass_in = 0.0;
        double mass_out = 0.0;
        for (int32_t j = 0; j < ny; ++j) {
            for (int32_t i = 0; i < nx; ++i) {
                const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
                mass_in += w_cur[idx] * area[idx];
                mass_out += w_adv[idx] * area[idx];
            }
        }
        if (mass_out > MASS_TINY) {
            const double scale = mass_in / mass_out;
            for (size_t k = 0; k < n; ++k) {
                w_adv[k] = w_adv[k] * scale;
            }
        }

        /* 4) Rates from w_cur (explicit). */
        for (size_t k = 0; k < n; ++k) {
            flux_u[k] = w_cur[k] * u[k];
            flux_v[k] = w_cur[k] * v[k];
        }
        divergence(flux_u, flux_v, ny, nx, dx_m, dy_m, div_out);

        for (int32_t j = 0; j < ny; ++j) {
            for (int32_t i = 0; i < nx; ++i) {
                const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
                const double wc = w_cur[idx];
                const double ws = w_sat[idx];
                const double p_ls_step = (wc > ws) ? ((wc - ws) / TAU_CLOUD_S) : 0.0;
                const double w_crit = W_CRIT_FRACTION * ws;
                const double p_conv_th = (wc > w_crit) ? ((wc - w_crit) / TAU_CONV_S) : 0.0;
                const double conv = (-div_out[idx] > 0.0) ? (-div_out[idx]) : 0.0;
                const double p_conv_step = p_conv_th + convergence_k * conv;
                double e_rate = 0.0;
                if (is_water[idx]) {
                    const double deficit = ws - wc;
                    e_rate = (deficit > 0.0) ? (deficit / EVAP_TIMESCALE_S) : 0.0;
                }
                const double oro = oro_rate[idx];

                /* 5) Update w. */
                w_cur[idx] = w_adv[idx] + dt_seconds * (e_rate - p_ls_step - p_conv_step - oro);

                /* 6) Accumulate totals (dt * rates). */
                p_ls[idx] += dt_seconds * p_ls_step;
                p_conv[idx] += dt_seconds * p_conv_step;
                p_oro[idx] += dt_seconds * oro;
                evap[idx] += dt_seconds * e_rate;
            }
        }
    }

    /* Write back w. */
    for (size_t k = 0; k < n; ++k) {
        w[k] = w_cur[k];
    }

    return PG_OK;
}
