#pragma once
/*
 * C ABI для горячих ядер planet-gen (D4).
 *
 * Правила ABI:
 * - только C ABI, extern "C", без исключений через границу;
 * - массивы row-major contiguous, размеры (ny, nx) / (n_points, n_vertices);
 * - возврат: int32_t статус (0 = OK, ненулевой = ошибка);
 * - вызывающий выделяет выходные буферы.
 *
 * Минимальный первый порт: pg_point_in_polygon_batch (нулевой климат-риск).
 * Заготовки: moisture/ocean step_from/step_to (сигнатуры, реализация позже).
 */

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(PLANETGEN_KERNELS_EXPORTS)
#    define PG_API __declspec(dllexport)
#  else
#    define PG_API __declspec(dllimport)
#  endif
#else
#  define PG_API
#endif

#define PG_ABI_VERSION 1

enum pg_status {
    PG_OK = 0,
    PG_ERR_BAD_ARGUMENT = 1,
    PG_ERR_NOT_IMPLEMENTED = 2,
    PG_ERR_INTERNAL = 3
};

#ifdef __cplusplus
extern "C" {
#endif

PG_API int32_t pg_abi_version(void);

/*
 * Batch point-in-polygon (правило чётности, как planetgen.torus.point_in_polygon).
 *
 * points_xy: [n_points * 2] пар (x, y).
 * poly_xy:   [n_vertices * 2] пар (x, y) в порядке обхода.
 * out_mask:  [n_points] байт, 1 = внутри, 0 = снаружи.
 */
PG_API int32_t pg_point_in_polygon_batch(
    const double* points_xy,
    int32_t n_points,
    const double* poly_xy,
    int32_t n_vertices,
    uint8_t* out_mask);

/* Заготовка: moisture (влага), диапазон шагов [step_from, step_to). */
PG_API int32_t pg_moisture_step_range(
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
    double* evap);

/* Заготовка: ocean (адвекция/релаксация тепла + streamfunction), диапазон шагов. */
PG_API int32_t pg_ocean_step_range(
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
    int32_t step_to);

/* Установить число потоков OpenMP (n<=0 -> игнор). */
PG_API void pg_set_num_threads(int32_t n);

#ifdef __cplusplus
} /* extern "C" */
#endif
