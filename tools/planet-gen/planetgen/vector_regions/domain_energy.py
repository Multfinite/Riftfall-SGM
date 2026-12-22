"""Conservative energy/temperature transport on arbitrary vector domains (VEC-V3b-5a).

Additive module on top of ``vector_regions.transport`` (V3b-1),
``vector_regions.domain_transport`` (V3b-3 water pattern) and
``climate.ebalance`` (read-only).  Implements a single-process vertical slice:
area-weighted temperature state per domain, conservative D-diffusion heat
transport through shared ``BoundaryEdge`` flux, local CFL sub-stepping,
area-weighted sources/sinks (net shortwave/longwave/latent/sensible), physical
temperature clamping and energy-balance diagnostics.  Annual and seasonal EBM
wrappers reuse ``climate.ebalance`` on domain centroid/area inputs.

No production climate module or legacy ``planetgen/vector.py`` is modified;
all climate/ebalance/solver access is read-only.
"""
from __future__ import annotations

import math
from collections.abc import Mapping
from typing import Any

import numpy as np

from . import transport as _tr
from .domain_graph import DomainGraph
from planetgen.climate import ebalance as _eb

EARTH_RADIUS_M = 6_371_000.0
CFL_LIMIT = 0.8
_TEMP_MIN_DEFAULT = -100.0
_TEMP_MAX_DEFAULT = 100.0
_MAX_SUBSTEPS_DEFAULT = 100000
_MASS_TINY = 1.0e-12
_NEG_TOL = 1.0e-9

# Reused ebalance constants (read-only).
A_CONSTANT = _eb.A_CONSTANT
B_CONSTANT = _eb.B_CONSTANT
C_OCEAN = _eb.C_OCEAN
C_LAND = _eb.C_LAND
DEFAULT_STEPS = _eb.DEFAULT_STEPS
DEFAULT_DT_S = _eb.DEFAULT_DT_S
DEFAULT_BELTS = _eb.DEFAULT_BELTS
SEASONAL_T_MONTH_ABS_LIMIT_C = _eb.SEASONAL_T_MONTH_ABS_LIMIT_C


def _as_graph(graph: Any) -> DomainGraph:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "edges") and hasattr(graph, "radius_m"):
        return _tr._as_graph(graph)
    raise ValueError("expected DomainGraph (or duck-typed graph)")


def _areas(graph: Any) -> np.ndarray:
    return np.asarray(_tr.areas(graph), dtype=np.float64)


def _D(graph: Any, d_w_m2_k, transport_d_w_m2_k) -> float:
    if transport_d_w_m2_k is not None:
        try:
            v = float(transport_d_w_m2_k)
            if math.isfinite(v) and v >= 0.0:
                return v
        except (TypeError, ValueError):
            pass
    if d_w_m2_k is not None:
        try:
            v = float(d_w_m2_k)
            if math.isfinite(v) and v >= 0.0:
                return v
        except (TypeError, ValueError):
            pass
    g = _as_graph(graph)
    return float(_eb.D_H) / (float(g.radius_m) ** 2)


