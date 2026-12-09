"""Builtin SIM plugin: soil moisture bucket proxy (hydrosphere/surface)."""
from __future__ import annotations

ID = "hydrosphere.soil_moisture_bucket"
NAME = "SoilMoistureBucket"
VERSION = "0.1.0"
SPHERE = "hydrosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.temperature_relaxation",)
PROVIDES = ("hydrology.soil_moisture_m",)
READS = ("hydrology.soil_moisture_m", "atmosphere.surface_temp_c", "atmosphere.cloud_fraction", "static.ocean_mask")
WRITES = ("hydrology.soil_moisture_m",)
PARAMETERS = {"enabled": True, "capacity_m": 0.2, "rain_gain": 0.01, "evap_loss": 0.008}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def step(ctx):
    st = ctx.state
    soil = _get(st, "initial", "hydrology.soil_moisture_m")
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    clouds = _get(st, "initial", "atmosphere.cloud_fraction")
    ocean = _get(st, "static", "ocean_mask")
    if temp is None:
        return
    ny = len(temp); nx = len(temp[0]) if ny else 0
    cap = float(ctx.params.get("capacity_m", 0.2))
    rain_gain = float(ctx.params.get("rain_gain", 0.01))
    evap_loss = float(ctx.params.get("evap_loss", 0.008))
    out = []
    for j in range(ny):
        row = []
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else False
            if is_ocean:
                row.append(0.0)
                continue
            s = float(soil[j][i]) if soil is not None else 0.05
            t = float(temp[j][i])
            c = float(clouds[j][i]) if clouds is not None else 0.3
            precip = rain_gain * max(0.0, c - 0.2)
            evap = evap_loss * max(0.0, (t + 20.0) / 60.0) * (1.0 - 0.5 * c)
            s = min(cap, max(0.0, s + precip - evap))
            row.append(s)
        out.append(row)
    st.setdefault("layers", {}).setdefault("initial", {})["hydrology.soil_moisture_m"] = {"kind":"scalar","units":"m","data":out,"proxy":True}
