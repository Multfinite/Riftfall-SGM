"""Atmosphere phenomenon plugin: precipitation (rain/storm carrier proxy)."""
from __future__ import annotations
ID="atmosphere.precipitation"; NAME="Precipitation"; VERSION="0.1.0"; SPHERE="atmosphere"; PHASES=("simulation_tick",)
DEPENDS_ON=("atmosphere.clouds",); PROVIDES=("atmosphere.precipitation_rate_mm_day",); READS=("atmosphere.cloud_fraction","atmosphere.surface_temp_c"); WRITES=("diagnostic.atmosphere.precipitation_rate_mm_day",)
PARAMETERS={"enabled":True,"base_mm_day":5.0}
def activate(ctx): return True
def _get(s,l,f):
    o=s.get("layers",{}).get(l,{}).get(f); return o.get("data") if isinstance(o,dict) else None
def step(ctx):
    st=ctx.state; c=_get(st,"initial","atmosphere.cloud_fraction"); t=_get(st,"initial","atmosphere.surface_temp_c")
    if c is None: return
    out=[]
    for j,row in enumerate(c):
        rr=[]
        for i,cv in enumerate(row):
            tv=float(t[j][i]) if t is not None else 15.0
            rate=max(0.0, float(ctx.params.get("base_mm_day",5.0))*max(0.0,float(cv)-0.2)*(1.0+max(0.0,tv)/60.0))
            rr.append(rate)
        out.append(rr)
    st.setdefault("layers",{}).setdefault("diagnostic",{})["atmosphere.precipitation_rate_mm_day"]={"kind":"scalar","units":"mm/day","data":out,"proxy":True}
