from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import math

SCHEMA = "planet.field/1"

# Only the three 2D-grid classes are globe slices. [А] Q1/Q4: `event`/`history`
# are append-only record tables, not fields; they must be ignored here even
# when present in planet.state/1, so export/stitch never trips over them.
GRID_LAYERS = ("static", "initial", "diagnostic")


def _is_num(x: Any) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool) and math.isfinite(float(x))


def _normalize_grid(data: Any) -> list[list[float]] | None:
    if not isinstance(data, list) or not data or not isinstance(data[0], list):
        return None
    # ensure rectangular numeric grid
    ny = len(data)
    nx = len(data[0])
    out: list[list[float]] = []
    for row in data:
        if not isinstance(row, list) or len(row) != nx:
            return None
        orow: list[float] = []
        for v in row:
            if not _is_num(v):
                return None
            orow.append(float(v))
        out.append(orow)
    return out


def _field_id(layer: str, name: str) -> str:
    # Stable, globe/visualizer-friendly IDs.
    aliases = {
        ("static", "ocean_mask"): "water.mask",
        ("static", "land_mask"): "land.mask",
        ("initial", "atmosphere.surface_temp_c"): "temperature.surface_c",
        ("initial", "atmosphere.cloud_fraction"): "cloudiness.total",
        ("initial", "atmosphere.precipitable_water_mm"): "moisture.precipitable_water_mm",
        ("initial", "atmosphere.wind_u_ms"): "wind.u",
        ("initial", "atmosphere.wind_v_ms"): "wind.v",
        ("initial", "ocean.sst_c"): "ocean.sst_c",
        ("initial", "ocean.salinity_psu"): "ocean.salinity_psu",
        ("initial", "cryosphere.sea_ice_fraction"): "cryosphere.sea_ice_fraction",
        ("initial", "cryosphere.snow_swe_m"): "cryosphere.snow_swe_m",
        ("diagnostic", "cryosphere.snow_melt_mm_day"): "cryosphere.snow_melt_mm_day",
        ("initial", "hydrology.soil_moisture_m"): "hydrology.soil_moisture_m",
        ("diagnostic", "surface.albedo"): "albedo.surface",
        ("diagnostic", "terrain.class"): "terrain.class",
        ("diagnostic", "terrain.slope"): "terrain.slope",
        ("diagnostic", "terrain.roughness"): "terrain.roughness",
        ("diagnostic", "atmosphere.precipitation_rate_mm_day"): "precipitation.rate_mm_day",
        ("diagnostic", "atmosphere.precipitation_rain_mm_day"): "precipitation.rain_mm_day",
        ("diagnostic", "atmosphere.precipitation_snow_mm_day"): "precipitation.snow_mm_day",
        ("diagnostic", "atmosphere.orographic_uplift"): "atmosphere.orographic_uplift",
        ("diagnostic", "hydrology.runoff_mm_day"): "hydrology.runoff_mm_day",
        ("diagnostic", "hydrology.infiltration_mm_day"): "hydrology.infiltration_mm_day",
        ("diagnostic", "hydrology.freshwater_flux_proxy"): "hydrology.freshwater_flux_proxy",
        ("diagnostic", "hydrosphere.flow_direction_d4"): "water.flow_direction_d4",
        ("diagnostic", "hydrosphere.river_discharge_m3s_grid"): "water.river_discharge_m3s_grid",
        ("diagnostic", "hydrosphere.drainage_flow_accum_m3_day_grid"): "water.drainage_flow_accum_m3_day",
        ("diagnostic", "hydrosphere.river_discharge_m3s"): "water.river_discharge_m3s",
        ("diagnostic", "hydrosphere.drainage_flow_accum"): "water.drainage_flow_accum",
        ("diagnostic", "resources.resource_potential_grid"): "geo.resource_potential",
        ("diagnostic", "lithosphere.seismic_potential"): "lithosphere.seismic_potential",
        ("diagnostic", "climate.koppen"): "classify.koppen",
        ("diagnostic", "climate.biome_id"): "biome.id",
    }
    return aliases.get((layer, name), f"state.{layer}.{name}")


def _units(name: str, obj: dict[str, Any]) -> str:
    u = obj.get("units")
    if isinstance(u, str) and u:
        return u
    return ""


def export_state_fields(state: dict[str, Any], out_dir: str | Path, *, t: int, dt_seconds: int,
                        selected: set[str] | None = None, changed_only: bool = False,
                        previous: dict[tuple[str, str], list[list[float]]] | None = None,
                        prefix: str = "") -> dict[str, Any]:
    """Export 2D grid fields from planet.state/1 as planet.field/1 JSON slices.

    Returns manifest with exported/changed field ids and the current grid cache.
    """
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    layers = state.get("layers", {})
    grid = state.get("grid", {})
    nx = int(grid.get("nx") or 0)
    ny = int(grid.get("ny") or 0)
    manifest: dict[str, Any] = {
        "schema": "planet.sim-field-export/1",
        "t": t,
        "dtSeconds": dt_seconds,
        "fields": [],
    }
    cache: dict[tuple[str, str], list[list[float]]] = {}
    for layer_name in GRID_LAYERS:
        layer = layers.get(layer_name, {})
        if not isinstance(layer, dict):
            continue
        for name, obj in layer.items():
            if not isinstance(obj, dict):
                continue
            data = _normalize_grid(obj.get("data"))
            if data is None:
                continue
            if ny and nx and (len(data) != ny or len(data[0]) != nx):
                # skip node grids / mismatched grids for globe slice export
                continue
            fid = _field_id(layer_name, name)
            if selected is not None and fid not in selected and name not in selected and f"{layer_name}.{name}" not in selected:
                continue
            key = (layer_name, name)
            cache[key] = data
            changed = True
            if previous is not None and key in previous:
                changed = previous[key] != data
            if changed_only and not changed:
                continue
            doc = {
                "schema": SCHEMA,
                "fieldId": fid,
                "sourcePath": f"layers.{layer_name}.{name}",
                "kind": str(obj.get("kind") or "scalar"),
                "grid": {
                    "nx": len(data[0]),
                    "ny": len(data),
                    "spacingDeg": (360.0 / len(data[0])) if data and data[0] else None,
                    "originLon": grid.get("originLon", -180.0),
                    "originLat": grid.get("originLat", 90.0),
                    "coverage": "sphere",
                },
                "units": _units(name, obj),
                "dtype": "float32",
                "precision": "json",
                "t": t,
                "dtSeconds": dt_seconds,
                "provenance": {
                    "source": "worldsim",
                    "stateSchema": state.get("schema"),
                    "layer": layer_name,
                    "name": name,
                    "seed": (state.get("meta") or {}).get("seed"),
                    "epoch": (state.get("meta") or {}).get("epoch"),
                },
                # planet.field/1-compatible scalar payload
                "data": {"v": data},
            }
            fname = f"{prefix}{fid}.json".replace("/", "_")
            (out_dir / fname).write_text(json.dumps(doc, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
            manifest["fields"].append({"fieldId": fid, "sourcePath": doc["sourcePath"], "file": fname, "changed": changed})
    (out_dir / "export-manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    manifest["_cache"] = cache
    return manifest
