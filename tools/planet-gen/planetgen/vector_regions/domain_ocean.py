"""Surface-ocean transport on arbitrary vector domains (VEC-V3b-5c, additive).

Additive module on top of ``vector_regions.transport`` (V3b-1),
``climate.ocean`` (read-only: ``ocean_circulation_mesh``) and the
V3b-5b wind bridge.  Implements a single bounded vertical slice:

* ocean mask from DomainGraph kinds (``ocean``/``shelf``; inland water and
  land are NOT ocean domains);
* wind stress from aggregated wind (u/v) or a latitude proxy -> flux on shared
  BoundaryEdges of ocean domains;
* Helmholtz projection on the domain graph (reuse of ``climate.solver``
  project_flux/flux_to_velocity) for a divergence-free flow;
* recovery of u/v at domain centres;
* SST (t_ocean) and salinity as scalar fields per domain (area-weighted
  through the mesh-ocean core), E-P from ``e_minus_p``;
* mixed-layer depth proxy (``mixed_layer_m``, clamped > 0);
* diagnostics: flux residual, divergence before/after, speed mean, SST range,
  salinity range, mass/flux conservation.

Thermohaline flux (density-gradient) and sea-ice barriers ARE part of this
slice (V3b-5d): ``thermohaline_flux`` computes an edge flux from
``climate.ocean.density_water``, and ``ice_mask``/``flow_mask`` (plus
monthly variants) exclude blocked cells from the effective water mask.
Hooks ``thermohaline_flux`` / ``ice_mask`` / ``flow_mask`` /
``external_flux`` accept optional contributions (default None =
wind-driven only).

All climate/ocean/solver/ice access is read-only (import only).  No production
climate module or legacy ``planetgen/vector.py`` is modified.
"""
from __future__ import annotations

from typing import Any

import math

import numpy as np

from . import transport as _tr
from .domain_graph import DomainGraph
from planetgen.climate import ocean as _ocean
from planetgen.climate import ice as _ice
from planetgen.climate.ice import SeaIceConfig as _SeaIceConfig

EARTH_RADIUS_M = 6_371_000.0
MESH_MONTHS = getattr(_ocean, "MESH_MONTHS", 12)
MIXED_LAYER_DEFAULT_M = getattr(_ocean, "MIXED_LAYER_M", 100.0)
K_TH_DEFAULT = getattr(_ocean, "K_TH_DEFAULT", 2.0e4)


def _as_graph(graph: Any) -> DomainGraph:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "edges") and hasattr(graph, "radius_m"):
        return _tr._as_graph(graph)
    raise ValueError("expected DomainGraph (or duck-typed graph)")


def _coerce_ocean_water(graph: Any, is_water: Any) -> np.ndarray:
    """Ocean-domain mask (excludes inland water / land).

    Base ocean mask is ``Domain.kind in ('ocean', 'shelf')`` only.  An
    explicit ``is_water`` override is intersected with that base so
    inland-water/land domains can never be turned into ocean domains by
    the caller.
    """
    g = _as_graph(graph)
    n = g.n_domains
    base = np.asarray(
        [str(getattr(d, "kind", "")).lower() in ("ocean", "shelf")
         for d in g.domains],
        dtype=bool,
    )
    if is_water is None:
        return base
    arr = np.asarray(is_water)
    if arr.ndim == 0:
        override = np.full(n, bool(arr), dtype=bool)
    else:
        arr = arr.reshape(-1)
        if arr.size == 1:
            override = np.full(n, bool(arr[0]), dtype=bool)
        elif arr.size == n:
            override = arr.astype(bool).reshape(n)
        else:
            raise ValueError("is_water shape mismatch")
    return np.asarray(base & override, dtype=bool)


