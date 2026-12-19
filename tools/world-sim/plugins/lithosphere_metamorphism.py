"""Builtin SIM plugin: metamorphic-facies classification (T/P proxy, WP-4).

Temperature proxy comes from heat flow, pressure proxy from depth below the
surface (negative elevation) plus sediment thickness. Facies form an ordered
enum: ``zeolite < greenschist < amphibolite < granulite``. Purely diagnostic:
``proxy=True`` on both written fields.
"""
from __future__ import annotations

ID = "lithosphere.metamorphism"
NAME = "Metamorphism"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.metamorphic_facies", "lithosphere.metamorphism_meta")
READS = ("initial.energy.heat_flow_wm2", "static.lithosphere.sediment_thickness_m", "static.elevation_m")
WRITES = ("diagnostic.lithosphere.metamorphic_facies", "diagnostic.lithosphere.metamorphism_meta")
PARAMETERS = {
    "enabled": True,
    "surface_temp_c": 10.0,
    "heat_to_c": 2000.0,
    "kbar_per_km": 0.27,
    "pressure_c_per_kbar": 60.0,
    "zeolite_max_c": 200.0,
    "greenschist_max_c": 400.0,
    "amphibolite_max_c": 600.0,
}

FACIES = ("zeolite", "greenschist", "amphibolite", "granulite")
_FACIES_CODE = {name: idx + 1 for idx, name in enumerate(FACIES)}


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


def _min(grid, default=0.0):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return min(vals) if vals else default


def _max(grid, default=0.0):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return max(vals) if vals else default


def _facies(t_eff_c, params):
    if t_eff_c < float(params.get("zeolite_max_c", 200.0)):
        return "zeolite"
    if t_eff_c < float(params.get("greenschist_max_c", 400.0)):
        return "greenschist"
    if t_eff_c < float(params.get("amphibolite_max_c", 600.0)):
        return "amphibolite"
    return "granulite"


def step(ctx):
    st = ctx.state
    heat_raw = _get(st, "initial", "energy.heat_flow_wm2")
    heat_grid = _as_grid(heat_raw)
    if heat_grid is None:
        ctx.skip("missing-input", field="initial.energy.heat_flow_wm2")
        return
    ny, nx = _dims(heat_grid)
    heat = _as_num_grid(heat_raw, ny, nx)
    if heat is None or ny <= 0 or nx <= 0:
        ctx.skip("mismatched-grid", field="initial.energy.heat_flow_wm2")
        return

    elev_raw = _get(st, "static", "elevation_m")
    elev = _as_num_grid(elev_raw, ny, nx)
    elev_source = "static.elevation_m" if elev is not None else "none"
    if elev is None:
        if elev_raw is not None:
            ctx.degrade("mismatched-grid", field="static.elevation_m", expected=[ny, nx], action="pressure 0")
        else:
            ctx.degrade("missing-input", field="static.elevation_m", fallback="pressure 0")
        elev = [[0.0] * nx for _ in range(ny)]

    sediment_raw = _get(st, "static", "lithosphere.sediment_thickness_m")
    sediment = _as_num_grid(sediment_raw, ny, nx)
    sediment_source = "static.lithosphere.sediment_thickness_m" if sediment is not None else "none"
    if sediment is None:
        if sediment_raw is not None:
            ctx.degrade("mismatched-grid", field="static.lithosphere.sediment_thickness_m",
                        expected=[ny, nx], action="ignored")
        sediment = [[0.0] * nx for _ in range(ny)]

    params = ctx.params
    surface_c = float(params.get("surface_temp_c", 10.0))
    heat_to_c = max(0.0, float(params.get("heat_to_c", 2000.0)))
    kbar_per_km = max(0.0, float(params.get("kbar_per_km", 0.27)))
    pressure_c_per_kbar = max(0.0, float(params.get("pressure_c_per_kbar", 60.0)))

    codes = [[0] * nx for _ in range(ny)]
    temp = [[0.0] * nx for _ in range(ny)]
    pressure = [[0.0] * nx for _ in range(ny)]
    counts = {name: 0 for name in FACIES}
    for j in range(ny):
        for i in range(nx):
            t_c = surface_c + heat_to_c * max(0.0, heat[j][i])
            depth_m = max(0.0, -elev[j][i]) + max(0.0, sediment[j][i])
            p_kbar = kbar_per_km * depth_m / 1000.0
            t_eff = t_c + pressure_c_per_kbar * p_kbar
            name = _facies(t_eff, params)
            codes[j][i] = _FACIES_CODE[name]
            temp[j][i] = t_c
            pressure[j][i] = p_kbar
            counts[name] += 1

    legend = {str(_FACIES_CODE[name]): name for name in FACIES}
    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.metamorphic_facies"] = {
        "kind": "enum", "units": "code", "data": codes, "legend": legend, "proxy": True,
    }
    diag["lithosphere.metamorphism_meta"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": "proxy",
            "formula": "facies(heat_flow -> T, depth = max(0,-elev) + sediment -> P; T_eff = T + pressure_c_per_kbar * P)",
            "enum": dict(legend),
            "legend": dict(legend),
            "codes": dict(_FACIES_CODE),
            "order": list(FACIES),
            "thresholds_c": {
                "zeolite_max": float(params.get("zeolite_max_c", 200.0)),
                "greenschist_max": float(params.get("greenschist_max_c", 400.0)),
                "amphibolite_max": float(params.get("amphibolite_max_c", 600.0)),
            },
            "surface_temp_c": surface_c,
            "heat_to_c": heat_to_c,
            "kbar_per_km": kbar_per_km,
            "pressure_c_per_kbar": pressure_c_per_kbar,
            "elevation_source": elev_source,
            "sediment_source": sediment_source,
            "cells": ny * nx,
            "counts": counts,
            "temperature_mean_c": round(_mean(temp), 6),
            "temperature_min_c": round(_min(temp), 6),
            "temperature_max_c": round(_max(temp), 6),
            "pressure_mean_kbar": round(_mean(pressure), 6),
            "pressure_max_kbar": round(_max(pressure), 6),
            "heat_flow_mean_wm2": round(_mean(heat), 9),
        },
    }


def init_state(ctx):
    step(ctx)
