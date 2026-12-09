"""Builtin SIM plugin: simple temperature relaxation (atmosphere/energy coupling)."""
from __future__ import annotations

ID = "atmosphere.temperature_relaxation"
NAME = "TemperatureRelaxation"
VERSION = "0.1.0"
SPHERE = "atmosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("energy.solar_insolation",)
PROVIDES = ("atmosphere.surface_temp_c",)
READS = ("atmosphere.surface_temp_c", "energy.solar_forcing_wm2", "atmosphere.cloud_fraction", "surface.albedo")
WRITES = ("atmosphere.surface_temp_c",)
PARAMETERS = {"enabled": True, "relaxation": 0.05}


def activate(ctx):
    return True


def _get_data(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    if isinstance(obj, dict):
        return obj.get("data")
    return None


def step(ctx):
    state = ctx.state
    t = _get_data(state, "initial", "atmosphere.surface_temp_c")
    if t is None:
        return
    forcing = _get_data(state, "diagnostic", "energy.solar_forcing_wm2")
    clouds = _get_data(state, "initial", "atmosphere.cloud_fraction")
    albedo = _get_data(state, "diagnostic", "surface.albedo")
    relax = float(getattr(ctx, "params", {}).get("relaxation", PARAMETERS["relaxation"]))
    ny = len(t); nx = len(t[0]) if ny else 0
    out = []
    for j in range(ny):
        row = []
        for i in range(nx):
            cur = float(t[j][i])
            f = float(forcing[j][i]) if forcing is not None else 200.0
            c = float(clouds[j][i]) if clouds is not None else 0.3
            a = float(albedo[j][i]) if albedo is not None else 0.2
            # toy equilibrium: warmer with forcing, cooler with albedo/clouds
            target = (f * (1.0 - a) * (1.0 - 0.2 * c) / 4.0 / 5.67e-8) ** 0.25 - 273.15
            target = max(-120.0, min(120.0, target))
            row.append(cur + relax * (target - cur))
        out.append(row)
    state["layers"]["initial"]["atmosphere.surface_temp_c"]["data"] = out