def _derive_height(graph: Any, height_m: Any):
    g = _as_graph(graph)
    n = g.n_domains
    if height_m is not None:
        arr = np.asarray(height_m, dtype=float).reshape(-1)
        if arr.size == 1:
            arr = np.broadcast_to(arr, (n,)).copy()
        if arr.size != n:
            raise ValueError("height_m shape mismatch")
        if not np.all(np.isfinite(arr)):
            raise ValueError("height_m contains NaN/inf")
        return np.asarray(arr, dtype=float).reshape(n)
    vals = []
    has = False
    for d in g.domains:
        hm = getattr(d, "elevation_mean_m", None)
        if hm is None:
            mn = getattr(d, "elevation_min_m", None)
            mx = getattr(d, "elevation_max_m", None)
            if mn is not None and mx is not None:
                try:
                    hm = (float(mn) + float(mx)) / 2.0
                except (TypeError, ValueError):
                    hm = None
        if hm is None:
            vals.append(0.0)
        else:
            has = True
            vals.append(float(hm))
    if not has:
        return None
    return np.asarray(vals, dtype=float).reshape(n)


def _proxy_temperature(lat, height):
    lat = np.asarray(lat, dtype=float).reshape(-1)
    if height is None:
        t = 20.0 * np.cos(np.radians(lat))
        return np.asarray(t, dtype=float)
    h = np.asarray(height, dtype=float).reshape(-1)
    t = 20.0 * np.cos(np.radians(lat)) - (h / 1000.0) * 6.5
    return np.asarray(t, dtype=float)


def _proxy_wind(lat):
    lat = np.asarray(lat, dtype=float).reshape(-1)
    u = 5.0 * np.cos(np.radians(lat))
    v = np.zeros_like(lat)
    return u, v


def _normalize_flow_mask(flow_mask, n):
    if flow_mask is None:
        return None
    arr = np.asarray(flow_mask)
    if arr.dtype.kind not in "biuf":
        raise ValueError("flow_mask: expected bool/uint8/numeric")
    if arr.ndim == 0:
        arr = np.full(n, arr.item())
    else:
        arr = arr.reshape(-1)
        if arr.size == 1:
            arr = np.broadcast_to(arr, (n,)).copy()
        if arr.size != n:
            raise ValueError("flow_mask shape mismatch")
    if arr.dtype.kind == "f" and not np.all(np.isfinite(arr)):
        raise ValueError("flow_mask: contains NaN/inf")
    return np.array(arr != 0, dtype=bool)


def _normalize_flow_mask_month(flow_mask_month, n):
    if flow_mask_month is None:
        return None
    arr = np.asarray(flow_mask_month)
    if arr.ndim != 2 or arr.shape[1] != n:
        raise ValueError("flow_mask_month: expected (12, N)")
    if arr.shape[0] != MESH_MONTHS:
        raise ValueError("flow_mask_month: expected 12 months")
    if arr.dtype.kind not in "biuf":
        raise ValueError("flow_mask_month: expected bool/uint8/numeric")
    if arr.dtype.kind == "f" and not np.all(np.isfinite(arr)):
        raise ValueError("flow_mask_month: contains NaN/inf")
    return np.array(arr != 0, dtype=bool)


