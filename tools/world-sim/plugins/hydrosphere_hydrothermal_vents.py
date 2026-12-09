"""Hydrosphere phenomenon plugin: underwater hydrothermal vents (proxy flux)."""
from __future__ import annotations
ID="hydrosphere.hydrothermal_vents"; NAME="HydrothermalVents"; VERSION="0.1.0"; SPHERE="hydrosphere"; PHASES=("simulation_tick","generation_initial")
DEPENDS_ON=(); PROVIDES=("hydrosphere.vent_heat_flux",); READS=("static.ocean_mask",); WRITES=("diagnostic.hydrosphere.vent_heat_flux_wm2",)
PARAMETERS={"enabled":True,"vent_wm2":0.02}
def activate(ctx): return True
def _emit(ctx):
    st=ctx.state; ocean=_get(st,"static","ocean_mask")
    if ocean is None: return
    v=float(ctx.params.get("vent_wm2",0.02))
    out=[[v if bool(ocean[j][i]) else 0.0 for i in range(len(ocean[0]))] for j in range(len(ocean))]
    st.setdefault("layers",{}).setdefault("diagnostic",{})["hydrosphere.vent_heat_flux_wm2"]={"kind":"scalar","units":"W/m2","data":out,"proxy":True}
def _get(s,l,f):
    o=s.get("layers",{}).get(l,{}).get(f); return o.get("data") if isinstance(o,dict) else None
def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
