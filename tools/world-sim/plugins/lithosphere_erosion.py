"""Builtin SIM plugin: erosion-rate diagnostic (slope x runoff proxy, WP-3).

Per cell: ``max(0, h - min(h_neighbours)) / cell_size_m * erodibility *
(1 + runoff_factor * runoff_mm_day)``. Purely diagnostic: ``static.elevation_m``
is never modified; a coupled consumer (sedimentation, deltas) decides what to do
with the rate. ``proxy=True`` on both written fields.
"""
from __future__ import annotations

ID = "lithosphere.erosion"
NAME = "Erosion"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.erosion_rate_m", "lithosphere.erosion_meta")
READS = ("static.elevation_m", "diagnostic.hydrology.runoff_mm_day")
WRITES = ("diagnostic.lithosphere.erosion_rate_m", "diagnostic.lithosphere.erosion_meta")
PARAMETERS = {"enabled": True, "erodibility": 0.05, "runoff_factor": 0.02, "cell_size_m": 0.0, "max_rate_m": 100.0}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def _as_grid(v):
    if not isinstance(v, list) or not v:
        return None
    if isinstance(v[0], list):
        return v
    return [v]


def _dims(g):
    if not isinstance(g, list) or not g:
        return 0, 0
    if isinstance(g[0], list):
        return len(g), len(g[0])
    return 1, len(g)


def _num(v):
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        return float(v)
    return None


def _as_num_grid(v, ny, nx, default=None):
    """Numeric ny x nx grid; `default=None` means "None when missing/mismatched"."""
    g = _as_grid(v)
    if g is None or len(g) != ny:
        return None if default is None else [[float(default)] * nx for _ in range(ny)]
    out = []
    for j in range(ny):
        row = g[j]
        if not isinstance(row, list) or len(row) != nx:
            return None if default is None else [[float(default)] * nx for _ in range(ny)]
        out.append([_num(x) if _num(x) is not None else 0.0 for x in row])
    return out


def _mean(grid, default=0.0):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return (sum(vals) / len(vals)) if vals else default


def _max(grid, default=0.0):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return max(vals) if vals else default


def _min(grid, default=0.0):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return min(vals) if vals else default


def _neighbors4(j, i, ny, nx):
    for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        jj, ii = j + dj, i + di
        if 0 <= jj < ny and 0 <= ii < nx:
            yield jj, ii


def _cell_size(ctx):
    """Explicit parameter first, then the state grid resolution, then 1 km."""
    size = float(ctx.params.get("cell_size_m", 0.0) or 0.0)
    if size > 0:
        return size, "param"
    lon_deg = float((ctx.state.get("grid") or {}).get("cellLonDeg") or 0.0)
    if lon_deg > 0:
        return lon_deg * 111320.0, "grid.cellLonDeg"
    return 1000.0, "default"


def step(ctx):
    st = ctx.state
    elev_raw = _get(st, "static", "elevation_m")
    elev_grid = _as_grid(elev_raw)
    if elev_grid is None:
        ctx.skip("missing-input", field="static.elevation_m")
        return
    ny, nx = _dims(elev_grid)
    elev = _as_num_grid(elev_raw, ny, nx)
    if elev is None or ny <= 0 or nx <= 0:
        ctx.skip("mismatched-grid", field="static.elevation_m")
        return

    runoff = _as_num_grid(_get(st, "diagnostic", "hydrology.runoff_mm_day"), ny, nx)
    runoff_source = "diagnostic.hydrology.runoff_mm_day"
    if runoff is None:
        runoff = [[0.0] * nx for _ in range(ny)]
        runoff_source = "none"
        ctx.degrade("missing-input", field="diagnostic.hydrology.runoff_mm_day", fallback="zero")

    cell_size, cell_size_source = _cell_size(ctx)
    erodibility = max(0.0, float(ctx.params.get("erodibility", 0.05)))
    runoff_factor = max(0.0, float(ctx.params.get("runoff_factor", 0.02)))
    max_rate = float(ctx.params.get("max_rate_m", 100.0))

    rate = [[0.0] * nx for _ in range(ny)]
    slope_cells = 0
    total = 0.0
    for j in range(ny):
        for i in range(nx):
            h = elev[j][i]
            lowest = h
            for jj, ii in _neighbors4(j, i, ny, nx):
                if elev[jj][ii] < lowest:
                    lowest = elev[jj][ii]
            relief = max(0.0, h - lowest)
            if relief <= 0.0:
                continue
            slope = relief / cell_size
            factor = 1.0 + runoff_factor * max(0.0, runoff[j][i])
            v = slope * erodibility * factor
            if max_rate > 0:
                v = min(max_rate, v)
            rate[j][i] = v
            total += v
            if v > 0.0:
                slope_cells += 1

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.erosion_rate_m"] = {"kind": "scalar", "units": "m/tick", "data": rate, "proxy": True}
    diag["lithosphere.erosion_meta"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": "proxy",
            "formula": "max(0, h - min(h_neighbours)) / cell_size_m * erodibility * (1 + runoff_factor * runoff_mm_day)",
            "cell_size_m": round(cell_size, 6),
            "cell_size_source": cell_size_source,
            "erodibility": erodibility,
            "runoff_factor": runoff_factor,
            "runoff_source": runoff_source,
            "cells": ny * nx,
            "slope_cells": slope_cells,
            "erosion_mean_m": round(total / max(1, ny * nx), 9),
            "erosion_max_m": round(_max(rate), 9),
            "erosion_total_m": round(total, 9),
            "elevation_min_m": round(_min(elev), 6),
            "elevation_max_m": round(_max(elev), 6),
            "dt_days": round(max(0.0, float(getattr(ctx, "dt_seconds", 86400) or 0)) / 86400.0, 9),
        },
    }


def init_state(ctx):
    step(ctx)