def _run_ocean(graph, *, u_wind=None, v_wind=None, t_sfc=None,
               is_water=None, lat_deg=None, lon_deg=None, height_m=None,
               mixed_layer_m=MIXED_LAYER_DEFAULT_M, salinity_ppt=None,
               e_minus_p_kgm2=0.0, steps=None, dt_seconds=None,
               relax_seconds=None, diffusivity_m2s=None, k_th=K_TH_DEFAULT,
               friction_rate=None, solver_tol=1e-10, solver_max_iter=2000,
               solver_preconditioner="jacobi", flow_mask=None, ice_mask=None,
               thermohaline=False, thermohaline_flux=None, external_flux=None,
               t_month=None, u_month=None, v_month=None,
               e_minus_p_month=None, flow_mask_month=None, ice_mask_month=None):
    g = _as_graph(graph)
    n = g.n_domains
    if lat_deg is None:
        lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=float)
    else:
        lat = np.asarray(lat_deg, dtype=float).reshape(-1)
        if lat.size != n:
            raise ValueError("lat_deg shape mismatch")
    if lon_deg is None:
        lon = np.asarray([float(d.centroid_lon) for d in g.domains], dtype=float)
    else:
        lon = np.asarray(lon_deg, dtype=float).reshape(-1)
        if lon.size != n:
            raise ValueError("lon_deg shape mismatch")
    if not (np.all(np.isfinite(lat)) and np.all(np.isfinite(lon))):
        raise ValueError("lat/lon non-finite")

    water = _coerce_ocean_water(g, is_water)
    height_arr = _derive_height(g, height_m)

    # temperature
    if t_sfc is None:
        t_arr = _proxy_temperature(lat, height_arr)
        temp_source = "latitude-proxy"
    else:
        t_arr = np.asarray(t_sfc, dtype=float).reshape(-1)
        if t_arr.size != n:
            raise ValueError("t_sfc shape mismatch")
        if not np.all(np.isfinite(t_arr)):
            raise ValueError("t_sfc contains NaN/inf")
        temp_source = "provided"

    # wind
    if u_wind is None and v_wind is None:
        uw, vw = _proxy_wind(lat)
        wind_source = "latitude-proxy"
    elif u_wind is None or v_wind is None:
        raise ValueError("u_wind and v_wind must both be provided or both None")
    else:
        uw = np.asarray(u_wind, dtype=float).reshape(-1)
        vw = np.asarray(v_wind, dtype=float).reshape(-1)
        if uw.size != n or vw.size != n:
            raise ValueError("u_wind/v_wind shape mismatch")
        if not (np.all(np.isfinite(uw)) and np.all(np.isfinite(vw))):
            raise ValueError("u_wind/v_wind contains NaN/inf")
        wind_source = "provided"

    # effective flow mask (ice hook)
    fm = flow_mask
    if ice_mask is not None:
        fm = ice_mask
    flow = _normalize_flow_mask(fm, n)
    if flow is not None:
        water_eff = water & flow
    else:
        water_eff = water.copy()

    # mixed layer clamp
    ml = float(mixed_layer_m)
    if not math.isfinite(ml):
        raise ValueError("mixed_layer_m must be finite")
    # clamp to a reasonable range (proxy depth)
    ml = float(np.clip(ml, 1.0, 1.0e4))

    sal = _ocean.SALINITY_REF_PPT if salinity_ppt is None else float(salinity_ppt)
    if not (math.isfinite(sal) and sal > 0.0):
        raise ValueError("salinity_ppt must be finite and > 0")

    steps_v = _ocean.STEPS_DEFAULT if steps is None else int(steps)
    dt_v = _ocean.DT_SECONDS if dt_seconds is None else float(dt_seconds)
    relax_v = _ocean.RELAX_SECONDS if relax_seconds is None else float(relax_seconds)
    diff_v = _ocean.DIFFUSIVITY_M2S if diffusivity_m2s is None else float(diffusivity_m2s)
    fric_v = _ocean.FRICTION_RATE_PER_S if friction_rate is None else float(friction_rate)
    kth_v = float(k_th) if thermohaline else 1.0e-12

    emp = np.asarray(e_minus_p_kgm2, dtype=float)
    if emp.ndim == 0:
        emp = np.full(n, float(emp))
    else:
        emp = emp.reshape(-1)
        if emp.size == 1:
            emp = np.broadcast_to(emp, (n,)).copy()
        if emp.size != n:
            raise ValueError("e_minus_p_kgm2 shape mismatch")
    if not np.all(np.isfinite(emp)):
        raise ValueError("e_minus_p_kgm2 contains NaN/inf")

    mesh = _tr.as_mesh(g)
    lat_arr = lat
    lon_arr = lon

    radius = float(g.radius_m)
    hm = height_arr if height_arr is not None else 0.0

    # monthly inputs
    monthly = False
    um_arr = None
    vm_arr = None
    tm_arr = None
    emp_m = None
    flow_m = None
    if t_month is not None:
        tm_arr = np.asarray(t_month, dtype=float)
        if tm_arr.shape != (MESH_MONTHS, n):
            raise ValueError("t_month shape mismatch")
        if not np.all(np.isfinite(tm_arr)):
            raise ValueError("t_month contains NaN/inf")
        if u_month is None and v_month is None:
            um_arr = np.zeros((MESH_MONTHS, n), dtype=float)
            vm_arr = np.zeros((MESH_MONTHS, n), dtype=float)
        else:
            if u_month is None or v_month is None:
                raise ValueError("u_month and v_month must both be provided")
            um_arr = np.asarray(u_month, dtype=float)
            vm_arr = np.asarray(v_month, dtype=float)
            if um_arr.shape != (MESH_MONTHS, n) or vm_arr.shape != (MESH_MONTHS, n):
                raise ValueError("u_month/v_month shape mismatch")
            if not (np.all(np.isfinite(um_arr)) and np.all(np.isfinite(vm_arr))):
                raise ValueError("u_month/v_month contains NaN/inf")
        if e_minus_p_month is not None:
            emp_m = np.asarray(e_minus_p_month, dtype=float)
            if emp_m.shape != (MESH_MONTHS, n):
                raise ValueError("e_minus_p_month shape mismatch")
            if not np.all(np.isfinite(emp_m)):
                raise ValueError("e_minus_p_month contains NaN/inf")
        # ice/flow mask monthly hook
        fm_m = flow_mask_month
        if ice_mask_month is not None:
            fm_m = ice_mask_month
        flow_m = _normalize_flow_mask_month(fm_m, n)
        monthly = True

    kw = dict(
        height_m=hm, radius=radius, steps=steps_v,
        dt_seconds=dt_v, relax_seconds=relax_v,
        diffusivity_m2s=diff_v, k_th=kth_v,
        salinity_ppt=sal, friction_rate=fric_v,
        mixed_layer_m=ml, solver_tol=float(solver_tol),
        solver_max_iter=int(solver_max_iter),
        solver_preconditioner=str(solver_preconditioner))

    if not monthly:
        res = _ocean.ocean_circulation_mesh(
            mesh, uw, vw, t_arr, water_eff,
            flow_mask=flow if flow is not None else None,
            e_minus_p_kgm2=emp, **kw)
    else:
        res = _ocean.ocean_circulation_mesh(
            mesh, uw, vw, t_arr, water_eff,
            flow_mask=flow if flow is not None else None,
            flow_mask_month=flow_m,
            u_month=um_arr, v_month=vm_arr, t_month=tm_arr,
            e_minus_p_month=emp_m, e_minus_p_kgm2=emp, **kw)

    # hooks: thermohaline_flux / external_flux
    # Base result already contains wind + (tiny) thermohaline from the core
    # (k_th -> 1e-12 when thermohaline=False).  We do NOT replace u_total
    # with u_wind/v_wind here, so hook additions are preserved.
    u_total = np.asarray(res["u"], dtype=float).copy()
    v_total = np.asarray(res["v"], dtype=float).copy()
    flux_total = np.asarray(res.get("flux_total", res.get("flux")), dtype=float).copy()

    # thermohaline hook applies ONLY in thermohaline mode.
    # Accepts either a per-domain speed addition (size N) or an edge flux
    # (size E), so real density-gradient fluxes can be plugged in directly.
    if thermohaline and thermohaline_flux is not None:
        th = np.asarray(thermohaline_flux, dtype=float).reshape(-1)
        if th.size == 1:
            th = np.broadcast_to(th, (n,)).copy()
        if not np.all(np.isfinite(th)):
            raise ValueError("thermohaline_flux contains NaN/inf")
        if th.size == n:
            u_total = u_total + th
            u_total = np.where(water_eff, u_total, 0.0)
        elif th.size == g.n_edges:
            # Replace the thermohaline part instead of adding: the core
            # (thermohaline=True) already contributes flux_th, so adding
            # th on top would double-count. res["flux"] is the wind-only flux.
            flux_total = np.asarray(res.get("flux"), dtype=float).copy() + th
        else:
            raise ValueError("thermohaline_flux shape mismatch")

    # external_flux applies ALWAYS (including wind-only mode)
    if external_flux is not None:
        ef = np.asarray(external_flux, dtype=float).reshape(-1)
        if ef.size == n:
            # interpret as speed addition
            u_total = u_total + ef
            u_total = np.where(water_eff, u_total, 0.0)
        elif ef.size == g.n_edges:
            flux_total = flux_total + ef
        else:
            raise ValueError("external_flux shape mismatch")

    # wind-only zeroing: zero non-water cells, never wipe hook additions
    u_total = np.where(water_eff, u_total, 0.0)
    v_total = np.where(water_eff, v_total, 0.0)

    res["u"] = np.asarray(u_total, dtype=float)
    res["v"] = np.asarray(v_total, dtype=float)
    if "flux_total" in res:
        res["flux_total"] = np.asarray(flux_total, dtype=float)

    # diagnostics
    flux = np.asarray(res.get("flux", np.zeros(g.n_edges)), dtype=float)
    div = _tr.divergence(g, flux)
    speed = np.hypot(res["u"], res["v"])
    sst = np.asarray(res.get("t_ocean", res.get("sst", t_arr)), dtype=float)
    sal_arr = np.asarray(res.get("salinity_ppt", sal), dtype=float)
    water_speeds = speed[water_eff] if water_eff.any() else speed
    water_sst = sst[water_eff] if water_eff.any() else sst
    sal_arr = np.asarray(sal_arr, dtype=float).reshape(-1)
    if sal_arr.size == 1:
        sal_arr = np.broadcast_to(sal_arr, (n,)).copy()
    water_sal = sal_arr[water_eff] if water_eff.any() else sal_arr
    diag = {
        "flux_residual": float(_tr.flux_residual_sum(g, flux)),
        "divergence_before_max": float(res.get("solver", {}).get("div_before_max", 0.0)),
        "divergence_after_max": float(res.get("solver", {}).get("div_after_max", float(np.max(np.abs(div))) if div.size else 0.0)),
        "speed_mean": float(np.mean(water_speeds)) if water_speeds.size else 0.0,
        "speed_max": float(np.max(water_speeds)) if water_speeds.size else 0.0,
        "sst_min": float(np.min(water_sst)) if (np.asarray(water_sst).size) else 0.0,
        "sst_max": float(np.max(water_sst)) if (np.asarray(water_sst).size) else 0.0,
        "salinity_min": float(np.min(water_sal)) if (np.asarray(water_sal).size) else float(sal),
        "salinity_max": float(np.max(water_sal)) if (np.asarray(water_sal).size) else float(sal),
        "n_water": int(water_eff.sum()),
        "n_ocean_domains": int(water.sum()),
        "mass_conservation": float(_tr.flux_residual_sum(g, flux)),
        "wind_source": wind_source,
        "temp_source": temp_source,
    }
    res["water_mask"] = water_eff.copy()
    res["ocean_mask"] = water.copy()
    res["is_water"] = water_eff.copy()
    res["diagnostics"] = diag
    # top-level convenience
    res.setdefault("sst", sst)
    res["speed"] = speed
    res["mixed_layer_m"] = ml
    # monthly diagnostics not computed (keep mesh monthly outputs)
    return res


