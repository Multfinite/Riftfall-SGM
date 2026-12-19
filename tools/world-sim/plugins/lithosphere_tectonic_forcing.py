"""Builtin SIM plugin: tectonic vertical forcing (uplift/subsidence proxy, WP-3).

The plate history owns the truth about boundary types (GEN); this plugin evolves
it inside the simulation. Convergent/subduction/collision boundaries uplift the
crust, divergent/rift boundaries subside it, and transform boundaries only
accumulate shear strain without any vertical motion. Magnitudes are a proxy:
``base_rate_m * |strain_rate| * dt_days`` (or ``base_rate_m * dt_days`` when the
strain-rate grid is absent), damped by the current elevation as a simple
isostatic counterweight. Every written field carries ``proxy=True``.
"""
from __future__ import annotations

ID = "lithosphere.tectonic_forcing"
NAME = "TectonicForcing"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.tectonic_uplift_m", "lithosphere.tectonic_subsidence_m", "lithosphere.tectonic_forcing")
READS = ("diagnostic.lithosphere.boundary_type", "diagnostic.lithosphere.strain_rate", "static.elevation_m")
WRITES = ("diagnostic.lithosphere.tectonic_uplift_m", "diagnostic.lithosphere.tectonic_subsidence_m", "diagnostic.lithosphere.tectonic_forcing")
PARAMETERS = {"enabled": True, "base_rate_m": 1.0, "max_strain": 5.0, "isostasy_ref_m": 5000.0}

# Canon boundary codes (planet-gen `litoform_maps.BOUNDARY_CODES`,
# geology-data-contract §5.2): 0 undefined, 1 divergent, 2 convergent,
# 3 subduction, 4 collision, 5 transform, 6..12 secondary kinds.
_UNDEFINED = 0
_DIVERGENT = 1
_CONVERGENT = 2
_SUBDUCTION = 3
_COLLISION = 4
_TRANSFORM = 5

_UPLIFT_CODES = frozenset((_CONVERGENT, _SUBDUCTION, _COLLISION))
_SUBSIDENCE_CODES = frozenset((_DIVERGENT,))
_SHEAR_CODES = frozenset((_TRANSFORM,))

# Name -> canon code. `rift`/`ridge` are the divergent refinements the GEN
# mapper mentions (geology-data-contract §5.2 table), `trench`/`orogeny` are
# natural aliases. Unknown non-empty names map to `other` (12).
_BOUNDARY_NAMES = {
    "undefined": _UNDEFINED, "none": _UNDEFINED, "unknown": _UNDEFINED,
    "divergent": _DIVERGENT, "ridge": _DIVERGENT, "rift": _DIVERGENT, "spreading": _DIVERGENT,
    "convergent": _CONVERGENT,
    "subduction": _SUBDUCTION, "trench": _SUBDUCTION,
    "collision": _COLLISION, "orogeny": _COLLISION,
    "transform": _TRANSFORM, "strike_slip": _TRANSFORM,
    "passive": 6, "fracture_zone": 7, "triple_junction": 8, "intraplate": 9,
    "accretionary": 10, "back_arc": 11, "other": 12,
}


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


def _boundary_code(v):
    n = _num(v)
    if n is not None:
        return int(n)
    s = str(v or "").strip().lower()
    if not s:
        return _UNDEFINED
    if s in _BOUNDARY_NAMES:
        return _BOUNDARY_NAMES[s]
    try:
        return int(float(s))
    except (TypeError, ValueError):
        return _BOUNDARY_NAMES["other"]


def _dt_days(ctx):
    return max(0.0, float(getattr(ctx, "dt_seconds", 86400) or 0)) / 86400.0


def step(ctx):
    st = ctx.state
    boundary = _as_grid(_get(st, "diagnostic", "lithosphere.boundary_type"))
    if boundary is None:
        ctx.skip("missing-input", field="diagnostic.lithosphere.boundary_type")
        return
    ny, nx = _dims(boundary)
    if ny <= 0 or nx <= 0:
        ctx.skip("empty-input", field="diagnostic.lithosphere.boundary_type")
        return

    strain = _as_num_grid(_get(st, "diagnostic", "lithosphere.strain_rate"), ny, nx)
    strain_source = "diagnostic.lithosphere.strain_rate"
    if strain is None:
        strain_source = "constant"
        ctx.degrade("missing-input", field="diagnostic.lithosphere.strain_rate", fallback="constant")

    elev = _as_num_grid(_get(st, "static", "elevation_m"), ny, nx)
    if elev is None:
        elev = [[0.0] * nx for _ in range(ny)]
        ctx.degrade("missing-input", field="static.elevation_m", fallback="zeros")

    dt_days = _dt_days(ctx)
    base_rate = max(0.0, float(ctx.params.get("base_rate_m", 1.0)))
    max_strain = max(0.0, float(ctx.params.get("max_strain", 5.0)))
    iso_ref = float(ctx.params.get("isostasy_ref_m", 5000.0))

    uplift = [[0.0] * nx for _ in range(ny)]
    subsidence = [[0.0] * nx for _ in range(ny)]
    code_counts = {}
    uplift_cells = subsidence_cells = shear_cells = neutral_cells = 0
    uplift_sum = subsidence_sum = shear_sum = 0.0
    for j in range(ny):
        row = boundary[j] if isinstance(boundary[j], list) else []
        for i in range(nx):
            code = _boundary_code(row[i] if i < len(row) else 0)
            code_counts[code] = code_counts.get(code, 0) + 1
            s = strain[j][i] if strain is not None else None
            mag = base_rate * (min(max_strain, abs(s)) if s is not None else 1.0) * dt_days
            h = elev[j][i]
            damp = 1.0 / (1.0 + max(0.0, h) / iso_ref) if iso_ref > 0 else 1.0
            if code in _UPLIFT_CODES:
                uplift[j][i] = mag * damp
                uplift_sum += uplift[j][i]
                uplift_cells += 1
            elif code in _SUBSIDENCE_CODES:
                subsidence[j][i] = mag * damp
                subsidence_sum += subsidence[j][i]
                subsidence_cells += 1
            elif code in _SHEAR_CODES:
                shear_sum += mag
                shear_cells += 1
            else:
                neutral_cells += 1

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.tectonic_uplift_m"] = {"kind": "scalar", "units": "m/tick", "data": uplift, "proxy": True}
    diag["lithosphere.tectonic_subsidence_m"] = {"kind": "scalar", "units": "m/tick", "data": subsidence, "proxy": True}
    diag["lithosphere.tectonic_forcing"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": "proxy",
            "dt_days": round(dt_days, 9),
            "base_rate_m": base_rate,
            "max_strain": max_strain,
            "strain_source": strain_source,
            "boundary_source": "diagnostic.lithosphere.boundary_type",
            "cells": ny * nx,
            "uplift_cells": uplift_cells,
            "subsidence_cells": subsidence_cells,
            "shear_cells": shear_cells,
            "neutral_cells": neutral_cells,
            "uplift_mean_m": round(uplift_sum / max(1, uplift_cells), 9),
            "uplift_max_m": round(_max(uplift), 9),
            "subsidence_mean_m": round(subsidence_sum / max(1, subsidence_cells), 9),
            "subsidence_max_m": round(_max(subsidence), 9),
            "shear_strain_sum": round(shear_sum, 9),
            "net_vertical_mean_m": round((uplift_sum - subsidence_sum) / max(1, ny * nx), 9),
            "elevation_mean_m": round(_mean(elev), 6),
            "boundary_code_counts": {str(k): v for k, v in sorted(code_counts.items())},
        },
    }


def init_state(ctx):
    step(ctx)
