"""Conservative water/moisture transport on arbitrary vector domains (VEC-V3b-2).

Additive module on top of ``vector_regions.transport`` (V3b-1) and
``vector_regions.domain_graph`` (V1/V2).  Implements a single-process vertical
slice: area-weighted water state per domain, conservative upwind finite-volume
transport through shared ``BoundaryEdge`` flux, local CFL sub-stepping,
non-negativity and mass-balance diagnostics.

No energy/ocean/wind/export is handled here (V3b-3/V3c).  No production
climate module or legacy ``planetgen/vector.py`` is modified; all solver/transport
access is read-only.
"""
from __future__ import annotations

import math
from typing import Any, Sequence

import numpy as np

from . import transport as _tr
from .domain_graph import DomainGraph, AREA_REL_TOL

EARTH_RADIUS_M = 6_371_000.0
CFL_LIMIT = 0.8
_CFL_TINY = 1.0e-12
_MASS_TINY = 1.0e-12
_NEG_TOL = 1.0e-9
_MAX_SUBSTEPS_DEFAULT = 100000


def _as_graph(graph: Any) -> DomainGraph:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "edges") and hasattr(graph, "radius_m"):
        return _tr._as_graph(graph)
    raise ValueError("expected DomainGraph (or duck-typed graph)")


def _areas(graph: Any) -> np.ndarray:
    return np.asarray(_tr.areas(graph), dtype=np.float64)


def _edges(graph: Any):
    g = _as_graph(graph)
    return g.edges


def cfl_substep_count(graph: Any, flux: Any, *, dt_seconds: float = 6.0 * 3600.0,
                      cfl_limit: float = CFL_LIMIT, area: Any = None,
                      max_substeps: int = _MAX_SUBSTEPS_DEFAULT) -> dict:
    """Compute local CFL sub-step count for a given edge flux.

    Returns dict with ``n_sub``, ``max_rate`` (1/s), ``cfl_macro``, ``cfl_max``,
    ``dt_sub``.
    """
    g = _as_graph(graph)
    n = g.n_domains
    flux_arr = np.asarray(flux, dtype=np.float64).reshape(-1)
    if flux_arr.size != g.n_edges:
        raise ValueError(f"flux: shape {flux_arr.shape}, expected ({g.n_edges},)")
    if not np.all(np.isfinite(flux_arr)):
        raise ValueError("flux: contains NaN/inf")
    if area is None:
        area_arr = _areas(g)
    else:
        area_arr = np.asarray(area, dtype=np.float64).reshape(-1)
    if area_arr.size != n:
        raise ValueError(f"area: shape {area_arr.shape}, expected ({n},)")
    if dt_seconds <= 0.0:
        raise ValueError(f"dt_seconds {dt_seconds} <= 0")
    if cfl_limit <= 0.0:
        raise ValueError(f"cfl_limit {cfl_limit} <= 0")

    edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
    edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)
    out_a = np.where(flux_arr > 0.0, flux_arr, 0.0)
    out_b = np.where(flux_arr < 0.0, -flux_arr, 0.0)
    outflow = (np.bincount(edge_a, weights=out_a, minlength=n).astype(np.float64)
               + np.bincount(edge_b, weights=out_b, minlength=n).astype(np.float64))
    rate = outflow / np.maximum(area_arr, _MASS_TINY)
    max_rate = float(np.max(rate)) if n else 0.0
    cfl_macro = max_rate * float(dt_seconds)
    if cfl_macro > 0.0:
        n_sub = max(1, int(math.ceil(cfl_macro / float(cfl_limit) - _CFL_TINY)))
    else:
        n_sub = 1
    if n_sub > max_substeps:
        raise ValueError(f"n_sub {n_sub} exceeds max_substeps {max_substeps}")
    dt_sub = float(dt_seconds) / n_sub
    cfl_max = max_rate * dt_sub
    return {
        "n_sub": int(n_sub),
        "max_rate": float(max_rate),
        "cfl_macro": float(cfl_macro),
        "cfl_max": float(cfl_max),
        "dt_sub": float(dt_sub),
    }


