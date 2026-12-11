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


def _shape(g):
    if not isinstance(g, (list, tuple)) or not g or not isinstance(g[0], (list, tuple)):
        return (0, 0)
    return (len(g), len(g[0]))


def _checked(ctx, value, field, ny, nx):
    """Return a 2D input only when it matches the driving grid; else report why."""
    if value is None:
        return None
    vy, vx = _shape(value)
    if vy == 0 or vx == 0:
        ctx.degrade("empty-grid", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    if (vy, vx) != (ny, nx):
        ctx.degrade("shape-mismatch", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    return value


def step(ctx):
    st = ctx.state
    albedo = _get(st, "diagnostic", "surface.albedo")
    ocean = _get(st, "static", "ocean_mask")
    if albedo is None:
        # try to bootstrap from ocean mask, but report that the primary input was absent
        if ocean is None:
            ctx.skip("missing-input", field="diagnostic.surface.albedo",
                     fallback="static.ocean_mask unavailable")
            return
        oy, ox = _shape(ocean)
        if oy == 0 or ox == 0:
            ctx.skip("empty-grid", field="static.ocean_mask", actual=[oy, ox],
                     fallback_for="diagnostic.surface.albedo")
            return
        ctx.degrade("input-bootstrap", field="diagnostic.surface.albedo", from_field="static.ocean_mask")
        albedo = [[0.06 if ocean[j][i] else 0.2 for i in range(ox)] for j in range(oy)]
    ny, nx = _shape(albedo)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="diagnostic.surface.albedo", actual=[ny, nx])
        return
    ocean = _checked(ctx, ocean, "static.ocean_mask", ny, nx)
    ice = _checked(ctx, _get(st, "initial", "cryosphere.sea_ice_fraction"),
                   "initial.cryosphere.sea_ice_fraction", ny, nx)
    soil = _checked(ctx, _get(st, "initial", "hydrology.soil_moisture_m"),
                    "initial.hydrology.soil_moisture_m", ny, nx)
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
