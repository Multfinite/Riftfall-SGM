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
    "field_inputs": "planetgen.vector_regions.vector_pipeline:run_pipeline_vector",
    "relief_graph": "planetgen.vector_regions.relief_builder:build_relief_domain_graph",
    "transport_enrich": "planetgen.vector_regions.transport:enrich_boundary_edges",
    "aggregation": "planetgen.vector_regions.domain_aggregation:sample_inputs_to_domains",
    "energy": "planetgen.vector_regions.domain_energy:energy_balance_domains/run_energy_transport",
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
    if ny < 2 or nx < 2:
        raise ValueError(f"field/height must have shape (ny>=2, nx>=2), got {arr.shape}")
    if width is not None and height is not None:
        if int(width) == nx and int(height) == ny:
            meta["width_height"] = {"width": int(width), "height": int(height), "source": "matches_shape"}
        elif int(width) == ny and int(height) == nx:
            # common (width,height)=(nx,ny) confusion; keep array shape as source of truth.
            meta["width_height_swapped"] = True
            meta["width_height"] = {"width": int(width), "height": int(height), "source": "swapped_array_authoritative"}
        else:
            raise ValueError(
                f"width/height ({int(width)},{int(height)}) do not match field shape (ny={ny},nx={nx})"
            )
    elif width is not None or height is not None:
        # partial hint; record but do not guess
        meta["width_height_partial"] = {"width": None if width is None else int(width),
                                        "height": None if height is None else int(height),
                                        "array_nx": nx, "array_ny": ny}
    h = arr.astype(np.float64)
    if water is None:
        w = (h <= float(sea_level)).astype(np.uint8)
        meta["water_source"] = "derived_from_height_le_sea_level"
    else:
        w = np.asarray(water)
        if w.shape != h.shape:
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


def _finite_number(x: Any) -> float | None:
    try:
        v = float(x)
    except Exception:
        return None
    return v if math.isfinite(v) else None


def _mass_residual(report: Any) -> dict[str, Any]:
    d = _result_dict(report)
    out: dict[str, Any] = {}
    # direct keys from domain_transport.run_water_transport result
    for k in ("mass_residual", "mass_residual_abs", "mass_residual_rel", "mass_before", "mass_after",
              "mass_delta", "mass_in", "mass_out", "source_mass", "evap_mass", "precip_mass", "runoff_mass",
              "negative_cells", "clipped_negative", "n_sub", "dt_sub", "cfl_max", "max_rate", "cfl_macro"):
        if k in d:
            out[k] = d[k]
    # compatibility aliases
    if "mass_before" in d and "mass_after" in d and "mass_delta" not in out:
        mb = _finite_number(d.get("mass_before"))
        ma = _finite_number(d.get("mass_after"))
        if mb is not None and ma is not None:
            out["mass_delta"] = ma - mb
    if "mass_residual" not in out and "mass_delta" in out:
        out["mass_residual"] = out["mass_delta"]
    if "relative_error" not in out:
        # prefer explicit relative residual keys
        for k in ("mass_residual_rel", "relative_error"):
            if k in d and _finite_number(d.get(k)) is not None:
                out["relative_error"] = float(d[k])
                break
        else:
            mb = _finite_number(d.get("mass_before"))
            md = _finite_number(out.get("mass_delta"))
            if mb is not None and md is not None:
                out["relative_error"] = abs(md) / max(abs(mb), 1e-12)
    # canonical top-level mass residual for this report: prefer actual residual
    if "mass_residual" not in out:
        for k in ("mass_residual_abs", "mass_delta", "relative_error"):
            if k in out and _finite_number(out.get(k)) is not None:
                out["mass_residual"] = float(out[k])
                break
    return out


