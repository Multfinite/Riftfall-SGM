"""Domain-level wind transport on arbitrary vector domains (VEC-V3b-5b, additive)."""
from __future__ import annotations

import math
from typing import Any

import numpy as np

from . import transport as _tr
from .domain_graph import DomainGraph
from planetgen.climate import wind as _wind
from planetgen.climate import solver as _solver

EARTH_RADIUS_M = 6_371_000.0
MESH_MONTHS = getattr(_wind, "MESH_MONTHS", 12)
SPEED_LIMIT_MS = getattr(_wind, "SPEED_LIMIT_MS", 25.0)


def _as_graph(graph: Any) -> DomainGraph:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "edges") and hasattr(graph, "radius_m"):
        return _tr._as_graph(graph)
    raise ValueError("expected DomainGraph (or duck-typed graph)")


def _areas(graph: Any) -> np.ndarray:
    return np.asarray(_tr.areas(graph), dtype=np.float64)


def _coerce_water(graph: Any, is_water: Any) -> np.ndarray:
    g = _as_graph(graph)
    n = g.n_domains
    if is_water is None:
        return np.asarray([bool(getattr(d, "is_water", False)) for d in g.domains],
                          dtype=bool)
    arr = np.asarray(is_water)
    if arr.ndim == 0:
        return np.full(n, bool(arr), dtype=bool)
    arr = arr.reshape(-1)
    if arr.size == 1:
        return np.full(n, bool(arr[0]), dtype=bool)
    if arr.size != n:
        raise ValueError("is_water shape mismatch")
    return arr.astype(bool).reshape(n)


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
        return np.asarray(arr, dtype=float).reshape(n), "provided"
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
        return None, "none"
    return np.asarray(vals, dtype=float).reshape(n), "domain-elevation"


def _derive_landform(graph: Any, landform_class: Any):
    g = _as_graph(graph)
    n = g.n_domains
    if landform_class is not None:
        arr = np.asarray(landform_class)
        if arr.ndim == 0:
            arr = np.full(n, int(arr))
        arr = arr.reshape(-1)
        if arr.size == 1:
            arr = np.broadcast_to(arr, (n,)).copy()
        if arr.size != n:
            raise ValueError("landform_class shape mismatch")
        return arr
    vals = [getattr(d, "landform_class", None) for d in g.domains]
    if all(v is None for v in vals):
        return None
    out = np.zeros(n, dtype=np.int64)
    for i, v in enumerate(vals):
        out[i] = 0 if v is None else int(v)
    return out


def _proxy_temperature(lat, height):
    lat = np.asarray(lat, dtype=float).reshape(-1)
    if height is None:
        t = 20.0 * np.cos(np.radians(lat))
        return np.asarray(t, dtype=float), "latitude-proxy"
    h = np.asarray(height, dtype=float).reshape(-1)
    t = 20.0 * np.cos(np.radians(lat)) - (h / 1000.0) * 6.5
    return np.asarray(t, dtype=float), "height-latitude-proxy"


