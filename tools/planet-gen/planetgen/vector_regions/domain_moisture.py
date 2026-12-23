"""Vector-domain moisture transport / precipitation budget (VEC-V4b-1/2b, additive).

Local conservative operator on a `DomainGraph`.  Vector-native moisture slice:
moves column water (`W`, mm) by wind edge flux, applies wind-speed shadow/rainout
relaxation (mesh-analog), adds moisture-divergence convergence precipitation term,
adds/removes water by E-P bookkeeping, and produces orographic precipitation from
wind upslope against domain height gradient.  V4b-2b adds mesh-parity physics
(shadow/rainout, convergence_k, monthly 12,N driver + annual aggregation, global
evap rescaling/balance report) while keeping conservative advection and
non-negative/clipped mass handling.

Reused read-only signatures (real, not guessed):
- `vector_regions.transport.velocity_to_flux` (converts domain-center
  velocity (N,3) to edge flux (E,); it calls `transport.as_mesh` internally)
  and `transport.areas` for domain geometry.
- `vector_regions.domain_transport.cfl_substep_count` /
  `upwind_mass_flux` for conservative upwind transport and CFL substeps.
- `climate.moisture.saturation_vapor_pressure` / `saturation_mixing_ratio`
  / `saturation_water_mm` / `condensation_rates` / `evaporation_rate` /
  `relative_humidity` / `cloudiness` for thermodynamic/moisture invariants.
  (`transport.gradient` / `transport.flux_to_velocity` are NOT used here.)

Local (documented) operators:
- `_uv_to_xyz`: converts local east/north wind components (u,v) to 3D
  velocity for `transport.velocity_to_flux`.
- `_domain_local_gradient`: local least-squares gradient (east,north m)
  per domain from neighbor centroids; zero fallback for isolated/degenerate
  domains.
- `_orographic_rate_domains`: orographic precipitation from local
  least-squares domain height gradient (not grid bilinear shadow sampler from
  `climate.moisture` and not edge gradient misuse);
- shadow/rainout relaxation (local analog of mesh `SHADOW_LAND_M`/`SHADOW_OCEAN_M`);
- convergence term from upwind moisture-flux divergence (mesh analog, `convergence_k`);
- macro-step operator split: conservative upwind advection substeps, shadow relaxation,
  then explicit moisture physics (E, P_ls, P_conv, P_oro, runoff clamp) with a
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
SHADOW_LAND_M = _moist.SHADOW_LAND_M
SHADOW_OCEAN_M = _moist.SHADOW_OCEAN_M
MESH_MONTHS = 12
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


def _monthly_driver(value: Any, n: int, name: str) -> np.ndarray | None:
    """Normalize scalar/(n,)/(12,n)/(n,12)/(1,n) to (12,n) float64."""
    if value is None:
        return None
    arr = np.asarray(value, dtype=np.float64)
    if arr.ndim == 0:
        return np.full((MESH_MONTHS, n), float(arr), dtype=np.float64)
    if arr.ndim == 1:
        if arr.size == 1:
            return np.full((MESH_MONTHS, n), float(arr.reshape(-1)[0]), dtype=np.float64)
        if arr.size == n:
            return np.broadcast_to(arr.reshape(1, n), (MESH_MONTHS, n)).copy()
    if arr.ndim == 2:
        if arr.shape == (MESH_MONTHS, n):
            return arr.copy()
        if arr.shape == (n, MESH_MONTHS):
            return arr.T.copy()
        if arr.shape == (1, n):
            return np.broadcast_to(arr, (MESH_MONTHS, n)).copy()
        if arr.shape == (MESH_MONTHS, 1):
            return np.broadcast_to(arr, (MESH_MONTHS, n)).copy()
    raise ValueError(f"{name}: expected scalar, ({n},), (12,{n}) or ({n},12), got {arr.shape}")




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
                            t_month: Any = None,
                            u_month: Any = None,
                            v_month: Any = None,
                            wind_flux_month: Any = None,
                            precip_month_driver: Any = None,
                            sbar_month: Any = None,
                            is_water: Any = None,
                            pressure_pa: float = PRESSURE_DEFAULT,
                            gravity: float = GRAVITY_DEFAULT,
                            dt_seconds: float = DT_DEFAULT_S,
                            steps: int = 1,
                            cfl_limit: float = CFL_LIMIT,
                            w_max_mm: float = W_MAX_MM,
                            convergence_k: float = CONVERGENCE_K,
                            clip_negative: bool = True) -> dict:
    """Conservative moisture/precipitation budget on vector domains.

    V4b-2b mesh-parity additions (additive): wind-speed shadow/rainout relaxation,
    convergence_k moisture-divergence precipitation term, optional monthly (12,N)
    driver (t_month/u_month/v_month/wind_flux_month) with annual aggregation, and
    global evaporation rescaling/balance report (mesh-style E-P closure).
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
    lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=np.float64)
    lon = np.asarray([float(d.centroid_lon) for d in g.domains], dtype=np.float64)
    ext_source_rate = _source_rate_from_inputs(n, source_rate=source_rate, evap_rate=evap_rate,
                                               precipitation_rate=precipitation_rate,
                                               source=source, evaporation=evaporation)

    monthly = any(x is not None for x in (t_month, u_month, v_month, wind_flux_month))
    t_month_arr = _monthly_driver(t_month, n, "t_month")
    u_month_arr = _monthly_driver(u_month, n, "u_month")
    v_month_arr = _monthly_driver(v_month, n, "v_month")
    flux_month_arr = _monthly_driver(wind_flux_month, g.n_edges, "wind_flux_month") if wind_flux_month is not None else None
    if monthly:
        if t_month_arr is None:
            t_base = temperature if temperature is not None else (t_sfc if t_sfc is not None else np.full(n, 15.0))
            t_month_arr = _monthly_driver(t_base, n, "temperature")
        if u_month_arr is None:
            u_month_arr = _monthly_driver(0.0 if u is None else u, n, "u")
        if v_month_arr is None:
            v_month_arr = _monthly_driver(0.0 if v is None else v, n, "v")
        t_src = "monthly"
    else:
        t_base = temperature if temperature is not None else (t_sfc if t_sfc is not None else np.full(n, 15.0))
        t_src = "provided" if (temperature is not None or t_sfc is not None) else "default_15c"
        t_month_arr = _monthly_driver(t_base, n, "temperature")[:1]
        u_month_arr = _monthly_driver(0.0 if u is None else u, n, "u")[:1]
        v_month_arr = _monthly_driver(0.0 if v is None else v, n, "v")[:1]
        flux_month_arr = None

    months_n = t_month_arr.shape[0]
    precip_month = np.zeros((months_n, n), dtype=np.float64)
    evap_month = np.zeros((months_n, n), dtype=np.float64)
    runoff_month = np.zeros((months_n, n), dtype=np.float64)
    w_month = np.zeros((months_n, n), dtype=np.float64)
    p_ls_month = np.zeros((months_n, n), dtype=np.float64)
    p_conv_month = np.zeros((months_n, n), dtype=np.float64)
    p_oro_month = np.zeros((months_n, n), dtype=np.float64)
    transport_net = 0.0
    neg_clip_mass = 0.0
    shadow_mass_total = 0.0
    source_applied_total = 0.0
    evap_applied_total = 0.0
    precip_applied_total = 0.0
    runoff_applied_total = 0.0
    adv_renorm_mass_total = 0.0
    wmax_clip_mass_total = 0.0
    mass_before = float(np.sum(area * w_state))
    n_sub_last = 1
    cfl_last = {"cfl_max": 0.0, "cfl_macro": 0.0, "n_sub": 1, "dt_sub": float(dt_seconds)}

    for mi in range(months_n):
        t = _arr("temperature", t_month_arr[mi], n)
        u_arr = _arr("u", u_month_arr[mi], n)
        v_arr = _arr("v", v_month_arr[mi], n)
        wf = None if flux_month_arr is None else np.asarray(flux_month_arr[mi], dtype=np.float64).reshape(-1)
        flux = _coerce_wind_flux(g, wind_flux=wf if wf is not None else wind_flux, u=u_arr, v=v_arr, lat_deg=lat, lon_deg=lon)
        cfl = _dt.cfl_substep_count(g, flux, dt_seconds=dt_seconds, cfl_limit=cfl_limit, area=area)
        n_sub = int(cfl["n_sub"]); dt_sub = float(cfl["dt_sub"])
        n_sub_last = n_sub; cfl_last = cfl

        e_s = np.asarray(_moist.saturation_vapor_pressure(t), dtype=np.float64)
        q_sat = np.asarray(_moist.saturation_mixing_ratio(e_s, pressure_pa), dtype=np.float64)
        w_sat = np.asarray(_moist.saturation_water_mm(t, pressure_pa=pressure_pa, gravity=gravity), dtype=np.float64)
        oro_rate = _orographic_rate_domains(g, u=u_arr, v=v_arr, height_m=h, q_sat=q_sat)
        speed = np.hypot(u_arr, v_arr)
        land_f = np.exp(-speed * dt_seconds / _moist.SHADOW_LAND_M)
        ocean_f = np.exp(-speed * dt_seconds / _moist.SHADOW_OCEAN_M)

        p_m = np.zeros(n, dtype=np.float64)
        e_m = np.zeros(n, dtype=np.float64)
        r_m = np.zeros(n, dtype=np.float64)
        pls_m = np.zeros(n, dtype=np.float64)
        pco_m = np.zeros(n, dtype=np.float64)
        por_m = np.zeros(n, dtype=np.float64)
        for _ in range(int(steps)):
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
            mass_adv_before = float(np.sum(area * w_before_adv))
            mass_adv_after = float(np.sum(area * w_state))
            if mass_adv_after > _MASS_TINY and abs(mass_adv_after - mass_adv_before) / max(abs(mass_adv_before), _MASS_TINY) > 1e-12:
                w_state_renorm = w_state * (mass_adv_before / mass_adv_after)
                adv_renorm_mass_total += float(np.sum(area * (w_state_renorm - w_state)))
                w_state = w_state_renorm
                mass_adv_after = float(np.sum(area * w_state))
            transport_net += mass_adv_after - mass_adv_before

            # Shadow/rainout relaxation (mesh analog): explicit mass source/sink, tracked.
            w_sh = np.where(water, w_sat + (w_state - w_sat) * ocean_f, w_state * land_f)
            w_sh = np.clip(w_sh, 0.0, w_max_mm)
            shadow_mass_total += float(np.sum(area * (w_sh - w_state)))

            p_ls, p_conv_th = _moist.condensation_rates(w_sh, w_sat)
            fm_conv = np.asarray(_dt.upwind_mass_flux(g, w_sh, flux), dtype=np.float64)
            edge_a = np.asarray([e.a for e in g.edges], dtype=np.int64)
            edge_b = np.asarray([e.b for e in g.edges], dtype=np.int64)
            div_w = ((np.bincount(edge_b, weights=fm_conv, minlength=n).astype(np.float64)
                      - np.bincount(edge_a, weights=fm_conv, minlength=n).astype(np.float64))
                     / np.maximum(area, _MASS_TINY))
            p_conv = np.asarray(p_conv_th, dtype=np.float64) + float(convergence_k) * np.maximum(0.0, -div_w)
            e_rate = np.asarray(_moist.evaporation_rate(w_sh, w_sat, water), dtype=np.float64)
            src_rate = np.asarray(ext_source_rate, dtype=np.float64)

            p_oro = np.maximum(0.0, oro_rate)
            p_ls = np.maximum(0.0, p_ls)
            p_conv = np.maximum(0.0, p_conv)
            e_rate = np.maximum(0.0, e_rate)

            avail = np.maximum(0.0, w_sh + dt_seconds * (e_rate + np.maximum(src_rate, 0.0)))
            p_total_rate = p_ls + p_conv + p_oro
            scale = np.ones(n, dtype=np.float64)
            over = p_total_rate * dt_seconds > avail + 1e-12
            scale[over] = avail[over] / np.maximum(p_total_rate[over] * dt_seconds, _MASS_TINY)
            p_ls = p_ls * scale; p_conv = p_conv * scale; p_oro = p_oro * scale
            p_total_rate = p_ls + p_conv + p_oro

            w_next = w_sh + dt_seconds * (e_rate + src_rate - p_total_rate)
            runoff = np.maximum(0.0, w_next - w_max_mm)
            w_next = w_next - runoff
            neg = w_next < 0.0
            if np.any(neg):
                deficit = -w_next[neg]
                take_e = np.minimum(deficit, e_rate[neg] * dt_seconds)
                e_rate[neg] = e_rate[neg] - take_e / dt_seconds
                deficit = deficit - take_e
                take_s = np.minimum(deficit, np.maximum(src_rate[neg], 0.0) * dt_seconds)
                src_rate[neg] = src_rate[neg] - take_s / dt_seconds
                deficit = deficit - take_s
                w_next[neg] = 0.0
                neg_clip_mass += float(np.sum(area[neg] * deficit))
            w_next_clipped = np.clip(w_next, 0.0, w_max_mm)
            wmax_clip_mass_total += float(np.sum(area * (w_next_clipped - w_next)))
            w_next = w_next_clipped

            # Applied (actual) mass terms for this step.
            evap_applied_total += float(np.sum(area * (dt_seconds * e_rate)))
            source_applied_total += float(np.sum(area * (dt_seconds * src_rate)))
            precip_applied_total += float(np.sum(area * (dt_seconds * p_total_rate)))
            runoff_applied_total += float(np.sum(area * (dt_seconds * runoff)))

            p_m += dt_seconds * p_total_rate
            e_m += dt_seconds * e_rate
            r_m += dt_seconds * runoff
            pls_m += dt_seconds * p_ls
            pco_m += dt_seconds * p_conv
            por_m += dt_seconds * p_oro
            w_state = w_next

        precip_month[mi] = p_m
        evap_month[mi] = e_m
        runoff_month[mi] = r_m
        p_ls_month[mi] = pls_m
        p_conv_month[mi] = pco_m
        p_oro_month[mi] = por_m
        w_month[mi] = w_state.copy()

    precip_total = np.sum(precip_month, axis=0)
    evap_total = np.sum(evap_month, axis=0)
    runoff_total = np.sum(runoff_month, axis=0)
    p_ls_total = np.sum(p_ls_month, axis=0)
    p_conv_total = np.sum(p_conv_month, axis=0)
    p_oro_total = np.sum(p_oro_month, axis=0)
    source_total = ext_source_rate * dt_seconds * steps * months_n
    source_total_nominal = np.asarray(source_total, dtype=np.float64)

    mass_after = float(np.sum(area * w_state))
    sum_p = float(np.sum(area * precip_total))
    sum_e = float(np.sum(area * evap_total))
    evap_scale = sum_p / sum_e if sum_e > _MASS_TINY else 1.0
    evap_total_scaled = evap_total * evap_scale
    evap_month_scaled = evap_month * evap_scale
    sum_e_scaled = float(np.sum(area * evap_total_scaled))
    balance_ratio = abs(sum_p - sum_e_scaled) / sum_e_scaled if sum_e_scaled > _MASS_TINY else 0.0

    # Mass balance uses ACTUAL applied terms (what was added/removed to state),
    # not nominal rates. Shadow/rainout is an explicit mass source/sink (mesh analog).
    # Budget: mass_after - mass_before == transport_net + shadow + evap_applied + source_applied
    #         - precip_applied - runoff_applied + neg_clip_mass + wmax_clip_mass_total
    evap_applied_mass = float(evap_applied_total)
    source_applied_mass = float(source_applied_total)
    precip_applied_mass = float(precip_applied_total)
    runoff_applied_mass = float(runoff_applied_total)
    shadow_applied_mass = float(shadow_mass_total)
    applied_delta = (transport_net + shadow_applied_mass + evap_applied_mass + source_applied_mass
                     - precip_applied_mass - runoff_applied_mass
                     + float(neg_clip_mass) + float(wmax_clip_mass_total))
    mass_residual = (mass_after - mass_before) - applied_delta
    mass_residual_abs = abs(mass_residual)
    # Relative to total water throughput (applied inputs/outputs) for a stable denominator.
    mass_ref = max(abs(mass_before) + abs(evap_applied_mass) + abs(source_applied_mass) + abs(shadow_applied_mass)
                   + abs(precip_applied_mass) + abs(runoff_applied_mass) + abs(transport_net), _MASS_TINY)
    mass_residual_rel = mass_residual_abs / mass_ref
    # Legacy-style lhs/rhs fields (applied basis) for diagnostics compatibility.
    lhs = mass_after + precip_applied_mass + runoff_applied_mass
    rhs = mass_before + evap_applied_mass + source_applied_mass + shadow_applied_mass + transport_net + float(neg_clip_mass) + float(wmax_clip_mass_total)

    total_time_s = float(steps) * float(dt_seconds) * float(months_n)
    to_year = (365.25 * 86400.0) / max(total_time_s, _MASS_TINY)
    precip_mm_year = precip_total * to_year
    evap_mm_year = evap_total_scaled * to_year
    runoff_mm_year = runoff_total * to_year
    source_mm_year = source_total * to_year

    t_last = _arr("temperature", t_month_arr[-1], n)
    e_s = np.asarray(_moist.saturation_vapor_pressure(t_last), dtype=np.float64)
    q_sat = np.asarray(_moist.saturation_mixing_ratio(e_s, pressure_pa), dtype=np.float64)
    w_sat = np.asarray(_moist.saturation_water_mm(t_last, pressure_pa=pressure_pa, gravity=gravity), dtype=np.float64)
    rh = np.asarray(_moist.relative_humidity(w_state, np.maximum(w_sat, _MASS_TINY)), dtype=np.float64)
    clouds = np.asarray(_moist.cloudiness(rh), dtype=np.float64)
    precip_sum = float(np.sum(area * precip_total))
    oro_frac = float(np.sum(area * p_oro_total) / max(precip_sum, _MASS_TINY))

    diagnostics = {
        "mass_before": mass_before, "mass_after": mass_after, "mass_lhs": lhs, "mass_rhs": rhs,
        "mass_residual": float(mass_residual), "mass_residual_abs": float(mass_residual_abs), "mass_residual_rel": float(mass_residual_rel),
        "transport_net": float(transport_net), "min_moisture": float(np.min(w_state)), "max_moisture": float(np.max(w_state)),
        "min_precipitation_mm_year": float(np.min(precip_mm_year)), "max_precipitation_mm_year": float(np.max(precip_mm_year)),
        "min_w_sat": float(np.min(w_sat)), "max_w_sat": float(np.max(w_sat)),
        "cfl": cfl_last, "n_sub": int(n_sub_last), "substeps": int(n_sub_last), "dt_seconds": float(dt_seconds), "steps": int(steps),
        "months": int(months_n), "orographic_fraction": float(oro_frac), "neg_clip_mass": float(neg_clip_mass),
        "temperature_source": t_src, "wind_flux_source": "provided" if wind_flux is not None else ("uv" if (u is not None and v is not None) else "zero"),
        "evap_scale": float(evap_scale), "balance_ratio": float(balance_ratio),
        "shadow_rainout": True, "convergence_k": float(convergence_k),
        # Applied (actual) mass terms (mm * m^2) used by the closure budget.
        "source_applied_mass": source_applied_mass,
        "evap_applied_mass": evap_applied_mass,
        "precip_applied_mass": precip_applied_mass,
        "runoff_applied_mass": runoff_applied_mass,
        "shadow_applied_mass": shadow_applied_mass,
        "adv_renorm_mass": float(adv_renorm_mass_total),
        "wmax_clip_mass": float(wmax_clip_mass_total),
        "source_nominal_mass": float(np.sum(area * source_total_nominal)),
        "mass_applied_delta": float(applied_delta),
        "mass_ref": float(mass_ref),
        "budget_basis": "applied_terms_v4b2b_f1",
    }
    out = {
        "moisture": np.asarray(w_state, dtype=np.float64), "w": np.asarray(w_state, dtype=np.float64),
        "precipitation": np.asarray(precip_mm_year, dtype=np.float64), "precipitation_mm_year": np.asarray(precip_mm_year, dtype=np.float64),
        "precipitation_mm_interval": np.asarray(precip_total, dtype=np.float64),
        "evaporation": np.asarray(evap_mm_year, dtype=np.float64), "evaporation_mm_year": np.asarray(evap_mm_year, dtype=np.float64),
        "evaporation_mm_interval": np.asarray(evap_total_scaled, dtype=np.float64),
        "runoff": np.asarray(runoff_mm_year, dtype=np.float64), "runoff_mm_year": np.asarray(runoff_mm_year, dtype=np.float64),
        "runoff_mm_interval": np.asarray(runoff_total, dtype=np.float64),
        "source": np.asarray(source_mm_year, dtype=np.float64), "source_mm_year": np.asarray(source_mm_year, dtype=np.float64),
        "source_mm_interval": np.asarray(source_total, dtype=np.float64),
        "p_ls_mm_year": np.asarray(p_ls_total * to_year, dtype=np.float64),
        "p_conv_mm_year": np.asarray(p_conv_total * to_year, dtype=np.float64),
        "p_oro_mm_year": np.asarray(p_oro_total * to_year, dtype=np.float64),
        "w_sat": np.asarray(w_sat, dtype=np.float64), "q_sat": np.asarray(q_sat, dtype=np.float64), "rh": rh, "cloudiness": clouds,
        "diagnostics": diagnostics,
        "mass_residual": float(mass_residual), "mass_residual_abs": float(mass_residual_abs), "mass_residual_rel": float(mass_residual_rel),
        "n_sub": int(n_sub_last), "cfl_max": float(cfl_last.get("cfl_max", 0.0)), "cfl_macro": float(cfl_last.get("cfl_macro", 0.0)),
        "orographic_fraction": float(oro_frac), "evap_scale": float(evap_scale), "balance_ratio": float(balance_ratio),
    }
    if monthly or months_n == 12:
        # Each monthly slice covers (steps*dt) seconds; convert to mm/year-equivalent
        # so annual == mean(monthly_slices), not sum.
        to_year_month = to_year * float(months_n)
        out["w_month"] = w_month
        out["precip_month"] = precip_month * to_year_month
        out["evap_month"] = evap_month_scaled * to_year_month
        out["runoff_month"] = runoff_month * to_year_month
        out["p_ls_month"] = p_ls_month * to_year_month
        out["p_conv_month"] = p_conv_month * to_year_month
        out["p_oro_month"] = p_oro_month * to_year_month
        out["precip_month_mm_interval"] = precip_month
        out["t_month"] = t_month_arr
    return out

__all__ = [
    "moisture_budget_domains",
    "CFL_LIMIT",
    "DT_DEFAULT_S",
    "W_MAX_MM",
]
