"""Builtin SIM plugin: simple internal vegetation cover response (biosphere).

Note: populations are owned by external service; this is only vegetation fraction proxy.
"""
from __future__ import annotations

ID = "biosphere.vegetation_cover"
NAME = "VegetationCover"
VERSION = "0.1.0"
SPHERE = "biosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ("hydrosphere.soil_moisture_bucket",)
PROVIDES = ("biosphere.vegetation_cover",)
READS = ("atmosphere.surface_temp_c", "hydrology.soil_moisture_m", "static.ocean_mask")
WRITES = ("biosphere.vegetation_cover",)
PARAMETERS = {"enabled": True}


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


def _compute(ctx):
    state = ctx.state
    temp = _get(state, "initial", "atmosphere.surface_temp_c")
    if temp is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return None
    ny, nx = _shape(temp)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return None
    soil = _checked(ctx, _get(state, "initial", "hydrology.soil_moisture_m"),
                    "initial.hydrology.soil_moisture_m", ny, nx)
    ocean = _checked(ctx, _get(state, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    out=[]
    for j in range(ny):
        row=[]
        for i in range(nx):
            if ocean is not None and bool(ocean[j][i]):
                row.append(0.0); continue
            t=float(temp[j][i]); s=float(soil[j][i]) if soil is not None else 0.05
            temp_factor = max(0.0, 1.0 - abs(t-22.0)/40.0)
            moist_factor = max(0.0, min(1.0, s/0.15))
            row.append(max(0.0, min(1.0, temp_factor*moist_factor)))
        out.append(row)
    return out


def init_state(ctx):
    out = _compute(ctx)
    if out is not None:
        ctx.state.setdefault("layers", {}).setdefault("initial", {})["biosphere.vegetation_cover"] = {"kind":"scalar","units":"1","data":out,"proxy":True}


def step(ctx):
    init_state(ctx)