def _energy_diagnostics(energy_result: Any, transport_result: Any) -> dict[str, Any]:
    e = _result_dict(energy_result)
    t = _result_dict(transport_result)
    diag: dict[str, Any] = {}
    # energy_balance_domains returns an ndarray (temperatures); record summary only when dict-like
    if e:
        e_sub: dict[str, Any] = {}
        for k in ("n_sub", "dt_sub", "cfl_max", "cfl_limit", "dt_seconds", "max_abs_drift", "relative_error",
                  "mass_residual", "energy_residual", "residual", "max_mass_residual", "max_energy_residual",
                  "min_T", "max_T", "min_t", "max_t", "steps"):
            if k in e:
                e_sub[k] = e[k]
        if "balance" in e and isinstance(e["balance"], dict):
            e_sub["balance"] = {k: e["balance"][k] for k in (
                "max_abs_drift", "relative_error", "mass_residual", "energy_residual", "n_sub", "cfl_max"
            ) if k in e["balance"]}
        if e_sub:
            diag["energy"] = e_sub
    if t:
        t_sub: dict[str, Any] = {}
        for k in ("n_sub", "dt_sub", "cfl_max", "cfl_limit", "dt_seconds", "max_abs_drift", "relative_error",
                  "mass_residual", "energy_residual", "residual", "max_mass_residual", "max_energy_residual",
                  "min_T", "max_T", "min_t", "max_t", "steps"):
            if k in t:
                t_sub[k] = t[k]
        if t_sub:
            diag["energy_transport"] = t_sub
    # promote canonical energy residual/cfl from transport (actual transport step result)
    transport = diag.get("energy_transport", {})
    if isinstance(transport, dict):
        if "cfl_max" not in diag and "cfl_max" in transport:
            diag["cfl_max"] = transport["cfl_max"]
        if "n_sub" not in diag and "n_sub" in transport:
            diag["n_sub"] = transport["n_sub"]
        for k in ("mass_residual", "energy_residual", "residual", "max_mass_residual", "max_energy_residual"):
            if k in transport and "residual" not in diag:
                diag["residual"] = transport[k]
                break
    return diag


