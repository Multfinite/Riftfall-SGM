#include "planetgen_kernels.h"

/*
 * CPU scalar reference: правило чётности (even-odd), эквивалентно
 * planetgen.torus.point_in_polygon(px, py, poly).
 *
 * Семантика намеренно совпадает с Python:
 * - обход рёбер (i, j=i-1);
 * - условие пересечения: (yi > py) != (yj > py);
 * - x_cross = (xj - xi) * (py - yi) / (yj - yi) + xi;
 * - внутри, если px < x_cross переключило состояние нечётное число раз.
 *
 * Деление на (yj - yi) безопасно: условие выше гарантирует != 0.
 */

static inline uint8_t pg_point_in_polygon_scalar(
        double px,
        double py,
        const double* poly_xy,
        int32_t n_vertices) {
    if (poly_xy == nullptr || n_vertices < 3) {
        return 0;
    }
    bool inside = false;
    int32_t j = n_vertices - 1;
    for (int32_t i = 0; i < n_vertices; ++i) {
        const double xi = poly_xy[2 * i];
        const double yi = poly_xy[2 * i + 1];
        const double xj = poly_xy[2 * j];
        const double yj = poly_xy[2 * j + 1];
        if ((yi > py) != (yj > py)) {
            const double x_cross = (xj - xi) * (py - yi) / (yj - yi) + xi;
            if (px < x_cross) {
                inside = !inside;
            }
        }
        j = i;
    }
    return inside ? 1u : 0u;
}

extern "C" PG_API int32_t pg_point_in_polygon_batch(
        const double* points_xy,
        int32_t n_points,
        const double* poly_xy,
        int32_t n_vertices,
        uint8_t* out_mask) {
    if (out_mask == nullptr || n_points < 0 || n_vertices < 0) {
        return PG_ERR_BAD_ARGUMENT;
    }
    if (n_points > 0 && points_xy == nullptr) {
        return PG_ERR_BAD_ARGUMENT;
    }
    if (n_vertices > 0 && poly_xy == nullptr) {
        return PG_ERR_BAD_ARGUMENT;
    }
    for (int32_t p = 0; p < n_points; ++p) {
        const double px = points_xy[2 * p];
        const double py = points_xy[2 * p + 1];
        out_mask[p] = pg_point_in_polygon_scalar(px, py, poly_xy, n_vertices);
    }
    return PG_OK;
}
