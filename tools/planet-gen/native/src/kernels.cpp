#include "planetgen_kernels.h"

/*
 * Минимальные реализации/заглушки ABI.
 * Горячие ядра (moisture/ocean) будут портированы после golden-эквивалентности.
 */

extern "C" PG_API int32_t pg_abi_version(void) {
    return PG_ABI_VERSION;
}

extern "C" PG_API int32_t pg_moisture_step_range(
        double* /*w*/,
        const double* /*u*/,
        const double* /*v*/,
        const double* /*t_sfc*/,
        const double* /*height_m*/,
        const uint8_t* /*is_water*/,
        const double* /*lat_deg*/,
        int32_t /*ny*/,
        int32_t /*nx*/,
        double /*dt_seconds*/,
        double /*pressure_pa*/,
        double /*gravity*/,
        double /*radius_m*/,
        double /*w_max_mm*/,
        double /*convergence_k*/,
        int32_t /*step_from*/,
        int32_t /*step_to*/,
        double* /*p_ls*/,
        double* /*p_conv*/,
        double* /*p_oro*/,
        double* /*evap*/) {
    return PG_ERR_NOT_IMPLEMENTED;
}

extern "C" PG_API int32_t pg_ocean_step_range(
        double* /*psi*/,
        double* /*t_ocean*/,
        const double* /*t_sfc*/,
        const double* /*u_wind*/,
        const double* /*v_wind*/,
        const uint8_t* /*is_water*/,
        int32_t /*ny*/,
        int32_t /*nx*/,
        double /*dx_m*/,
        double /*dy_m*/,
        double /*dt_seconds*/,
        double /*relax_seconds*/,
        double /*diffusivity_m2s*/,
        double /*friction_rate*/,
        int32_t /*jacobi_iterations*/,
        int32_t /*step_from*/,
        int32_t /*step_to*/) {
    return PG_ERR_NOT_IMPLEMENTED;
}
