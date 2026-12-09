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


def _compute(state):
    temp = _get(state, "initial", "atmosphere.surface_temp_c")
    soil = _get(state, "initial", "hydrology.soil_moisture_m")
    ocean = _get(state, "static", "ocean_mask")
    if temp is None:
        return None
    ny=len(temp); nx=len(temp[0]) if ny else 0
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
    out=_compute(ctx.state)
    if out is not None:
        ctx.state.setdefault("layers", {}).setdefault("initial", {})["biosphere.vegetation_cover"] = {"kind":"scalar","units":"1","data":out,"proxy":True}


def step(ctx):
    init_state(ctx)