def _water_flags(graph: Any, is_water: Any = None) -> list[bool]:
    g = _as_graph(graph)
    n = g.n_domains
    domains = list(g.domains)
    flags = [False] * n
    water_kinds = {"ocean", "shelf", "lake", "water", "sea"}

    def _kw(d):
        return str(getattr(d, "kind", "")).lower() in water_kinds

    if is_water is None:
        for i, d in enumerate(domains):
            iw = getattr(d, "is_water", None)
            flags[i] = (bool(iw) if iw is not None else _kw(d)) or _kw(d)
        return flags

    if isinstance(is_water, (list, tuple, np.ndarray)):
        arr = list(is_water)
        if len(arr) == n:
            for i in range(n):
                kw = _kw(domains[i])
                flags[i] = bool(arr[i]) or kw
            return flags
        if len(arr) == 1:
            for i in range(n):
                kw = _kw(domains[i])
                flags[i] = bool(arr[0]) or kw
            return flags

    if isinstance(is_water, Mapping) and not isinstance(is_water, np.ndarray):
        for i, d in enumerate(domains):
            v = is_water.get(d.id, is_water.get(str(d.id), None)) if hasattr(is_water, "get") else None
            kw = _kw(domains[i])
            if v is None:
                iw = getattr(d, "is_water", None)
                base = bool(iw) if iw is not None else kw
            else:
                base = bool(v)
            flags[i] = base or kw
        return flags

    if isinstance(is_water, np.ndarray) and getattr(is_water, "ndim", 0) == 2:
        try:
            from . import domain_aggregation as _da
            res = _da.sample_inputs_to_domains(g, water_mask=is_water)
            for i, d in enumerate(domains):
                info = res.get(d.id, {}) if isinstance(res, Mapping) else {}
                wf = info.get("water_fraction", None)
                iw = info.get("is_water", None)
                kw = _kw(domains[i])
                if iw is not None:
                    flags[i] = bool(iw) or kw
                elif wf is not None:
                    flags[i] = bool(float(wf) >= 0.5) or kw
                else:
                    flags[i] = kw
            return flags
        except Exception:
            pass

    try:
        sc = bool(is_water)
        for i in range(n):
            kw = _kw(domains[i])
            flags[i] = sc or kw
        return flags
    except Exception:
        pass

    for i, d in enumerate(domains):
        flags[i] = _kw(d)
    return flags


def _to_rate_array(x: Any, n: int) -> np.ndarray:
    arr = np.asarray(x, dtype=np.float64).reshape(-1)
    if arr.size == 1:
        arr = np.broadcast_to(arr, (n,)).copy()
    if arr.size != n:
        raise ValueError(f"rate array: shape {np.asarray(x).shape}, expected ({n},) or scalar")
    if not np.all(np.isfinite(arr)):
        raise ValueError("rate array: contains NaN/inf")
    return np.asarray(arr, dtype=np.float64).reshape(-1).copy()


def conductance(graph: Any, d_w_m2_k: Any = None, *,
                transport_d_w_m2_k: Any = None) -> np.ndarray:
    """Edge conductance ``D * shared_length_m / length_m`` (heat, W/(m*K) basis)."""
    g = _as_graph(graph)
    D = _D(g, d_w_m2_k, transport_d_w_m2_k)
    if g.n_edges == 0:
        return np.zeros(0, dtype=np.float64)
    L = np.asarray([e.length_m for e in g.edges], dtype=np.float64)
    S = np.asarray([e.shared_length_m for e in g.edges], dtype=np.float64)
    return np.asarray(D * S / L, dtype=np.float64)


def heat_flux(graph: Any, T: Any, *, d_w_m2_k: Any = None,
              transport_d_w_m2_k: Any = None, external_flux: Any = None) -> np.ndarray:
    """Edge heat flux a->b: ``-conductance * (T_b - T_a)`` (+ optional external)."""
    g = _as_graph(graph)
    Tarr = np.asarray(T, dtype=np.float64).reshape(-1)
    if Tarr.size != g.n_domains:
        raise ValueError(f"T: shape {Tarr.shape}, expected ({g.n_domains},)")
    cond = conductance(g, d_w_m2_k=d_w_m2_k, transport_d_w_m2_k=transport_d_w_m2_k)
    ea = np.asarray([e.a for e in g.edges], dtype=np.int64)
    eb = np.asarray([e.b for e in g.edges], dtype=np.int64)
    q = cond * (Tarr[ea] - Tarr[eb])
    if external_flux is not None:
        q = q + np.asarray(external_flux, dtype=np.float64).reshape(-1)
    return np.asarray(q, dtype=np.float64)


diffusion_flux = heat_flux
edge_heat_flux = heat_flux