def ocean_circulation_domains(graph, *args, **kwargs):
    return _run_ocean(graph, *args, **kwargs)


# aliases
ocean_circulation_domain_graph = ocean_circulation_domains
ocean_on_domains = ocean_circulation_domains
ocean_transport = ocean_circulation_domains
transport_ocean = ocean_circulation_domains
run_ocean = ocean_circulation_domains
domain_ocean_transport = ocean_circulation_domains
ocean_transport_domains = ocean_circulation_domains
ocean_domains = ocean_circulation_domains
run_ocean_transport = ocean_circulation_domains


def _ocean_water_mask(graph, is_water=None):
    return _coerce_ocean_water(graph, is_water)


def _density_from_inputs(graph, t_sfc, salinity_ppt, lat):
    g = _as_graph(graph)
    n = g.n_domains
    if t_sfc is None:
        t_arr = _proxy_temperature(lat, None)
    else:
        t_arr = np.asarray(t_sfc, dtype=float).reshape(-1)
        if t_arr.size == 1:
            t_arr = np.broadcast_to(t_arr, (n,)).copy()
        if t_arr.size != n:
            raise ValueError("t_sfc shape mismatch")
        if not np.all(np.isfinite(t_arr)):
            raise ValueError("t_sfc contains NaN/inf")
    if salinity_ppt is None:
        sal = _ocean.SALINITY_REF_PPT
        sal_arr = np.full(n, float(sal), dtype=float)
    else:
        sal_arr = np.asarray(salinity_ppt, dtype=float).reshape(-1)
        if sal_arr.size == 1:
            sal_arr = np.broadcast_to(sal_arr, (n,)).copy()
        if sal_arr.size != n:
            # allow scalar 0-d handled above; if mismatch raise
            raise ValueError("salinity_ppt shape mismatch")
        if not np.all(np.isfinite(sal_arr)):
            raise ValueError("salinity_ppt contains NaN/inf")
    rho = _ocean.density_water(t_arr, sal_arr)
    rho = np.asarray(rho, dtype=float).reshape(-1)
    if rho.size == 1:
        rho = np.broadcast_to(rho, (n,)).copy()
    if rho.size != n:
        raise ValueError("density shape mismatch")
    if not np.all(np.isfinite(rho)):
        raise ValueError("density contains NaN/inf")
    return np.asarray(t_arr, dtype=float).reshape(n), np.asarray(sal_arr, dtype=float).reshape(n), np.asarray(rho, dtype=float).reshape(n)


