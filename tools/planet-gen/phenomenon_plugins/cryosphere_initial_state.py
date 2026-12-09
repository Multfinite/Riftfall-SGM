from __future__ import annotations
import numpy as np

ID = "cryosphere.initial_state"
NAME = "CryosphereInitialState"
VERSION = "0.1.0"
SPHERE = "cryosphere"
PHASES = ("generation_initial",)
DEPENDS_ON = ()
PROVIDES = ("cryosphere.sea_ice_fraction", "cryosphere.snow_swe_m")
READS = ("initial.atmosphere.surface_temp_c", "static.ocean_mask")
WRITES = ("cryosphere.sea_ice_fraction", "cryosphere.snow_swe_m")
PARAMETERS = {"enabled": True}


def activate(ctx):
    return True


def _get_data(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def init_state(ctx):
    st = ctx.state
    t = _get_data(st, "initial", "atmosphere.surface_temp_c")
    ocean = _get_data(st, "static", "ocean_mask")
    if t is None:
        return
    tarr = np.asarray(t, dtype=np.float32)
    ocean_arr = np.asarray(ocean, dtype=np.uint8) if ocean is not None else np.zeros_like(tarr, dtype=np.uint8)
    sea_ice = np.where(ocean_arr > 0, np.clip((-2.0 - tarr) / 10.0, 0.0, 1.0), 0.0).astype(np.float32)
    snow = np.where(ocean_arr > 0, 0.0, np.clip((-tarr) / 20.0, 0.0, 1.0) * 0.05).astype(np.float32)
    init = st.setdefault("layers", {}).setdefault("initial", {})
    init["cryosphere.sea_ice_fraction"] = {"kind":"scalar","units":"1","data":sea_ice.tolist(),"proxy":True}
    init["cryosphere.snow_swe_m"] = {"kind":"scalar","units":"m","data":snow.tolist(),"proxy":True}