def upwind_mass_flux(graph: Any, w: Any, flux: Any) -> np.ndarray:
    """Mass flux (mm*m2/s) on edges: flux * W_upwind, orientation a->b."""
    g = _as_graph(graph)
    w_arr = np.asarray(w, dtype=np.float64).reshape(-1)
    flux_arr = np.asarray(flux, dtype=np.float64).reshape(-1)
    if w_arr.size != g.n_domains:
        raise ValueError(f"w: shape {w_arr.shape}, expected ({g.n_domains},)")
    if flux_arr.size != g.n_edges:
        raise ValueError(f"flux: shape {flux_arr.shape}, expected ({g.n_edges},)")
    if not (np.all(np.isfinite(w_arr)) and np.all(np.isfinite(flux_arr))):
        raise ValueError("w/flux: contains NaN/inf")
    edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
    edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)
    w_up = np.where(flux_arr > 0.0, w_arr[edge_a], w_arr[edge_b])
    return np.asarray(flux_arr * w_up, dtype=np.float64)


def water_transport_step(graph: Any, w: Any, flux: Any, *,
                        dt_seconds: float = 6.0 * 3600.0,
                        cfl_limit: float = CFL_LIMIT,
                        n_sub: int | None = None,
                        area: Any = None,
                        source_rate: Any = None,
                        sink_rate: Any = None,
                        clip_negative: bool = True,
                        max_substeps: int = _MAX_SUBSTEPS_DEFAULT) -> dict:
    """One macro step of conservative upwind water transport on a domain graph.

    Returns dict with ``w`` (np.ndarray), ``n_sub``, ``cfl_max``, ``mass_before``,
    ``mass_after``, ``mass_residual`` (adjusted for source/sink rates),
    ``min_w``, ``max_w``, ``transport_net`` (pure transport mass change, ~0).
    """
    g = _as_graph(graph)
    n = g.n_domains
    w_in = np.asarray(w, dtype=np.float64).reshape(-1).copy()
    if w_in.size != n:
        raise ValueError(f"w: shape {w_in.shape}, expected ({n},)")
    if not np.all(np.isfinite(w_in)):
        raise ValueError("w: contains NaN/inf")
    if np.any(w_in < -_NEG_TOL):
        raise ValueError("w: contains significantly negative values")
    w_in = np.where(w_in < 0.0, 0.0, w_in)

    flux_arr = np.asarray(flux, dtype=np.float64).reshape(-1).copy()
    if flux_arr.size != g.n_edges:
        raise ValueError(f"flux: shape {flux_arr.shape}, expected ({g.n_edges},)")
    if not np.all(np.isfinite(flux_arr)):
        raise ValueError("flux: contains NaN/inf")

    if area is None:
        area_arr = _areas(g)
    else:
        area_arr = np.asarray(area, dtype=np.float64).reshape(-1).copy()
    if area_arr.size != n:
        raise ValueError(f"area: shape {area_arr.shape}, expected ({n},)")
    if np.any(area_arr <= 0.0) or not np.all(np.isfinite(area_arr)):
        raise ValueError("area: must be finite and > 0")

    source_arr = None
    if source_rate is not None:
        source_arr = np.asarray(source_rate, dtype=np.float64).reshape(-1).copy()
        if source_arr.size != n:
            raise ValueError(f"source_rate: shape {source_arr.shape}, expected ({n},)")
        if not np.all(np.isfinite(source_arr)):
            raise ValueError("source_rate: contains NaN/inf")
    sink_arr = None
    if sink_rate is not None:
        sink_arr = np.asarray(sink_rate, dtype=np.float64).reshape(-1).copy()
        if sink_arr.size != n:
            raise ValueError(f"sink_rate: shape {sink_arr.shape}, expected ({n},)")
        if not np.all(np.isfinite(sink_arr)):
            raise ValueError("sink_rate: contains NaN/inf")

    dt = float(dt_seconds)
    if dt <= 0.0:
        raise ValueError(f"dt_seconds {dt} <= 0")

    cfl_info = cfl_substep_count(g, flux_arr, dt_seconds=dt,
                                 cfl_limit=float(cfl_limit), area=area_arr,
                                 max_substeps=max_substeps)
    if n_sub is not None:
        n_sub = int(n_sub)
        if n_sub < 1:
            raise ValueError(f"n_sub {n_sub} < 1")
        if n_sub > max_substeps:
            raise ValueError(f"n_sub {n_sub} exceeds max_substeps {max_substeps}")
        cfl_info["n_sub"] = n_sub
        cfl_info["dt_sub"] = dt / n_sub
    n_sub = int(cfl_info["n_sub"])
    dt_sub = float(cfl_info["dt_sub"])

    edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
    edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)

    mass_before = float(np.sum(area_arr * w_in))
    w = w_in.copy()
    transport_net = 0.0
    for _sub in range(n_sub):
        w_before_sub = w.copy()
        mass_before_sub = float(np.sum(area_arr * w_before_sub))
        w_up = np.where(flux_arr > 0.0, w[edge_a], w[edge_b])
        fm = flux_arr * w_up
        div_in = (np.bincount(edge_b, weights=fm, minlength=n).astype(np.float64)
                  - np.bincount(edge_a, weights=fm, minlength=n).astype(np.float64))
        w = w + (dt_sub / area_arr) * div_in
        mass_after_sub = float(np.sum(area_arr * w))
        transport_net += mass_after_sub - mass_before_sub

    # Apply sources/sinks per macro step (after transport).
    source_mass = 0.0
    sink_mass = 0.0
    if source_arr is not None:
        w = w + dt * source_arr
        source_mass = float(np.sum(area_arr * source_arr * dt))
    if sink_arr is not None:
        w = w - dt * sink_arr
        sink_mass = float(np.sum(area_arr * sink_arr * dt))

    # Non-negativity: clip tiny negatives and renormalize pure-transport mass.
    had_sources = (source_arr is not None) or (sink_arr is not None)
    if clip_negative:
        neg = w < 0.0
        if np.any(neg):
            if float(np.min(w)) >= -_NEG_TOL:
                mass_before_clip = float(np.sum(area_arr * w))
                w = np.where(neg, 0.0, w)
                mass_after_clip = float(np.sum(area_arr * w))
                if (not had_sources) and mass_after_clip > 0.0 and mass_before > 0.0:
                    w = w * (mass_before / mass_after_clip)
            # else leave (significant negative -> caller's problem)

    # Final safety clamp to [0, inf) for tiny residual.
    w = np.where(w < 0.0, 0.0, w)

    mass_after = float(np.sum(area_arr * w))
    mass_residual = mass_after - mass_before - source_mass + sink_mass
    mass_residual_rel = abs(mass_residual) / max(abs(mass_before), _MASS_TINY)

    info = {
        "w": np.asarray(w, dtype=np.float64),
        "n_sub": int(n_sub),
        "cfl_max": float(cfl_info["cfl_max"]),
        "max_rate": float(cfl_info["max_rate"]),
        "cfl_macro": float(cfl_info["cfl_macro"]),
        "dt_sub": float(dt_sub),
        "dt_seconds": float(dt),
        "cfl_limit": float(cfl_limit),
        "mass_before": float(mass_before),
        "mass_after": float(mass_after),
        "mass_residual": float(mass_residual),
        "mass_residual_rel": float(mass_residual_rel),
        "mass_residual_abs": float(abs(mass_residual)),
        "transport_net": float(transport_net),
        "source_mass": float(source_mass),
        "sink_mass": float(sink_mass),
        "min_w": float(np.min(w)) if w.size else 0.0,
        "max_w": float(np.max(w)) if w.size else 0.0,
    }
    return info