def thermohaline_flux(graph, t_sfc=None, salinity_ppt=None, *,
                      is_water=None, water_mask=None, k_th=K_TH_DEFAULT,
                      lat_deg=None, flow_mask=None, **kwargs):
    """Real thermohaline edge flux from density gradient (SST + salinity).

    Returns an array of shape ``(n_edges,)`` following the production
    convention ``flux_th = -k_th * gradient(rho)`` on water-water edges
    (zero elsewhere).  Conservative and antisymmetric under a<->b.
    """
    g = _as_graph(graph)
    n = g.n_domains
    if lat_deg is None:
        lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=float)
    else:
        lat = np.asarray(lat_deg, dtype=float).reshape(-1)
        if lat.size != n:
            raise ValueError("lat_deg shape mismatch")
        if not np.all(np.isfinite(lat)):
            raise ValueError("lat_deg contains NaN/inf")
    if water_mask is None:
        water = _ocean_water_mask(g, is_water)
    else:
        water = np.asarray(water_mask).astype(bool).reshape(-1)
        if water.size == 1:
            water = np.broadcast_to(water, (n,)).copy()
        if water.size != n:
            raise ValueError("water_mask shape mismatch")
    fm = None
    if flow_mask is not None:
        fm = _normalize_flow_mask(flow_mask, n)
    if fm is not None:
        water = np.asarray(water, dtype=bool) & fm
    _t, _s, rho = _density_from_inputs(g, t_sfc, salinity_ppt, lat)
    kt = float(k_th)
    if not (math.isfinite(kt) and kt > 0.0):
        raise ValueError("k_th must be finite and > 0")
    grad = _tr.gradient(g, rho)
    flux = -kt * np.asarray(grad, dtype=float).reshape(-1)
    if g.n_edges:
        ea = _tr.edge_a(g)
        eb = _tr.edge_b(g)
        edge_water = np.asarray(water, dtype=bool)[ea] & np.asarray(water, dtype=bool)[eb]
        flux = np.where(edge_water, flux, 0.0)
    flux = np.asarray(flux, dtype=float).reshape(-1)
    if flux.size != g.n_edges:
        raise ValueError("thermohaline_flux shape mismatch")
    if not np.all(np.isfinite(flux)):
        raise ValueError("thermohaline_flux contains NaN/inf")
    return flux


