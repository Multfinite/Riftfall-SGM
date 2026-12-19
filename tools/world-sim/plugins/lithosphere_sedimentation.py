"""Builtin SIM plugin: sedimentation-rate diagnostic (basin fill proxy, WP-4).

Per cell: ``deposit_coeff * max(0, mean(h_neighbours) - h)``, scaled by the
erosion rate (material released upslope) and runoff (transport) when those
diagnostics exist. Deposition only happens in local lows: a cell must be lower
than the mean of its neighbours. Purely diagnostic: ``static.elevation_m`` is
never modified; a coupled consumer (deltas, sediment thickness) decides what to
do with the rate. ``proxy=True`` on both written fields.
"""
from __future__ import annotations

ID = "lithosphere.sedimentation"
NAME = "Sedimentation"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.sedimentation_rate_m", "lithosphere.sedimentation_meta")
READS = ("static.elevation_m", "diagnostic.lithosphere.erosion_rate_m", "diagnostic.hydrology.runoff_mm_day")
WRITES = ("diagnostic.lithosphere.sedimentation_rate_m", "diagnostic.lithosphere.sedimentation_meta")
PARAMETERS = {"enabled": True, "deposit_coeff": 0.05, "erosion_scale": 1.0, "runoff_scale": 0.01, "max_rate_m": 100.0}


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


def _as_num_grid(v, ny, nx):
    """Numeric ny x nx grid, or None when missing/mismatched."""
    g = _as_grid(v)
    if g is None or len(g) != ny:
        return None
    out = []
    for j in range(ny):
        row = g[j]
        if not isinstance(row, list) or len(row) != nx:
            return None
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


def _neighbors8(j, i, ny, nx):
    for dj in (-1, 0, 1):
        for di in (-1, 0, 1):
            if dj == 0 and di == 0:
                continue
            jj, ii = j + dj, i + di
            if 0 <= jj < ny and 0 <= ii < nx:
                yield jj, ii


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

    erosion_raw = _get(st, "diagnostic", "lithosphere.erosion_rate_m")
    erosion = _as_num_grid(erosion_raw, ny, nx)
    erosion_source = "diagnostic.lithosphere.erosion_rate_m" if erosion is not None else "none"
    if erosion is None:
        if erosion_raw is not None:
            ctx.degrade("mismatched-grid", field="diagnostic.lithosphere.erosion_rate_m",
                        expected=[ny, nx], action="ignored")
        erosion = [[0.0] * nx for _ in range(ny)]

    runoff_raw = _get(st, "diagnostic", "hydrology.runoff_mm_day")
    runoff = _as_num_grid(runoff_raw, ny, nx)
    runoff_source = "diagnostic.hydrology.runoff_mm_day" if runoff is not None else "none"
    if runoff is None:
        if runoff_raw is not None:
            ctx.degrade("mismatched-grid", field="diagnostic.hydrology.runoff_mm_day",
                        expected=[ny, nx], action="ignored")
        runoff = [[0.0] * nx for _ in range(ny)]

    deposit_coeff = max(0.0, float(ctx.params.get("deposit_coeff", 0.05)))
    erosion_scale = max(0.0, float(ctx.params.get("erosion_scale", 1.0)))
    runoff_scale = max(0.0, float(ctx.params.get("runoff_scale", 0.01)))
    max_rate = float(ctx.params.get("max_rate_m", 100.0))

    rate = [[0.0] * nx for _ in range(ny)]
    deposition_cells = 0
    total = 0.0
    for j in range(ny):
        for i in range(nx):
            h = elev[j][i]
            nsum = 0.0
            ncount = 0
            for jj, ii in _neighbors8(j, i, ny, nx):
                nsum += elev[jj][ii]
                ncount += 1
            if ncount == 0:
                continue
            relief = (nsum / ncount) - h
            if relief <= 0.0:
                continue
            factor = 1.0 + erosion_scale * max(0.0, erosion[j][i])
            factor *= 1.0 + runoff_scale * max(0.0, runoff[j][i])
            v = deposit_coeff * relief * factor
            if max_rate > 0:
                v = min(max_rate, v)
            rate[j][i] = v
            total += v
            if v > 0.0:
                deposition_cells += 1

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.sedimentation_rate_m"] = {"kind": "scalar", "units": "m/tick", "data": rate, "proxy": True}
    diag["lithosphere.sedimentation_meta"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": "proxy",
            "formula": "deposit_coeff * max(0, mean(h_neighbours) - h) * (1 + erosion_scale * erosion_m) * (1 + runoff_scale * runoff_mm_day)",
            "deposit_coeff": deposit_coeff,
            "erosion_scale": erosion_scale,
            "runoff_scale": runoff_scale,
            "erosion_source": erosion_source,
            "runoff_source": runoff_source,
            "cells": ny * nx,
            "deposition_cells": deposition_cells,
            "sedimentation_mean_m": round(total / max(1, ny * nx), 9),
            "sedimentation_max_m": round(_max(rate), 9),
            "sedimentation_total_m": round(total, 9),
            "elevation_min_m": round(_min(elev), 6),
            "elevation_max_m": round(_max(elev), 6),
            "dt_days": round(max(0.0, float(getattr(ctx, "dt_seconds", 86400) or 0)) / 86400.0, 9),
        },
    }


def init_state(ctx):
    step(ctx)
