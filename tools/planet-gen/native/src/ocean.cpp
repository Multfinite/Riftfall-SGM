#include "planetgen_kernels.h"

#include <cmath>
#include <cstdint>
#include <vector>

#if defined(_OPENMP)
#include <omp.h>
#endif

/*
 * CPU scalar reference: ocean step range (D4).
 *
 * Semantics (minimal, matches Python ocean_circulation / advect_temperature step):
 * - wind stress + stress vorticity from (u_wind, v_wind) on water
 * - frictional Stommel streamfunction solve: r*nabla^2 psi = zeta_tau
 *   initial guess via 2D DFT Poisson solve (same eigenvalues as wind.py),
 *   then Jacobi iterations with Dirichlet psi=0 on land (periodic wrap).
 * - wind-driven currents from psi: u_cur = -dpsi_dy, v_cur = dpsi_dx (zero on land)
 * - thermohaline current from t_sfc with default salinity (e_minus_p=0, k_th default)
 *   (matches ocean_circulation defaults; no extra ABI params)
 * - temperature advection/diffusion/relaxation steps over [step_from, step_to)
 *   using t_sfc as relaxation target and t_ocean as carried state.
 *
 * Contract (like moisture): caller initializes t_ocean before first range
 * (usually t_ocean = t_sfc.copy()) and passes it back in for subsequent ranges.
 * psi is computed deterministically from inputs each call.
 */

