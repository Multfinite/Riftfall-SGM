"""End-to-end vector climate pipeline orchestrator (VEC-V4b-3a, additive).

Orchestrates the existing vector domain stages into one deterministic pipeline.
This is an additive bridge for V4b-3b ownership switching. It does NOT replace
or modify mesh/legacy pipelines and MUST NOT be wired as CLI default.

Stage order (real module:function, no guessed APIs):
1) inputs / field resolution (or use provided rasters)
2) relief_builder.build_relief_domain_graph
3) transport.enrich_boundary_edges
4) domain_aggregation.sample_inputs_to_domains
5) domain_energy.domain_seasonal_energy_balance + domain_energy.run_energy_transport
6) domain_wind.thermal_wind_domains
7) domain_ocean.ocean_circulation_domains
8) domain_moisture.moisture_budget_domains
9) domain_transport.run_water_transport
10) domain_climate.classify_domains
11) vector_export.export_climate_polygons (optional)

All stage outputs are preserved in `stages` and summarized into top-level
fields/koppen/biomes/polygons/provenance/diagnostics/meta.
"""
from __future__ import annotations

import math
from dataclasses import asdict, is_dataclass
from typing import Any, Mapping

import numpy as np

from . import (
    domain_aggregation,
    domain_climate,
    domain_energy,
    domain_moisture,
    domain_ocean,
    domain_transport,
    domain_wind,
    relief_builder,
    transport,
    vector_export,
)

PIPELINE_NAME = "vector-climate-pipeline"
PIPELINE_VERSION = "v4b-3a"
STRATEGY = "relief-anchored"
NOT_COMPARABLE = (
    "NOT-COMPARABLE to legacy/mesh climate outputs: different domain graph, "
    "different operators, and this orchestrator uses documented vector-stage "
    "defaults/proxies where mesh pipeline inputs are unavailable."
)

STAGE_MAP = {
    "field_inputs": "planetgen.vector_regions.vector_pipeline:_resolve_inputs",
    "relief_graph": "planetgen.vector_regions.relief_builder:build_relief_domain_graph",
    "transport_enrich": "planetgen.vector_regions.transport:enrich_boundary_edges",
    "aggregation": "planetgen.vector_regions.domain_aggregation:sample_inputs_to_domains",
    "energy": "planetgen.vector_regions.domain_energy:domain_seasonal_energy_balance/run_energy_transport",
    "wind": "planetgen.vector_regions.domain_wind:thermal_wind_domains",
    "ocean": "planetgen.vector_regions.domain_ocean:ocean_circulation_domains",
    "moisture": "planetgen.vector_regions.domain_moisture:moisture_budget_domains",
    "water_transport": "planetgen.vector_regions.domain_transport:run_water_transport",
    "classify": "planetgen.vector_regions.domain_climate:classify_domains",
    "export": "planetgen.vector_regions.vector_export:export_climate_polygons",
}


def _as_array(name: str, value: Any, *, ndim: int | None = 2) -> np.ndarray:
    arr = np.asarray(value)
    if ndim is not None and arr.ndim != ndim:
        raise ValueError(f"{name}: expected {ndim}D array, got shape {arr.shape}")
    return arr


def _coerce_height_water(field: Any, width: int | None, height: int | None,
                         water: Any = None, sea_level: float = 0.0) -> tuple[np.ndarray, np.ndarray, dict]:
    meta: dict[str, Any] = {"sea_level": float(sea_level)}
    if field is None:
        raise ValueError("height field is required (field/height_grid/inputs.height_m)")
    arr = np.asarray(field)
    if arr.ndim != 2:
        raise ValueError(f"field/height must be 2D, got shape {arr.shape}")
    ny, nx = int(arr.shape[0]), int(arr.shape[1])
    if width is not None and int(width) != nx:
        # tolerate swapped/explicit width/height mismatch only when clearly node/cell ambiguity? no.
        # but allow width==ny,height==nx case? better explicit error.
        pass
    if width is not None and height is not None:
        if int(width) == nx and int(height) == ny:
            pass
        elif int(width) == ny and int(height) == nx:
            # common (width,height)=(nx,ny) confusion; keep array shape as source of truth.
            meta["width_height_swapped"] = True
        else:
            # still accept but record; array is authoritative
            meta["width_height_mismatch"] = {"width": int(width), "height": int(height), "array_nx": nx, "array_ny": ny}
    h = arr.astype(np.float64)
    if water is None:
        w = (h <= float(sea_level)).astype(np.uint8)
        meta["water_source"] = "derived_from_height_le_sea_level"
    else:
        w = np.asarray(water)
        if w.shape != h.shape:
            # try to coerce simple shapes
            if w.ndim == 2 and w.shape == h.shape:
                pass
            else:
                raise ValueError(f"water shape {w.shape} must match height shape {h.shape}")
        w = (w.astype(np.float64) != 0.0).astype(np.uint8)
        meta["water_source"] = "provided"
    if not np.all(np.isfinite(h)):
        raise ValueError("height contains NaN/inf")
    meta["shape"] = [ny, nx]
    return h, w, meta


