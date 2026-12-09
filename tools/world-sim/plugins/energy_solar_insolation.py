"""Builtin SIM plugin: solar forcing proxy (energy sphere)."""
from __future__ import annotations
import math

ID = "energy.solar_insolation"
NAME = "SolarInsolation"
VERSION = "0.1.0"
SPHERE = "energy"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("energy.solar_forcing_wm2",)
READS = ()
WRITES = ("diagnostic.energy.solar_forcing_wm2",)
PARAMETERS = {"enabled": True, "solar_constant_wm2": 1361.0}


def activate(ctx):
    return bool(ctx.params.get("enabled", PARAMETERS["enabled"])) if hasattr(ctx, "params") else True


def step(ctx):
    state = ctx.state
    layers = state.setdefault("layers", {})
    init = layers.setdefault("initial", {})
    diag = layers.setdefault("diagnostic", {})
    # determine grid shape from any known field
    ref = init.get("atmosphere.surface_temp_c") or init.get("ocean.sst_c")
    if not isinstance(ref, dict) or "data" not in ref:
        return
    data = ref["data"]
    ny = len(data)
    nx = len(data[0]) if ny else 0
    s0 = float(getattr(ctx, "params", {}).get("solar_constant_wm2", PARAMETERS["solar_constant_wm2"]))
    # very simple latitude factor by row index
    out = []
    for j in range(ny):
        lat_factor = math.cos(math.pi * (j + 0.5) / max(1, ny) - math.pi / 2)
        val = max(0.0, s0 * lat_factor)
        out.append([float(val) for _ in range(nx)])
    diag["energy.solar_forcing_wm2"] = {"kind": "scalar", "units": "W/m2", "data": out, "note": "proxy"}