def cfl_substep_count(graph: Any, flux: Any = None, *, dt_seconds: float = 6.0 * 3600.0,
                      cfl_limit: float = CFL_LIMIT, area: Any = None,
                      T: Any = None, d_w_m2_k: Any = None,
                      transport_d_w_m2_k: Any = None,
                      max_substeps: int = _MAX_SUBSTEPS_DEFAULT) -> dict:
    """Compute local CFL sub-step count for a heat flux (or derive from T/D)."""
    g = _as_graph(graph)
    n = g.n_domains
    for e in g.edges:
        if not (math.isfinite(float(e.length_m)) and float(e.length_m) > 0.0):
            raise ValueError("edge length_m must be finite and > 0")
        if not (math.isfinite(float(e.shared_length_m)) and float(e.shared_length_m) > 0.0):
            raise ValueError("edge shared_length_m must be finite and > 0")
    if flux is None:
        if T is not None:
            flux = heat_flux(g, T, d_w_m2_k=d_w_m2_k, transport_d_w_m2_k=transport_d_w_m2_k)
        else:
            flux = conductance(g, d_w_m2_k=d_w_m2_k, transport_d_w_m2_k=transport_d_w_m2_k)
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
    if not np.all(np.isfinite(area_arr)):
        raise ValueError("area: contains NaN/inf")
    if np.any(area_arr <= 0.0):
        raise ValueError("area: must be finite and > 0")
    if dt_seconds <= 0.0:
        raise ValueError(f"dt_seconds {dt_seconds} <= 0")
    if cfl_limit <= 0.0:
        raise ValueError(f"cfl_limit {cfl_limit} <= 0")

    edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
    edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)
    # Conservative CFL: a receiving domain also changes at rate |flux|/area,
    # so the worst case over in- and outflow must be used (not only outflow,
    # which underestimates n_sub for small-area receiving domains).
    mag = np.abs(flux_arr)
    outflow = (np.bincount(edge_a, weights=mag, minlength=n).astype(np.float64)
               + np.bincount(edge_b, weights=mag, minlength=n).astype(np.float64))
    rate = outflow / np.maximum(area_arr, _MASS_TINY)
    max_rate = float(np.max(rate)) if n else 0.0
    cfl_macro = max_rate * float(dt_seconds)
    if cfl_macro > 0.0:
        n_sub = max(1, int(math.ceil(cfl_macro / float(cfl_limit) - 1e-12)))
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


def _source_rate_array(graph: Any, n: int, *, source_rate=None, forcing=None,
                      forcing_wm2=None, shortwave=None, longwave=None,
                      latent=None, sensible=None, greenhouse_forcing=None,
                      ocean_flux=None, is_water=None, heat_capacity=None,
                      c_ocean=C_OCEAN, c_land=C_LAND) -> np.ndarray:
    water_flags = _water_flags(graph, is_water)
    if heat_capacity is None:
        c_arr = np.where(np.asarray(water_flags, dtype=bool), float(c_ocean), float(c_land)).astype(np.float64)
    else:
        c_arr = _to_rate_array(heat_capacity, n)
    net_wm2 = np.zeros(n, dtype=np.float64)
    for cand in (forcing, forcing_wm2):
        if cand is not None:
            net_wm2 = net_wm2 + _to_rate_array(cand, n)
    if shortwave is not None:
        net_wm2 = net_wm2 + _to_rate_array(shortwave, n)
    if longwave is not None:
        net_wm2 = net_wm2 - _to_rate_array(longwave, n)
    if latent is not None:
        # latent heat flux: positive evap removes energy
        net_wm2 = net_wm2 - _to_rate_array(latent, n)
    if sensible is not None:
        net_wm2 = net_wm2 + _to_rate_array(sensible, n)
    if greenhouse_forcing is not None:
        net_wm2 = net_wm2 + _to_rate_array(greenhouse_forcing, n)
    if ocean_flux is not None:
        net_wm2 = net_wm2 + _to_rate_array(ocean_flux, n)
    sr = net_wm2 / np.maximum(c_arr, _MASS_TINY)
    if source_rate is not None:
        sr = sr + _to_rate_array(source_rate, n)
    return sr


