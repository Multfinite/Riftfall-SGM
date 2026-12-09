"""Lithosphere/topography phenomenon plugin: terrain entities (mountains/hills/depressions).

Registers terrain features as explicit domain entities derived from elevation.
"""
from __future__ import annotations

ID = "lithosphere.terrain_features"
NAME = "TerrainFeatures"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("terrain.class", "terrain.slope", "terrain.roughness")
READS = ("static.elevation_m",)
WRITES = ("diagnostic.terrain.class", "diagnostic.terrain.slope", "diagnostic.terrain.roughness")
PARAMETERS = {"enabled": True, "mountain_m": 1500.0, "hill_m": 300.0, "depression_m": -50.0}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def _to_grid(data):
    if data is None:
        return None
    # list of rows
    if isinstance(data, list) and data and isinstance(data[0], list):
        return data
    return None


def _to_cell_grid(elev, grid):
    ny = len(elev); nx = len(elev[0]) if ny else 0
    gny = int((grid or {}).get("ny") or 0)
    gnx = int((grid or {}).get("nx") or 0)
    # node grid (ny+1 x nx+1) -> cell grid (ny x nx)
    if gny and gnx and ny == gny + 1 and nx == gnx + 1:
        out = []
        for j in range(gny):
            row = []
            for i in range(gnx):
                row.append((float(elev[j][i]) + float(elev[j][i+1]) + float(elev[j+1][i]) + float(elev[j+1][i+1])) / 4.0)
            out.append(row)
        return out
    return elev


def _compute(state, params):
    elev = _to_grid(_get(state, "static", "elevation_m"))
    if elev is None:
        return None
    elev = _to_cell_grid(elev, state.get("grid"))
    ny = len(elev); nx = len(elev[0]) if ny else 0
    mountain_m = float(params.get("mountain_m", 1500.0))
    hill_m = float(params.get("hill_m", 300.0))
    depression_m = float(params.get("depression_m", -50.0))
    cls = []
    slope = []
    rough = []
    for j in range(ny):
        cls_row=[]; slope_row=[]; rough_row=[]
        for i in range(nx):
            h = float(elev[j][i])
            # simple neighborhood slope proxy
            hL = float(elev[j][i-1]) if i>0 else h
            hR = float(elev[j][i+1]) if i+1<nx else h
            hU = float(elev[j-1][i]) if j>0 else h
            hD = float(elev[j+1][i]) if j+1<ny else h
            sl = ((hR-hL)**2 + (hD-hU)**2) ** 0.5
            if h >= mountain_m:
                c = 3  # mountain/high mountain
            elif h >= hill_m:
                c = 2  # hill/highland
            elif h <= depression_m:
                c = -1 # depression/basin
            else:
                c = 1  # plain/lowland
            cls_row.append(c)
            slope_row.append(sl)
            rough_row.append(min(1.0, sl/500.0 + (0.2 if c==3 else 0.1 if c==2 else 0.0)))
        cls.append(cls_row); slope.append(slope_row); rough.append(rough_row)
    return cls, slope, rough


def _emit(ctx):
    out = _compute(ctx.state, getattr(ctx, "params", PARAMETERS))
    if out is None:
        return
    cls, slope, rough = out
    diag = ctx.state.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["terrain.class"] = {"kind":"mask","units":"code","data":cls,"legend":{"-1":"depression/basin","1":"plain/lowland","2":"hill/highland","3":"mountain"},"proxy":True}
    diag["terrain.slope"] = {"kind":"scalar","units":"m_per_cell","data":slope,"proxy":True}
    diag["terrain.roughness"] = {"kind":"scalar","units":"1","data":rough,"proxy":True}


def init_state(ctx): _emit(ctx)
def step(ctx): _emit(ctx)