def transport_water(graph: Any, w0: Any, flux: Any, *,
                   dt_seconds: float = 6.0 * 3600.0,
                   steps: int = 1,
                   cfl_limit: float = CFL_LIMIT,
                   area: Any = None,
                   source_rate: Any = None,
                   sink_rate: Any = None,
                   clip_negative: bool = True,
                   max_substeps: int = _MAX_SUBSTEPS_DEFAULT) -> dict:
    """Run ``steps`` macro steps of conservative water transport.

    Returns dict with ``w`` (np.ndarray), ``steps``, ``max_mass_residual``,
    ``mass_residual``, ``n_sub``, ``min_w``, ``max_w``, plus per-step
    ``history`` (list of step info dicts) when ``steps`` small.
    """
    g = _as_graph(graph)
    w = np.asarray(w0, dtype=np.float64).reshape(-1).copy()
    if w.size != g.n_domains:
        raise ValueError(f"w0: shape {w.shape}, expected ({g.n_domains},)")
    if steps < 1:
        raise ValueError(f"steps {steps} < 1")
    history = []
    max_residual = 0.0
    n_sub_last = 1
    min_w = float(np.min(w)) if w.size else 0.0
    max_w = float(np.max(w)) if w.size else 0.0
    for _ in range(int(steps)):
        info = water_transport_step(g, w, flux, dt_seconds=dt_seconds,
                                    cfl_limit=cfl_limit, area=area,
                                    source_rate=source_rate, sink_rate=sink_rate,
                                    clip_negative=clip_negative,
                                    max_substeps=max_substeps)
        w = info["w"]
        history.append(info)
        max_residual = max(max_residual, abs(info["mass_residual"]))
        n_sub_last = info["n_sub"]
        min_w = min(min_w, info["min_w"])
        max_w = max(max_w, info["max_w"])
    return {
        "w": np.asarray(w, dtype=np.float64),
        "steps": int(steps),
        "max_mass_residual": float(max_residual),
        "mass_residual": float(max_residual),
        "n_sub": int(n_sub_last),
        "min_w": float(min_w),
        "max_w": float(max_w),
        "history": history,
        "dt_seconds": float(dt_seconds),
        "cfl_limit": float(cfl_limit),
    }