def energy_transport_step(graph: Any, T: Any, flux: Any = None, *,
                         dt_seconds: float = 6.0 * 3600.0,
                         cfl_limit: float = CFL_LIMIT,
                         n_sub: int | None = None,
                         area: Any = None,
                         source_rate: Any = None,
                         forcing: Any = None,
                         forcing_wm2: Any = None,
                         shortwave: Any = None,
                         longwave: Any = None,
                         latent: Any = None,
                         sensible: Any = None,
                         greenhouse_forcing: Any = None,
                         ocean_flux: Any = None,
                         is_water: Any = None,
                         heat_capacity: Any = None,
                         c_ocean: float = C_OCEAN,
                         c_land: float = C_LAND,
                         d_w_m2_k: Any = None,
                         transport_d_w_m2_k: Any = None,
                         external_flux: Any = None,
                         clip_min: float = _TEMP_MIN_DEFAULT,
                         clip_max: float = _TEMP_MAX_DEFAULT,
                         clamp_temperature: bool = True,
                         max_substeps: int = _MAX_SUBSTEPS_DEFAULT,
                         force_n_sub: bool = False) -> dict:
    """One macro step of conservative D-diffusion energy/temperature transport."""
    g = _as_graph(graph)
    n = g.n_domains
    T_in = np.asarray(T, dtype=np.float64).reshape(-1).copy()
    if T_in.size != n:
        raise ValueError(f"T: shape {T_in.shape}, expected ({n},)")
    if not np.all(np.isfinite(T_in)):
        raise ValueError("T: contains NaN/inf")
    if np.any(T_in < -1e3) or np.any(T_in > 1e3):
        raise ValueError("T: out of plausible range")

    flux_arr = None
    if flux is not None:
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

    sr = _source_rate_array(g, n, source_rate=source_rate, forcing=forcing,
                            forcing_wm2=forcing_wm2, shortwave=shortwave,
                            longwave=longwave, latent=latent, sensible=sensible,
                            greenhouse_forcing=greenhouse_forcing,
                            ocean_flux=ocean_flux, is_water=is_water,
                            heat_capacity=heat_capacity, c_ocean=c_ocean,
                            c_land=c_land)
    # ensure water flags consistent with passed c_ocean/c_land? _source_rate uses defaults; ok

    D = _D(g, d_w_m2_k, transport_d_w_m2_k)
    # conductance
    if g.n_edges > 0:
        L = np.asarray([e.length_m for e in g.edges], dtype=np.float64)
        S = np.asarray([e.shared_length_m for e in g.edges], dtype=np.float64)
        cond = D * S / L
    else:
        cond = np.zeros(0, dtype=np.float64)

    ea = np.asarray([e.a for e in g.edges], dtype=np.int64)
    eb = np.asarray([e.b for e in g.edges], dtype=np.int64)

    # CFL based on conductance (worst-case)
    if n_sub is None:
        if g.n_edges > 0:
            outflow = np.bincount(ea, weights=cond, minlength=n).astype(np.float64) \
                + np.bincount(eb, weights=cond, minlength=n).astype(np.float64)
            rate = outflow / np.maximum(area_arr, _MASS_TINY)
            max_rate = float(np.max(rate)) if n else 0.0
        else:
            max_rate = 0.0
        cfl_macro = max_rate * float(dt_seconds)
        if cfl_macro > 0.0:
            n_sub_calc = max(1, int(math.ceil(cfl_macro / float(cfl_limit) - 1e-12)))
        else:
            n_sub_calc = 1
        n_sub = n_sub_calc
    else:
        n_sub = int(n_sub)
        if n_sub < 1:
            raise ValueError(f"n_sub {n_sub} < 1")
        if n_sub > max_substeps:
            raise ValueError(f"n_sub {n_sub} exceeds max_substeps {max_substeps}")

    # CFL info from conductance flux (or provided flux)
    cfl_info = cfl_substep_count(g, (flux_arr if flux_arr is not None else cond),
                                 dt_seconds=float(dt_seconds), cfl_limit=float(cfl_limit),
                                 area=area_arr, max_substeps=max_substeps)
    required_n_sub = int(cfl_info["n_sub"])
    cfl_warning = None
    if n_sub < required_n_sub:
        # auto clamp unless forced
        if not force_n_sub:
            n_sub = required_n_sub
            cfl_warning = ("n_sub below CFL requirement; clamped to "
                           f"required n_sub={required_n_sub}")
        else:
            cfl_warning = ("n_sub violates CFL requirement "
                           f"(provided {n_sub} < required {required_n_sub})")
    if n_sub > max_substeps:
        raise ValueError(f"n_sub {n_sub} exceeds max_substeps {max_substeps}")

    dt = float(dt_seconds)
    if dt <= 0.0:
        raise ValueError(f"dt_seconds {dt} <= 0")
    dt_sub = dt / float(n_sub)
    cfl_max = float(cfl_info["max_rate"]) * dt_sub
    cfl_violated = bool(cfl_max > float(cfl_limit) + 1e-12)
    if cfl_violated and cfl_warning is None:
        cfl_warning = f"cfl_max exceeds cfl_limit: {cfl_max} > {cfl_limit}"

    energy_before = float(np.sum(area_arr * T_in))

    T = T_in.copy()
    transport_net = 0.0
    for _sub in range(int(n_sub)):
        T_before_sub = T.copy()
        # diffusion flux (recomputed each substep)
        q = cond * (T[ea] - T[eb]) if g.n_edges > 0 else np.zeros(0)
        if flux_arr is not None:
            q = q + flux_arr
        if g.n_edges > 0:
            div_in = (np.bincount(eb, weights=q, minlength=n).astype(np.float64)
                      - np.bincount(ea, weights=q, minlength=n).astype(np.float64))
        else:
            div_in = np.zeros(n, dtype=np.float64)
        T = T + (dt_sub / area_arr) * div_in
        transport_net += float(np.sum(area_arr * (T - T_before_sub)))

    # sources per macro step
    available = T + dt * sr
    # no sink clamping needed for temperature (can be negative), but keep finite
    source_energy = float(np.sum(area_arr * sr * dt))
    T = T + dt * sr

    # clamp temperature
    clamp_count = 0
    if clamp_temperature:
        below = T < clip_min
        above = T > clip_max
        clamp_count = int(np.sum(below) + np.sum(above))
        T = np.clip(T, clip_min, clip_max)

    energy_after = float(np.sum(area_arr * T))
    sources_net = float(np.sum(area_arr * sr * dt))
    energy_residual = energy_after - energy_before - sources_net
    energy_residual_rel = abs(energy_residual) / max(abs(energy_before), _MASS_TINY)

    info = {
        "T": np.asarray(T, dtype=np.float64),
        "t": np.asarray(T, dtype=np.float64),
        "temperature": np.asarray(T, dtype=np.float64),
        "w": np.asarray(T, dtype=np.float64),
        "n_sub": int(n_sub),
        "cfl_max": float(cfl_max),
        "max_rate": float(cfl_info["max_rate"]),
        "cfl_macro": float(cfl_info["cfl_macro"]),
        "dt_sub": float(dt_sub),
        "dt_seconds": float(dt),
        "cfl_limit": float(cfl_limit),
        "energy_before": float(energy_before),
        "energy_after": float(energy_after),
        "mass_before": float(energy_before),
        "mass_after": float(energy_after),
        "energy_residual": float(energy_residual),
        "mass_residual": float(energy_residual),
        "residual": float(energy_residual),
        "energy_residual_rel": float(energy_residual_rel),
        "mass_residual_rel": float(energy_residual_rel),
        "energy_residual_abs": float(abs(energy_residual)),
        "mass_residual_abs": float(abs(energy_residual)),
        "transport_net": float(transport_net),
        "source_energy": float(source_energy),
        "source_mass": float(source_energy),
        "sources_net": float(sources_net),
        "sources_net_energy": float(sources_net),
        "clamp_count": int(clamp_count),
        "clamped": bool(clamp_count > 0),
        "min_T": float(np.min(T)) if T.size else 0.0,
        "max_T": float(np.max(T)) if T.size else 0.0,
        "min_t": float(np.min(T)) if T.size else 0.0,
        "max_t": float(np.max(T)) if T.size else 0.0,
        "min_temperature": float(np.min(T)) if T.size else 0.0,
        "max_temperature": float(np.max(T)) if T.size else 0.0,
        "min_w": float(np.min(T)) if T.size else 0.0,
        "max_w": float(np.max(T)) if T.size else 0.0,
        "cfl_warning": cfl_warning,
        "cfl_violated": bool(cfl_violated),
        "required_n_sub": int(required_n_sub),
    }
    return info


