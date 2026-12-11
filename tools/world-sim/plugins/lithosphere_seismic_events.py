"""Builtin SIM plugin: deterministic seismic events (scaffold, Q4/Q6)."""
from __future__ import annotations

import hashlib

ID = "lithosphere.seismic_events"
NAME = "SeismicEvents"
VERSION = "0.1.0"
SPHERE = "lithosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("lithosphere.seismic_event", "lithosphere.seismic_rate", "lithosphere.seismic_potential")
READS = ("diagnostic.lithosphere.boundary_type", "diagnostic.lithosphere.strain_rate", "diagnostic.lithosphere.fault_density", "diagnostic.lithosphere.seismic_potential")
WRITES = ("diagnostic.lithosphere.seismic_rate", "diagnostic.lithosphere.seismic_event_count", "diagnostic.lithosphere.seismic_potential")
PARAMETERS = {"enabled": True, "max_rate": 4.0, "base_proxy_rate": 0.05}

# Q6 mapping baseline
_BOUNDARY_SOURCE = {"convergent": "boundary", "divergent": "boundary", "transform": "boundary", "subduction": "boundary", "collision": "boundary", "rift": "boundary"}


def activate(ctx):
    return True


def _layer(state, cls, field):
    v = (state.get("layers", {}).get(cls, {}) or {}).get(field)
    return v.get("data") if isinstance(v, dict) else None


def _mean(grid, default=0.0):
    if not isinstance(grid, list) or not grid:
        return default
    vals = []
    for row in grid:
        if isinstance(row, list):
            for v in row:
                try:
                    vals.append(float(v))
                except Exception:
                    pass
    return (sum(vals) / len(vals)) if vals else default


def _mode_kind(boundary_grid):
    # pick dominant non-zero/non-unknown code string-ish from grid
    counts = {}
    if not isinstance(boundary_grid, list):
        return "unknown"
    for row in boundary_grid:
        if not isinstance(row, list):
            continue
        for v in row:
            k = str(v)
            if not k or k in ("0", "none", "unknown", "undefined"):
                continue
            counts[k] = counts.get(k, 0) + 1
    if not counts:
        return "unknown"
    return max(counts.items(), key=lambda kv: kv[1])[0]


def _source_kind(boundary_kind: str, fault_density: float) -> str:
    if boundary_kind in _BOUNDARY_SOURCE:
        return "boundary"
    if fault_density > 0.05:
        return "fault"
    return "other"


def _det_u01(key: str) -> float:
    h = hashlib.blake2b(key.encode("utf-8"), digest_size=8).digest()
    return int.from_bytes(h, "big") / float(2**64)


def _as_grid(v):
    if isinstance(v, list) and v and isinstance(v[0], list):
        return v
    return None


def _potential_grid(boundary, strain, fault, max_rate):
    bg=_as_grid(boundary); sg=_as_grid(strain); fg=_as_grid(fault)
    ref = bg or sg or fg
    if ref is None: return None
    ny=len(ref); nx=len(ref[0]) if ny else 0
    out=[]
    for j in range(ny):
        row=[]
        for i in range(nx):
            b = bg[j][i] if bg and j < len(bg) and i < len(bg[j]) else 0
            s = float(sg[j][i]) if sg and j < len(sg) and i < len(sg[j]) and isinstance(sg[j][i],(int,float)) else 0.0
            f = float(fg[j][i]) if fg and j < len(fg) and i < len(fg[j]) and isinstance(fg[j][i],(int,float)) else 0.0
            p = max(0.0, abs(s)*0.20 + max(0.0,f)*0.35 + (0.10 if str(b) in _BOUNDARY_SOURCE else 0.0))
            row.append(max(0.0, min(1.0, p / max(1e-9, float(max_rate)))))
        out.append(row)
    return out


def step(ctx):
    st = ctx.state
    boundary = _layer(st, "diagnostic", "lithosphere.boundary_type")
    strain = _layer(st, "diagnostic", "lithosphere.strain_rate")
    fault = _layer(st, "diagnostic", "lithosphere.fault_density")
    potential = _layer(st, "diagnostic", "lithosphere.seismic_potential")

    strain_m = _mean(strain, 0.0)
    fault_m = _mean(fault, 0.0)
    pot_m = _mean(potential, -1.0)
    bkind = _mode_kind(boundary)
    max_rate = float(ctx.params.get("max_rate", 4.0))

    if pot_m >= 0.0:
        rate = max(0.0, min(max_rate, pot_m * max_rate))
        mode = "field"
    else:
        rate = float(ctx.params.get("base_proxy_rate", 0.05)) + max(0.0, strain_m) * 0.20 + max(0.0, fault_m) * 0.35
        if bkind in _BOUNDARY_SOURCE:
            rate += 0.10
        rate = max(0.0, min(max_rate, rate))
        mode = "proxy"

    # deterministic count
    tick = int((st.get("meta") or {}).get("t", 0))
    frac = rate - int(rate)
    extra = 1 if _det_u01(f"seis|{tick}|{rate:.6f}") < frac else 0
    count = int(rate) + extra
    source_kind = _source_kind(bkind, fault_m)

    for i in range(count):
        mag = 2.0 + 6.0 * (0.35 * min(1.0, rate / 4.0) + 0.65 * _det_u01(f"mag|{tick}|{i}|{rate:.6f}"))
        ctx.events.append({
            "type": "seismic_event",
            "source_kind": source_kind,
            "boundary_type": bkind,
            "magnitude": round(mag, 2),
            "tick": tick,
            "plugin": ID,
            "mode": mode,
        })

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["lithosphere.seismic_rate"] = {"kind": "scalar", "units": "1/tick", "data": rate, "proxy": mode != "field"}
    diag["lithosphere.seismic_event_count"] = {"kind": "scalar", "units": "count", "data": count, "proxy": mode != "field"}
    pot_grid = _potential_grid(boundary, strain, fault, max_rate)
    if pot_grid is not None and _layer(st, "diagnostic", "lithosphere.seismic_potential") is None:
        diag["lithosphere.seismic_potential"] = {"kind":"scalar","units":"1","data":pot_grid,"proxy":True}

def init_state(ctx):
    step(ctx)
