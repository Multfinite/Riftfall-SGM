from __future__ import annotations
import numpy as np

ID = "biosphere.vegetation_cover_initial"
NAME = "VegetationCoverInitial"
VERSION = "0.1.0"
SPHERE = "biosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ("hydrosphere.initial_state",)
PROVIDES = ("biosphere.vegetation_cover",)
READS = ("initial.atmosphere.surface_temp_c", "initial.hydrology.soil_moisture_m", "static.ocean_mask")
WRITES = ("biosphere.vegetation_cover")
PARAMETERS = {"enabled": True}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def init_state(ctx):
    st = ctx.state
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    soil = _get(st, "initial", "hydrology.soil_moisture_m")
    ocean = _get(st, "static", "ocean_mask")
    if temp is None:
        return
    t = np.asarray(temp, dtype=np.float32)
    s = np.asarray(soil, dtype=np.float32) if soil is not None else np.full_like(t, 0.05)
    oc = np.asarray(ocean, dtype=np.uint8) if ocean is not None else np.zeros_like(t, dtype=np.uint8)
    temp_factor = np.clip(1.0 - np.abs(t - 22.0) / 40.0, 0.0, 1.0)
    moist_factor = np.clip(s / 0.15, 0.0, 1.0)
    veg = np.where(oc > 0, 0.0, np.clip(temp_factor * moist_factor, 0.0, 1.0)).astype(np.float32)
    st.setdefault("layers", {}).setdefault("initial", {})["biosphere.vegetation_cover"] = {"kind":"scalar","units":"1","data":veg.tolist(),"proxy":True}
