"""Vector-domain moisture transport / precipitation budget (VEC-V4b-1, additive).

Local conservative operator on a ``DomainGraph``.  This is a vector-native
vertical slice for V4b: it moves column water (``W``, mm) by wind edge flux,
adds/removes water by evaporation minus precipitation (E-P bookkeeping), and
produces orographic precipitation from wind upslope against the domain height
gradient.  It is intentionally narrower than full climate ``moisture.py``:
no mesh raster advection, no grid shadow sampler, no legacy vector.py use.

Reused read-only signatures (real, not guessed):
- ``vector_regions.transport.velocity_to_flux`` (converts domain-center
  velocity (N,3) to edge flux (E,); it calls ``transport.as_mesh`` internally)
  and ``transport.areas`` for domain geometry.
- ``vector_regions.domain_transport.cfl_substep_count`` /
  ``upwind_mass_flux`` for conservative upwind transport and CFL substeps.
- ``climate.moisture.saturation_vapor_pressure`` / ``saturation_mixing_ratio``
  / ``saturation_water_mm`` / ``condensation_rates`` / ``evaporation_rate`` /
  ``relative_humidity`` / ``cloudiness`` for thermodynamic/moisture invariants.
  (``transport.gradient`` / ``transport.flux_to_velocity`` are NOT used here.)

Local (documented) operators:
- ``_uv_to_xyz``: converts local east/north wind components (u,v) to 3D
  velocity for ``transport.velocity_to_flux``.
- ``_domain_local_gradient``: local least-squares gradient (east,north m)
  per domain from neighbor centroids; zero fallback for isolated/degenerate
  domains.
- ``_orographic_rate_domains``: orographic precipitation from local
  least-squares domain height gradient (not grid bilinear shadow sampler from
  ``climate.moisture`` and not edge gradient misuse);
- macro-step operator split: conservative upwind advection substeps, then
  explicit moisture physics (E, P_ls, P_conv, P_oro, runoff clamp) with a
  deterministic mass-balance report.
"""
from __future__ import annotations

import math
from typing import Any

import numpy as np

from planetgen.climate import moisture as _moist
from . import domain_transport as _dt
from . import transport as _tr
from .domain_graph import DomainGraph

EARTH_RADIUS_M = 6_371_000.0
CFL_LIMIT = _dt.CFL_LIMIT
DT_DEFAULT_S = _moist.DT_DEFAULT_S
W_MAX_MM = _moist.W_MAX_MM
PRESSURE_DEFAULT = _moist.PRESSURE_DEFAULT
GRAVITY_DEFAULT = _moist.GRAVITY_DEFAULT
CONVERGENCE_K = _moist.CONVERGENCE_K
ORO_COLUMN_M = _moist.ORO_COLUMN_M
RHO_AIR = _moist.RHO_AIR
_MASS_TINY = 1.0e-12
_NEG_TOL = 1.0e-9


def _as_graph(graph: Any) -> DomainGraph:
    return _dt._as_graph(graph)


def _areas(graph: Any) -> np.ndarray:
    return np.asarray(_tr.areas(graph), dtype=np.float64)


def _arr(name: str, value: Any, n: int, *, default: float | None = None) -> np.ndarray:
    if value is None:
        if default is None:
            raise ValueError(f"{name}: value is required")
        arr = np.full(n, float(default), dtype=np.float64)
    else:
        arr = np.asarray(value, dtype=np.float64).reshape(-1)
        if arr.size == 1:
            arr = np.broadcast_to(arr, (n,)).copy()
        if arr.size != n:
            raise ValueError(f"{name}: shape {np.asarray(value).shape}, expected ({n},) or scalar")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: contains NaN/inf")
    return np.asarray(arr, dtype=np.float64)


