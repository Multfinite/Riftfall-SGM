"""Atmosphere phenomenon plugin: terrain influence on wind (mountains/hills/depressions).

Uses terrain features (if present) or elevation directly.
"""
from __future__ import annotations

ID = "atmosphere.terrain_wind"
NAME = "TerrainWindInfluence"
VERSION = "0.1.0"
SPHERE = "atmosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ("lithosphere.terrain_features",)
PROVIDES = ("atmosphere.wind_u_ms", "atmosphere.wind_v_ms")
READS = ("atmosphere.wind_u_ms","atmosphere.wind_v_ms","static.elevation_m","diagnostic.terrain.roughness")
WRITES = ("atmosphere.wind_u_ms","atmosphere.wind_v_ms","diagnostic.atmosphere.wind_terrain_applied")
PARAMETERS = {"enabled": True, "drag_per_roughness": 0.35}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def _emit(ctx):
    st = ctx.state
    u = _get(st, "initial", "atmosphere.wind_u_ms")
    v = _get(st, "initial", "atmosphere.wind_v_ms")
    rough = _get(st, "diagnostic", "terrain.roughness")
    elev = _get(st, "static", "elevation_m")
    if u is None or v is None:
        # no wind field in state yet; nothing to modify
        st.setdefault("layers", {}).setdefault("diagnostic", {})["atmosphere.wind_terrain_applied"] = {"kind":"table","units":"","data":{"applied":False,"reason":"no_wind_fields"}}
        return
    ny=len(u); nx=len(u[0]) if ny else 0
    outu=[]; outv=[]
    k=float(getattr(ctx,'params',PARAMETERS).get('drag_per_roughness',0.35))
    for j in range(ny):
        ru=[]; rv=[]
        for i in range(nx):
            rf = float(rough[j][i]) if rough is not None else (0.2 if elev is not None and float(elev[j][i])>1000 else 0.05)
            drag = 1.0/(1.0 + k*max(0.0, rf))
            ru.append(float(u[j][i])*drag)
            rv.append(float(v[j][i])*drag)
        outu.append(ru); outv.append(rv)
    init = st.setdefault("layers", {}).setdefault("initial", {})
    init["atmosphere.wind_u_ms"] = {"kind":"scalar","units":"m/s","data":outu,"proxy":True}
    init["atmosphere.wind_v_ms"] = {"kind":"scalar","units":"m/s","data":outv,"proxy":True}
    st.setdefault("layers", {}).setdefault("diagnostic", {})["atmosphere.wind_terrain_applied"] = {"kind":"table","units":"","data":{"applied":True,"drag_per_roughness":k},"proxy":True}


def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
