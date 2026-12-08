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