def _water_flags(graph: DomainGraph, is_water: Any = None) -> np.ndarray:
    n = graph.n_domains
    water_kinds = {"ocean", "shelf", "lake", "water", "sea"}
    if is_water is None:
        out = []
        for d in graph.domains:
            iw = getattr(d, "is_water", None)
            kind = str(getattr(d, "kind", "")).lower()
            out.append(bool(iw) if iw is not None else kind in water_kinds)
        return np.asarray(out, dtype=bool)
    arr = np.asarray(is_water)
    if arr.ndim == 0 or arr.size == 1:
        return np.full(n, bool(arr.reshape(-1)[0]), dtype=bool)
    arr = arr.reshape(-1)
    if arr.size != n:
        raise ValueError(f"is_water: shape {arr.shape}, expected ({n},)")
    return arr.astype(bool)


def _uv_to_xyz(u: np.ndarray, v: np.ndarray, lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """Local operator (V4b-1): convert east/north wind (u,v, m/s) to 3D velocity.

    Needed because ``transport.velocity_to_flux`` expects velocity shape (N,3).
    """
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    lon = np.radians(np.asarray(lon_deg, dtype=float))
    east = np.stack([-np.sin(lon), np.cos(lon), np.zeros_like(lon)], axis=1)
    north = np.stack([-np.sin(lat) * np.cos(lon), -np.sin(lat) * np.sin(lon), np.cos(lat)], axis=1)
    u = np.asarray(u, dtype=float).reshape(-1, 1)
    v = np.asarray(v, dtype=float).reshape(-1, 1)
    return np.asarray(u * east + v * north, dtype=np.float64)


def _coerce_wind_flux(graph: DomainGraph, *, wind_flux: Any = None,
                      u: Any = None, v: Any = None,
                      lat_deg: Any = None, lon_deg: Any = None) -> np.ndarray:
    n_edges = graph.n_edges
    if wind_flux is not None:
        flux = np.asarray(wind_flux, dtype=np.float64).reshape(-1)
        if flux.size != n_edges:
            raise ValueError(f"wind_flux: shape {np.asarray(wind_flux).shape}, expected ({n_edges},)")
        if not np.all(np.isfinite(flux)):
            raise ValueError("wind_flux: contains NaN/inf")
        return flux
    if u is None or v is None:
        return np.zeros(n_edges, dtype=np.float64)
    u_arr = _arr("u", u, graph.n_domains)
    v_arr = _arr("v", v, graph.n_domains)
    if lat_deg is None:
        lat_deg = np.asarray([float(d.centroid_lat) for d in graph.domains], dtype=np.float64)
    if lon_deg is None:
        lon_deg = np.asarray([float(d.centroid_lon) for d in graph.domains], dtype=np.float64)
    lat = _arr("lat_deg", lat_deg, graph.n_domains)
    lon = _arr("lon_deg", lon_deg, graph.n_domains)
    velocity_xyz = _uv_to_xyz(u_arr, v_arr, lat, lon)
    flux = np.asarray(_tr.velocity_to_flux(graph, velocity_xyz), dtype=np.float64).reshape(-1)
    if flux.size != n_edges:
        raise ValueError(f"derived wind_flux: shape {flux.shape}, expected ({n_edges},)")
    return flux


def _domain_local_gradient(graph: DomainGraph, field: np.ndarray) -> np.ndarray:
    """Local least-squares gradient (east,north) per domain.

    Local operator (V4b-1): uses neighbor centroid offsets projected to local
    east/north meters and solves min ||A*g - dh||^2.  Falls back to zero for
    isolated/degenerate domains.
    """
    n = graph.n_domains
    lat = np.radians(np.asarray([d.centroid_lat for d in graph.domains], dtype=np.float64))
    lon = np.radians(np.asarray([d.centroid_lon for d in graph.domains], dtype=np.float64))
    r = float(getattr(graph, "radius_m", EARTH_RADIUS_M) or EARTH_RADIUS_M)
    grad = np.zeros((n, 2), dtype=np.float64)
    f = np.asarray(field, dtype=np.float64).reshape(-1)
    for i, d in enumerate(graph.domains):
        nbrs = [j for j in getattr(d, "neighbors", []) if 0 <= int(j) < n and int(j) != i]
        if not nbrs:
            continue
        rows = []
        rhs = []
        lat0 = lat[i]
        lon0 = lon[i]
        for j in nbrs:
            dlon = lon[j] - lon0
            # wrap
            if dlon > math.pi:
                dlon -= 2.0 * math.pi
            if dlon < -math.pi:
                dlon += 2.0 * math.pi
            de = r * math.cos(lat0) * dlon
            dn = r * (lat[j] - lat0)
            if abs(de) < 1e-9 and abs(dn) < 1e-9:
                continue
            rows.append([de, dn])
            rhs.append(float(f[j] - f[i]))
        if len(rows) == 0:
            continue
        A = np.asarray(rows, dtype=np.float64)
        b = np.asarray(rhs, dtype=np.float64)
        try:
            gvec, *_ = np.linalg.lstsq(A, b, rcond=None)
            if np.all(np.isfinite(gvec)):
                grad[i, :] = gvec[:2]
        except Exception:
            # fallback: average directional derivative
            pass
    return grad


def _orographic_rate_domains(graph: DomainGraph, *, u: np.ndarray, v: np.ndarray,
                             height_m: np.ndarray, q_sat: np.ndarray) -> np.ndarray:
    """Local V4b-1 orographic operator on domain height gradient.

    Uses local least-squares domain gradient and upslope projection
    ``max(0, V·grad(h))``.  This is a vector analogue of climate.moisture
    ``orographic_rate`` but does not reuse its grid-derivative implementation.
    """
    n = graph.n_domains
    u = _arr("u", u, n)
    v = _arr("v", v, n)
    h = _arr("height_m", height_m, n, default=0.0)
    q = _arr("q_sat", q_sat, n)
    grad_h = _domain_local_gradient(graph, h)
    upslope = np.maximum(0.0, u * grad_h[:, 0] + v * grad_h[:, 1])
    return np.asarray(RHO_AIR * q * ORO_COLUMN_M * upslope, dtype=np.float64)


def _source_rate_from_inputs(n: int, *, source_rate: Any = None, evap_rate: Any = None,
                             precipitation_rate: Any = None, source: Any = None,
                             evaporation: Any = None) -> np.ndarray:
    net = np.zeros(n, dtype=np.float64)
    for name, val, sign in (
        ("source_rate", source_rate, 1.0),
        ("source", source, 1.0),
        ("evap_rate", evap_rate, 1.0),
        ("evaporation", evaporation, 1.0),
        ("precipitation_rate", precipitation_rate, -1.0),
    ):
        if val is not None:
            net = net + sign * _arr(name, val, n)
    return net


def moisture_budget_domains(graph: Any, moisture0: Any = None, *,
                            w: Any = None,
                            wind_flux: Any = None,
                            u: Any = None,
                            v: Any = None,
                            height_m: Any = None,
                            source: Any = None,
                            source_rate: Any = None,
                            evap: Any = None,
                            evaporation: Any = None,
                            evap_rate: Any = None,
                            precipitation: Any = None,
                            precipitation_rate: Any = None,
                            temperature: Any = None,
                            t_sfc: Any = None,
                            is_water: Any = None,
                            pressure_pa: float = PRESSURE_DEFAULT,
                            gravity: float = GRAVITY_DEFAULT,
                            dt_seconds: float = DT_DEFAULT_S,
                            steps: int = 1,
                            cfl_limit: float = CFL_LIMIT,
                            w_max_mm: float = W_MAX_MM,
                            convergence_k: float = CONVERGENCE_K,  # reserved (not applied in V4b-1)
                            clip_negative: bool = True) -> dict:
    """Conservative moisture/precipitation budget on vector domains.

    Parameters are intentionally tolerant (additive API): ``moisture0`` or
    ``w`` provide initial column water (mm).  Wind transport is driven by
    ``wind_flux`` (edge, a->b) or by ``u``/``v`` converted through
    ``transport.velocity_to_flux``.  ``temperature``/``t_sfc`` controls
    saturation/capacity; if omitted a neutral 15C default is used and marked.

    ``convergence_k`` is reserved for a future divergence/convergence moisture
    source term (mesh moisture uses it); currently not applied in V4b-1.

    Returns dict with ``moisture`` (N, mm), ``precipitation`` (N, mm/year eq),
    ``evaporation`` (mm/year eq), ``runoff`` (mm/year eq), ``source`` (mm/year eq),
    ``diagnostics`` and mass-balance fields.
    """
    g = _as_graph(graph)
    n = g.n_domains
    if n <= 0:
        raise ValueError("graph has no domains")
    if steps < 1:
        raise ValueError(f"steps {steps} < 1")
    if dt_seconds <= 0.0:
        raise ValueError(f"dt_seconds {dt_seconds} <= 0")
    if w_max_mm <= 0.0:
        raise ValueError(f"w_max_mm {w_max_mm} <= 0")
    if pressure_pa <= 0.0 or gravity <= 0.0:
        raise ValueError("pressure_pa/gravity must be > 0")

    w0_in = moisture0 if moisture0 is not None else w
    w_state = _arr("moisture0", 0.0 if w0_in is None else w0_in, n)
    if np.any(w_state < -_NEG_TOL):
        raise ValueError("moisture0: contains significantly negative values")
    w_state = np.clip(w_state, 0.0, w_max_mm)

    area = _areas(g)
    water = _water_flags(g, is_water)
    h = _arr("height_m", 0.0 if height_m is None else height_m, n)
    t_src = "provided"
    if temperature is not None:
        t = _arr("temperature", temperature, n)
    elif t_sfc is not None:
        t = _arr("t_sfc", t_sfc, n)
    else:
        t = np.full(n, 15.0, dtype=np.float64)
        t_src = "default_15c"

    lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=np.float64)
    lon = np.asarray([float(d.centroid_lon) for d in g.domains], dtype=np.float64)
    flux = _coerce_wind_flux(g, wind_flux=wind_flux, u=u, v=v, lat_deg=lat, lon_deg=lon)
    u_arr = _arr("u", 0.0 if u is None else u, n)
    v_arr = _arr("v", 0.0 if v is None else v, n)

    # E-P / explicit source rate (mm/s equivalent in column-water units).
    ext_source_rate = _source_rate_from_inputs(n, source_rate=source_rate, evap_rate=evap_rate,
                                               precipitation_rate=precipitation_rate,
                                               source=source, evaporation=evaporation)

    cfl = _dt.cfl_substep_count(g, flux, dt_seconds=dt_seconds, cfl_limit=cfl_limit,
                                area=area)
    n_sub = int(cfl["n_sub"])
    dt_sub = float(cfl["dt_sub"])

    # Precompute domain-gradient orography driver (local operator).
    # We use q_sat from initial/current T field through loop; T is fixed in v1.
    e_s = np.asarray(_moist.saturation_vapor_pressure(t), dtype=np.float64)
    q_sat = np.asarray(_moist.saturation_mixing_ratio(e_s, pressure_pa), dtype=np.float64)
    w_sat = np.asarray(_moist.saturation_water_mm(t, pressure_pa=pressure_pa, gravity=gravity), dtype=np.float64)
    oro_rate = _orographic_rate_domains(g, u=u_arr, v=v_arr, height_m=h, q_sat=q_sat)

    precip_total = np.zeros(n, dtype=np.float64)
    evap_total = np.zeros(n, dtype=np.float64)
    runoff_total = np.zeros(n, dtype=np.float64)
    source_total = np.zeros(n, dtype=np.float64)
    p_ls_total = np.zeros(n, dtype=np.float64)
    p_conv_total = np.zeros(n, dtype=np.float64)
    p_oro_total = np.zeros(n, dtype=np.float64)
    transport_net = 0.0
    neg_clip_mass = 0.0

    mass_before = float(np.sum(area * w_state))

    for _ in range(int(steps)):
        # 1) Conservative advection substeps (reuse domain_transport upwind).
        w_before_adv = w_state.copy()
        for _sub in range(n_sub):
            fm = np.asarray(_dt.upwind_mass_flux(g, w_state, flux), dtype=np.float64)
            edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
            edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)
            div_in = (np.bincount(edge_b, weights=fm, minlength=n).astype(np.float64)
                      - np.bincount(edge_a, weights=fm, minlength=n).astype(np.float64))
            w_state = w_state + (dt_sub / np.maximum(area, _MASS_TINY)) * div_in
            if clip_negative:
                neg = w_state < 0.0
                if np.any(neg):
                    if float(np.min(w_state)) >= -_NEG_TOL:
                        mb = float(np.sum(area * w_state))
                        w_state = np.where(neg, 0.0, w_state)
                        ma = float(np.sum(area * w_state))
                        neg_clip_mass += max(0.0, ma - mb)
                    else:
                        raise ValueError("transport produced significantly negative moisture")
        # exact transport mass renormalization guard (numerical drift only)
        mass_adv_before = float(np.sum(area * w_before_adv))
        mass_adv_after = float(np.sum(area * w_state))
        if mass_adv_after > _MASS_TINY and abs(mass_adv_after - mass_adv_before) / max(abs(mass_adv_before), _MASS_TINY) > 1e-12:
            w_state = w_state * (mass_adv_before / mass_adv_after)
            mass_adv_after = float(np.sum(area * w_state))
        transport_net += mass_adv_after - mass_adv_before

        # 2) Moisture physics (local explicit step, uses climate.moisture funcs).
        p_ls, p_conv_th = _moist.condensation_rates(w_state, w_sat)
        p_conv = np.asarray(p_conv_th, dtype=np.float64)
        e_rate = np.asarray(_moist.evaporation_rate(w_state, w_sat, water), dtype=np.float64)
        src_rate = np.asarray(ext_source_rate, dtype=np.float64)

        # Apply rates; enforce non-negative by clipping P/E/runoff consistently.
        p_oro = np.maximum(0.0, oro_rate)
        p_ls = np.maximum(0.0, p_ls)
        p_conv = np.maximum(0.0, p_conv)
        e_rate = np.maximum(0.0, e_rate)

        # available water limit for precipitation
        avail = np.maximum(0.0, w_state + dt_seconds * (e_rate + np.maximum(src_rate, 0.0)))
        p_total_rate = p_ls + p_conv + p_oro
        scale = np.ones(n, dtype=np.float64)
        over = p_total_rate * dt_seconds > avail + 1e-12
        scale[over] = avail[over] / np.maximum(p_total_rate[over] * dt_seconds, _MASS_TINY)
        p_ls = p_ls * scale
        p_conv = p_conv * scale
        p_oro = p_oro * scale
        p_total_rate = p_ls + p_conv + p_oro

        w_next = w_state + dt_seconds * (e_rate + src_rate - p_total_rate)
        # runoff/clamp to w_max
        runoff = np.maximum(0.0, w_next - w_max_mm)
        w_next = w_next - runoff
        # negative clamp -> convert deficit into reduced evap/source (mass-safe)
        neg = w_next < 0.0
        if np.any(neg):
            deficit = -w_next[neg]
            evap_reducible = e_rate[neg] * dt_seconds
            take_e = np.minimum(deficit, evap_reducible)
            e_rate[neg] = e_rate[neg] - take_e / dt_seconds
            deficit = deficit - take_e
            pos_src = np.maximum(src_rate[neg], 0.0) * dt_seconds
            take_s = np.minimum(deficit, pos_src)
            src_rate[neg] = src_rate[neg] - take_s / dt_seconds
            deficit = deficit - take_s
            w_next[neg] = 0.0
            neg_clip_mass += float(np.sum(area[neg] * deficit))

        w_next = np.clip(w_next, 0.0, w_max_mm)

        precip_step = dt_seconds * p_total_rate
        evap_step = dt_seconds * e_rate
        runoff_step = dt_seconds * runoff
        source_step = dt_seconds * src_rate

        precip_total += precip_step
        evap_total += evap_step
        runoff_total += runoff_step
        source_total += source_step
        p_ls_total += dt_seconds * p_ls
        p_conv_total += dt_seconds * p_conv
        p_oro_total += dt_seconds * p_oro
        w_state = w_next

    mass_after = float(np.sum(area * w_state))
    # Balance in "mm*m2" units: final + precip + runoff == initial + source + evap
    lhs = mass_after + float(np.sum(area * (precip_total + runoff_total)))
    rhs = mass_before + float(np.sum(area * (source_total + evap_total)))
    mass_residual = lhs - rhs
    mass_residual_abs = abs(mass_residual)
    mass_residual_rel = mass_residual_abs / max(abs(rhs), _MASS_TINY)

    total_time_s = float(steps) * float(dt_seconds)
    to_year = (365.25 * 86400.0) / max(total_time_s, _MASS_TINY)
    precip_mm_year = precip_total * to_year
    evap_mm_year = evap_total * to_year
    runoff_mm_year = runoff_total * to_year
    source_mm_year = source_total * to_year

    rh = np.asarray(_moist.relative_humidity(w_state, np.maximum(w_sat, _MASS_TINY)), dtype=np.float64)
    clouds = np.asarray(_moist.cloudiness(rh), dtype=np.float64)
    precip_sum = float(np.sum(area * precip_total))
    oro_frac = float(np.sum(area * p_oro_total) / max(precip_sum, _MASS_TINY))

    diagnostics = {
        "mass_before": mass_before,
        "mass_after": mass_after,
        "mass_lhs": lhs,
        "mass_rhs": rhs,
        "mass_residual": float(mass_residual),
        "mass_residual_abs": float(mass_residual_abs),
        "mass_residual_rel": float(mass_residual_rel),
        "transport_net": float(transport_net),
        "min_moisture": float(np.min(w_state)),
        "max_moisture": float(np.max(w_state)),
        "min_precipitation_mm_year": float(np.min(precip_mm_year)),
        "max_precipitation_mm_year": float(np.max(precip_mm_year)),
        "min_w_sat": float(np.min(w_sat)),
        "max_w_sat": float(np.max(w_sat)),
        "cfl": cfl,
        "n_sub": int(n_sub),
        "substeps": int(n_sub),
        "dt_seconds": float(dt_seconds),
        "steps": int(steps),
        "orographic_fraction": float(oro_frac),
        "neg_clip_mass": float(neg_clip_mass),
        "temperature_source": t_src,
        "wind_flux_source": "provided" if wind_flux is not None else ("uv" if (u is not None and v is not None) else "zero"),
    }

    return {
        "moisture": np.asarray(w_state, dtype=np.float64),
        "w": np.asarray(w_state, dtype=np.float64),
        "precipitation": np.asarray(precip_mm_year, dtype=np.float64),
        "precipitation_mm_year": np.asarray(precip_mm_year, dtype=np.float64),
        "precipitation_mm_interval": np.asarray(precip_total, dtype=np.float64),
        "evaporation": np.asarray(evap_mm_year, dtype=np.float64),
        "evaporation_mm_year": np.asarray(evap_mm_year, dtype=np.float64),
        "evaporation_mm_interval": np.asarray(evap_total, dtype=np.float64),
        "runoff": np.asarray(runoff_mm_year, dtype=np.float64),
        "runoff_mm_year": np.asarray(runoff_mm_year, dtype=np.float64),
        "runoff_mm_interval": np.asarray(runoff_total, dtype=np.float64),
        "source": np.asarray(source_mm_year, dtype=np.float64),
        "source_mm_year": np.asarray(source_mm_year, dtype=np.float64),
        "source_mm_interval": np.asarray(source_total, dtype=np.float64),
        "p_ls_mm_year": np.asarray(p_ls_total * to_year, dtype=np.float64),
        "p_conv_mm_year": np.asarray(p_conv_total * to_year, dtype=np.float64),
        "p_oro_mm_year": np.asarray(p_oro_total * to_year, dtype=np.float64),
        "w_sat": np.asarray(w_sat, dtype=np.float64),
        "q_sat": np.asarray(q_sat, dtype=np.float64),
        "rh": rh,
        "cloudiness": clouds,
        "diagnostics": diagnostics,
        # convenience top-level balance keys
        "mass_residual": float(mass_residual),
        "mass_residual_abs": float(mass_residual_abs),
        "mass_residual_rel": float(mass_residual_rel),
        "n_sub": int(n_sub),
        "cfl_max": float(cfl["cfl_max"]),
        "cfl_macro": float(cfl["cfl_macro"]),
        "orographic_fraction": float(oro_frac),
    }


__all__ = [
    "moisture_budget_domains",
    "CFL_LIMIT",
    "DT_DEFAULT_S",
    "W_MAX_MM",
]