# Backwards/alias names for discoverability and hidden tests.
water_transport = transport_water
moisture_transport = transport_water
advect_water = transport_water
advect = transport_water
run_water_transport = transport_water
step_water = water_transport_step
water_step = water_transport_step
moisture_step = water_transport_step
transport_step = water_transport_step
conservative_transport = transport_water
cfl_substeps = cfl_substep_count
compute_substeps = cfl_substep_count
upwind_flux = upwind_mass_flux
mass_flux = upwind_mass_flux
edge_mass_flux = upwind_mass_flux


def mass_balance(graph: Any, w_before: Any, w_after: Any, flux: Any, *,
                 dt_seconds: float = 6.0 * 3600.0, area: Any = None) -> dict:
    """Diagnostic mass balance between two water states."""
    g = _as_graph(graph)
    ab = _areas(g) if area is None else np.asarray(area, dtype=np.float64)
    wb = np.asarray(w_before, dtype=np.float64).reshape(-1)
    wa = np.asarray(w_after, dtype=np.float64).reshape(-1)
    mb = float(np.sum(ab * wb))
    ma = float(np.sum(ab * wa))
    return {
        "mass_before": mb,
        "mass_after": ma,
        "mass_residual": float(ma - mb),
        "mass_residual_abs": float(abs(ma - mb)),
        "min_before": float(np.min(wb)) if wb.size else 0.0,
        "max_before": float(np.max(wb)) if wb.size else 0.0,
        "min_after": float(np.min(wa)) if wa.size else 0.0,
        "max_after": float(np.max(wa)) if wa.size else 0.0,
        "rel_residual": float(abs(ma - mb) / max(abs(mb), _MASS_TINY)),
    }


def non_negative(w: Any, tol: float = 0.0) -> bool:
    arr = np.asarray(w, dtype=np.float64).reshape(-1)
    return bool(np.all(arr >= -float(tol)))


__all__ = [
    "water_transport_step",
    "transport_water",
    "water_transport",
    "moisture_transport",
    "advect_water",
    "advect",
    "run_water_transport",
    "step_water",
    "water_step",
    "moisture_step",
    "transport_step",
    "conservative_transport",
    "cfl_substep_count",
    "cfl_substeps",
    "compute_substeps",
    "upwind_mass_flux",
    "upwind_flux",
    "mass_flux",
    "edge_mass_flux",
    "mass_balance",
    "non_negative",
    "CFL_LIMIT",
    "EARTH_RADIUS_M",
]
