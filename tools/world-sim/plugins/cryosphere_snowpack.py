"""Builtin SIM plugin: snowpack SWE accumulation/melt proxy (cryosphere)."""
from __future__ import annotations

ID = "cryosphere.snowpack"
NAME = "Snowpack"
VERSION = "0.1.0"
SPHERE = "cryosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.temperature_relaxation", "atmosphere.precipitation")
PROVIDES = ("cryosphere.snow_swe_m", "cryosphere.snow_melt_mm_day")
READS = (
    "cryosphere.snow_swe_m",
    "atmosphere.surface_temp_c",
    "atmosphere.precipitation_snow_mm_day",
    "static.ocean_mask",
)
WRITES = ("cryosphere.snow_swe_m", "diagnostic.cryosphere.snow_melt_mm_day")
PARAMETERS = {
    "enabled": True,
    "melt_mm_day_per_c": 3.0,
    "freeze_threshold_c": 0.0,
    "max_swe_m": 50.0,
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

    melt_factor = float(getattr(ctx, "params", PARAMETERS).get("melt_mm_day_per_c", 3.0))
    freeze_c = float(getattr(ctx, "params", PARAMETERS).get("freeze_threshold_c", 0.0))
    max_swe_m = float(getattr(ctx, "params", PARAMETERS).get("max_swe_m", 50.0))
    dt_days = max(1e-9, float(getattr(ctx, "dt_seconds", 86400)) / 86400.0)

    snow_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_snow_mm_day"),
                         "diagnostic.atmosphere.precipitation_snow_mm_day", ny, nx)
    swe = _checked(ctx, _get(st, "initial", "cryosphere.snow_swe_m"),
                   "initial.cryosphere.snow_swe_m", ny, nx)
    ocean = _checked(ctx, _get(st, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    out = []
    melt_out = []
    total_snow = 0.0
    total_melt = 0.0
    n_land = 0
    for j in range(ny):
        row = []
        mrow = []
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else False
            if is_ocean:
                row.append(0.0)
                mrow.append(0.0)
                continue
            t = float(temp[j][i])
            cur = float(swe[j][i]) if swe is not None else 0.0
            snow_mm_day = max(0.0, float(snow_rate[j][i])) if snow_rate is not None else 0.0
            add_m = snow_mm_day * 0.001 * dt_days
            pot_melt_mm_day = melt_factor * max(0.0, t - freeze_c) if t > freeze_c else 0.0
            pot_melt_m = pot_melt_mm_day * 0.001 * dt_days
            melt_m = min(cur + add_m, pot_melt_m)
            new_swe = max(0.0, min(max_swe_m, cur + add_m - melt_m))
            row.append(new_swe)
            melt_mm_day = melt_m / (0.001 * dt_days)
            mrow.append(melt_mm_day)
            total_snow += snow_mm_day * dt_days
            total_melt += melt_mm_day * dt_days
            n_land += 1
        out.append(row)
        melt_out.append(mrow)

    st.setdefault("layers", {}).setdefault("initial", {})["cryosphere.snow_swe_m"] = {
        "kind": "scalar", "units": "m", "data": out, "proxy": True
    }
    st.setdefault("layers", {}).setdefault("diagnostic", {})["cryosphere.snow_melt_mm_day"] = {
        "kind": "scalar", "units": "mm/day", "data": melt_out, "proxy": True
    }
    if n_land:
        ctx.fluxes["cryosphere.snowfall_mm_mean"] = total_snow / n_land
        ctx.fluxes["cryosphere.snowmelt_mm_mean"] = total_melt / n_land
