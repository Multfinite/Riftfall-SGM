"""Builtin SIM plugin: ocean mixed-layer thermal inertia proxy."""
from __future__ import annotations

ID = "ocean.mixed_layer_thermal"
NAME = "OceanMixedLayerThermal"
VERSION = "0.1.0"
SPHERE = "hydrosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("energy.solar_insolation", "atmosphere.temperature_relaxation")
PROVIDES = ("ocean.sst_c", "ocean.mixed_layer_temp_c")
READS = ("ocean.sst_c", "atmosphere.surface_temp_c", "static.ocean_mask", "energy.solar_forcing_wm2")
WRITES = ("ocean.sst_c", "ocean.mixed_layer_temp_c")
PARAMETERS = {"enabled": True, "relaxation": 0.02, "depth_m": 50.0}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def step(ctx):
    st = ctx.state
    sst = _get(st, "initial", "ocean.sst_c")
    tair = _get(st, "initial", "atmosphere.surface_temp_c")
    ocean = _get(st, "static", "ocean_mask")
    forcing = _get(st, "diagnostic", "energy.solar_forcing_wm2")
    if tair is None:
        return
    ny = len(tair); nx = len(tair[0]) if ny else 0
    relax = float(ctx.params.get("relaxation", 0.02))
    out = []
    for j in range(ny):
        row = []
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else True
            ta = float(tair[j][i])
            cur = float(sst[j][i]) if sst is not None else ta
            if not is_ocean:
                row.append(cur)
                continue
            f = float(forcing[j][i]) if forcing is not None else 200.0
            target = ta + (f - 200.0) / 400.0
            row.append(cur + relax * (target - cur))
        out.append(row)
    st.setdefault("layers", {}).setdefault("initial", {})["ocean.sst_c"] = {"kind":"scalar","units":"C","data":out,"proxy":True}
    st.setdefault("layers", {}).setdefault("initial", {})["ocean.mixed_layer_temp_c"] = {"kind":"scalar","units":"C","data":out,"proxy":True}
    st.setdefault("layers", {}).setdefault("initial", {})["ocean.mixed_layer_depth_m"] = {"kind":"scalar","units":"m","data":[[float(ctx.params.get("depth_m",50.0)) for _ in range(nx)] for _ in range(ny)],"proxy":True}
