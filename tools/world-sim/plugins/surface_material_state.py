"""Surface phenomenon plugin: material/state classes (ice/water/rock/soil proxy)."""
from __future__ import annotations
ID="surface.material_state"; NAME="SurfaceMaterialState"; VERSION="0.1.0"; SPHERE="surface"; PHASES=("simulation_tick","generation_initial")
DEPENDS_ON=("cryosphere.sea_ice" if False else ()); PROVIDES=("surface.material_class",); READS=("static.ocean_mask","cryosphere.sea_ice_fraction","hydrology.soil_moisture_m"); WRITES=("diagnostic.surface.material_class",)
PARAMETERS={"enabled":True}
# class codes: 0=ocean_water,1=sea_ice,2=rock_or_soil,3=wet_soil
def activate(ctx): return True
def _get(s,l,f):
    o=s.get("layers",{}).get(l,{}).get(f); return o.get("data") if isinstance(o,dict) else None
def _shape(g):
    if not isinstance(g, (list, tuple)) or not g or not isinstance(g[0], (list, tuple)): return (0,0)
    return (len(g), len(g[0]))

def _checked(ctx, value, field, ny, nx):
    """Return a 2D input only when it matches the driving grid; else report why."""
    if value is None: return None
    vy, vx = _shape(value)
    if vy == 0 or vx == 0:
        ctx.degrade("empty-grid", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    if (vy, vx) != (ny, nx):
        ctx.degrade("shape-mismatch", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    return value

def _emit(ctx):
    st=ctx.state; ocean=_get(st,"static","ocean_mask")
    if ocean is None:
        ctx.skip("missing-input", field="static.ocean_mask")
        return
    ny,nx=_shape(ocean)
    if ny==0 or nx==0:
        ctx.skip("empty-grid", field="static.ocean_mask", actual=[ny, nx])
        return
    ice=_checked(ctx, _get(st,"initial","cryosphere.sea_ice_fraction"), "initial.cryosphere.sea_ice_fraction", ny, nx)
    soil=_checked(ctx, _get(st,"initial","hydrology.soil_moisture_m"), "initial.hydrology.soil_moisture_m", ny, nx)
    out=[]
    for j in range(ny):
        row=[]
        for i in range(nx):
            if bool(ocean[j][i]):
                icef=float(ice[j][i]) if ice is not None else 0.0
                row.append(1 if icef>=0.5 else 0)
            else:
                s=float(soil[j][i]) if soil is not None else 0.05
                row.append(3 if s>0.12 else 2)
        out.append(row)
    st.setdefault("layers",{}).setdefault("diagnostic",{})["surface.material_class"]={"kind":"mask","units":"code","data":out,"proxy":True}
def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
