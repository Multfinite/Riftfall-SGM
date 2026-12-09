"""Atmosphere phenomenon plugin: moisture/cloud advection proxy by wind (terrain-aware wind)."""
from __future__ import annotations

import math

ID = "atmosphere.moisture_advection"
NAME = "MoistureAdvection"
VERSION = "0.1.1"
SPHERE = "atmosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.terrain_wind",)
PROVIDES = ("atmosphere.precipitable_water_mm", "atmosphere.cloud_fraction")
READS = ("atmosphere.precipitable_water_mm", "atmosphere.cloud_fraction", "atmosphere.wind_u_ms", "atmosphere.wind_v_ms")
WRITES = ("atmosphere.precipitable_water_mm", "atmosphere.cloud_fraction", "diagnostic.atmosphere.moisture_advection")
PARAMETERS = {"enabled": True, "mix": 0.25, "max_cells": 1.5}


def activate(ctx):
    return True


def _get(s, l, f):
    o = s.get("layers", {}).get(l, {}).get(f)
    return o.get("data") if isinstance(o, dict) else None


def _set(s, l, f, data, units, kind="scalar", proxy=True):
    s.setdefault("layers", {}).setdefault(l, {})[f] = {"kind": kind, "units": units, "data": data, "proxy": proxy}


def _sample(field, y, x):
    ny = len(field); nx = len(field[0]) if ny else 0
    if ny == 0 or nx == 0:
        return 0.0
    # periodic longitude, clamped latitude
    yy = min(ny - 1, max(0, int(round(y))))
    xx = int(round(x)) % nx
    return float(field[yy][xx])


def _advect(field, u, v, dt_seconds, lat_deg_rows, radius_m, mix, max_cells):
    ny = len(field); nx = len(field[0]) if ny else 0
    if ny == 0 or nx == 0 or u is None or v is None:
        return field, {"applied": False}
    out = []
    max_shift = 0.0
    for j in range(ny):
        row = []
        lat = float(lat_deg_rows[j]) if lat_deg_rows else (90.0 - (j + 0.5) * 180.0 / ny)
        dx_m = 2.0 * math.pi * radius_m * max(0.1, math.cos(math.radians(lat))) / nx
        dy_m = math.pi * radius_m / ny
        for i in range(nx):
            uu = float(u[j][i])
            vv = float(v[j][i])
            di = (uu * dt_seconds / dx_m) if dx_m > 0 else 0.0
            dj = -(vv * dt_seconds / dy_m) if dy_m > 0 else 0.0  # v northward, row index increases southward
            di = max(-max_cells, min(max_cells, di))
            dj = max(-max_cells, min(max_cells, dj))
            max_shift = max(max_shift, abs(di), abs(dj))
            src = _sample(field, j - dj, i - di)
            cur = float(field[j][i])
            row.append((1.0 - mix) * cur + mix * src)
        out.append(row)
    return out, {"applied": True, "maxShiftCells": max_shift, "mix": mix}


def _grid_shape(g):
    if not isinstance(g, list) or not g or not isinstance(g[0], list):
        return (0, 0)
    return (len(g), len(g[0]))


def step(ctx):
    st = ctx.state
    u = _get(st, "initial", "atmosphere.wind_u_ms")
    v = _get(st, "initial", "atmosphere.wind_v_ms")
    if u is None or v is None or _grid_shape(u) == (0, 0) or _grid_shape(v) == (0, 0):
        st.setdefault("layers", {}).setdefault("diagnostic", {})["atmosphere.moisture_advection"] = {"kind":"table","units":"","data":{"applied":False,"reason":"no_wind"}}
        return
    params = getattr(ctx, "params", PARAMETERS)
    mix = float(params.get("mix", 0.25))
    max_cells = float(params.get("max_cells", 1.5))
    dt = float(getattr(ctx, "dt_seconds", 86400) or 86400)
    radius = float(((st.get("meta") or {}).get("radius_m")) or 6371000.0)
    ny = len(u)
    lat_rows = [90.0 - (j + 0.5) * 180.0 / ny for j in range(ny)]

    diag = {"applied": True}
    pw = _get(st, "initial", "atmosphere.precipitable_water_mm")
    if pw is not None:
        out, info = _advect(pw, u, v, dt, lat_rows, radius, mix, max_cells)
        _set(st, "initial", "atmosphere.precipitable_water_mm", out, "mm", proxy=True)
        diag["precipitable_water_mm"] = info
    cl = _get(st, "initial", "atmosphere.cloud_fraction")
    if cl is not None:
        out, info = _advect(cl, u, v, dt, lat_rows, radius, mix, max_cells)
        # clamp cloud fraction
        out = [[max(0.0, min(1.0, float(x))) for x in row] for row in out]
        _set(st, "initial", "atmosphere.cloud_fraction", out, "1", proxy=True)
        diag["cloud_fraction"] = info

    st.setdefault("layers", {}).setdefault("diagnostic", {})["atmosphere.moisture_advection"] = {"kind":"table","units":"","data":diag,"proxy":True}