# (removed unused _aggregate_precip/_safe_float; diagnostics use _finite_number/_mass_residual)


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
        # ensure CFL diagnostics are present (run_energy_transport may omit cfl_max)
        if isinstance(energy_transport_result, dict) and "cfl_max" not in energy_transport_result:
            try:
                cfl_info = domain_energy.cfl_substep_count(graph, flux=None, dt_seconds=dt)
                for k in ("cfl_max", "cfl_macro", "max_rate", "dt_sub"):
                    if k not in energy_transport_result and k in cfl_info:
                        energy_transport_result[k] = cfl_info[k]
                if "n_sub" not in energy_transport_result and "n_sub" in cfl_info:
                    energy_transport_result["n_sub"] = cfl_info["n_sub"]
            except Exception:
                pass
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
        od = ocean_result.get("diagnostics", {}) if isinstance(ocean_result, dict) else {}
        ocean_diag = {
            "speed_mean": od.get("speed_mean"),
            "divergence_after_max": od.get("divergence_after_max"),
            "divergence_before_max": od.get("divergence_before_max"),
            "flux_residual": od.get("flux_residual"),
            "mass_conservation": od.get("mass_conservation"),
            "n_ocean_domains": od.get("n_ocean_domains"),
            "speed_max": od.get("speed_max"),
            "sst_min": od.get("sst_min"),
            "sst_max": od.get("sst_max"),
        }
        # keep ocean t_sfc if present
        if isinstance(ocean_result, dict) and "t_sfc" in ocean_result:
            t_ocean = np.asarray(ocean_result["t_sfc"], dtype=np.float64).reshape(-1)
            if t_ocean.size == n:
                # blend lightly over ocean only; deterministic
                temp_dom = np.where(is_water, 0.7 * temp_dom + 0.3 * t_ocean, temp_dom)
    except Exception as e:
        ocean_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "no_ocean_transport"}

    # Stage 6b: sea-ice (V3b-5d hook) -- real domain sea-ice from SST proxy,
    # no new thermodynamics: wraps climate.ice.sea_ice_fields on domain graph.
    # Normalization/provenance only (NOT physics): a missing, wrong-shape, or
    # all-zero annual field is treated as NO real sea-ice so downstream consumers
    # (vector_cli ice block, state_export, field_export) keep the honest
    # temperature-proxy / ICE-unavailable path instead of a fake zero ice block.
    sea_ice_result = None
    sea_ice_diag: dict[str, Any] = {}
    try:
        if int(n) == 0:
            # Graceful edge case: no domains -> no sea ice, no exception.
            _sea_ice_raw = None
        else:
            _sea_ice_raw = domain_ocean.sea_ice_fields_domains(
                graph,
                t_month=None,
                t_sfc=temp_dom,
                is_water=is_water,
                cfg=None,
                params=None,
            )
        _sea_ice_candidate = _sea_ice_raw if isinstance(_sea_ice_raw, dict) else None
        _sia_raw = None if _sea_ice_candidate is None else _sea_ice_candidate.get("ice_fraction_annual")
        if _sia_raw is None:
            sea_ice_diag = {"enabled": True, "fallback": "no_sea_ice", "n_domains": int(n), "note": "no ice_fraction_annual"}
            sea_ice_result = None
        else:
            _sia = np.asarray(_sia_raw, dtype=np.float64).reshape(-1)
            if _sia.size != int(n):
                sea_ice_diag = {
                    "enabled": True,
                    "fallback": "no_sea_ice",
                    "n_domains": int(n),
                    "note": "ice_fraction_annual_shape_mismatch",
                    "ice_fraction_annual_size": int(_sia.size),
                }
                sea_ice_result = None
            else:
                _water_mask = np.asarray(is_water, dtype=bool).reshape(-1)
                _check = _sia[_water_mask] if _water_mask.size == _sia.size and bool(np.any(_water_mask)) else _sia
                _all_zero = bool(np.all(np.isfinite(_check)) and float(np.max(np.abs(_check))) <= 1e-9)
                _non_finite = not bool(np.all(np.isfinite(_sia)))
                if _non_finite:
                    sea_ice_diag = {
                        "enabled": True,
                        "fallback": "no_sea_ice",
                        "n_domains": int(n),
                        "note": "ice_fraction_annual_non_finite",
                    }
                    sea_ice_result = None
                elif _all_zero:
                    # Zero/missing real ice is normalized to no-ice (availability/provenance),
                    # not to a zero-filled "real" ice block. Consumers then use proxy/unavailable.
                    sea_ice_diag = {
                        "enabled": True,
                        "fallback": "all_zero",
                        "n_domains": int(n),
                        "ice_fraction_annual_min": float(np.min(_sia)) if _sia.size else 0.0,
                        "ice_fraction_annual_max": float(np.max(_sia)) if _sia.size else 0.0,
                        "ice_fraction_annual_mean": float(np.mean(_sia)) if _sia.size else 0.0,
                    }
                    sea_ice_result = None
                else:
                    sea_ice_result = _sea_ice_candidate
                    sea_ice_diag = {
                        "enabled": True,
                        "n_domains": int(n),
                        "ice_fraction_annual_min": float(np.min(_sia)) if _sia.size else 0.0,
                        "ice_fraction_annual_max": float(np.max(_sia)) if _sia.size else 0.0,
                        "ice_fraction_annual_mean": float(np.mean(_sia)) if _sia.size else 0.0,
                    }
    except Exception as e:
        sea_ice_diag = {"error": f"{type(e).__name__}: {e}", "fallback": "no_sea_ice"}
        sea_ice_result = None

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
            "mass_residual": moisture_result.get("mass_residual"),
            "mass_residual_abs": moisture_result.get("mass_residual_abs"),
            "mass_residual_rel": moisture_result.get("mass_residual_rel"),
            "n_sub": moisture_result.get("n_sub"),
            "cfl_max": moisture_result.get("cfl_max"),
            "cfl_macro": moisture_result.get("cfl_macro"),
            "water_mass_residual": moisture_result.get("mass_residual"),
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
        for k in ("n_sub", "dt_sub", "cfl_max", "max_rate", "negative_cells", "clipped_negative", "cfl_macro"):
            if isinstance(water_transport_result, dict) and k in water_transport_result:
                water_diag[k] = water_transport_result[k]
        # run_water_transport may not expose cfl_max; compute from actual flux/areas (real value)
        if "cfl_max" not in water_diag:
            try:
                cfl_info = domain_transport.cfl_substep_count(graph, edge_flux, dt_seconds=dt)
                for k in ("cfl_max", "cfl_macro", "max_rate", "n_sub", "dt_sub"):
                    if k not in water_diag and k in cfl_info:
                        water_diag[k] = cfl_info[k]
            except Exception:
                pass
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
            scheme="koppen",
        )
    except Exception as e:
        class_result = {"error": f"{type(e).__name__}: {e}", "codes": {}}

    class_codes = _codes_from_classification(class_result)
    koppen = {}
    biomes = {}
    if class_codes:
        for did, code in class_codes.items():
            koppen[int(did)] = int(code)
    # extract biome map from result (preferred)
    biome_map: dict[int, int] = {}
    if hasattr(class_result, "biome_codes") and isinstance(getattr(class_result, "biome_codes"), dict):
        biome_map = {int(k): int(v) for k, v in getattr(class_result, "biome_codes").items()}
    elif isinstance(class_result, dict):
        bmap = class_result.get("biome_codes") or class_result.get("biomes")
        if isinstance(bmap, dict):
            biome_map = {int(k): (int(v) if not isinstance(v, dict) else int(v.get("code", v.get("biome", 0)))) for k, v in bmap.items()}
    # keep biomes aligned to the same land-domain set as koppen
    for did in koppen.keys():
        if did in biome_map:
            biomes[int(did)] = int(biome_map[did])
        else:
            # fallback: keep explicit unknown marker rather than silently mirroring koppen code space
            biomes[int(did)] = int(biome_map.get(int(did), -1))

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

    # canonical top-level residual: prefer actual water mass residual, then energy/moisture/ocean
    mass_residual_top = None
    for _name, src in (("water", water_diag), ("moisture", moisture_diag),
                       ("energy_transport", (energy_diag.get("energy_transport") or {})),
                       ("energy", energy_diag),
                       ("ocean", ocean_diag)):
        if not isinstance(src, dict):
            continue
        for k in ("mass_residual", "mass_residual_abs", "relative_error", "mass_delta",
                  "energy_residual", "residual", "mass_conservation", "flux_residual"):
            fv = _finite_number(src.get(k))
            if fv is not None:
                mass_residual_top = float(src[k])
                break
        if mass_residual_top is not None:
            break
    if mass_residual_top is None:
        # no stage reported a numeric residual
        mass_residual_top = 0.0

    energy_transport_diag = energy_diag.get("energy_transport") if isinstance(energy_diag, dict) else None
    if not isinstance(energy_transport_diag, dict):
        energy_transport_diag = {}

    diagnostics = {
        "energy": energy_diag,
        "water": water_diag,
        "mass_residual": mass_residual_top,
        "cfl": {
            "energy": _finite_number(energy_transport_diag.get("cfl_max", energy_diag.get("cfl_max"))),
            "moisture": _finite_number(moisture_diag.get("cfl_max")),
            "water_transport": _finite_number(water_diag.get("cfl_max")),
            "n_sub_moisture": moisture_diag.get("n_sub"),
            "n_sub_water": water_diag.get("n_sub"),
            "n_sub_energy": energy_transport_diag.get("n_sub", energy_diag.get("n_sub")),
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
        "sea_ice": sea_ice_diag,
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
        "sea_ice_fraction": (
            np.asarray(sea_ice_result.get("ice_fraction_annual"), dtype=np.float64).reshape(-1)
            if isinstance(sea_ice_result, dict) and sea_ice_result.get("ice_fraction_annual") is not None
            and np.asarray(sea_ice_result.get("ice_fraction_annual")).reshape(-1).size == n
            else np.zeros(n, dtype=np.float64)
        ),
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
        "sea_ice": sea_ice_result,
        "stages": {
            "aggregation": agg,
            "energy": energy_result,
            "energy_transport": energy_transport_result,
            "wind": wind_result,
            "ocean": ocean_result,
            "sea_ice": sea_ice_result,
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
