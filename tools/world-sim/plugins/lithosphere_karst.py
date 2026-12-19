"""Builtin SIM plugin: karst intensity and cave density proxy (lithosphere).

Soluble carbonate rock is not carried by the state, so it is proxied from
sediment thickness and the lithospheric province. Karst grows with warm, wet
climate: intensity = precipitation_norm * temp_factor * solubility.
"""
from __future__ import annotations

ID = "lithosphere.karst"
NAME = "Karst"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("lithosphere.karst_intensity", "lithosphere.cave_density")
READS = (
    "initial.atmosphere.surface_temp_c",
    "diagnostic.atmosphere.precipitation_rate_mm_day",
    "initial.atmosphere.precipitation_mm_year",
    "static.elevation_m",
    "initial.lithosphere.sediment_thickness_m",
    "static.lithosphere.sediment_thickness_m",
    "static.lithosphere.province_type",
)
WRITES = (
    "diagnostic.lithosphere.karst_intensity",
    "diagnostic.lithosphere.cave_density",
    "diagnostic.lithosphere.karst_meta",
)
PARAMETERS = {
    "enabled": True,
    "precip_ref_mm_day": 6.0,
    "temp_floor_c": -15.0,
    "temp_opt_c": 20.0,
    "base_solubility": 0.3,
    "sediment_full_m": 1000.0,
    "sediment_gain": 0.6,
    "platform_solubility": 0.9,
    "cave_threshold": 0.35,
    "days_per_year": 365.25,
}

# Province names treated as a carbonate-platform proxy. The current planet
# contract has no "platform" value; a craton is the stable-platform analogue.
_PLATFORM_NAMES = {"platform", "craton"}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def _field(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj if isinstance(obj, dict) else None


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


def _first_grid(ctx, state, specs, ny, nx):
    """Return (data, field_id) for the first present input that matches the grid."""
    for layer, fid in specs:
        value = _checked(ctx, _get(state, layer, fid), f"{layer}.{fid}", ny, nx)
        if value is not None:
            return value, f"{layer}.{fid}"
    return None, None


def _clamp01(x):
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def _is_platform(value, legend) -> bool:
    if value is None:
        return False
    if isinstance(value, str):
        return value.strip().lower() in _PLATFORM_NAMES
    try:
        code = int(value)
    except (TypeError, ValueError):
        return False
    name = (legend or {}).get(str(code), (legend or {}).get(code))
    if name is not None:
        return str(name).strip().lower() in _PLATFORM_NAMES
    # No legend: 1 is "craton" in the current province contract.
    return code == 1


def step(ctx):
    st = ctx.state
    p = ctx.params
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    if temp is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(temp)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return

    precip, precip_src = _first_grid(ctx, st, (
        ("diagnostic", "atmosphere.precipitation_rate_mm_day"),
        ("initial", "atmosphere.precipitation_mm_year"),
    ), ny, nx)
    if precip is None:
        ctx.skip("missing-input",
                 field="diagnostic.atmosphere.precipitation_rate_mm_day|initial.atmosphere.precipitation_mm_year")
        return
    precip_is_rate = "mm_day" in (precip_src or "")

    elev = _checked(ctx, _get(st, "static", "elevation_m"), "static.elevation_m", ny, nx)
    sediment, sediment_src = _first_grid(ctx, st, (
        ("initial", "lithosphere.sediment_thickness_m"),
        ("static", "lithosphere.sediment_thickness_m"),
    ), ny, nx)
    province = _checked(ctx, _get(st, "static", "lithosphere.province_type"),
                        "static.lithosphere.province_type", ny, nx)
    province_field = _field(st, "static", "lithosphere.province_type")
    legend = (province_field or {}).get("legend") or {}

    precip_ref = max(1e-9, float(p.get("precip_ref_mm_day", 6.0)))
    t_floor = float(p.get("temp_floor_c", -15.0))
    t_opt = float(p.get("temp_opt_c", 20.0))
    base_sol = _clamp01(float(p.get("base_solubility", 0.3)))
    sed_full = max(1e-9, float(p.get("sediment_full_m", 1000.0)))
    sed_gain = _clamp01(float(p.get("sediment_gain", 0.6)))
    platform_sol = _clamp01(float(p.get("platform_solubility", 0.9)))
    cave_thr = _clamp01(float(p.get("cave_threshold", 0.35)))
    days_per_year = max(1e-9, float(p.get("days_per_year", 365.25)))

    intensity = []
    caves = []
    total_k = 0.0
    cave_cells = 0
    for j in range(ny):
        krow = []
        crow = []
        for i in range(nx):
            t = float(temp[j][i])
            p_mm_day = float(precip[j][i])
            if not precip_is_rate:
                p_mm_day /= days_per_year
            p_mm_day = max(0.0, p_mm_day)
            p_norm = _clamp01(p_mm_day / precip_ref)
            t_factor = _clamp01((t - t_floor) / max(1e-9, t_opt - t_floor))
            sed_m = max(0.0, float(sediment[j][i])) if sediment is not None else 0.0
            solubility = base_sol + (1.0 - base_sol) * sed_gain * _clamp01(sed_m / sed_full)
            if province is not None and _is_platform(province[j][i], legend):
                solubility = max(solubility, platform_sol)
            exposure = 1.0
            if elev is not None and float(elev[j][i]) <= 0.0:
                exposure = 0.0  # submerged cells host no subaerial karst (proxy)
            k = _clamp01(p_norm * t_factor * solubility * exposure)
            cave = 0.0 if k <= cave_thr else _clamp01((k - cave_thr) / max(1e-9, 1.0 - cave_thr))
            if cave > 0.0:
                cave_cells += 1
            total_k += k
            krow.append(k)
            crow.append(cave)
        intensity.append(krow)
        caves.append(crow)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.karst_intensity"] = {"kind": "scalar", "units": "1", "data": intensity, "proxy": True}
    diag["lithosphere.cave_density"] = {"kind": "scalar", "units": "1", "data": caves, "proxy": True}
    mean_k = total_k / float(ny * nx)
    diag["lithosphere.karst_meta"] = {"kind": "meta", "units": "1", "data": {
        "mode": "proxy",
        "cave_threshold": cave_thr,
        "cells": ny * nx,
        "cave_cells": cave_cells,
        "mean_intensity": round(mean_k, 6),
        "inputs": {
            "temperature": True,
            "precipitation": precip_src,
            "sediment_thickness": sediment_src,
            "province_type": province is not None,
            "elevation": elev is not None,
        },
    }, "proxy": True}
    ctx.fluxes["lithosphere.karst_mean"] = mean_k


def init_state(ctx):
    step(ctx)
