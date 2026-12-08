#include <cstdint>
#include <cstddef>
#include <immintrin.h>

/*
 * AVX2-compiled moisture rate/update loop (D4).
 * Compiled as a separate TU with /arch:AVX2. Same arithmetic/order as scalar
 * reference per element (element-wise independent, so vectorization is bit-identical
 * for IEEE-754 add/mul/max with /fp:precise).
 */

static inline __m256d max_pd(__m256d a, __m256d b) { return _mm256_max_pd(a, b); }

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
        double convergence_k) {
    const __m256d v_zero = _mm256_setzero_pd();
    const __m256d v_tau_cloud = _mm256_set1_pd(6.0e3);
    const __m256d v_tau_conv = _mm256_set1_pd(6.0 * 3600.0);
    const __m256d v_wcrit_frac = _mm256_set1_pd(0.8);
    const __m256d v_evap_tau = _mm256_set1_pd(12.0 * 3600.0);
    const __m256d v_dt = _mm256_set1_pd(dt_seconds);
    const __m256d v_ck = _mm256_set1_pd(convergence_k);

    int32_t i = 0;
    const int32_t n4 = n & ~3;
    for (; i < n4; i += 4) {
        const __m256d wc = _mm256_loadu_pd(w_cur + i);
        const __m256d wa = _mm256_loadu_pd(w_adv + i);
        const __m256d ws = _mm256_loadu_pd(w_sat + i);
        const __m256d div = _mm256_loadu_pd(div_out + i);
        const __m256d oro = _mm256_loadu_pd(oro_rate + i);

        const __m256d p_ls_step = max_pd(v_zero, _mm256_div_pd(_mm256_sub_pd(wc, ws), v_tau_cloud));
        const __m256d w_crit = _mm256_mul_pd(v_wcrit_frac, ws);
        const __m256d p_conv_th = max_pd(v_zero, _mm256_div_pd(_mm256_sub_pd(wc, w_crit), v_tau_conv));
        const __m256d conv = max_pd(v_zero, _mm256_sub_pd(v_zero, div)); /* -div */
        const __m256d p_conv_step = _mm256_add_pd(p_conv_th, _mm256_mul_pd(v_ck, conv));

        /* evaporation only over water */
        const __m256d deficit = _mm256_sub_pd(ws, wc);
        const __m256d e_raw = max_pd(v_zero, _mm256_div_pd(deficit, v_evap_tau));
        /* water mask per lane */
        double e_tmp[4];
        _mm256_storeu_pd(e_tmp, e_raw);
        for (int lane = 0; lane < 4; ++lane) {
            if (!is_water[i + lane]) e_tmp[lane] = 0.0;
        }
        const __m256d e_rate = _mm256_loadu_pd(e_tmp);

        const __m256d w_new = _mm256_add_pd(wa, _mm256_mul_pd(v_dt, _mm256_sub_pd(_mm256_sub_pd(_mm256_sub_pd(e_rate, p_ls_step), p_conv_step), oro)));
        _mm256_storeu_pd(w_out + i, w_new);

        _mm256_storeu_pd(p_ls + i, _mm256_add_pd(_mm256_loadu_pd(p_ls + i), _mm256_mul_pd(v_dt, p_ls_step)));
        _mm256_storeu_pd(p_conv + i, _mm256_add_pd(_mm256_loadu_pd(p_conv + i), _mm256_mul_pd(v_dt, p_conv_step)));
        _mm256_storeu_pd(p_oro + i, _mm256_add_pd(_mm256_loadu_pd(p_oro + i), _mm256_mul_pd(v_dt, oro)));
        _mm256_storeu_pd(evap + i, _mm256_add_pd(_mm256_loadu_pd(evap + i), _mm256_mul_pd(v_dt, e_rate)));
    }

    /* scalar tail */
    for (; i < n; ++i) {
        const double wc = w_cur[i];
        const double ws = w_sat[i];
        const double p_ls_step = (wc > ws) ? ((wc - ws) / 6.0e3) : 0.0;
        const double w_crit = 0.8 * ws;
        const double p_conv_th = (wc > w_crit) ? ((wc - w_crit) / (6.0 * 3600.0)) : 0.0;
        const double conv = (-div_out[i] > 0.0) ? (-div_out[i]) : 0.0;
        const double p_conv_step = p_conv_th + convergence_k * conv;
        double e_rate = 0.0;
        if (is_water[i]) {
            const double deficit = ws - wc;
            e_rate = (deficit > 0.0) ? (deficit / (12.0 * 3600.0)) : 0.0;
        }
        const double oro = oro_rate[i];
        w_out[i] = w_adv[i] + dt_seconds * (e_rate - p_ls_step - p_conv_step - oro);
        p_ls[i] += dt_seconds * p_ls_step;
        p_conv[i] += dt_seconds * p_conv_step;
        p_oro[i] += dt_seconds * oro;
        evap[i] += dt_seconds * e_rate;
    }
}
