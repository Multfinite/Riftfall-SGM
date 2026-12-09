from __future__ import annotations
import numpy as np

ID = "hydrosphere.initial_state"
NAME = "HydrosphereInitialState"
VERSION = "0.1.0"
SPHERE = "hydrosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("hydrology.soil_moisture_m")
READS = ("diagnostic.atmosphere.precipitation_mm_year", "diagnostic.atmosphere.evaporation_mm_year", "static.ocean_mask")
WRITES = ("hydrology.soil_moisture_m")
PARAMETERS = {"enabled": True}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def init_state(ctx):
    st = ctx.state
    p = _get(st, "diagnostic", "atmosphere.precipitation_mm_year")
    e = _get(st, "diagnostic", "atmosphere.evaporation_mm_year")
    ocean = _get(st, "static", "ocean_mask")
    if p is None or e is None:
        return
    parr = np.asarray(p, dtype=np.float32)
    earr = np.asarray(e, dtype=np.float32)
    ocean_arr = np.asarray(ocean, dtype=np.uint8) if ocean is not None else np.zeros_like(parr, dtype=np.uint8)
    soil = np.where(ocean_arr > 0, 0.0, np.clip((parr - earr) / 2000.0 + 0.25, 0.0, 1.0) * 0.2).astype(np.float32)
    st.setdefault("layers", {}).setdefault("initial", {})["hydrology.soil_moisture_m"] = {"kind":"scalar","units":"m","data":soil.tolist(),"proxy":True}
