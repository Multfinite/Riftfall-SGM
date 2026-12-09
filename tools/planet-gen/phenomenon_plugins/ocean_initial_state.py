from __future__ import annotations
import numpy as np

ID = "ocean.initial_state"
NAME = "OceanInitialState"
VERSION = "0.1.0"
SPHERE = "hydrosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("ocean.mixed_layer_depth_m", "ocean.mixed_layer_temp_c")
READS = ("initial.ocean.sst_c", "static.ocean_mask")
WRITES = ("ocean.mixed_layer_depth_m", "ocean.mixed_layer_temp_c")
PARAMETERS = {"enabled": True, "mixed_layer_depth_m": 50.0}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def init_state(ctx):
    st = ctx.state
    sst = _get(st, "initial", "ocean.sst_c")
    ocean = _get(st, "static", "ocean_mask")
    if sst is None:
        return
    sst_arr = np.asarray(sst, dtype=np.float32)
    ocean_arr = np.asarray(ocean, dtype=np.uint8) if ocean is not None else np.ones_like(sst_arr, dtype=np.uint8)
    depth = np.where(ocean_arr > 0, float(PARAMETERS["mixed_layer_depth_m"]), 0.0).astype(np.float32)
    init = st.setdefault("layers", {}).setdefault("initial", {})
    init["ocean.mixed_layer_depth_m"] = {"kind":"scalar","units":"m","data":depth.tolist(),"proxy":True}
    init["ocean.mixed_layer_temp_c"] = {"kind":"scalar","units":"C","data":sst_arr.tolist(),"proxy":True}
