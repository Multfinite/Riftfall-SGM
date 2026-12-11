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
    tair = _get(st, "initial", "atmosphere.surface_temp_c")
    if tair is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(tair)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    sst = _checked(ctx, _get(st, "initial", "ocean.sst_c"), "initial.ocean.sst_c", ny, nx)
    ocean = _checked(ctx, _get(st, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    forcing = _checked(ctx, _get(st, "diagnostic", "energy.solar_forcing_wm2"),
                       "diagnostic.energy.solar_forcing_wm2", ny, nx)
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
