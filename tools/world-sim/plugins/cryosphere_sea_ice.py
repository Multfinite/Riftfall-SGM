"""Builtin SIM plugin: sea-ice fraction proxy (cryosphere)."""
from __future__ import annotations

ID = "cryosphere.sea_ice"
NAME = "SeaIceProxy"
VERSION = "0.1.0"
SPHERE = "cryosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.temperature_relaxation",)
PROVIDES = ("cryosphere.sea_ice_fraction",)
READS = ("atmosphere.surface_temp_c", "static.ocean_mask")
WRITES = ("cryosphere.sea_ice_fraction",)
PARAMETERS = {"enabled": True, "freeze_c": -2.0, "full_ice_c": -20.0}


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
    t = _get(st, "initial", "atmosphere.surface_temp_c")
    if t is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(t)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    ocean = _checked(ctx, _get(st, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    freeze = float(getattr(ctx, "params", {}).get("freeze_c", -2.0))
    full = float(getattr(ctx, "params", {}).get("full_ice_c", -20.0))
    out = []
    for j, row in enumerate(t):
        rr = []
        for i, tv in enumerate(row):
            is_ocean = bool(ocean[j][i]) if ocean is not None else True
            if not is_ocean:
                rr.append(0.0)
            else:
                frac = (freeze - float(tv)) / max(1e-6, (freeze - full))
                rr.append(max(0.0, min(1.0, frac)))
        out.append(rr)
    st.setdefault("layers", {}).setdefault("initial", {})["cryosphere.sea_ice_fraction"] = {"kind":"scalar","units":"1","data":out,"proxy":True}