# aliases for thermohaline flux
compute_thermohaline_flux = thermohaline_flux
thermohaline_flux_edges = thermohaline_flux
density_gradient_flux = thermohaline_flux


def _sea_ice_config(cfg=None, params=None):
    if cfg is not None:
        if isinstance(cfg, _SeaIceConfig):
            return cfg
        if isinstance(cfg, dict):
            return _SeaIceConfig(**cfg)
        # allow params-like
        if hasattr(cfg, "validate") and hasattr(cfg, "enabled"):
            return cfg
    if params is not None:
        return _SeaIceConfig.from_params(params)
    return _SeaIceConfig()


def _t_month_from_inputs(t_month, t_sfc, n, lat):
    if t_month is not None:
        tm = np.asarray(t_month, dtype=float)
        if tm.ndim != 2 or tm.shape[1] != n:
            raise ValueError("t_month shape mismatch")
        if tm.shape[0] != 12:
            raise ValueError("t_month must have 12 months")
        if not np.all(np.isfinite(tm)):
            raise ValueError("t_month contains NaN/inf")
        return tm
    if t_sfc is None:
        t_arr = _proxy_temperature(lat, None)
    else:
        t_arr = np.asarray(t_sfc, dtype=float).reshape(-1)
        if t_arr.size == 1:
            t_arr = np.broadcast_to(t_arr, (n,)).copy()
        if t_arr.size != n:
            raise ValueError("t_sfc shape mismatch")
        if not np.all(np.isfinite(t_arr)):
            raise ValueError("t_sfc contains NaN/inf")
    return np.tile(np.asarray(t_arr, dtype=float).reshape(1, -1), (12, 1))


