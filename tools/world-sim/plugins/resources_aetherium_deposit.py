"""Example resource plugin (non-real kind): aetherium deposit potential (Q5 extensibility)."""
from __future__ import annotations
ID="resources.aetherium_deposit"; NAME="AetheriumDepositPotential"; VERSION="0.1.0"; SPHERE="resources"; PHASES=("simulation_tick","generation_initial")
DEPENDS_ON=(); PROVIDES=("resources.aetherium_potential",); READS=("diagnostic.lithosphere.boundary_type","initial.energy.heat_flow_wm2"); WRITES=("diagnostic.resources.aetherium_potential",)
PARAMETERS={"enabled":True}
def activate(ctx): return True
def _get(s,c,f):
    v=(s.get("layers",{}).get(c,{}) or {}).get(f); return v.get("data") if isinstance(v,dict) else None
def _mean(g,d=0.0):
    if not isinstance(g,list): return d
    vals=[float(x) for row in g for x in (row if isinstance(row,list) else [row]) if isinstance(x,(int,float))]
    return (sum(vals)/len(vals)) if vals else d
def _emit(ctx):
    st=ctx.state; boundary=_get(st,"diagnostic","lithosphere.boundary_type"); heat=_get(st,"initial","energy.heat_flow_wm2")
    p=0.05 + (0.15 if _mean(heat,0.0)>0.1 else 0.0)
    if isinstance(boundary,list):
        flat=[str(x) for row in boundary for x in (row if isinstance(row,list) else [row])]
        if any(x not in ("0","none","unknown","undefined") for x in flat): p+=0.2
    p=max(0.0,min(1.0,p))
    st.setdefault("layers",{}).setdefault("diagnostic",{})["resources.aetherium_potential"]={"kind":"scalar","units":"1","data":p,"proxy":True,"resource_kind":"aetherium","real_world_example":False}
def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
