#include "planetgen_kernels.h"

/*
 * Реализации/заглушки ABI.
 *
 * pg_point_in_polygon_batch: native/src/point_in_polygon.cpp
 * pg_moisture_step_range:    native/src/moisture.cpp (CPU scalar reference)
 * pg_ocean_step_range:       native/src/ocean.cpp (CPU scalar reference)
 */

extern "C" PG_API int32_t pg_abi_version(void) {
    return PG_ABI_VERSION;
}


#ifdef _OPENMP
#include <omp.h>
#endif

extern "C" PG_API void pg_set_num_threads(int32_t n) {
#ifdef _OPENMP
    if (n > 0) omp_set_num_threads((int)n);
#else
    (void)n;
#endif
}