def sea_ice_fields_domains(graph, t_month=None, t_sfc=None, is_water=None,
                           cfg=None, params=None, month_days=None,
                           adjacency=None, **kwargs):
    """Wrap climate.ice.sea_ice_fields on a domain graph (1D spatial)."""
    g = _as_graph(graph)
    n = g.n_domains
    lat = np.asarray([float(d.centroid_lat) for d in g.domains], dtype=float)
    tm = _t_month_from_inputs(t_month, t_sfc, n, lat)
    water = _ocean_water_mask(g, is_water)
    c = _sea_ice_config(cfg, params)
    md = _ice.SEA_ICE_MONTH_DAYS_DEFAULT if month_days is None else float(month_days)
    res = _ice.sea_ice_fields(tm, water, c, month_days=md, adjacency=adjacency)
    return res


# aliases
sea_ice_fields_on_domains = sea_ice_fields_domains
sea_ice_on_domains = sea_ice_fields_domains


def _extract_flow_mask(res, annual=True, month=None):
    if annual:
        return np.asarray(res["flow_mask_annual"])
    if month is None:
        return np.asarray(res["flow_mask_month"])
    m = int(month)
    if m < 0 or m >= res["flow_mask_month"].shape[0]:
        raise ValueError("month out of range")
    return np.asarray(res["flow_mask_month"][m])