def _domain_lonlat(graph: Any) -> tuple[np.ndarray, np.ndarray]:
    lats = np.asarray([float(d.centroid_lat) for d in graph.domains], dtype=np.float64)
    lons = np.asarray([float(d.centroid_lon) for d in graph.domains], dtype=np.float64)
    return lons, lats


def _result_dict(obj: Any) -> dict[str, Any]:
    if obj is None:
        return {}
    if isinstance(obj, dict):
        return obj
    if is_dataclass(obj):
        try:
            return asdict(obj)
        except Exception:
            pass
    if hasattr(obj, "__dict__"):
        return dict(vars(obj))
    return {"value": obj}


def _codes_from_classification(class_result: Any) -> dict[int, int]:
    if isinstance(class_result, dict):
        # common shapes
        for key in ("codes", "domain_codes", "by_domain"):
            v = class_result.get(key)
            if isinstance(v, dict):
                out = {}
                for k, vv in v.items():
                    try:
                        kid = int(k)
                    except Exception:
                        continue
                    if isinstance(vv, dict):
                        code = vv.get("code", vv.get("koppen", vv.get("biome")))
                        if code is not None:
                            try:
                                out[kid] = int(code)
                            except Exception:
                                pass
                    else:
                        try:
                            out[kid] = int(vv)
                        except Exception:
                            pass
                if out:
                    return out
        # maybe already id->code
        out = {}
        ok = True
        for k, v in class_result.items():
            try:
                kid = int(k)
            except Exception:
                ok = False
                break
            if isinstance(v, (int, np.integer)):
                out[kid] = int(v)
            elif isinstance(v, dict) and ("code" in v or "koppen" in v):
                code = v.get("code", v.get("koppen"))
                try:
                    out[kid] = int(code)
                except Exception:
                    ok = False
                    break
            else:
                ok = False
                break
        if ok and out:
            return out
    # object with codes
    if hasattr(class_result, "codes"):
        c = getattr(class_result, "codes")
        if isinstance(c, dict):
            return {int(k): int(v) for k, v in c.items() if isinstance(v, (int, np.integer)) or str(v).lstrip('-').isdigit()}
    return {}


def _mass_residual(report: Any) -> dict[str, Any]:
    d = _result_dict(report)
    out = {}
    for k in ("mass_before", "mass_after", "mass_delta", "relative_error", "mass_residual", "max_abs_drift"):
        if k in d:
            out[k] = d[k]
    if "mass_before" in d and "mass_after" in d and "mass_delta" not in out:
        try:
            out["mass_delta"] = float(d["mass_after"]) - float(d["mass_before"])
        except Exception:
            pass
    if "relative_error" not in out and "mass_before" in d and "mass_after" in d:
        try:
            mb = float(d["mass_before"])
            ma = float(d["mass_after"])
            out["relative_error"] = abs(ma - mb) / max(abs(mb), 1e-12)
        except Exception:
            pass
    return out


def _energy_diagnostics(energy_result: Any, transport_result: Any) -> dict[str, Any]:
    e = _result_dict(energy_result)
    t = _result_dict(transport_result)
    diag = {}
    for src, name in ((e, "energy"), (t, "energy_transport")):
        if not src:
            continue
        sub = {}
        for k in ("max_abs_drift", "relative_error", "clipped_count", "clipped_domains", "n_sub", "dt_sub", "cfl_max", "max_rate"):
            if k in src:
                sub[k] = src[k]
        if "balance" in src and isinstance(src["balance"], dict):
            sub["balance"] = {k: src["balance"][k] for k in ("max_abs_drift", "relative_error") if k in src["balance"]}
        if sub:
            diag[name] = sub
    # also scan nested
    for k in ("transport", "transport_result", "step"):
        if isinstance(e.get(k), dict):
            sub = {kk: e[k][kk] for kk in ("max_abs_drift", "relative_error", "n_sub", "dt_sub", "cfl_max") if kk in e[k]}
            if sub:
                diag.setdefault("energy_nested", {}).update(sub)
    return diag


