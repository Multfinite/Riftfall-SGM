#include "planetgen_kernels.h"

#include <cmath>
#include <cstdint>
#include <vector>

#if defined(_OPENMP)
#include <omp.h>
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#endif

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
 *
 * D4 perf notes:
 * - per-step allocations removed (reused buffers for sample/divergence/derivatives)
 * - divergence computes only du_dx + dv_dy (no unused derivative buffers)
 * - OpenMP parallel for on independent element loops (bit-identical where order kept)
 * - mass rebalance reduction kept serial for bit-identical result
 * - optional AVX2 rate/update loop via runtime CPUID dispatch (separate TU, /arch:AVX2)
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
    int32_t r = v % n;
    if (r < 0) r += n;
    return r;
}

inline double deg_to_rad(double d) {
    return d * (PI / 180.0);
}

struct BilinearSampler {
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

#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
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
    if (out.size() != n) out.resize(n);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (int32_t idx = 0; idx < static_cast<int32_t>(n); ++idx) {
        const size_t uidx = static_cast<size_t>(idx);
        const double f00 = field[static_cast<size_t>(s.j0m[uidx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[uidx])];
        const double f10 = field[static_cast<size_t>(s.j1m[uidx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[uidx])];
        const double f01 = field[static_cast<size_t>(s.j0m[uidx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[uidx])];
        const double f11 = field[static_cast<size_t>(s.j1m[uidx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[uidx])];
        out[uidx] = s.w00[uidx] * f00 + s.w10[uidx] * f10 + s.w01[uidx] * f01 + s.w11[uidx] * f11;
    }
}

static void derivatives_into(
        const std::vector<double>& f,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        std::vector<double>& df_dx,
        std::vector<double>& df_dy) {
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    if (df_dx.size() != n) df_dx.assign(n, 0.0);
    if (df_dy.size() != n) df_dy.assign(n, 0.0);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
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

static void divergence_into(
        const std::vector<double>& u,
        const std::vector<double>& v,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        std::vector<double>& du_dx,
        std::vector<double>& dv_dy,
        std::vector<double>& out) {
    /* Compute only du_dx and dv_dy (no unused cross-derivatives / allocations). */
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    if (du_dx.size() != n) du_dx.assign(n, 0.0);
    if (dv_dy.size() != n) dv_dy.assign(n, 0.0);
    if (out.size() != n) out.assign(n, 0.0);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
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
            du_dx[idx] = (u[idx_ip] - u[idx_im]) / (2.0 * dx_m);
            dv_dy[idx] = -((v[idx_jp] - v[idx_jm]) / (2.0 * dy_m));
            out[idx] = du_dx[idx] + dv_dy[idx];
        }
    }
}

static bool is_finite_double(double x) {
    return std::isfinite(x) != 0;
}

static bool cpu_has_avx2() {
#if defined(_MSC_VER)
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, 0);
    const int max_leaf = regs[0];
    if (max_leaf < 7) return false;
    __cpuidex(regs, 7, 0);
    const bool avx2 = (regs[1] & (1 << 5)) != 0; /* EBX bit 5 */
    /* also require OSXSAVE+AVX via leaf 1 */
    __cpuid(regs, 1);
    const bool osxsave = (regs[2] & (1 << 27)) != 0;
    const bool avx = (regs[2] & (1 << 28)) != 0;
    if (!(osxsave && avx && avx2)) return false;
    /* check xcr0 has ymm enabled (bits 1,2) */
    unsigned long long xcr0 = _xgetbv(0);
    return (xcr0 & 0x6) == 0x6;
#else
    return false;
#endif
}

} // namespace

/* Implemented in moisture_avx2.cpp (compiled with /arch:AVX2). */
extern "C" void pg_moisture_rate_update_avx2(
        const double* w_cur,
        const double* w_adv,
        const double* w_sat,
        const double* div_out,
        const double* oro_rate,
        const uint8_t* is_water,
        double* w_out,
        double* p_ls,
        double* p_conv,
        double* p_oro,
        double* evap,
        int32_t n,
        double dt_seconds,
        double convergence_k);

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

    /* Precompute invariants (hoisted out of step loop). */
    std::vector<double> area(n, 0.0);
    std::vector<double> w_sat(n, 0.0);
    std::vector<double> q_sat(n, 0.0);
    std::vector<double> oro_rate(n, 0.0);
    std::vector<double> land_f(n, 0.0);
    std::vector<double> ocean_f(n, 0.0);
    std::vector<double> dj(n, 0.0);
    std::vector<double> di(n, 0.0);

#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (int32_t j = 0; j < ny; ++j) {
        const double a = std::cos(deg_to_rad(lat_deg[j]));
        for (int32_t i = 0; i < nx; ++i) {
            const size_t idx = static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i);
            area[idx] = a;
        }
    }