namespace {

constexpr double RHO_AIR = 1.2;
constexpr double DRAG_COEFF = 1.3e-3;
constexpr double RHO_WATER = 1025.0;
constexpr double MIXED_LAYER_M = 100.0;
constexpr double THERMAL_EXPANSION_K = 2.0e-4;
constexpr double HALINE_CONTRACTION_PPT = 7.6e-4;
constexpr double SALINITY_REF_PPT = 35.0;
constexpr double TEMP_REF_C = 0.0;
constexpr double K_TH_DEFAULT = 2.0e4;
constexpr double _NULL_RELATIVE = 1.0e-15;
constexpr double PI = 3.14159265358979323846;

inline int32_t wrap_index(int32_t v, int32_t n) {
    int32_t r = v % n;
    if (r < 0) r += n;
    return r;
}

static bool is_finite_double(double x) {
    return std::isfinite(x) != 0;
}

/* Derivatives matching planetgen.climate.wind.derivatives (periodic both axes). */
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

/* Poisson eigenvalues matching wind.poisson_eigenvalues (rfft2 layout, but we use full DFT). */
static double poisson_eigenvalue(int32_t m, int32_t n_mode, int32_t ny, int32_t nx, double dx_m, double dy_m) {
    const double ky2 = std::sin(2.0 * PI * static_cast<double>(m) / static_cast<double>(ny));
    const double kx2 = std::sin(2.0 * PI * static_cast<double>(n_mode) / static_cast<double>(nx));
    return (ky2 * ky2) / (dy_m * dy_m) + (kx2 * kx2) / (dx_m * dx_m);
}

/*
 * Solve r * nabla^2 psi = zeta via 2D DFT (full complex DFT, separable).
 * Matches Python: psi_hat = rfft2(zeta) / (friction_rate * lam); null modes -> 0.
 * Real input/output.
 */
static void poisson_solve_friction_dft(
        const std::vector<double>& zeta,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        double friction_rate,
        std::vector<double>& psi_out) {
    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    /* Forward DFT: Z[k,l] = sum_{j,i} zeta[j,i] * exp(-2*pi*i*(k*j/ny + l*i/nx)) */
    std::vector<double> Zre(n, 0.0);
    std::vector<double> Zim(n, 0.0);

    /* separable: first transform rows (x/i), then columns (y/j) */
    std::vector<double> tmp_re(n, 0.0);
    std::vector<double> tmp_im(n, 0.0);
    for (int32_t j = 0; j < ny; ++j) {
        for (int32_t l = 0; l < nx; ++l) {
            double sre = 0.0;
            double sim = 0.0;
            for (int32_t i = 0; i < nx; ++i) {
                const double ang = -2.0 * PI * static_cast<double>(l) * static_cast<double>(i) / static_cast<double>(nx);
                const double v = zeta[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i)];
                sre += v * std::cos(ang);
                sim += v * std::sin(ang);
            }
            tmp_re[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sre;
            tmp_im[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sim;
        }
    }
    for (int32_t l = 0; l < nx; ++l) {
        for (int32_t k = 0; k < ny; ++k) {
            double sre = 0.0;
            double sim = 0.0;
            for (int32_t j = 0; j < ny; ++j) {
                const double ang = -2.0 * PI * static_cast<double>(k) * static_cast<double>(j) / static_cast<double>(ny);
                const double c = std::cos(ang);
                const double s = std::sin(ang);
                const double re = tmp_re[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                const double im = tmp_im[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                sre += re * c - im * s;
                sim += re * s + im * c;
            }
            Zre[static_cast<size_t>(k) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sre;
            Zim[static_cast<size_t>(k) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sim;
        }
    }

    /* Find max eigenvalue for null threshold (same as python). */
    double lam_max = 0.0;
    for (int32_t k = 0; k < ny; ++k) {
        for (int32_t l = 0; l < nx; ++l) {
            const double lam = poisson_eigenvalue(k, l, ny, nx, dx_m, dy_m);
            if (lam > lam_max) lam_max = lam;
        }
    }
    const double null_thr = _NULL_RELATIVE * lam_max;

    /* Divide by friction_rate * lam (or zero for null modes). */
    for (int32_t k = 0; k < ny; ++k) {
        for (int32_t l = 0; l < nx; ++l) {
            const size_t idx = static_cast<size_t>(k) * static_cast<size_t>(nx) + static_cast<size_t>(l);
            const double lam = poisson_eigenvalue(k, l, ny, nx, dx_m, dy_m);
            if (lam < null_thr) {
                Zre[idx] = 0.0;
                Zim[idx] = 0.0;
            } else {
                const double denom = friction_rate * lam;
                Zre[idx] = Zre[idx] / denom;
                Zim[idx] = Zim[idx] / denom;
            }
        }
    }

    /* Inverse DFT: psi[j,i] = (1/N) * sum_{k,l} Z[k,l] * exp(+2*pi*i*(k*j/ny + l*i/nx)) */
    /* separable inverse: first columns (k/j) then rows (l/i) */
    std::vector<double> tmp2_re(n, 0.0);
    std::vector<double> tmp2_im(n, 0.0);
    for (int32_t l = 0; l < nx; ++l) {
        for (int32_t j = 0; j < ny; ++j) {
            double sre = 0.0;
            double sim = 0.0;
            for (int32_t k = 0; k < ny; ++k) {
                const double ang = 2.0 * PI * static_cast<double>(k) * static_cast<double>(j) / static_cast<double>(ny);
                const double c = std::cos(ang);
                const double s = std::sin(ang);
                const double re = Zre[static_cast<size_t>(k) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                const double im = Zim[static_cast<size_t>(k) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                sre += re * c - im * s;
                sim += re * s + im * c;
            }
            tmp2_re[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sre;
            tmp2_im[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)] = sim;
        }
    }
    psi_out.assign(n, 0.0);
    const double invN = 1.0 / (static_cast<double>(ny) * static_cast<double>(nx));
    for (int32_t j = 0; j < ny; ++j) {
        for (int32_t i = 0; i < nx; ++i) {
            double sre = 0.0;
            for (int32_t l = 0; l < nx; ++l) {
                const double ang = 2.0 * PI * static_cast<double>(l) * static_cast<double>(i) / static_cast<double>(nx);
                const double c = std::cos(ang);
                const double s = std::sin(ang);
                const double re = tmp2_re[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                const double im = tmp2_im[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(l)];
                sre += re * c - im * s;
            }
            psi_out[static_cast<size_t>(j) * static_cast<size_t>(nx) + static_cast<size_t>(i)] = sre * invN;
        }
    }
}

/* Bilinear sampler (same as moisture.cpp). */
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
    for (int32_t ii = 0; ii < static_cast<int32_t>(n); ++ii) {
        const size_t idx = static_cast<size_t>(ii);
        const double f00 = field[static_cast<size_t>(s.j0m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[idx])];
        const double f10 = field[static_cast<size_t>(s.j1m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i0m[idx])];
        const double f01 = field[static_cast<size_t>(s.j0m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[idx])];
        const double f11 = field[static_cast<size_t>(s.j1m[idx]) * static_cast<size_t>(nx) + static_cast<size_t>(s.i1m[idx])];
        out[idx] = s.w00[idx] * f00 + s.w10[idx] * f10 + s.w01[idx] * f01 + s.w11[idx] * f11;
    }
}

} // namespace

extern "C" PG_API int32_t pg_ocean_step_range(
        double* psi,
        double* t_ocean,
        const double* t_sfc,
        const double* u_wind,
        const double* v_wind,
        const uint8_t* is_water,
        int32_t ny,
        int32_t nx,
        double dx_m,
        double dy_m,
        double dt_seconds,
        double relax_seconds,
        double diffusivity_m2s,
        double friction_rate,
        int32_t jacobi_iterations,
        int32_t step_from,
        int32_t step_to) {
    if (ny < 2 || nx < 2) return PG_ERR_BAD_ARGUMENT;
    if (step_from < 0 || step_to < step_from) return PG_ERR_BAD_ARGUMENT;
    if (dx_m <= 0.0 || dy_m <= 0.0 || dt_seconds <= 0.0 || relax_seconds <= 0.0 || diffusivity_m2s < 0.0) {
        return PG_ERR_BAD_ARGUMENT;
    }
    if (friction_rate <= 0.0 || jacobi_iterations < 0) return PG_ERR_BAD_ARGUMENT;
    if (!psi || !t_ocean || !t_sfc || !u_wind || !v_wind || !is_water) return PG_ERR_BAD_ARGUMENT;

    const size_t n = static_cast<size_t>(ny) * static_cast<size_t>(nx);
    for (size_t k = 0; k < n; ++k) {
        if (!is_finite_double(t_sfc[k]) || !is_finite_double(u_wind[k]) || !is_finite_double(v_wind[k]) ||
            !is_finite_double(t_ocean[k]) || !is_finite_double(psi[k])) {
            return PG_ERR_BAD_ARGUMENT;
        }
    }

    /* Step 1: wind stress. */
    std::vector<double> tau_x(n, 0.0);
    std::vector<double> tau_y(n, 0.0);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
        const size_t k = static_cast<size_t>(kk);
        const double uw = u_wind[k];
        const double vw = v_wind[k];
        const double speed = std::hypot(uw, vw);
        const double scale = RHO_AIR * DRAG_COEFF * speed;
        tau_x[k] = scale * uw;
        tau_y[k] = scale * vw;
    }

    /* Step 2: stress vorticity (ocean only). */
    std::vector<double> dtau_y_dx;
    std::vector<double> dtau_y_dy_unused;
    std::vector<double> dtau_x_dx_unused;
    std::vector<double> dtau_x_dy;
    derivatives(tau_y, ny, nx, dx_m, dy_m, dtau_y_dx, dtau_y_dy_unused);
    derivatives(tau_x, ny, nx, dx_m, dy_m, dtau_x_dx_unused, dtau_x_dy);
    std::vector<double> zeta(n, 0.0);
    const double denom_z = RHO_WATER * MIXED_LAYER_M;
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
        const size_t k = static_cast<size_t>(kk);
        const double z = (dtau_y_dx[k] - dtau_x_dy[k]) / denom_z;
        zeta[k] = (is_water[k] != 0) ? z : 0.0;
    }

    /* Step 3-4: streamfunction (FFT Poisson initial guess + Jacobi). */
    std::vector<double> psi_cur(n, 0.0);
    poisson_solve_friction_dft(zeta, ny, nx, dx_m, dy_m, friction_rate, psi_cur);
    for (size_t k = 0; k < n; ++k) {
        if (is_water[k] == 0) psi_cur[k] = 0.0;
    }
    std::vector<double> source(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        source[k] = zeta[k] / friction_rate;
    }
    const double inv_dx2 = 1.0 / (dx_m * dx_m);
    const double inv_dy2 = 1.0 / (dy_m * dy_m);
    const double denom_j = 2.0 * inv_dx2 + 2.0 * inv_dy2;
    std::vector<double> psi_new(n, 0.0);
    for (int32_t it = 0; it < jacobi_iterations; ++it) {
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
                const double neighbours = (psi_cur[idx_ip] + psi_cur[idx_im]) * inv_dx2
                                        + (psi_cur[idx_jp] + psi_cur[idx_jm]) * inv_dy2;
                psi_new[idx] = (neighbours - source[idx]) / denom_j;
            }
        }
        for (size_t k = 0; k < n; ++k) {
            psi_cur[k] = (is_water[k] != 0) ? psi_new[k] : 0.0;
        }
    }

    /* Currents from psi. */
    std::vector<double> dpsi_dx;
    std::vector<double> dpsi_dy;
    derivatives(psi_cur, ny, nx, dx_m, dy_m, dpsi_dx, dpsi_dy);
    std::vector<double> u_total(n, 0.0);
    std::vector<double> v_total(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        u_total[k] = -dpsi_dy[k];
        v_total[k] = dpsi_dx[k];
    }

    /* Step 5: thermohaline current (defaults: S=S0, e_minus_p=0, k_th default). */
    /* rho = RHO_WATER * (1 - alpha_T*(T-T0) + beta_S*(S-S0)); S=S0 => haline term 0 */
    std::vector<double> rho(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        rho[k] = RHO_WATER * (1.0 - THERMAL_EXPANSION_K * (t_sfc[k] - TEMP_REF_C));
    }
    std::vector<double> drho_dx;
    std::vector<double> drho_dy;
    derivatives(rho, ny, nx, dx_m, dy_m, drho_dx, drho_dy);
    for (size_t k = 0; k < n; ++k) {
        u_total[k] += -K_TH_DEFAULT * drho_dx[k];
        v_total[k] += -K_TH_DEFAULT * drho_dy[k];
        if (is_water[k] == 0) {
            u_total[k] = 0.0;
            v_total[k] = 0.0;
        }
    }

    /* Step 6: advect temperature over [step_from, step_to). */
    std::vector<double> t_cur(t_ocean, t_ocean + n);
    std::vector<double> dj(n, 0.0);
    std::vector<double> di(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        dj[k] = -v_total[k] * dt_seconds / dy_m;
        di[k] = u_total[k] * dt_seconds / dx_m;
    }
    BilinearSampler sampler;
    build_bilinear_sampler(ny, nx, dj, di, sampler);
    std::vector<double> t_dep;
    std::vector<double> lap(n, 0.0);
    const double relax_w = dt_seconds / relax_seconds;
    const double diff_w = dt_seconds * diffusivity_m2s;

    for (int32_t step = step_from; step < step_to; ++step) {
        (void)step;
        sample_bilinear(t_cur, nx, sampler, t_dep);
        /* Periodic Laplacian (same stencil as python). */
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
                lap[idx] = (t_dep[idx_ip] - 2.0 * t_dep[idx] + t_dep[idx_im]) * inv_dx2
                         + (t_dep[idx_jp] - 2.0 * t_dep[idx] + t_dep[idx_jm]) * inv_dy2;
            }
        }
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (int32_t kk = 0; kk < static_cast<int32_t>(n); ++kk) {
            const size_t k = static_cast<size_t>(kk);
            t_cur[k] = (t_dep[k] + diff_w * lap[k] + relax_w * t_sfc[k]) / (1.0 + relax_w);
        }
    }

    /* Write back. t_ocean is carried state (no land mask here: range-split identity;
     * caller may mask land=t_sfc as final post-processing, like ocean_circulation). */
    for (size_t k = 0; k < n; ++k) {
        t_ocean[k] = t_cur[k];
        psi[k] = psi_cur[k];
    }

    return PG_OK;
}