def _run_one(graph, t_sfc, *, is_water=None, lat_deg=None, lon_deg=None,
             height_m=None, landform_class=None, terrain_params=None,
             terrain_registry=None, period_seconds=86400.0,
             gravity=_wind.GRAVITY_DEFAULT, mode=_wind.MODE_SPHERICAL_PROXY,
             u0=_wind.U0_DEFAULT, speed_limit=SPEED_LIMIT_MS,
             zonal_bins=_wind.ZONAL_BINS, solver_tol=1e-10,
             solver_max_iter=2000, solver_preconditioner="jacobi",
             terrain_influence=True, temperature_source_override=None):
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
    water = _coerce_water(g, is_water)

    height_arr, height_source = _derive_height(g, height_m)
    lf = _derive_landform(g, landform_class)

    temp_source = temperature_source_override
    if t_sfc is None:
        t_arr, proxy_src = _proxy_temperature(lat, height_arr)
        temp_source = proxy_src if temp_source is None else temp_source
    else:
        t_arr = np.asarray(t_sfc, dtype=float).reshape(-1)
        if t_arr.size != n:
            raise ValueError("t_sfc shape mismatch")
        if not np.all(np.isfinite(t_arr)):
            raise ValueError("t_sfc non-finite")
        if temp_source is None:
            temp_source = "provided"

    do_terrain = bool(terrain_influence) and (height_arr is not None)

    mesh = _tr.as_mesh(g)
    kw = dict(
        period_seconds=float(period_seconds), gravity=float(gravity),
        mode=mode, u0=float(u0), speed_limit=float(speed_limit),
        zonal_bins=int(zonal_bins), solver_tol=float(solver_tol),
        solver_max_iter=int(solver_max_iter),
        solver_preconditioner=str(solver_preconditioner),
        height_m=height_arr, terrain_influence=do_terrain,
        landform_class=lf, terrain_params=terrain_params,
        terrain_registry=terrain_registry)
    res = _wind.thermal_wind_cells(mesh, t_arr, water, lat, lon, **kw)

    res = dict(res)
    res["temperatureSource"] = str(temp_source)
    res["heightSource"] = str(height_source)
    res["terrainInfluence"] = res.get("terrainInfluence", {"applied": False})
    try:
        flux = np.asarray(res.get("flux"), dtype=float)
        res["divergenceFinalMax"] = float(np.max(np.abs(_solver.divergence(mesh, flux)))) if flux.size else 0.0
    except Exception:
        res["divergenceFinalMax"] = float("nan")
    res["u_wind"] = res["u"]
    res["v_wind"] = res["v"]
    res["speed"] = np.hypot(res["u"], res["v"])
    ti = res.get("terrainInfluence") or {}
    res["dragMean"] = float(ti.get("dragMean", 1.0))
    res["blockedFraction"] = float(ti.get("blockedFraction", 0.0))
    res["maxDragFraction"] = float(ti.get("maxDragFraction", 0.0))
    return res


def thermal_wind_domains(graph, t_sfc=None, *, is_water=None, lat_deg=None,
                        lon_deg=None, height_m=None, landform_class=None,
                        t_month=None, **kwargs):
    g = _as_graph(graph)
    n = g.n_domains
    annual_t = t_sfc
    if annual_t is None and t_month is not None:
        tm = np.asarray(t_month, dtype=float)
        if tm.ndim != 2 or tm.shape[1] != n:
            raise ValueError("t_month shape mismatch")
        annual_t = np.mean(tm, axis=0)
    res = _run_one(g, annual_t, is_water=is_water, lat_deg=lat_deg,
                   lon_deg=lon_deg, height_m=height_m,
                   landform_class=landform_class, **kwargs)

    if t_month is None:
        return res

    months = np.asarray(t_month, dtype=float)
    if months.ndim != 2 or months.shape != (MESH_MONTHS, n):
        raise ValueError("t_month shape mismatch")
    if not np.all(np.isfinite(months)):
        raise ValueError("t_month non-finite")

    u_m = np.empty((MESH_MONTHS, n), dtype=float)
    v_m = np.empty((MESH_MONTHS, n), dtype=float)
    phi_m = np.empty((MESH_MONTHS, n), dtype=float)
    tanom_m = np.empty((MESH_MONTHS, n), dtype=float)
    kind_m = np.empty((MESH_MONTHS, n), dtype=np.uint8)
    clipped_m = np.empty(MESH_MONTHS, dtype=np.int64)
    iters_m = np.empty(MESH_MONTHS, dtype=np.int64)
    conv_m = np.empty(MESH_MONTHS, dtype=bool)
    rel_m = np.empty(MESH_MONTHS, dtype=float)
    flux_m = np.empty((MESH_MONTHS, g.n_edges), dtype=float)
    drag_m = np.empty(MESH_MONTHS, dtype=float)
    blocked_m = np.empty(MESH_MONTHS, dtype=float)
    maxdrag_m = np.empty(MESH_MONTHS, dtype=float)
    for m in range(MESH_MONTHS):
        r = _run_one(g, months[m], is_water=is_water, lat_deg=lat_deg,
                     lon_deg=lon_deg, height_m=height_m,
                     landform_class=landform_class, **kwargs)
        u_m[m] = r["u"]
        v_m[m] = r["v"]
        phi_m[m] = r["phi"]
        tanom_m[m] = r["t_anomaly"]
        kind_m[m] = r["wind_kind"]
        clipped_m[m] = r["clipped_cells"]
        iters_m[m] = r["solver"]["iterations"]
        conv_m[m] = r["solver"]["converged"]
        rel_m[m] = r["solver"]["rel_residual"]
        flux_m[m] = r["flux"]
        drag_m[m] = float(r.get("dragMean", 1.0))
        blocked_m[m] = float(r.get("blockedFraction", 0.0))
        maxdrag_m[m] = float(r.get("maxDragFraction", 0.0))

    res.update({
        "u_month": u_m,
        "v_month": v_m,
        "phi_month": phi_m,
        "t_anomaly_month": tanom_m,
        "wind_kind_month": kind_m,
        "clipped_cells_month": clipped_m,
        "solver_iterations_month": iters_m,
        "solver_converged_month": conv_m,
        "solver_rel_residual_month": rel_m,
        "flux_month": flux_m,
        "terrainDragMean_month": drag_m,
        "terrainBlockedFraction_month": blocked_m,
        "terrainMaxDragFraction_month": maxdrag_m,
    })
    return res


