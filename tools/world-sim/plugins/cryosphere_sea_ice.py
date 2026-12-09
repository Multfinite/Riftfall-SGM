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


def step(ctx):
    st = ctx.state
    t = _get(st, "initial", "atmosphere.surface_temp_c")
    if t is None:
        return
    ocean = _get(st, "static", "ocean_mask")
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
