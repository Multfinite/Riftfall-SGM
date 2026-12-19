"""Builtin SIM plugin: volcanic-edifice diagnostic (WP-4).

Edifices grow only on plate-boundary cells (subduction / collision / divergent
and their canonical refinements), modulated by heat flow and thinned
deterministically by a coordinate hash so a boundary never becomes a solid
wall. Purely diagnostic: ``proxy=True`` on both written fields.
"""
from __future__ import annotations

import hashlib

ID = "lithosphere.volcanism"
NAME = "Volcanism"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.volcanic_edifice_m", "lithosphere.volcanism_meta")
READS = ("diagnostic.lithosphere.boundary_type", "static.elevation_m", "initial.energy.heat_flow_wm2")
WRITES = ("diagnostic.lithosphere.volcanic_edifice_m", "diagnostic.lithosphere.volcanism_meta")
PARAMETERS = {"enabled": True, "edifice_rate_m": 120.0, "heat_ref_wm2": 0.09, "heat_factor_max": 2.0, "keep_fraction": 0.55}

# Canon taxonomy (geology-data-contract §5.2), used when the layer has no legend.
_BOUNDARY_NAMES = [
    "undefined", "divergent", "convergent", "subduction", "collision",
    "transform", "passive", "fracture_zone", "triple_junction",
    "intraplate", "accretionary", "back_arc", "other",
]

# Proxy edifice weight per boundary kind; absent/zero means no volcanism.
_BOUNDARY_WEIGHT = {
    "subduction": 1.0,
    "collision": 0.9,
    "divergent": 0.8,
    "rift": 0.8,
    "convergent": 0.7,
    "back_arc": 0.9,
    "island_arc": 1.0,
    "accretionary": 0.7,
    "triple_junction": 0.6,
}


def activate(ctx):
    return True


def _entry(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj if isinstance(obj, dict) else {}


def _data(state, layer, fid):
    return _entry(state, layer, fid).get("data")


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


def _boundary_name(value, legend):
    if isinstance(value, str):
        v = value.strip().lower()
        if not v:
            return "undefined"
        try:
            return _boundary_name(int(float(v)), legend)
        except ValueError:
            return v
    n = _num(value)
    if n is not None:
        code = int(n)
        if isinstance(legend, dict):
            name = legend.get(str(code), legend.get(code))
            if name is not None:
                return str(name).strip().lower()
        if 0 <= code < len(_BOUNDARY_NAMES):
            return _BOUNDARY_NAMES[code]
        return "other"
    return "undefined"


def _det_u01(key: str) -> float:
    h = hashlib.blake2b(key.encode("utf-8"), digest_size=8).digest()
    return int.from_bytes(h, "big") / float(2 ** 64)


def _mean(grid):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return (sum(vals) / len(vals)) if vals else 0.0


def _max(grid):
    vals = [float(v) for row in (grid or []) if isinstance(row, list) for v in row if _num(v) is not None]
    return max(vals) if vals else 0.0


def step(ctx):
    st = ctx.state
    b_entry = _entry(st, "diagnostic", "lithosphere.boundary_type")
    boundary = b_entry.get("data")
    bg = _as_grid(boundary)
    if bg is None:
        ctx.skip("missing-input", field="diagnostic.lithosphere.boundary_type")
        return
    ny, nx = _dims(bg)
    if ny <= 0 or nx <= 0:
        ctx.skip("empty-input", field="diagnostic.lithosphere.boundary_type")
        return
    legend = b_entry.get("legend") if isinstance(b_entry.get("legend"), dict) else {}

    elev_raw = _data(st, "static", "elevation_m")
    elev = _as_num_grid(elev_raw, ny, nx)
    elev_source = "static.elevation_m" if elev is not None else "none"
    if elev is None:
        if elev_raw is not None:
            ctx.degrade("mismatched-grid", field="static.elevation_m", expected=[ny, nx], action="ignored")
        else:
            ctx.degrade("missing-input", field="static.elevation_m", fallback="weight 1")

    heat_raw = _data(st, "initial", "energy.heat_flow_wm2")
    heat = _as_num_grid(heat_raw, ny, nx)
    heat_source = "initial.energy.heat_flow_wm2" if heat is not None else "none"
    if heat is None and heat_raw is not None:
        ctx.degrade("mismatched-grid", field="initial.energy.heat_flow_wm2", expected=[ny, nx], action="ignored")

    edifice_rate = max(0.0, float(ctx.params.get("edifice_rate_m", 120.0)))
    heat_ref = max(1e-9, float(ctx.params.get("heat_ref_wm2", 0.09)))
    heat_factor_max = max(0.0, float(ctx.params.get("heat_factor_max", 2.0)))
    keep_fraction = max(0.0, min(1.0, float(ctx.params.get("keep_fraction", 0.55))))

    edifice = [[0.0] * nx for _ in range(ny)]
    kind_counts = {}
    raw_counts = {}
    boundary_cells = 0
    edifice_cells = 0
    total = 0.0
    for j in range(ny):
        for i in range(nx):
            raw = bg[j][i]
            raw_counts[str(raw)] = raw_counts.get(str(raw), 0) + 1
            name = _boundary_name(raw, legend)
            kind_counts[name] = kind_counts.get(name, 0) + 1
            weight = _BOUNDARY_WEIGHT.get(name, 0.0)
            if weight <= 0.0:
                continue
            boundary_cells += 1
            if _det_u01(f"volc|{j}|{i}") >= keep_fraction:
                continue
            heat_factor = 0.0
            if heat is not None:
                heat_factor = min(heat_factor_max, max(0.0, (heat[j][i] - heat_ref) / heat_ref))
            elev_weight = 1.0
            if elev is not None:
                # shallow submarine edifices grow a bit larger to reach the surface
                elev_weight = 1.0 + min(0.5, max(0.0, -elev[j][i]) / 8000.0)
            v = edifice_rate * (1.0 + heat_factor) * weight * elev_weight
            edifice[j][i] = round(v, 6)
            total += v
            if v > 0.0:
                edifice_cells += 1

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.volcanic_edifice_m"] = {"kind": "scalar", "units": "m", "data": edifice, "proxy": True}
    diag["lithosphere.volcanism_meta"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": "proxy",
            "formula": "edifice_rate_m * (1 + heat_factor) * boundary_weight * elevation_weight, thinned by hash(j,i)",
            "edifice_rate_m": edifice_rate,
            "heat_ref_wm2": heat_ref,
            "heat_factor_max": heat_factor_max,
            "keep_fraction": keep_fraction,
            "elevation_source": elev_source,
            "heat_source": heat_source,
            "cells": ny * nx,
            "boundary_cells": boundary_cells,
            "edifice_cells": edifice_cells,
            "boundary_kind_counts": dict(sorted(kind_counts.items())),
            "boundary_code_counts": dict(sorted(raw_counts.items())),
            "active_boundary_kinds": sorted(_BOUNDARY_WEIGHT),
            "edifice_mean_m": round(total / max(1, ny * nx), 6),
            "edifice_max_m": round(_max(edifice), 6),
            "edifice_total_m": round(total, 6),
            "legend": {str(i): n for i, n in enumerate(_BOUNDARY_NAMES)},
        },
    }


def init_state(ctx):
    step(ctx)
