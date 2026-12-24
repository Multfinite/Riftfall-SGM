"""CLI adapter for vector climate pipeline (VEC-V4b-3b).

Additive wrapper: imports public run_pipeline_vector from vector_pipeline and
projects domain-native result to grid-shaped climate dict expected by legacy
CLI artifact/state/budget writers. No physics changes; NOT-COMPARABLE projection.
"""
from __future__ import annotations

from typing import Any

import numpy as np

from .vector_pipeline import run_pipeline_vector


def _nearest_domain_index(graph, lat2, lon2):
    dlat = np.radians(lat2.reshape(-1, 1)) - np.radians(np.asarray([d.centroid_lat for d in graph.domains])[None, :])
    dlon = np.radians(lon2.reshape(-1, 1)) - np.radians(np.asarray([d.centroid_lon for d in graph.domains])[None, :])
    dlon = (dlon + np.pi) % (2 * np.pi) - np.pi
    coslat = np.cos(np.radians(lat2.reshape(-1, 1)))
    dist2 = dlat * dlat + (coslat * dlon) * (coslat * dlon)
    return np.argmin(dist2, axis=1).astype(np.int64)


def vector_result_to_cli_climate(vector_result, *, field, params, seed=0, rng_algorithm="pcg32"):
    """Adapt run_pipeline_vector() result to CLI climate dict shape (additive)."""
    from ..climate import weather as _weather

    graph = vector_result["graph"]
    grid = getattr(params, "grid", None) or (int(vector_result["config"]["width"]), int(vector_result["config"]["height"]))
    nx, ny = int(grid[0]), int(grid[1])
    lat = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    lon2, lat2 = np.meshgrid(lon, lat)
    idx = _nearest_domain_index(graph, lat2, lon2)
    shape = (ny, nx)

    def proj(arr, fill=0.0):
        a = np.asarray(arr, dtype=np.float64).reshape(-1)
        if a.size != graph.n_domains:
            a = np.resize(a, (graph.n_domains,))
        return a[idx].reshape(shape)

    fields = vector_result.get("fields", {})
    temp = proj(fields.get("temperature", np.zeros(graph.n_domains)))
    precip = np.maximum(proj(fields.get("precip", np.zeros(graph.n_domains))), 0.0)
    u = proj(fields.get("u_wind", np.zeros(graph.n_domains)))
    v = proj(fields.get("v_wind", np.zeros(graph.n_domains)))
    uo = proj(fields.get("ocean_u", np.zeros(graph.n_domains)))
    vo = proj(fields.get("ocean_v", np.zeros(graph.n_domains)))
    is_water = proj(fields.get("is_water", np.zeros(graph.n_domains))).astype(bool)
    height_m = proj(fields.get("height_m", np.zeros(graph.n_domains)))
    koppen = np.asarray([vector_result.get("koppen", {}).get(int(d.id), 0) for d in graph.domains], dtype=np.int32)[idx].reshape(shape)
    biome = np.asarray([vector_result.get("biomes", {}).get(int(d.id), 0) for d in graph.domains], dtype=np.int32)[idx].reshape(shape)

    t_month = np.repeat(temp[np.newaxis, :, :], 12, axis=0)
    p_month = np.repeat(precip[np.newaxis, :, :], 12, axis=0)
    u_month = np.repeat(u[np.newaxis, :, :], 12, axis=0)
    v_month = np.repeat(v[np.newaxis, :, :], 12, axis=0)

    # build_weather_model requires moisture_out keys: precip_mm_year, cloudiness, w
    # (see planetgen.climate.weather.build_weather_model). precip is annual mm/year
    # projected from vector_result fields; cloudiness/w are adapter-level approximations.
    moisture_out = {
        "precip_mm_year": precip,
        "cloudiness": np.zeros(shape, dtype=np.float64),
        "w": np.maximum(precip / 50.0, 0.0).astype(np.float64),
    }
    model = _weather.build_weather_model(
        lat, is_water,
        {"t_sfc": temp, "t_month": t_month, "f_c": np.zeros(shape, dtype=np.float64)},
        moisture_out,
        seed,
        wind_month=(u_month, v_month),
        period_seconds=float(getattr(params, "rotation_period_seconds", 86400.0)),
        pressure_pa=float(getattr(params, "p0_hpa", 1013.25)) * 100.0,
        radius=graph.radius_m,
        gravity=float(getattr(params, "gravity_m_s2", 9.81)),
        rng_algorithm=rng_algorithm,
    )

    diagnostics = dict(vector_result.get("diagnostics", {}))
    diagnostics["engine"] = "vector"
    diagnostics["projection"] = "nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)"
    diagnostics["vector"] = {
        "meta": vector_result.get("meta"),
        "provenance": vector_result.get("provenance"),
        "config": vector_result.get("config"),
    }

    # sea-ice block: project domain-level sea-ice fields (V3b-5d hook) onto grid.
    sea_ice_src = vector_result.get("sea_ice")
    if not isinstance(sea_ice_src, dict):
        _stages = vector_result.get("stages")
        if isinstance(_stages, dict):
            sea_ice_src = _stages.get("sea_ice")
    ice_block = None
    if isinstance(sea_ice_src, dict) and sea_ice_src.get("ice_fraction_annual") is not None:
        n_dom = graph.n_domains

        def _proj1(arr):
            # Strict projection: wrong-length arrays are not silently resized/truncated.
            a = np.asarray(arr, dtype=np.float64).reshape(-1)
            if a.size != int(n_dom):
                return None
            return a[idx].reshape(shape)

        def _proj12(arr):
            a = np.asarray(arr, dtype=np.float64)
            # Monthly convention is (12, n_dom); accept (n_dom, 12) for robustness but
            # only when unambiguous, and never silently resize/drop by truncation.
            if a.ndim != 2:
                return None
            if a.shape == (12, int(n_dom)):
                src = a
            elif a.shape == (int(n_dom), 12) and int(n_dom) != 12:
                src = a.T
            else:
                return None
            return np.stack([src[m][idx].reshape(shape) for m in range(src.shape[0])], axis=0)

        annual = _proj1(sea_ice_src.get("ice_fraction_annual"))
        # Missing/invalid annual means no real ice block (do not fabricate/keep partial block).
        if annual is not None:
            ib: dict[str, Any] = {"ice_fraction_annual": annual}
            for key_src, key_dst in (
                ("ice_fraction", "ice_fraction"),
                ("ice_thickness_m", "ice_thickness_m"),
                ("fast_ice_mask", "fast_ice_mask"),
                ("ice_bridge_mask", "ice_bridge_mask"),
                ("flow_mask_month", "flow_mask_month"),
            ):
                if key_src in sea_ice_src and sea_ice_src.get(key_src) is not None:
                    p = _proj12(sea_ice_src.get(key_src))
                    # Invalid monthly shape is skipped (component only), annual remains authoritative.
                    if p is not None:
                        ib[key_dst] = p
            for key_src, key_dst in (
                ("ice_thickness_annual", "ice_thickness_annual"),
                ("ice_bridge_mask_annual", "ice_bridge_mask_annual"),
                ("flow_mask_annual", "flow_mask_annual"),
            ):
                if key_src in sea_ice_src and sea_ice_src.get(key_src) is not None:
                    p1 = _proj1(sea_ice_src.get(key_src))
                    if p1 is not None:
                        ib[key_dst] = p1
            ice_block = ib

    climate = {
        "version": 1,
        "mesh_mode": "vector",
        "climate_engine": "vector",
        "nx": nx,
        "ny": ny,
        "lat": lat,
        "lon": lon,
        "height_m": height_m,
        "is_water": is_water,
        "insolation": {"annual": np.zeros(shape), "monthly": np.zeros((12, ny, nx))},
        "temperature_c": temp,
        "orbit": {},
        "ice": ice_block,
        "surface": {"t_sfc": temp, "t_month": t_month, "a_season": np.zeros(shape), "f_c": np.zeros(shape)},
        "wind": {"u": u, "v": v, "u_month": u_month, "v_month": v_month},
        "wind_month": (u_month, v_month),
        "moisture": {"precip_mm_year": precip, "evap_mm_year": precip, "cloudiness": np.zeros(shape), "w": np.maximum(precip / 50.0, 0.0)},
        "ocean": {"u": uo, "v": vo, "t_ocean": temp, "t_anomaly": np.zeros(shape), "salinity_ppt": np.full(shape, 35.0), "current_kind": np.zeros(shape, dtype=np.uint8)},
        "classify": {"koppen": koppen, "biome_id": biome, "aridity": np.zeros(shape, dtype=np.uint8), "p_th": np.zeros(shape), "mat": temp, "t_max": temp, "t_min": temp, "p_ann": precip},
        "precip_month": p_month,
        "weather_model": model,
        "diagnostics": diagnostics,
        "config": {
            "s0Wm2": 1361.0, "s0Scale": 1.0, "s0Source": "vector-cli-adapter",
            "starLuminosityLSun": 1.0, "starDistanceAU": 1.0,
            "tiltDeg": float(getattr(params, "rotation_axis_tilt_deg", 23.5)),
            "periodSeconds": float(getattr(params, "rotation_period_seconds", 86400.0)),
            "eccentricity": float(getattr(params, "orbit_eccentricity", 0.0)),
            "greenhouseForcingWm2": 0.0,
            "pressurePa": float(getattr(params, "p0_hpa", 1013.25)) * 100.0,
            "gravityMs2": float(getattr(params, "gravity_m_s2", 9.81)),
            "salinityPpt": 35.0, "landAlbedo": 0.2, "oceanAlbedo": 0.06, "iceAlbedo": 0.6,
            "cloudinessDefault": 0.5, "moisturePrepassMode": "vector-adapter",
            "computeBackend": "cpu", "transportDWm2K": 0.0, "transportBWm2K": 4.0,
            "radiusKm": float(getattr(params, "planet_radius_km", graph.radius_m / 1000.0)),
            "tidalLock": bool(getattr(params, "rotation_tidal_lock", False)),
            "retrograde": bool(getattr(params, "rotation_retrograde", False)),
        },
        "climate": {"orbit": {}, "ice": ice_block},
        "vector": vector_result,
    }
    return climate


def run_pipeline_vector_cli(*, seed, field, params, rng_algorithm="pcg32", sea_level=0.0,
                            steps=None, steps_moisture=None, steps_energy=None, steps_ocean=None,
                            dt_seconds=None, export=True, min_area_m2=0.0):
    """CLI adapter: run vector pipeline and return grid-projected climate dict."""
    vector_result = run_pipeline_vector(
        seed=int(seed), params=params, field=field, sea_level=sea_level,
        steps=steps, steps_moisture=steps_moisture, steps_energy=steps_energy,
        steps_ocean=steps_ocean, dt_seconds=dt_seconds, export=export,
        min_area_m2=min_area_m2)
    return vector_result_to_cli_climate(vector_result, field=field, params=params, seed=seed, rng_algorithm=rng_algorithm)