# aliases
energy_step = energy_transport_step
step_energy = energy_transport_step
heat_step = energy_transport_step
transport_energy_step = energy_transport_step
diffusion_step = energy_transport_step
energy_diffusion_step = energy_transport_step


def transport_energy(graph: Any, T0: Any, flux: Any = None, *,
                    dt_seconds: float = 6.0 * 3600.0,
                    steps: int = 1,
                    cfl_limit: float = CFL_LIMIT,
                    area: Any = None,
                    source_rate: Any = None,
                    forcing: Any = None,
                    forcing_wm2: Any = None,
                    shortwave: Any = None,
                    longwave: Any = None,
                    latent: Any = None,
                    sensible: Any = None,
                    greenhouse_forcing: Any = None,
                    ocean_flux: Any = None,
                    is_water: Any = None,
                    heat_capacity: Any = None,
                    c_ocean: float = C_OCEAN,
                    c_land: float = C_LAND,
                    d_w_m2_k: Any = None,
                    transport_d_w_m2_k: Any = None,
                    external_flux: Any = None,
                    clip_min: float = _TEMP_MIN_DEFAULT,
                    clip_max: float = _TEMP_MAX_DEFAULT,
                    clamp_temperature: bool = True,
                    max_substeps: int = _MAX_SUBSTEPS_DEFAULT,
                    force_n_sub: bool = False) -> dict:
    """Run ``steps`` macro steps of conservative energy/temperature transport."""
    g = _as_graph(graph)
    T = np.asarray(T0, dtype=np.float64).reshape(-1).copy()
    if T.size != g.n_domains:
        raise ValueError(f"T0: shape {T.shape}, expected ({g.n_domains},)")
    if steps < 1:
        raise ValueError(f"steps {steps} < 1")
    history = []
    max_residual = 0.0
    n_sub_last = 1
    min_T = float(np.min(T)) if T.size else 0.0
    max_T = float(np.max(T)) if T.size else 0.0
    for _ in range(int(steps)):
        info = energy_transport_step(g, T, flux, dt_seconds=dt_seconds,
                                     cfl_limit=cfl_limit, area=area,
                                     source_rate=source_rate, forcing=forcing,
                                     forcing_wm2=forcing_wm2, shortwave=shortwave,
                                     longwave=longwave, latent=latent,
                                     sensible=sensible,
                                     greenhouse_forcing=greenhouse_forcing,
                                     ocean_flux=ocean_flux, is_water=is_water,
                                     heat_capacity=heat_capacity, c_ocean=c_ocean,
                                     c_land=c_land, d_w_m2_k=d_w_m2_k,
                                     transport_d_w_m2_k=transport_d_w_m2_k,
                                     external_flux=external_flux,
                                     clip_min=clip_min, clip_max=clip_max,
                                     clamp_temperature=clamp_temperature,
                                     max_substeps=max_substeps,
                                     force_n_sub=force_n_sub)
        T = info["T"]
        history.append(info)
        max_residual = max(max_residual, abs(info["energy_residual"]))
        n_sub_last = info["n_sub"]
        min_T = min(min_T, info["min_T"])
        max_T = max(max_T, info["max_T"])
    return {
        "T": np.asarray(T, dtype=np.float64),
        "t": np.asarray(T, dtype=np.float64),
        "temperature": np.asarray(T, dtype=np.float64),
        "w": np.asarray(T, dtype=np.float64),
        "steps": int(steps),
        "max_energy_residual": float(max_residual),
        "max_mass_residual": float(max_residual),
        "energy_residual": float(max_residual),
        "mass_residual": float(max_residual),
        "residual": float(max_residual),
        "n_sub": int(n_sub_last),
        "min_T": float(min_T),
        "max_T": float(max_T),
        "min_t": float(min_T),
        "max_t": float(max_T),
        "min_temperature": float(min_T),
        "max_temperature": float(max_T),
        "min_w": float(min_T),
        "max_w": float(max_T),
        "history": history,
        "dt_seconds": float(dt_seconds),
        "cfl_limit": float(cfl_limit),
    }


