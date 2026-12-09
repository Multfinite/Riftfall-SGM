from __future__ import annotations
import math

ID = "energy.solar_forcing"
NAME = "SolarForcing"
VERSION = "0.1.0"
SPHERE = "energy"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("diagnostic.energy.solar_forcing_wm2",)
READS = ("initial.atmosphere.surface_temp_c",)
WRITES = ("diagnostic.energy.solar_forcing_wm2",)
PARAMETERS = {"enabled": True, "solar_constant_wm2": 1361.0}


def activate(ctx):
    return True


def init_state(ctx):
    state = ctx.state
    ref = state.get("layers", {}).get("initial", {}).get("atmosphere.surface_temp_c")
    if not isinstance(ref, dict) or "data" not in ref:
        return
    data = ref["data"]; ny=len(data); nx=len(data[0]) if ny else 0
    s0 = float(PARAMETERS["solar_constant_wm2"])
    out=[]
    for j in range(ny):
        lat_factor = math.cos(math.pi * (j + 0.5) / max(1, ny) - math.pi / 2)
        out.append([max(0.0, s0*lat_factor) for _ in range(nx)])
    state.setdefault("layers", {}).setdefault("diagnostic", {})["energy.solar_forcing_wm2"] = {"kind":"scalar","units":"W/m2","data":out,"note":"proxy"}