#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
        const size_t k = static_cast<size_t>(kk);
        const double t = t_sfc[k];
        const double e_s = MAGNUS_A_PA * std::exp(MAGNUS_B * t / (MAGNUS_C_DEG + t));
        const double denom = pressure_pa - 0.378 * e_s;
        /* validation done in serial fallback below if needed */
        const double qs = (denom > 0.0 && is_finite_double(e_s)) ? (EPS_RATIO * e_s / denom) : 0.0;
        q_sat[k] = qs;
        w_sat[k] = W_SAT_SCALE * e_s / gravity;

        const double speed = std::hypot(u[k], v[k]);
        land_f[k] = std::exp(-speed * dt_seconds / SHADOW_LAND_M);
        ocean_f[k] = std::exp(-speed * dt_seconds / SHADOW_OCEAN_M);

        dj[k] = -v[k] * dt_seconds / dy_m;
        di[k] = u[k] * dt_seconds / dx_m;
    }
    /* serial validation for e_s/denom (rare bad case) */
    for (size_t k = 0; k < n; ++k) {
        const double t = t_sfc[k];
        const double e_s = MAGNUS_A_PA * std::exp(MAGNUS_B * t / (MAGNUS_C_DEG + t));
        const double denom = pressure_pa - 0.378 * e_s;
        if (!(denom > 0.0) || !is_finite_double(e_s) || !is_finite_double(denom)) {
            return PG_ERR_BAD_ARGUMENT;
        }
    }

    /* Orographic rate (one-time). */
    {
        std::vector<double> h(height_m, height_m + n);
        std::vector<double> dh_dx;
        std::vector<double> dh_dy;
        derivatives_into(h, ny, nx, dx_m, dy_m, dh_dx, dh_dy);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
            const size_t k = static_cast<size_t>(kk);
            const double up_slope = u[k] * dh_dx[k] + v[k] * dh_dy[k];
            const double up = up_slope > 0.0 ? up_slope : 0.0;
            oro_rate[k] = RHO_AIR * q_sat[k] * ORO_COLUMN_M * up;
        }
    }

    BilinearSampler sampler;
    build_bilinear_sampler(ny, nx, dj, di, sampler);

    std::vector<double> w_cur(w, w + n);
    std::vector<double> w_dep(n, 0.0);
    std::vector<double> w_adv(n, 0.0);
    std::vector<double> flux_u(n, 0.0);
    std::vector<double> flux_v(n, 0.0);
    std::vector<double> du_dx(n, 0.0);
    std::vector<double> dv_dy(n, 0.0);
    std::vector<double> div_out(n, 0.0);
    /* Fixed per-row partials for deterministic pairwise/tree reduction (independent of thread count). */
    std::vector<double> row_mass_in(static_cast<size_t>(ny), 0.0);
    std::vector<double> row_mass_out(static_cast<size_t>(ny), 0.0);

    const bool use_avx2 = cpu_has_avx2();

    for (int32_t step = step_from; step < step_to; ++step) {
        (void)step;
        sample_bilinear(w_cur, nx, sampler, w_dep);

        /* Shadow (land/ocean) + clip. */
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
            const size_t k = static_cast<size_t>(kk);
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

        /* Mass rebalance: deterministic fixed pairwise/tree reduction.
         * Per-row sums computed in parallel (fixed row decomposition),
         * then combined in fixed pairwise tree order (independent of thread count). */
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (int32_t j = 0; j < ny; ++j) {
            double rin = 0.0;
            double rout = 0.0;
            const size_t row = static_cast<size_t>(j) * static_cast<size_t>(nx);
            for (int32_t i = 0; i < nx; ++i) {
                const size_t idx = row + static_cast<size_t>(i);
                rin += w_cur[idx] * area[idx];
                rout += w_adv[idx] * area[idx];
            }
            row_mass_in[static_cast<size_t>(j)] = rin;
            row_mass_out[static_cast<size_t>(j)] = rout;
        }
        /* Fixed tree reduction over rows (pairwise collapse, deterministic). */
        int32_t m = ny;
        while (m > 1) {
            const int32_t half = (m + 1) / 2;
            for (int32_t k = 0; k < m / 2; ++k) {
                row_mass_in[static_cast<size_t>(k)] = row_mass_in[static_cast<size_t>(2 * k)] + row_mass_in[static_cast<size_t>(2 * k + 1)];
                row_mass_out[static_cast<size_t>(k)] = row_mass_out[static_cast<size_t>(2 * k)] + row_mass_out[static_cast<size_t>(2 * k + 1)];
            }
            if (m % 2 == 1) {
                row_mass_in[static_cast<size_t>(half - 1)] = row_mass_in[static_cast<size_t>(m - 1)];
                row_mass_out[static_cast<size_t>(half - 1)] = row_mass_out[static_cast<size_t>(m - 1)];
            }
            m = half;
        }
        const double mass_in = row_mass_in[0];
        const double mass_out = row_mass_out[0];
        if (mass_out > MASS_TINY) {
            const double scale = mass_in / mass_out;
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
            for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
                w_adv[static_cast<size_t>(kk)] = w_adv[static_cast<size_t>(kk)] * scale;
            }
        }

        /* Flux + divergence (reused buffers, no per-step allocs). */
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
            const size_t k = static_cast<size_t>(kk);
            flux_u[k] = w_cur[k] * u[k];
            flux_v[k] = w_cur[k] * v[k];
        }
        divergence_into(flux_u, flux_v, ny, nx, dx_m, dy_m, du_dx, dv_dy, div_out);

        /* Rate + update + accumulate. AVX2 path when available (same arithmetic/order per element). */
        if (use_avx2) {
            pg_moisture_rate_update_avx2(
                w_cur.data(), w_adv.data(), w_sat.data(), div_out.data(), oro_rate.data(),
                is_water, w_cur.data(), p_ls, p_conv, p_oro, evap,
                static_cast<int32_t>(n), dt_seconds, convergence_k);
        } else {
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
            for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
                const size_t idx = static_cast<size_t>(kk);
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
                w_cur[idx] = w_adv[idx] + dt_seconds * (e_rate - p_ls_step - p_conv_step - oro);
                p_ls[idx] += dt_seconds * p_ls_step;
                p_conv[idx] += dt_seconds * p_conv_step;
                p_oro[idx] += dt_seconds * oro;
                evap[idx] += dt_seconds * e_rate;
            }
        }
    }

    for (size_t k = 0; k < n; ++k) {
        w[k] = w_cur[k];
    }
    return PG_OK;
}