# aliases
energy_transport = transport_energy
heat_transport = transport_energy
run_energy_transport = transport_energy
step_energy_transport = energy_transport_step
energy_balance_transport = transport_energy


def energy_balance_domains(graph: Any, annual_flux: Any, alpha: Any,
                          is_water: Any = None, *, radius: float | None = None,
                          greenhouse_forcing: Any = 0.0,
                          ocean_flux: Any = None,
                          steps: int = DEFAULT_STEPS,
                          dt_s: float = DEFAULT_DT_S,
                          initial_c: Any = 0.0,
                          belts: int = DEFAULT_BELTS,
                          areas: Any = None,
                          transport_b_w_m2_k: Any = None,
                          transport_d_w_m2_k: Any = None,
                          clamp_min: float = _TEMP_MIN_DEFAULT,
                          clamp_max: float = _TEMP_MAX_DEFAULT) -> np.ndarray:
    """Annual EBM on domains (reuses climate.ebalance.energy_balance_cells)."""
    g = _as_graph(graph)
    n = g.n_domains
    lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=float)
    if areas is None:
        areas_arr = np.asarray([float(d.area_m2) for d in g.domains], dtype=float)
    else:
        areas_arr = np.asarray(areas, dtype=float)
    water_flags = _water_flags(g, is_water)
    r = float(g.radius_m) if radius is None else float(radius)
    # Auto-reduce belts to a feasible value for sparse domain sets.
    try:
        b_req = int(belts)
    except (TypeError, ValueError):
        b_req = _eb.DEFAULT_BELTS
    candidates = [b_req] + [c for c in (_eb.DEFAULT_BELTS, 24, 18, 12, 6, 4, 3, 2)
                    if 2 <= c < b_req]
    belts_use = b_req
    for b in candidates:
        if b < 2:
            continue
        try:
            idx = _eb.belt_index(lat, b)
            if bool(np.all(np.bincount(idx, minlength=b) > 0)):
                belts_use = int(b)
                break
        except Exception:
            continue
    if belts_use < 2:
        belts_use = 2
    t = _eb.energy_balance_cells(
        annual_flux, alpha, water_flags, lat, radius=r,
        greenhouse_forcing=greenhouse_forcing, ocean_flux=ocean_flux,
        steps=steps, dt_s=dt_s, initial_c=initial_c, belts=belts_use,
        areas=areas_arr, transport_b_w_m2_k=transport_b_w_m2_k,
        transport_d_w_m2_k=transport_d_w_m2_k)
    t = np.asarray(t, dtype=float)
    if clamp_min is not None or clamp_max is not None:
        lo = -np.inf if clamp_min is None else float(clamp_min)
        hi = np.inf if clamp_max is None else float(clamp_max)
        t = np.clip(t, lo, hi)
    return np.asarray(t, dtype=np.float64)


