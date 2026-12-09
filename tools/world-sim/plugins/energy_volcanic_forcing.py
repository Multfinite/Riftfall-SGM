"""Builtin SIM plugin: volcanic/geothermal forcing provider stub."""
from __future__ import annotations

ID = "energy.volcanic_forcing"
NAME = "VolcanicForcing"
VERSION = "0.1.0"
SPHERE = "energy"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("energy.volcanic_heat_wm2", "energy.aerosol_optical_depth")
READS = ()
WRITES = ("diagnostic.energy.volcanic_heat_wm2", "diagnostic.energy.aerosol_optical_depth")
PARAMETERS = {"enabled": True, "geothermal_wm2": 0.09, "volcanic_pulse": 0.0}


def activate(ctx):
    return True


def _shape(state):
    ref = state.get("layers", {}).get("initial", {}).get("atmosphere.surface_temp_c")
    if not isinstance(ref, dict) or "data" not in ref:
        return 0,0
    d=ref["data"]; return len(d), (len(d[0]) if d else 0)


def _emit(ctx):
    ny,nx=_shape(ctx.state)
    if ny==0: return
    heat=float(ctx.params.get("geothermal_wm2",0.09)) + float(ctx.params.get("volcanic_pulse",0.0))
    aod=max(0.0, float(ctx.params.get("volcanic_pulse",0.0))/100.0)
    diag=ctx.state.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["energy.volcanic_heat_wm2"]={"kind":"scalar","units":"W/m2","data":[[heat for _ in range(nx)] for _ in range(ny)],"proxy":True}
    diag["energy.aerosol_optical_depth"]={"kind":"scalar","units":"1","data":[[aod for _ in range(nx)] for _ in range(ny)],"proxy":True}


def init_state(ctx):
    _emit(ctx)


def step(ctx):
    _emit(ctx)