# Aliases
thermal_wind_domain_graph = thermal_wind_domains
thermal_wind_on_domains = thermal_wind_domains
wind_on_domains = thermal_wind_domains
wind_transport = thermal_wind_domains
transport_wind = thermal_wind_domains
run_wind = thermal_wind_domains
run_wind_transport = thermal_wind_domains
domain_wind_transport = thermal_wind_domains
wind_transport_domains = thermal_wind_domains


def thermal_wind_cells(graph_or_mesh, t_sfc=None, is_water=None,
                       lat_deg=None, lon_deg=None, **kwargs):
    if hasattr(graph_or_mesh, "domains"):
        g = _as_graph(graph_or_mesh)
        return thermal_wind_domains(g, t_sfc=t_sfc, is_water=is_water,
                                    lat_deg=lat_deg, lon_deg=lon_deg, **kwargs)
    mesh = graph_or_mesh
    if lat_deg is None or lon_deg is None:
        from planetgen.climate import sampling as _sampling
        lat0, lon0 = _sampling.mesh_center_latlon(mesh)
        lat_deg = lat0 if lat_deg is None else lat_deg
        lon_deg = lon0 if lon_deg is None else lon_deg
    if is_water is None:
        is_water = False
    if t_sfc is None:
        t_arr, _ = _proxy_temperature(np.asarray(lat_deg, dtype=float), None)
        t_sfc = t_arr
    return _wind.thermal_wind_cells(mesh, np.asarray(t_sfc, dtype=float),
                                    is_water, np.asarray(lat_deg, dtype=float),
                                    np.asarray(lon_deg, dtype=float), **kwargs)


def wind_transport_step(graph, *args, **kwargs):
    return thermal_wind_domains(graph, *args, **kwargs)


def divergence(graph, flux):
    return np.asarray(_tr.divergence(graph, flux), dtype=np.float64)


def antisymmetry_check(graph, flux):
    return bool(_tr.antisymmetry_check(graph, flux))


__all__ = [
    "thermal_wind_domains", "thermal_wind_domain_graph", "thermal_wind_on_domains",
    "wind_on_domains", "wind_transport", "transport_wind",
    "run_wind", "run_wind_transport", "domain_wind_transport",
    "wind_transport_domains", "thermal_wind_cells", "wind_transport_step",
    "divergence", "antisymmetry_check",
    "EARTH_RADIUS_M", "MESH_MONTHS", "SPEED_LIMIT_MS",
]