# aliases
domain_energy_balance = energy_balance_domains
energy_balance = energy_balance_domains
domains_energy_balance = energy_balance_domains


def seasonal_energy_balance_domains(graph: Any, t_annual: Any, flux_month: Any,
                                   alpha_month: Any, is_water: Any = None, *,
                                   c_ocean: float = C_OCEAN,
                                   c_land: float = C_LAND,
                                   transport_b_w_m2_k: Any = None,
                                   transport_d_w_m2_k: Any = None,
                                   month_days: float = 365.25 / 12.0,
                                   cycles: int = 2,
                                   belts: int = DEFAULT_BELTS,
                                   areas: Any = None,
                                   radius: float | None = None) -> dict:
    """Seasonal EBM on domains (reuses climate.ebalance.seasonal_energy_balance_cells)."""
    g = _as_graph(graph)
    n = g.n_domains
    lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=float)
    if areas is None:
        areas_arr = np.asarray([float(d.area_m2) for d in g.domains], dtype=float)
    else:
        areas_arr = np.asarray(areas, dtype=float)
    water_flags = _water_flags(g, is_water)
    r = float(g.radius_m) if radius is None else float(radius)
    belts_use = int(belts)
    for b in [int(belts)] + [c for c in (24, 18, 12, 6, 4, 3, 2) if c < int(belts)]:
        try:
            _eb._effective_seasonal_belts(lat, b)
            belts_use = b
            break
        except Exception:
            continue
    if belts_use < 2:
        belts_use = 2
    res = _eb.seasonal_energy_balance_cells(
        t_annual, flux_month, alpha_month, water_flags, lat,
        c_ocean=c_ocean, c_land=c_land,
        transport_b_w_m2_k=(B_CONSTANT if transport_b_w_m2_k is None else transport_b_w_m2_k),
        transport_d_w_m2_k=transport_d_w_m2_k,
        month_days=month_days, cycles=cycles, belts=belts_use,
        areas=areas_arr, radius=r)
    return res


