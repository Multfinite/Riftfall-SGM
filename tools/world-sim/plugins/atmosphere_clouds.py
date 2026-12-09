"""Atmosphere phenomenon plugin: clouds initial state (proxy)."""
from __future__ import annotations

ID = "atmosphere.clouds"
NAME = "Clouds"
VERSION = "0.3.1"
SPHERE = "atmosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("atmosphere.cloud_fraction",)
READS = ("atmosphere.surface_temp_c", "hydrology.soil_moisture_m")
WRITES = ("atmosphere.cloud_fraction",)
PARAMETERS = {"enabled": True}


def activate(ctx):
    return True


def _get(s, l, f):
    o = s.get("layers", {}).get(l, {}).get(f)
    return o.get("data") if isinstance(o, dict) else None


def _calc(state):
    t = _get(state, "initial", "atmosphere.surface_temp_c")
    soil = _get(state, "initial", "hydrology.soil_moisture_m")
    if t is None:
        return None
    out = []
    for j, row in enumerate(t):
        rr = []
        for i, tv in enumerate(row):
            s = float(soil[j][i]) if soil is not None else 0.05
            c = max(0.0, min(1.0, 0.25 + 0.8 * s + (0.05 if float(tv) > 20 else 0.0)))
            rr.append(c)
        out.append(rr)
    return out


def init_state(ctx):
    out = _calc(ctx.state)
    if out is not None:
        ctx.state.setdefault("layers", {}).setdefault("initial", {})["atmosphere.cloud_fraction"] = {
            "kind": "scalar", "units": "1", "data": out, "proxy": True
        }


def step(ctx):
    init_state(ctx)
