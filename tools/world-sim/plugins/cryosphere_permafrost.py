"""Builtin SIM plugin: permafrost fraction, active layer and glacier mask proxy (cryosphere)."""
from __future__ import annotations

ID = "cryosphere.permafrost"
NAME = "Permafrost"
VERSION = "0.1.0"
SPHERE = "cryosphere"
PHASES = ("simulation_tick", "generation_initial")
DEPENDS_ON = ()
PROVIDES = ("cryosphere.permafrost_fraction", "cryosphere.active_layer_depth_m", "cryosphere.glacier_mask")
READS = ("initial.atmosphere.surface_temp_c", "static.elevation_m")
WRITES = (
    "diagnostic.cryosphere.permafrost_fraction",
    "diagnostic.cryosphere.active_layer_depth_m",
    "diagnostic.cryosphere.glacier_mask",
    "diagnostic.cryosphere.permafrost_meta",
)
PARAMETERS = {
    "enabled": True,
    "full_permafrost_c": -2.0,
    "no_permafrost_c": 0.0,
    "active_layer_base_m": 2.0,
    "active_layer_min_factor": 0.2,
    "active_layer_temp_floor_c": -10.0,
    "active_layer_temp_opt_c": 10.0,
    "glacier_permafrost_min": 0.8,
    "sea_level_m": 0.0,
    "glacier_elev_offset_m": 1000.0,
}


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


def _clamp01(x):
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def step(ctx):
    st = ctx.state
    p = ctx.params
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    if temp is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(temp)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    elev = _checked(ctx, _get(st, "static", "elevation_m"), "static.elevation_m", ny, nx)
    if elev is None:
        ctx.degrade("missing-input", field="static.elevation_m", action="glacier_mask zero")

    full_c = float(p.get("full_permafrost_c", -2.0))
    none_c = float(p.get("no_permafrost_c", 0.0))
    span = max(1e-9, none_c - full_c)
    base_m = max(0.0, float(p.get("active_layer_base_m", 2.0)))
    min_factor = _clamp01(float(p.get("active_layer_min_factor", 0.2)))
    t_floor = float(p.get("active_layer_temp_floor_c", -10.0))
    t_opt = float(p.get("active_layer_temp_opt_c", 10.0))
    glacier_min = _clamp01(float(p.get("glacier_permafrost_min", 0.8)))
    sea_level = float(p.get("sea_level_m", 0.0))
    elev_offset = float(p.get("glacier_elev_offset_m", 1000.0))

    permafrost = []
    active = []
    glacier = []
    total_f = 0.0
    glacier_cells = 0
    for j in range(ny):
        frow = []
        arow = []
        grow = []
        for i in range(nx):
            t = float(temp[j][i])
            frac = _clamp01((none_c - t) / span)
            t_factor = _clamp01((t - t_floor) / max(1e-9, t_opt - t_floor))
            active_m = base_m * max(min_factor, t_factor)
            is_glacier = 0
            if frac > glacier_min and elev is not None and float(elev[j][i]) > sea_level + elev_offset:
                is_glacier = 1
            if is_glacier:
                glacier_cells += 1
            total_f += frac
            frow.append(frac)
            arow.append(active_m)
            grow.append(is_glacier)
        permafrost.append(frow)
        active.append(arow)
        glacier.append(grow)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["cryosphere.permafrost_fraction"] = {"kind": "scalar", "units": "1", "data": permafrost, "proxy": True}
    diag["cryosphere.active_layer_depth_m"] = {"kind": "scalar", "units": "m", "data": active, "proxy": True}
    diag["cryosphere.glacier_mask"] = {"kind": "mask", "units": "1", "data": glacier,
                                       "legend": {"0": "no glacier", "1": "glacier"}, "proxy": True}
    mean_f = total_f / float(ny * nx)
    diag["cryosphere.permafrost_meta"] = {"kind": "meta", "units": "1", "data": {
        "mode": "proxy",
        "full_permafrost_c": full_c,
        "no_permafrost_c": none_c,
        "glacier_permafrost_min": glacier_min,
        "glacier_level_m": sea_level + elev_offset,
        "cells": ny * nx,
        "glacier_cells": glacier_cells,
        "mean_permafrost": round(mean_f, 6),
        "inputs": {"temperature": True, "elevation": elev is not None},
    }, "proxy": True}
    ctx.fluxes["cryosphere.permafrost_mean"] = mean_f
    ctx.fluxes["cryosphere.glacier_fraction"] = glacier_cells / float(ny * nx)


def init_state(ctx):
    step(ctx)