# aliases
seasonal_energy_balance = seasonal_energy_balance_domains
domain_seasonal_energy_balance = seasonal_energy_balance_domains
seasonal_energy = seasonal_energy_balance_domains


def non_negative(T: Any, tol: float = 0.0) -> bool:
    arr = np.asarray(T, dtype=np.float64).reshape(-1)
    return bool(np.all(arr >= -float(tol)))


def mass_balance(graph: Any, T_before: Any, T_after: Any, flux: Any = None, *,
                 dt_seconds: float | None = None, area: Any = None) -> dict:
    """Diagnostic energy balance between two temperature states."""
    g = _as_graph(graph)
    ab = _areas(g) if area is None else np.asarray(area, dtype=np.float64)
    tb = np.asarray(T_before, dtype=np.float64).reshape(-1)
    ta = np.asarray(T_after, dtype=np.float64).reshape(-1)
    mb = float(np.sum(ab * tb))
    ma = float(np.sum(ab * ta))
    return {
        "mass_before": mb,
        "mass_after": ma,
        "energy_before": mb,
        "energy_after": ma,
        "mass_residual": float(ma - mb),
        "energy_residual": float(ma - mb),
        "mass_residual_abs": float(abs(ma - mb)),
        "energy_residual_abs": float(abs(ma - mb)),
        "rel_residual": float(abs(ma - mb) / max(abs(mb), _MASS_TINY)),
        "min_before": float(np.min(tb)) if tb.size else 0.0,
        "max_before": float(np.max(tb)) if tb.size else 0.0,
        "min_after": float(np.min(ta)) if ta.size else 0.0,
        "max_after": float(np.max(ta)) if ta.size else 0.0,
    }


energy_mass_balance = mass_balance
energy_balance_residual = mass_balance


def divergence(graph: Any, flux: Any) -> np.ndarray:
    return np.asarray(_tr.divergence(graph, flux), dtype=np.float64)


def antisymmetry_check(graph: Any, flux: Any) -> bool:
    return bool(_tr.antisymmetry_check(graph, flux))


def clamp_temperature(T: Any, lo: float = _TEMP_MIN_DEFAULT,
                      hi: float = _TEMP_MAX_DEFAULT) -> np.ndarray:
    return np.asarray(np.clip(np.asarray(T, dtype=float), lo, hi), dtype=np.float64)


__all__ = [
    "energy_transport_step", "energy_step", "step_energy", "heat_step",
    "transport_energy_step", "diffusion_step", "energy_diffusion_step",
    "transport_energy", "energy_transport", "heat_transport",
    "run_energy_transport", "step_energy_transport", "energy_balance_transport",
    "cfl_substep_count", "conductance", "heat_flux", "diffusion_flux",
    "edge_heat_flux", "energy_balance_domains", "energy_balance",
    "domain_energy_balance", "domains_energy_balance",
    "seasonal_energy_balance_domains", "seasonal_energy_balance",
    "domain_seasonal_energy_balance", "seasonal_energy",
    "non_negative", "mass_balance", "energy_mass_balance",
    "energy_balance_residual", "divergence", "antisymmetry_check",
    "clamp_temperature",
    "EARTH_RADIUS_M", "CFL_LIMIT", "A_CONSTANT", "B_CONSTANT",
    "C_OCEAN", "C_LAND", "DEFAULT_STEPS", "DEFAULT_DT_S", "DEFAULT_BELTS",
    "SEASONAL_T_MONTH_ABS_LIMIT_C",
]
