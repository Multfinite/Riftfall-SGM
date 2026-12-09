"""Builtin SIM plugin: atmosphere phenomena event stubs (storms/cyclones/acid rain etc.).

Registers phenomenon hooks and emits event records; physics is placeholder/proxy.
"""
from __future__ import annotations

ID = "atmosphere.phenomena_events"
NAME = "AtmospherePhenomenaEvents"
VERSION = "0.1.0"
SPHERE = "atmosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.temperature_relaxation", "hydrosphere.soil_moisture_bucket")
PROVIDES = ("atmosphere.events",)
READS = ("atmosphere.surface_temp_c", "atmosphere.cloud_fraction", "hydrology.soil_moisture_m")
WRITES = ("diagnostic.atmosphere.events",)
PARAMETERS = {
    "enabled": True,
    "enable_storms": True,
    "enable_cyclones": True,
    "enable_acid_rain": False,
    "enable_toxic_rain": False,
}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def step(ctx):
    st = ctx.state
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    clouds = _get(st, "initial", "atmosphere.cloud_fraction")
    soil = _get(st, "initial", "hydrology.soil_moisture_m")
    events = []
    if temp is None:
        return
    ny=len(temp); nx=len(temp[0]) if ny else 0
    # cheap detectors
    hot_wet=0; cold=0
    for j in range(ny):
        for i in range(nx):
            t=float(temp[j][i]); c=float(clouds[j][i]) if clouds else 0.0; s=float(soil[j][i]) if soil else 0.0
            if t>28 and c>0.6 and s>0.08: hot_wet+=1
            if t<-10: cold+=1
    total=max(1, ny*nx)
    if ctx.params.get("enable_storms", True) and hot_wet/total > 0.05:
        events.append({"type":"storm_system", "intensity": min(1.0, hot_wet/total*5), "proxy":True})
    if ctx.params.get("enable_cyclones", True) and hot_wet/total > 0.1:
        events.append({"type":"cyclone_risk", "intensity": min(1.0, hot_wet/total*3), "proxy":True})
    if ctx.params.get("enable_acid_rain", False):
        events.append({"type":"acid_rain", "intensity":0.0, "enabled":False, "proxy":True})
    if ctx.params.get("enable_toxic_rain", False):
        events.append({"type":"toxic_rain", "intensity":0.0, "enabled":False, "proxy":True})
    st.setdefault("layers", {}).setdefault("diagnostic", {})["atmosphere.events"] = {"kind":"table","units":"","data":events,"proxy":True}
