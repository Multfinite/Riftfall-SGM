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
    state = ctx.state
    t = _get_data(state, "initial", "atmosphere.surface_temp_c")
    if t is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(t)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    relax = float(getattr(ctx, "params", {}).get("relaxation", PARAMETERS["relaxation"]))
    forcing = _checked(ctx, _get_data(state, "diagnostic", "energy.solar_forcing_wm2"),
                       "diagnostic.energy.solar_forcing_wm2", ny, nx)
    clouds = _checked(ctx, _get_data(state, "initial", "atmosphere.cloud_fraction"),
                      "initial.atmosphere.cloud_fraction", ny, nx)
    albedo = _checked(ctx, _get_data(state, "diagnostic", "surface.albedo"),
                      "diagnostic.surface.albedo", ny, nx)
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