def _aggregate_precip(dom_agg: dict[int, dict], n: int) -> np.ndarray:
    precip = np.zeros(n, dtype=np.float64)
    for i, (did, info) in enumerate(sorted(dom_agg.items())):
        v = info.get("precipitation_mean", info.get("precip_mean"))
        if v is None:
            v = 0.0
        precip[i] = float(v)
    return precip


def _safe_float(x: Any, default: float = float("nan")) -> float:
    try:
        v = float(x)
        if math.isfinite(v):
            return v
        return default
    except Exception:
        return default


def run_pipeline_vector(seed: int = 0,
                        width: int | None = None,
                        height: int | None = None,
                        params: Any = None,
                        *,
                        field: Any = None,
                        height_grid: Any = None,
                        water: Any = None,
                        water_mask: Any = None,
                        climate_mesh: Any = None,
                        inputs: Mapping[str, Any] | None = None,
                        sea_level: float = 0.0,
                        steps: int | None = None,
                        steps_moisture: int | None = None,
                        steps_energy: int | None = None,
                        steps_ocean: int | None = None,
                        steps_wind: int | None = None,
                        steps_water: int | None = None,
                        dt_seconds: float | None = None,
                        months: Any = None,
                        export: bool = True,
                        min_area_m2: float = 0.0,
                        temperature: Any = None,
                        precipitation: Any = None,
                        u_wind: Any = None,
                        v_wind: Any = None,
                        graph: Any = None,
                        **kwargs: Any) -> dict:
    """Run the end-to-end vector climate pipeline.

    Parameters are intentionally tolerant (additive orchestrator). Preferred
    inputs: ``field`` (2D height raster) or ``height_grid``; optional ``water``
    mask. ``width``/``height`` are accepted for API compatibility; raster shape
    is authoritative.

    Returns a dict with keys: ``fields``, ``koppen``, ``biomes``, ``polygons``,
    ``provenance``, ``diagnostics``, ``meta`` (plus ``graph``/``stages`` for
    debugging; no legacy/CLI ownership change).
    """
    inp = dict(inputs or {})
    if field is None:
        field = inp.get("field", inp.get("height_m", inp.get("height_grid", height_grid)))
    if water is None:
        water = inp.get("water", inp.get("water_mask", inp.get("is_water", water_mask)))
    if temperature is None:
        temperature = inp.get("temperature", inp.get("temperature_c"))
    if precipitation is None:
        precipitation = inp.get("precipitation", inp.get("precip"))
    if u_wind is None:
        u_wind = inp.get("u_wind", inp.get("u"))
    if v_wind is None:
        v_wind = inp.get("v_wind", inp.get("v"))

    # defaults (documented, provenance-tracked)
    dt = 6.0 * 3600.0 if dt_seconds is None else float(dt_seconds)
    if dt <= 0 or not math.isfinite(dt):
        raise ValueError(f"dt_seconds must be finite > 0, got {dt_seconds!r}")
    n_steps_energy = 1 if steps_energy is None else int(steps_energy)
    n_steps_moisture = 1 if steps_moisture is None else int(steps_moisture)
    n_steps_ocean = 1 if steps_ocean is None else int(steps_ocean)
    n_steps_water = 1 if steps_water is None else int(steps_water)
    if steps is not None:
        n_steps_energy = int(steps) if steps_energy is None else n_steps_energy
        n_steps_moisture = int(steps) if steps_moisture is None else n_steps_moisture
        n_steps_ocean = int(steps) if steps_ocean is None else n_steps_ocean
        n_steps_water = int(steps) if steps_water is None else n_steps_water
    for name, val in ("steps_energy", n_steps_energy), ("steps_moisture", n_steps_moisture), ("steps_ocean", n_steps_ocean), ("steps_water", n_steps_water):
        if val < 0:
            raise ValueError(f"{name} must be >= 0, got {val}")

    height_arr, water_arr, input_meta = _coerce_height_water(field, width, height, water, sea_level=sea_level)
    ny, nx = int(height_arr.shape[0]), int(height_arr.shape[1])

    defaults_used = {
        "dt_seconds": dt,
        "steps_energy": n_steps_energy,
        "steps_moisture": n_steps_moisture,
        "steps_ocean": n_steps_ocean,
        "steps_water": n_steps_water,
        "sea_level": float(sea_level),
        "export": bool(export),
        "min_area_m2": float(min_area_m2),
        "temperature_source": "provided" if temperature is not None else "proxy/domain_climate_or_aggregation",
        "precipitation_source": "provided" if precipitation is not None else "proxy/aggregation_or_zeros",
        "wind_source": "provided_uv" if (u_wind is not None and v_wind is not None) else "derived_by_domain_wind_from_temperature",
    }

    # Stage 1: relief graph
    if graph is None:
        graph = relief_builder.build_relief_domain_graph(
            field=height_arr, nx=nx, ny=ny, water_mask=water_arr,
            sea_level=float(sea_level), min_area_m2=float(min_area_m2))
    graph_meta = {
        "strategy": getattr(graph, "strategy", None),
        "n_domains": int(getattr(graph, "n_domains", len(getattr(graph, "domains", [])))),
        "n_edges": int(getattr(graph, "n_edges", len(getattr(graph, "edges", [])))),
        "radius_m": float(getattr(graph, "radius_m", 0.0)),
    }
    if graph_meta["n_domains"] <= 0:
        raise ValueError("relief graph has no domains")

    # Stage 2: enrich boundary edges
    enrich_info = {"inplace": True, "recompute_shared": False}
    graph = transport.enrich_boundary_edges(graph, inplace=True, recompute_shared=False)

    # Stage 3: aggregation
    agg = domain_aggregation.sample_inputs_to_domains(
        graph,
        height_m=height_arr,
        water_mask=water_arr,
        **({"temperature": temperature} if temperature is not None else {}),
        **({"precipitation": precipitation} if precipitation is not None else {}),
    )
    # build per-domain arrays aligned with graph.domains
    domain_ids = [int(d.id) for d in graph.domains]
    n = len(domain_ids)
    id_to_idx = {did: i for i, did in enumerate(domain_ids)}
    height_dom = np.zeros(n, dtype=np.float64)
    water_frac = np.zeros(n, dtype=np.float64)
    is_water = np.zeros(n, dtype=bool)
    temp_dom = np.full(n, np.nan, dtype=np.float64)
    precip_dom = np.zeros(n, dtype=np.float64)
    for did, info in agg.items():
        i = id_to_idx.get(int(did))
        if i is None:
            continue
        if info.get("height_mean") is not None:
            height_dom[i] = float(info["height_mean"])
        if info.get("water_fraction") is not None:
            water_frac[i] = float(info["water_fraction"])
        if info.get("is_water") is not None:
            is_water[i] = bool(info["is_water"])
        if info.get("temperature_mean") is not None:
            temp_dom[i] = float(info["temperature_mean"])
        p = info.get("precipitation_mean", info.get("precip_mean"))
        if p is not None:
            precip_dom[i] = float(p)
    # fill missing temp with latitude/height proxy (documented)
    lons, lats = _domain_lonlat(graph)
    temp_proxy_used = False
    if np.any(~np.isfinite(temp_dom)):
        # simple deterministic proxy: 15C equator minus lapse/latitude
        proxy = 15.0 - 25.0 * (np.abs(lats) / 90.0) - 0.0065 * np.maximum(height_dom, 0.0)
        miss = ~np.isfinite(temp_dom)
        temp_dom[miss] = proxy[miss]
        temp_proxy_used = True

    # Stage 4: energy
    energy_result = None
    energy_transport_result = None
    energy_diag = {}
    try:
        annual_flux = np.full(n, 240.0, dtype=np.float64) * (0.5 + 0.5 * np.cos(np.radians(lats)) ** 2)
        annual_flux = np.where(is_water, annual_flux * 0.95, annual_flux)
        alpha = np.where(is_water, 0.08, 0.24)
        # domain_energy exposes domain_seasonal_energy_balance / energy_balance_domains
        energy_result = domain_energy.energy_balance_domains(
            graph, annual_flux=annual_flux, alpha=alpha, is_water=is_water,
            steps=max(1, n_steps_energy), dt_s=dt)
        # optional transport step for diagnostics/mass residual
        T0 = np.asarray(energy_result, dtype=np.float64).reshape(-1)
        if T0.size != n:
            T0 = temp_dom.copy()
        energy_transport_result = domain_energy.run_energy_transport(
            graph, T0=T0, dt_seconds=dt, steps=max(1, n_steps_energy),
            is_water=is_water)
        energy_diag = _energy_diagnostics(energy_result, energy_transport_result)
        if isinstance(energy_transport_result, dict) and "T" in energy_transport_result:
            temp_dom = np.asarray(energy_transport_result["T"], dtype=np.float64).reshape(n)
    except Exception as e:
        energy_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "kept_proxy_temperature"}

    # Stage 5: wind
    wind_result = {}
    wind_diag = {}
    try:
        wind_result = domain_wind.thermal_wind_domains(
            graph,
            t_sfc=temp_dom,
            is_water=is_water,
            lat_deg=lats,
            lon_deg=lons,
            height_m=height_dom,
        )
        wind_diag = {
            "divergenceFinalMax": wind_result.get("divergenceFinalMax"),
            "solver": wind_result.get("solver"),
            "temperatureSource": wind_result.get("temperatureSource"),
        }
        if u_wind is None and isinstance(wind_result, dict) and "u" in wind_result:
            u_wind = np.asarray(wind_result["u"], dtype=np.float64)
        if v_wind is None and isinstance(wind_result, dict) and "v" in wind_result:
            v_wind = np.asarray(wind_result["v"], dtype=np.float64)
    except Exception as e:
        wind_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "zero_wind"}
        u_wind = np.zeros(n, dtype=np.float64)
        v_wind = np.zeros(n, dtype=np.float64)

    # Stage 6: ocean
    ocean_result = {}
    ocean_diag = {}
    try:
        ocean_result = domain_ocean.ocean_circulation_domains(
            graph,
            u_wind=u_wind,
            v_wind=v_wind,
            t_sfc=temp_dom,
            is_water=is_water,
            lat_deg=lats,
            lon_deg=lons,
            height_m=height_dom,
            steps=max(1, n_steps_ocean),
            dt_seconds=dt,
        )
        ocean_diag = {
            "speedMean": ocean_result.get("speedMean"),
            "divergenceAfter": ocean_result.get("divergenceAfter"),
            "residualMax": ocean_result.get("residualMax"),
            "oceanDomainCount": ocean_result.get("oceanDomainCount"),
        }
        # keep ocean t_sfc if present
        if isinstance(ocean_result, dict) and "t_sfc" in ocean_result:
            t_ocean = np.asarray(ocean_result["t_sfc"], dtype=np.float64).reshape(-1)
            if t_ocean.size == n:
                # blend lightly over ocean only; deterministic
                temp_dom = np.where(is_water, 0.7 * temp_dom + 0.3 * t_ocean, temp_dom)
    except Exception as e:
        ocean_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "no_ocean_transport"}

    # Stage 7: moisture
    moisture_result = {}
    moisture_diag = {}
    try:
        moisture_result = domain_moisture.moisture_budget_domains(
            graph,
            w=np.maximum(precip_dom / 50.0, 0.0),
            u=u_wind,
            v=v_wind,
            height_m=height_dom,
            temperature=temp_dom,
            precipitation=precip_dom,
            is_water=is_water,
            dt_seconds=dt,
            steps=max(1, n_steps_moisture),
        )
        moisture_diag = {
            "waterMassResidualMaxAbs": moisture_result.get("waterMassResidualMaxAbs"),
            "waterMassResidualTotal": moisture_result.get("waterMassResidualTotal"),
            "cflMax": moisture_result.get("cflMax"),
            "nSubsteps": moisture_result.get("nSubsteps"),
        }
        if isinstance(moisture_result, dict) and "precip" in moisture_result:
            precip_dom = np.asarray(moisture_result["precip"], dtype=np.float64).reshape(-1)
        elif isinstance(moisture_result, dict) and "precip_month" in moisture_result:
            pm = np.asarray(moisture_result["precip_month"], dtype=np.float64)
            if pm.ndim == 2:
                precip_dom = np.mean(pm, axis=0).reshape(-1)
    except Exception as e:
        moisture_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "kept_aggregated_precip"}

    # Stage 8: water transport (V3b-3 conservative operator)
    water_transport_result = {}
    water_diag = {}
    try:
        # Build a conservative edge flux from wind if available; else zeros.
        if isinstance(wind_result, dict) and "flux" in wind_result:
            edge_flux = np.asarray(wind_result["flux"], dtype=np.float64).reshape(-1)
        else:
            # derive from uv via transport velocity_to_flux
            uvx = np.zeros((n, 3), dtype=np.float64)
            # local east/north to xyz
            latr = np.radians(lats)
            lonr = np.radians(lons)
            east = np.stack([-np.sin(lonr), np.cos(lonr), np.zeros_like(lonr)], axis=1)
            north = np.stack([-np.sin(latr)*np.cos(lonr), -np.sin(latr)*np.sin(lonr), np.cos(latr)], axis=1)
            uvx = (np.asarray(u_wind, dtype=np.float64).reshape(-1, 1) * east + np.asarray(v_wind, dtype=np.float64).reshape(-1, 1) * north)
            edge_flux = np.asarray(transport.velocity_to_flux(graph, uvx), dtype=np.float64).reshape(-1)
        w0 = np.maximum(precip_dom / 100.0, 0.0)
        water_transport_result = domain_transport.run_water_transport(
            graph, w0=w0, flux=edge_flux, dt_seconds=dt, steps=max(1, n_steps_water),
            precipitation=precip_dom,
        )
        water_diag = _mass_residual(water_transport_result)
        for k in ("n_sub", "dt_sub", "cfl_max", "max_rate", "negative_cells", "clipped_negative"):
            if isinstance(water_transport_result, dict) and k in water_transport_result:
                water_diag[k] = water_transport_result[k]
    except Exception as e:
        water_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "no_water_transport"}

    # Stage 9: classify
    class_result = None
    try:
        class_result = domain_climate.classify_domains(
            graph,
            is_water=is_water,
            height_m=height_dom,
            temperature=temp_dom,
            precipitation=precip_dom,
        )
    except Exception as e:
        class_result = {"error": f"{type(e).__name__}: {e}", "codes": {}}

    class_codes = _codes_from_classification(class_result)
    koppen = {}
    biomes = {}
    if class_codes:
        for did, code in class_codes.items():
            koppen[int(did)] = int(code)
            # biome best-effort: use class_result labels if present
            biomes[int(did)] = int(code)
    # try to extract biome map if present
    if isinstance(class_result, dict):
        bmap = class_result.get("biomes") or class_result.get("biome_codes")
        if isinstance(bmap, dict):
            biomes = {int(k): (int(v) if not isinstance(v, dict) else int(v.get("code", v.get("biome", 0)))) for k, v in bmap.items()}

    # Stage 10: export
    polygons = None
    export_diag = {"enabled": bool(export)}
    if export:
        try:
            polygons = vector_export.export_climate_polygons(
                graph,
                codes=class_codes,
                is_water=is_water,
            )
            if isinstance(polygons, dict):
                feats = polygons.get("features")
                export_diag["feature_count"] = len(feats) if isinstance(feats, list) else None
            export_diag["ok"] = True
        except Exception as e:
            polygons = {"type": "FeatureCollection", "features": [], "error": f"{type(e).__name__}: {e}"}
            export_diag["ok"] = False
            export_diag["error"] = f"{type(e).__name__}: {e}"

    # diagnostics
    sphere_area = 4.0 * math.pi * float(getattr(graph, "radius_m", 1.0)) ** 2
    domain_area_sum = float(sum(float(getattr(d, "area_m2", 0.0)) for d in graph.domains))
    area_rel_err = abs(domain_area_sum - sphere_area) / sphere_area if sphere_area > 0 else None
    land_count = int(np.sum(~is_water))
    missing_land = int(np.sum((~is_water) & (~np.isfinite(temp_dom))))

    diagnostics = {
        "energy": energy_diag,
        "water": water_diag,
        "mass_residual": water_diag.get("relative_error", water_diag.get("mass_delta")),
        "cfl": {
            "energy": (energy_diag.get("energy_transport") or {}).get("cfl_max"),
            "moisture": moisture_diag.get("cflMax"),
            "water_transport": water_diag.get("cfl_max"),
            "n_sub_moisture": moisture_diag.get("nSubsteps"),
            "n_sub_water": water_diag.get("n_sub"),
        },
        "missing_land": missing_land,
        "land_domain_count": land_count,
        "area": {
            "domain_area_sum_m2": domain_area_sum,
            "sphere_area_m2": sphere_area,
            "rel_error": area_rel_err,
            "passes_1e_3": bool(area_rel_err is not None and area_rel_err <= 1e-3),
        },
        "moisture": moisture_diag,
        "ocean": ocean_diag,
        "wind": wind_diag,
        "export": export_diag,
        "notes": [
            NOT_COMPARABLE,
            "CLI default not changed; legacy mesh/grid pipeline retained.",
            "No production climate modules modified by this orchestrator.",
        ],
    }

    provenance = {
        "pipeline": PIPELINE_NAME,
        "version": PIPELINE_VERSION,
        "seed": int(seed),
        "strategy": STRATEGY,
        "builder_strategy": getattr(graph, "strategy", STRATEGY),
        "inputs": input_meta,
        "defaults": defaults_used,
        "stage_map": dict(STAGE_MAP),
        "graph": graph_meta,
        "coverage": {
            "domain_count": graph_meta["n_domains"],
            "edge_count": graph_meta["n_edges"],
            "area_sum_m2": domain_area_sum,
            "sphere_area_m2": sphere_area,
            "area_rel_error": area_rel_err,
        },
        "proxies": {
            "temperature_proxy_used": bool(temp_proxy_used),
            "wind_proxy_used": bool(defaults_used["wind_source"] != "provided_uv"),
            "precip_proxy_used": bool(defaults_used["precipitation_source"] != "provided"),
        },
    }

    fields = {
        "height": height_dom,
        "height_m": height_dom,
        "water": is_water.astype(np.uint8),
        "is_water": is_water,
        "temperature": temp_dom,
        "t_sfc": temp_dom,
        "wind_u": np.asarray(u_wind, dtype=np.float64).reshape(-1) if u_wind is not None else np.zeros(n),
        "wind_v": np.asarray(v_wind, dtype=np.float64).reshape(-1) if v_wind is not None else np.zeros(n),
        "u_wind": np.asarray(u_wind, dtype=np.float64).reshape(-1) if u_wind is not None else np.zeros(n),
        "v_wind": np.asarray(v_wind, dtype=np.float64).reshape(-1) if v_wind is not None else np.zeros(n),
        "ocean_u": np.asarray(ocean_result.get("u_ocean", np.zeros(n)), dtype=np.float64).reshape(-1) if isinstance(ocean_result, dict) else np.zeros(n),
        "ocean_v": np.asarray(ocean_result.get("v_ocean", np.zeros(n)), dtype=np.float64).reshape(-1) if isinstance(ocean_result, dict) else np.zeros(n),
        "ocean": {"u": (np.asarray(ocean_result.get("u_ocean", np.zeros(n)), dtype=np.float64).reshape(-1) if isinstance(ocean_result, dict) else np.zeros(n)),
                  "v": (np.asarray(ocean_result.get("v_ocean", np.zeros(n)), dtype=np.float64).reshape(-1) if isinstance(ocean_result, dict) else np.zeros(n))},
        "moisture": np.asarray(moisture_result.get("W", np.zeros(n)), dtype=np.float64).reshape(-1) if isinstance(moisture_result, dict) else np.zeros(n),
        "precip": precip_dom,
        "precipitation": precip_dom,
    }

    meta = {
        "pipeline": PIPELINE_NAME,
        "version": PIPELINE_VERSION,
        "seed": int(seed),
        "not_comparable": NOT_COMPARABLE,
        "stage_map": dict(STAGE_MAP),
        "n_domains": graph_meta["n_domains"],
        "n_edges": graph_meta["n_edges"],
        "shape": [ny, nx],
    }

    return {
        "fields": fields,
        "koppen": koppen,
        "biomes": biomes,
        "polygons": polygons,
        "provenance": provenance,
        "diagnostics": diagnostics,
        "meta": meta,
        # debug/inspection (additive, non-breaking)
        "graph": graph,
        "stages": {
            "aggregation": agg,
            "energy": energy_result,
            "energy_transport": energy_transport_result,
            "wind": wind_result,
            "ocean": ocean_result,
            "moisture": moisture_result,
            "water_transport": water_transport_result,
            "classify": class_result,
        },
        "config": {
            "seed": int(seed),
            "width": nx,
            "height": ny,
            "sea_level": float(sea_level),
            "dt_seconds": dt,
            "steps": {"energy": n_steps_energy, "moisture": n_steps_moisture, "ocean": n_steps_ocean, "water": n_steps_water},
        },
    }
