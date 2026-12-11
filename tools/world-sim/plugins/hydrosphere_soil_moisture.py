"""Builtin SIM plugin: soil moisture bucket proxy (hydrosphere/surface)."""
from __future__ import annotations

ID = "hydrosphere.soil_moisture_bucket"
NAME = "SoilMoistureBucket"
VERSION = "0.4.0"
SPHERE = "hydrosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.temperature_relaxation", "atmosphere.precipitation", "cryosphere.snowpack")
PROVIDES = ("hydrology.soil_moisture_m", "hydrology.runoff_mm_day")
READS = (
    "hydrology.soil_moisture_m",
    "atmosphere.surface_temp_c",
    "atmosphere.cloud_fraction",
    "atmosphere.precipitation_rate_mm_day",
    "atmosphere.precipitation_rain_mm_day",
    "cryosphere.snow_melt_mm_day",
    "static.ocean_mask",
)
WRITES = ("hydrology.soil_moisture_m", "diagnostic.hydrology.runoff_mm_day", "diagnostic.hydrology.infiltration_mm_day")
PARAMETERS = {
    "enabled": True,
    "capacity_m": 0.2,
    "rain_gain": 0.01,
    "evap_loss": 0.008,
    "precip_to_m": 0.001,
    "runoff_fraction": 0.25,
}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def _shape(g):
    if not isinstance(g, (list, tuple)) or not g or not isinstance(g[0], (list, tuple)):
        return (0, 0)
    return (len(g), len(g[0]))


def _checked(ctx, value, field, ny, nx):
    """Return a 2D input only when it matches the driving grid; else report why."""
    if value is None:
        return None
    vy, vx = _shape(value)
    if vy == 0 or vx == 0:
        ctx.degrade("empty-grid", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    if (vy, vx) != (ny, nx):
        ctx.degrade("shape-mismatch", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    return value


def step(ctx):
    st = ctx.state
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    if temp is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(temp)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    soil = _checked(ctx, _get(st, "initial", "hydrology.soil_moisture_m"),
                    "initial.hydrology.soil_moisture_m", ny, nx)
    clouds = _checked(ctx, _get(st, "initial", "atmosphere.cloud_fraction"),
                      "initial.atmosphere.cloud_fraction", ny, nx)
    precip_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_rate_mm_day"),
                           "diagnostic.atmosphere.precipitation_rate_mm_day", ny, nx)
    rain_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_rain_mm_day"),
                         "diagnostic.atmosphere.precipitation_rain_mm_day", ny, nx)
    snow_melt = _checked(ctx, _get(st, "diagnostic", "cryosphere.snow_melt_mm_day"),
                         "diagnostic.cryosphere.snow_melt_mm_day", ny, nx)
    ocean = _checked(ctx, _get(st, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    cap = float(ctx.params.get("capacity_m", 0.2))
    rain_gain = float(ctx.params.get("rain_gain", 0.01))
    evap_loss = float(ctx.params.get("evap_loss", 0.008))
    precip_to_m = float(ctx.params.get("precip_to_m", 0.001))
    runoff_fraction = max(0.0, min(1.0, float(ctx.params.get("runoff_fraction", 0.25))))
    dt_days = max(1e-9, float(getattr(ctx, "dt_seconds", 86400)) / 86400.0)
    out = []
    runoff = []
    infiltration = []
    total_runoff = 0.0
    total_infil = 0.0
    total_evap = 0.0
    n_land = 0
    for j in range(ny):
        row = []
        row_runoff = []
        row_infil = []
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else False
            if is_ocean:
                row.append(0.0); row_runoff.append(0.0); row_infil.append(0.0)
                continue
            s = float(soil[j][i]) if soil is not None else 0.05
            t = float(temp[j][i])
            c = float(clouds[j][i]) if clouds is not None else 0.3
            if rain_rate is not None:
                precip_mm_day = max(0.0, float(rain_rate[j][i]))
            elif precip_rate is not None:
                precip_mm_day = max(0.0, float(precip_rate[j][i]))
            else:
                precip_mm_day = max(0.0, (rain_gain * max(0.0, c - 0.2) * dt_days) / max(1e-9, precip_to_m * dt_days))
            # add snowmelt as liquid water input on land
            melt_mm_day = max(0.0, float(snow_melt[j][i])) if snow_melt is not None else 0.0
            precip_mm_day += melt_mm_day
            # partition rain+melt into runoff/infiltration (proxy)
            sat = max(0.0, min(1.0, s / max(1e-9, cap)))
            runoff_mm_day = precip_mm_day * min(0.95, runoff_fraction + 0.5 * sat)
            infil_mm_day = max(0.0, precip_mm_day - runoff_mm_day)
            evap_mm_day = (evap_loss * max(0.0, (t + 20.0) / 60.0) * (1.0 - 0.5 * c)) / max(1e-9, precip_to_m)  # convert m/day proxy to mm/day equivalent
            # update soil in meters
            infil_m = infil_mm_day * precip_to_m * dt_days
            evap_m = min(s + infil_m, evap_mm_day * precip_to_m * dt_days)
            s = min(cap, max(0.0, s + infil_m - evap_m))
            row.append(s)
            row_runoff.append(runoff_mm_day)
            row_infil.append(infil_mm_day)
            total_runoff += runoff_mm_day * dt_days
            total_infil += infil_mm_day * dt_days
            total_evap += evap_mm_day * dt_days
            n_land += 1
        out.append(row); runoff.append(row_runoff); infiltration.append(row_infil)
    st.setdefault("layers", {}).setdefault("initial", {})["hydrology.soil_moisture_m"] = {"kind":"scalar","units":"m","data":out,"proxy":True}
    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["hydrology.runoff_mm_day"] = {"kind":"scalar","units":"mm/day","data":runoff,"proxy":True}
    diag["hydrology.infiltration_mm_day"] = {"kind":"scalar","units":"mm/day","data":infiltration,"proxy":True}
    if n_land:
        ctx.fluxes["hydrology.runoff_mm_mean"] = total_runoff / n_land
        ctx.fluxes["hydrology.infiltration_mm_mean"] = total_infil / n_land
        ctx.fluxes["hydrology.evap_mm_mean"] = total_evap / n_land
