"""Example resource plugin (real kind): iron ore potential (extensible domain, Q5)."""
from __future__ import annotations
ID="resources.iron_ore"; NAME="IronOrePotential"; VERSION="0.1.0"; SPHERE="resources"; PHASES=("simulation_tick","generation_initial")
DEPENDS_ON=(); PROVIDES=("resources.iron_ore_potential",); READS=("static.lithosphere.province_type","static.lithosphere.crust_age_s"); WRITES=("diagnostic.resources.iron_ore_potential",)
PARAMETERS={"enabled":True}
def activate(ctx): return True
def _get(s,c,f):
    v=(s.get("layers",{}).get(c,{}) or {}).get(f); return v.get("data") if isinstance(v,dict) else None
def _mean(g,d=0.0):
    if not isinstance(g,list): return d
    vals=[float(x) for row in g for x in (row if isinstance(row,list) else [row]) if isinstance(x,(int,float))]
    return (sum(vals)/len(vals)) if vals else d
def _emit(ctx):
    st=ctx.state; prov=_get(st,"static","lithosphere.province_type"); age=_get(st,"static","lithosphere.crust_age_s")
    p=0.1 + (0.25 if _mean(age,0.0)>0 else 0.0)
    # crude: cratons/old provinces -> higher [Г]
    if isinstance(prov,list):
        flat=[str(x) for row in prov for x in (row if isinstance(row,list) else [row])]
        if any(x in ("craton","shield") for x in flat): p+=0.2
    p=max(0.0,min(1.0,p))
    st.setdefault("layers",{}).setdefault("diagnostic",{})["resources.iron_ore_potential"]={"kind":"scalar","units":"1","data":p,"proxy":True,"resource_kind":"iron_ore","real_world_example":True}
def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
