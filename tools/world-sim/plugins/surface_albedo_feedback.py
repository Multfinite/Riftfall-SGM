"""Builtin SIM plugin: surface albedo feedback proxy (surface/cryosphere)."""
from __future__ import annotations

ID = "surface.albedo_feedback"
NAME = "SurfaceAlbedoFeedback"
VERSION = "0.1.0"
SPHERE = "surface"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("cryosphere.sea_ice", "hydrosphere.soil_moisture_bucket")
PROVIDES = ("surface.albedo",)
READS = ("surface.albedo", "cryosphere.sea_ice_fraction", "hydrology.soil_moisture_m", "static.ocean_mask")
WRITES = ("surface.albedo",)
PARAMETERS = {"enabled": True}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def step(ctx):
    st = ctx.state
    albedo = _get(st, "diagnostic", "surface.albedo")
    ice = _get(st, "initial", "cryosphere.sea_ice_fraction")
    soil = _get(st, "initial", "hydrology.soil_moisture_m")
    ocean = _get(st, "static", "ocean_mask")
    if albedo is None:
        # try to bootstrap from ocean mask
        if ocean is None:
            return
        albedo = [[0.06 if ocean[j][i] else 0.2 for i in range(len(ocean[0]))] for j in range(len(ocean))]
    ny = len(albedo); nx = len(albedo[0]) if ny else 0
    out=[]
    for j in range(ny):
        row=[]
        for i in range(nx):
            a = float(albedo[j][i])
            is_ocean = bool(ocean[j][i]) if ocean is not None else False
            if is_ocean:
                icef = float(ice[j][i]) if ice is not None else 0.0
                a = 0.06 * (1.0 - icef) + 0.6 * icef
            else:
                s = float(soil[j][i]) if soil is not None else 0.05
                # wetter soil slightly darker
                a = max(0.08, min(0.45, 0.25 - 0.4 * s))
            row.append(a)
        out.append(row)
    st.setdefault("layers", {}).setdefault("diagnostic", {})["surface.albedo"] = {"kind":"scalar","units":"1","data":out,"proxy":True}