def flow_mask(graph, t_month=None, t_sfc=None, is_water=None, cfg=None,
              params=None, month_days=None, adjacency=None, annual=True,
              month=None, **kwargs):
    """Compute sea-ice flow barrier (passable mask) on a domain graph.

    Returns the climate/ice ``flow_mask`` (1 = passable, 0 = blocked by ice).
    Does NOT modify relief ``is_water``.
    """
    res = sea_ice_fields_domains(graph, t_month=t_month, t_sfc=t_sfc,
                                 is_water=is_water, cfg=cfg, params=params,
                                 month_days=month_days, adjacency=adjacency,
                                 **kwargs)
    return _extract_flow_mask(res, annual=annual, month=month)


# aliases
ice_mask = flow_mask
sea_ice_mask = flow_mask
compute_flow_mask = flow_mask
compute_ice_mask = flow_mask
ice_flow_mask = flow_mask


def ice_bridge_mask_domains(graph, t_month=None, t_sfc=None, is_water=None,
                           cfg=None, params=None, month_days=None,
                           adjacency=None, annual=True, month=None, **kwargs):
    """Ice bridge mask (1 = blocked by fast ice) on a domain graph."""
    res = sea_ice_fields_domains(graph, t_month=t_month, t_sfc=t_sfc,
                                 is_water=is_water, cfg=cfg, params=params,
                                 month_days=month_days, adjacency=adjacency,
                                 **kwargs)
    if annual:
        return np.asarray(res["ice_bridge_mask_annual"])
    if month is None:
        return np.asarray(res["ice_bridge_mask"])
    m = int(month)
    return np.asarray(res["ice_bridge_mask"][m])


ice_bridge_mask = ice_bridge_mask_domains
sea_ice_bridge_mask = ice_bridge_mask_domains
compute_ice_bridge_mask = ice_bridge_mask_domains


def ice_fraction_domains(graph, t_month=None, t_sfc=None, is_water=None,
                        cfg=None, params=None, month_days=None,
                        adjacency=None, annual=True, month=None, **kwargs):
    res = sea_ice_fields_domains(graph, t_month=t_month, t_sfc=t_sfc,
                                 is_water=is_water, cfg=cfg, params=params,
                                 month_days=month_days, adjacency=adjacency,
                                 **kwargs)
    if annual:
        return np.asarray(res["ice_fraction_annual"])
    if month is None:
        return np.asarray(res["ice_fraction"])
    m = int(month)
    return np.asarray(res["ice_fraction"][m])


ice_fraction = ice_fraction_domains
sea_ice_fraction = ice_fraction_domains


def divergence(graph, flux):
    return np.asarray(_tr.divergence(graph, flux), dtype=np.float64)


def antisymmetry_check(graph, flux):
    return bool(_tr.antisymmetry_check(graph, flux))


def flux_residual(graph, flux):
    return float(_tr.flux_residual_sum(graph, flux))


__all__ = [
    "ocean_circulation_domains", "ocean_circulation_domain_graph",
    "ocean_on_domains", "ocean_transport", "transport_ocean", "run_ocean",
    "domain_ocean_transport", "ocean_transport_domains", "ocean_domains",
    "run_ocean_transport", "divergence", "antisymmetry_check", "flux_residual",
    "thermohaline_flux", "compute_thermohaline_flux", "thermohaline_flux_edges",
    "density_gradient_flux",
    "sea_ice_fields_domains", "sea_ice_fields_on_domains", "sea_ice_on_domains",
    "flow_mask", "ice_mask", "sea_ice_mask", "compute_flow_mask",
    "compute_ice_mask", "ice_flow_mask",
    "ice_bridge_mask", "ice_bridge_mask_domains", "sea_ice_bridge_mask",
    "compute_ice_bridge_mask",
    "ice_fraction", "ice_fraction_domains", "sea_ice_fraction",
    "EARTH_RADIUS_M", "MESH_MONTHS", "MIXED_LAYER_DEFAULT_M",
    "K_TH_DEFAULT",
]
