"""Vector-native artifact writers for climate maps (V4c-b2a, additive).

Writes maps/overlays/layers from DomainGraph + vector pipeline result without
projecting domains onto a regular grid and without calling legacy
climate/artifacts.py or climate/currents_lines.py.

Legacy writers remain on disk for reference/compatibility; this module is the
vector-path writer.
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np

from .. import geojson as _geojson
# V4c-b2c1: migrated shared symbols from retired climate.artifacts / climate.currents_lines.
# Wind file constants originally lived in climate/artifacts (re-export of temperature/wind MVP).
from .. import wind as _mvp_wind

WIND_SCHEMA = _mvp_wind.SCHEMA
WIND_FIELD_FILE = _mvp_wind.FIELD_FILE      # wind-field.json
WIND_ARROWS_FILE = _mvp_wind.ARROWS_FILE    # wind-arrows.geojson
WIND_STAGE = "WIND"

# Currents contract (migrated from climate/currents_lines.py).
CURRENTS_FILE = "currents-lines.geojson"
CURRENTS_LAYER_ID = "currents.lines"
CURRENTS_STAGE = "OCEAN"
CURRENTS_ORDER = 380

KIND_NONE = 0
KIND_WARM = 1
KIND_COLD = 2
KIND_NEUTRAL = 3

KIND_NAME = {KIND_WARM: "warm", KIND_COLD: "cold", KIND_NEUTRAL: "neutral"}
KIND_COLOR = {KIND_WARM: "#d62728", KIND_COLD: "#1f4fd8",
              KIND_NEUTRAL: "#111111"}
KIND_LABEL = {KIND_WARM: "Тёплое течение",
              KIND_COLD: "Холодное течение",
              KIND_NEUTRAL: "Нейтральное/смешанное течение"}

SPEED_NONE_MS = 0.02

STEP_DEG = 0.75
MAX_STEPS_PER_DIR = 60
SEED_STEP_DEG = 25.0
SEED_LON_STEP = SEED_STEP_DEG
SEED_LAT_STEP = SEED_STEP_DEG
SEED_LAT_MAX = 75.0
LAT_LIMIT_DEG = 85.0
MIN_LINE_LENGTH_DEG = 0.75

_COORD_DIGITS = 3


def _round_coord(value: float | int) -> float:
    """Round a coordinate to the currents overlay precision."""
    return round(float(value), _COORD_DIGITS) + 0.0


def validate_seed_step_deg(value: object) -> float:
    """Validate and normalize currents seed-step spacing in degrees."""
    try:
        step = float(value)
    except (TypeError, ValueError) as err:
        raise ValueError(
            "currents_seed_step: ожидается число (градусы), "
            f"получено {value!r}") from err
    if not math.isfinite(step) or step <= 0.0:
        raise ValueError(
            "currents_seed_step: шаг сетки затравок должен быть конечным "
            f"числом > 0, получено {value!r}")
    return step


def _kind_counts(features: list[dict]) -> dict[str, int]:
    """Count currents line features by kind name."""
    counts = {name: 0 for name in ("warm", "cold", "neutral")}
    for feature in features:
        name = (feature.get("properties") or {}).get("kind")
        if name in counts:
            counts[name] += 1
    return counts


def currents_layer_entry(collection: dict, *, file: str = CURRENTS_FILE, digest: str | None = None) -> dict:
    """Build the overlays.json layer entry for vector currents lines."""
    features = collection.get("features") or []
    counts = _kind_counts(features)
    present_codes = [code for code in (KIND_WARM, KIND_COLD, KIND_NEUTRAL)
                     if counts[KIND_NAME[code]] > 0]
    legend_codes = present_codes if present_codes else [KIND_WARM, KIND_COLD, KIND_NEUTRAL]
    legend_items = [{"label": KIND_LABEL[code], "color": KIND_COLOR[code]}
                    for code in legend_codes]
    if digest is None:
        digest = "sha256:"
    return {
        "id": CURRENTS_LAYER_ID,
        "label": "Течения (тёплое/холодное/нейтральное)",
        "group": "climate",
        "order": CURRENTS_ORDER,
        "file": file,
        "style": {"type": "line", "colorProperty": "color",
                  "width": 1.6, "opacity": 0.9},
        "properties": {"color": "color", "level": "level", "kind": "kind"},
        "button": {"kind": "toggle", "default": False},
        "legend": {"kind": "categories", "items": legend_items},
        "producer": {"stage": CURRENTS_STAGE,
                     "inputsDigest": digest,
                     "epoch": 0},
    }

from ..overlays import _sha256_file, build_manifest, validate_manifest, write_graticule_files
from ..vector_regions import vector_export as _vexport


VECTOR_WRITERS_VERSION = "v4c-b2a-vector-writers/1"


def _as_mapping(value):
    return value if isinstance(value, dict) else {}


def _domain_values(graph, source, *, default=0.0, dtype=float):
    """Coerce per-domain values from mapping/list/ndarray to dense array."""
    domains = list(graph.domains)
    n = len(domains)
    if source is None:
        return np.full(n, default, dtype=dtype)
    if isinstance(source, dict):
        out = np.full(n, default, dtype=dtype)
        for i, d in enumerate(domains):
            v = source.get(d.id, source.get(str(d.id), None))
            if v is None:
                continue
            try:
                out[i] = dtype(v)
            except Exception:
                out[i] = default
        return out
    arr = np.asarray(source)
    if arr.ndim == 0:
        return np.full(n, arr.item(), dtype=dtype)
    arr = arr.reshape(-1)
    if arr.size == n:
        return arr.astype(dtype)
    if arr.size == 1:
        return np.full(n, arr.item(), dtype=dtype)
    raise ValueError(f"per-domain array size {arr.size} != n_domains {n}")


def _write_json(path: Path, payload: dict) -> int:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n"
    path.write_text(text, encoding="utf-8", newline="\n")
    return len(text.encode("utf-8"))


def _temp_color(t_c: float) -> str:
    # Compact deterministic ramp (blue->cyan->green->yellow->red), no grid needed.
    stops = [
        (-40.0, (40, 70, 180)),
        (-10.0, (80, 170, 220)),
        (0.0, (120, 210, 210)),
        (10.0, (120, 200, 120)),
        (20.0, (230, 220, 90)),
        (30.0, (240, 150, 60)),
        (40.0, (210, 60, 50)),
    ]
    if t_c <= stops[0][0]:
        r, g, b = stops[0][1]
        return f"#{r:02x}{g:02x}{b:02x}"
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        if t_c <= t1:
            k = 0.0 if t1 == t0 else (t_c - t0) / (t1 - t0)
            rgb = [int(round(c0[i] + (c1[i] - c0[i]) * k)) for i in range(3)]
            return f"#{rgb[0]:02x}{rgb[1]:02x}{rgb[2]:02x}"
    r, g, b = stops[-1][1]
    return f"#{r:02x}{g:02x}{b:02x}"


def export_vector_temperature_polygons(graph, temp_c, *, is_water=None):
    """Dissolved vector temperature isobands from per-domain values."""
    t = _domain_values(graph, temp_c, default=np.nan, dtype=float)
    water = _domain_values(graph, is_water, default=0.0, dtype=float) >= 0.5
    finite = np.isfinite(t) & (~water)
    if not np.any(finite):
        return {"type": "FeatureCollection", "features": []}, []
    vals = t[finite]
    lo = float(np.floor(np.nanmin(vals) / 5.0) * 5.0)
    hi = float(np.ceil(np.nanmax(vals) / 5.0) * 5.0)
    if hi <= lo:
        hi = lo + 5.0
    levels = list(np.arange(lo, hi + 0.001, 5.0))
    # Use precip-style banding path by feeding synthetic precip = t shifted.
    shifted = np.where(finite, (t - lo) * 20.0, 0.0)  # 20 mm per 1C => 100 per 5C band
    fc = _vexport.export_climate_polygons(graph, precip=shifted, is_water=water)
    # Re-label/color as temperature bands.
    features = []
    legend = []
    for feat in fc.get("features", []):
        props = dict(feat.get("properties") or {})
        band = int(props.get("band", 0))
        low = lo + band * 5.0
        high = low + 5.0
        color = _temp_color((low + high) / 2.0)
        props.update({
            "level": round(low, 1),
            "high": round(high, 1),
            "tempC": round((low + high) / 2.0, 2),
            "unit": "°C",
            "label": f"{low:g}..{high:g} °C",
            "color": color,
        })
        features.append({"type": "Feature", "geometry": feat.get("geometry"), "properties": props})
        legend.append({"label": props["label"], "color": color})
    # de-dup legend preserving order
    seen = set()
    uniq = []
    for item in legend:
        k = (item["label"], item["color"])
        if k in seen:
            continue
        seen.add(k)
        uniq.append(item)
    return {"type": "FeatureCollection", "features": features}, uniq


def write_vector_climate_polygons(maps: Path, graph, vector_result: dict) -> tuple[list[dict], list[dict]]:
    """Write vector-native climate polygon layers; return (layers, report_blocks)."""
    maps = Path(maps)
    fields = _as_mapping(vector_result.get("fields"))
    graph_obj = graph
    temp = fields.get("temperature")
    precip = fields.get("precip")
    is_water = fields.get("is_water")
    layers = []
    blocks = []

    # Temperature
    (maps / "climate").mkdir(parents=True, exist_ok=True)
    temp_fc, temp_legend = export_vector_temperature_polygons(graph_obj, temp, is_water=is_water)
    temp_name = "climate/temperature-annual.geojson"
    temp_path = maps / temp_name
    temp_bytes = _geojson.write_collection(temp_path, temp_fc)
    temp_digest = _sha256_file(temp_path)
    layers.append({
        "id": "temperature.annual",
        "label": "Temperature, annual",
        "group": "climate",
        "order": 310,
        "file": temp_name,
        "style": {"type": "fill", "colorProperty": "color", "sortBy": "level", "opacity": 0.45, "outlineColor": "#0d141c"},
        "properties": {"color": "color", "level": "level", "value": "tempC", "unit": "unit", "label": "label"},
        "button": {"kind": "toggle", "default": True},
        "legend": {"kind": "bands", "unit": "°C", "items": temp_legend},
        "producer": {"stage": "CLIMATE", "inputsDigest": temp_digest, "epoch": 0},
    })
    blocks.append({"variable": "temperature", "file": "maps/" + temp_name, "features": len(temp_fc.get("features", [])), "bytes": temp_bytes, "engine": "vector"})

    # Precipitation
    precip_fc = _vexport.export_climate_polygons(graph_obj, precip=precip, is_water=is_water)
    precip_name = "climate/precipitation-annual.geojson"
    precip_path = maps / precip_name
    precip_bytes = _geojson.write_collection(precip_path, precip_fc)
    precip_legend = []
    for feat in precip_fc.get("features", []):
        p = feat.get("properties") or {}
        precip_legend.append({"label": p.get("label"), "color": p.get("color")})
    # uniq
    seen = set(); uniq = []
    for item in precip_legend:
        k = (item.get("label"), item.get("color"))
        if k in seen: continue
        seen.add(k); uniq.append(item)
    layers.append({
        "id": "precipitation.annual",
        "label": "Precipitation, annual",
        "group": "climate",
        "order": 320,
        "file": precip_name,
        "style": {"type": "fill", "colorProperty": "color", "sortBy": "level", "opacity": 0.45, "outlineColor": "#0d141c"},
        "properties": {"color": "color", "level": "level", "value": "level", "unit": "unit", "label": "label"},
        "button": {"kind": "toggle", "default": False},
        "legend": {"kind": "bands", "unit": "mm/year", "items": uniq},
        "producer": {"stage": "CLIMATE", "inputsDigest": _sha256_file(precip_path), "epoch": 0},
    })
    blocks.append({"variable": "precipitation", "file": "maps/" + precip_name, "features": len(precip_fc.get("features", [])), "bytes": precip_bytes, "engine": "vector"})
    return layers, blocks
def write_vector_wind(maps: Path, graph, vector_result: dict) -> tuple[dict | None, list[dict]]:
    """Write wind-field.json + wind-arrows.geojson from domain centroids/vectors."""
    maps = Path(maps)
    fields = _as_mapping(vector_result.get("fields"))
    u = _domain_values(graph, fields.get("u_wind"), default=np.nan, dtype=float)
    v = _domain_values(graph, fields.get("v_wind"), default=np.nan, dtype=float)
    valid = np.isfinite(u) & np.isfinite(v)
    if not np.any(valid):
        return None, []

    points = []
    speeds = []
    for i, d in enumerate(graph.domains):
        if not valid[i]:
            continue
        uu = float(u[i]); vv = float(v[i])
        sp = float(math.hypot(uu, vv))
        speeds.append(sp)
        points.append({
            "lon": round(float(d.centroid_lon), 3),
            "lat": round(float(d.centroid_lat), 3),
            "u": round(uu, 4),
            "v": round(vv, 4),
            "speed": round(sp, 4),
        })
    vmax = max(speeds) if speeds else 0.0

    data = {
        "schema": "planet.wind/1",
        "grid": {"type": "vector-domains", "count": len(points)},
        "units": {"lon": "deg", "lat": "deg", "u": "m/s", "v": "m/s", "speed": "m/s"},
        "source": {"model": "vector-pipeline", "stage": WIND_STAGE, "engine": "vector"},
        "points": points,
    }
    field_bytes = _write_json(maps / WIND_FIELD_FILE, data)

    features = []
    for p in points:
        lon = p["lon"]; lat = p["lat"]; uu = p["u"]; vv = p["v"]; speed = p["speed"]
        if speed <= 1e-9 or vmax <= 1e-9:
            bearing = 90.0
            length = 0.0
        else:
            bearing = (math.degrees(math.atan2(uu, vv)) % 360.0)
            length = 1.5 * (speed / vmax) * max(0.25, math.cos(math.radians(lat)))
        lon2 = ((lon + length * math.sin(math.radians(bearing)) + 180.0) % 360.0) - 180.0
        lat2 = max(-90.0, min(90.0, lat + length * math.cos(math.radians(bearing))))
        color = "#4aa3df" if speed < vmax * 0.5 else "#f28e2b"
        props = {"color": color, "field": "wind", "speed": speed, "level": speed, "bearing": round(bearing, 2), "sign": 1 if uu >= 0 else -1, "lon": lon, "lat": lat}
        features.append({"type": "Feature", "properties": {"kind": "wstem", **props}, "geometry": {"type": "LineString", "coordinates": [[lon, lat], [round(lon2, 4), round(lat2, 4)]]}})
        features.append({"type": "Feature", "properties": {"kind": "whead", **props}, "geometry": {"type": "Point", "coordinates": [round(lon2, 4), round(lat2, 4)]}})
    arrows_collection = {"type": "FeatureCollection", "features": features}
    arrows_bytes = _geojson.write_collection(maps / WIND_ARROWS_FILE, arrows_collection)
    digest = _sha256_file(maps / WIND_ARROWS_FILE)

    block = {
        "schema": "planet.wind/1",
        "file": "maps/" + WIND_FIELD_FILE,
        "points": len(points),
        "stepDeg": None,
        "units": dict(data["units"]),
        "source": dict(data["source"]),
        "maxSpeedMS": round(vmax, 3),
        "bytes": field_bytes,
        "arrows": {"file": "maps/" + WIND_ARROWS_FILE, "features": len(features), "pairs": len(features) // 2, "bytes": arrows_bytes},
        "engine": "vector",
    }
    layers = [
        {"id": "wind.stems", "label": "Wind (stems)", "group": "climate", "order": 340, "file": WIND_ARROWS_FILE,
         "style": {"type": "line", "colorProperty": "color", "width": 1.1, "opacity": 0.8},
         "properties": {"color": "color", "level": "level", "kind": "kind"}, "filter": {"kind": "wstem"},
         "button": {"kind": "toggle", "default": False},
         "legend": {"kind": "gradient", "field": "wind", "unit": "m/s"},
         "producer": {"stage": WIND_STAGE, "inputsDigest": digest, "epoch": 0}},
        {"id": "wind.heads", "label": "Wind (heads)", "group": "climate", "order": 341, "file": WIND_ARROWS_FILE,
         "style": {"type": "circle", "colorProperty": "color", "radius": 2.0, "opacity": 0.85},
         "properties": {"color": "color", "level": "level", "kind": "kind"}, "filter": {"kind": "whead"},
         "button": {"kind": "toggle", "default": False},
         "legend": {"kind": "gradient", "field": "wind", "unit": "m/s"},
         "producer": {"stage": WIND_STAGE, "inputsDigest": digest, "epoch": 0}},
    ]
    return block, layers


def _classify_current_kind_vector(u: float, v: float, lat: float, is_water: bool, speed: float) -> int:
    """Vector-native kinematic fallback classification (no temperature anomaly)."""
    if (not is_water) or speed < SPEED_NONE_MS:
        return 0
    # Deterministic heuristic from velocity/latitude (vector-native, no grid kind field).
    northward = v > 0.03
    southward = v < -0.03
    if lat >= 0:
        return KIND_WARM if northward else (KIND_COLD if southward else KIND_NEUTRAL)
    return KIND_WARM if southward else (KIND_COLD if northward else KIND_NEUTRAL)


def write_vector_currents_lines(maps: Path, graph, vector_result: dict, currents_seed_step: float | None = None) -> tuple[dict, dict]:
    """Write currents-lines.geojson as vector-domain line segments (no grid projection)."""
    maps = Path(maps)
    fields = _as_mapping(vector_result.get("fields"))
    u = _domain_values(graph, fields.get("ocean_u"), default=0.0, dtype=float)
    v = _domain_values(graph, fields.get("ocean_v"), default=0.0, dtype=float)
    water = _domain_values(graph, fields.get("is_water"), default=0.0, dtype=float) >= 0.5
    features = []
    for i, d in enumerate(graph.domains):
        if not water[i]:
            continue
        uu = float(u[i]); vv = float(v[i]); lat = float(d.centroid_lat); lon = float(d.centroid_lon)
        speed = float(math.hypot(uu, vv))
        kind_code = _classify_current_kind_vector(uu, vv, lat, True, speed)
        if kind_code not in KIND_NAME:
            continue
        # Small line in direction of flow; length scaled by speed, capped for readability.
        if speed < SPEED_NONE_MS:
            continue
        length = min(2.0, max(0.2, speed * 8.0))
        bearing = math.radians(math.degrees(math.atan2(uu, vv)) % 360.0)
        lon2 = ((lon + length * math.sin(bearing) + 180.0) % 360.0) - 180.0
        lat2 = max(-89.5, min(89.5, lat + length * math.cos(bearing)))
        coords = [[_round_coord(lon), _round_coord(lat)], [_round_coord(lon2), _round_coord(lat2)]]
        name = KIND_NAME[kind_code]
        features.append({
            "type": "Feature",
            "geometry": {"type": "LineString", "coordinates": coords},
            "properties": {
                "kind": name,
                "code": int(kind_code),
                "color": KIND_COLOR[kind_code],
                "level": int(kind_code),
                "speed_ms": round(speed, 3),
                "length_deg": round(length, 3),
                "domain_id": int(d.id),
            },
        })

    collection = {"type": "FeatureCollection", "features": features}
    target = maps / CURRENTS_FILE
    target.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(collection, ensure_ascii=False, separators=(",", ":")) + "\n"
    target.write_text(text, encoding="utf-8", newline="\n")
    counts = _kind_counts(features)
    block = {
        "file": "maps/" + CURRENTS_FILE,
        "features": len(features),
        "bytes": len(text.encode("utf-8")),
        "counts": counts,
        "annual": True,
        "overlay": CURRENTS_LAYER_ID,
        "engine": "vector",
        "params": {
            "source": "vector-domain-centroids",
            "stepDeg": SEED_STEP_DEG,
            "maxStepsPerDirection": MAX_STEPS_PER_DIR,
            "seedSpacingDeg": [currents_seed_step, currents_seed_step] if currents_seed_step is not None else [SEED_STEP_DEG, SEED_STEP_DEG],
            "seedStepDeg": currents_seed_step if currents_seed_step is not None else SEED_STEP_DEG,
            "seedLatMaxDeg": SEED_LAT_MAX,
            "latLimitDeg": LAT_LIMIT_DEG,
            "minLengthDeg": MIN_LINE_LENGTH_DEG,
            "minSpeedMS": SPEED_NONE_MS,
            "colorByKind": {
                "1": {"kind": KIND_NAME[KIND_WARM], "color": KIND_COLOR[KIND_WARM]},
                "2": {"kind": KIND_NAME[KIND_COLD], "color": KIND_COLOR[KIND_COLD]},
                "3": {"kind": KIND_NAME[KIND_NEUTRAL], "color": KIND_COLOR[KIND_NEUTRAL]},
            },
        },
    }
    layer = currents_layer_entry(collection, file=CURRENTS_FILE, digest=_sha256_file(target))
    return block, layer


def write_vector_overlays(maps: Path, *, seed, rng: str, layers: list[dict]) -> dict:
    """Write maps/overlays.json using existing manifest validator/contract."""
    write_graticule_files(Path(maps))
    manifest = build_manifest(str(seed), str(rng), Path(maps), extra=layers)
    errors = validate_manifest(manifest, Path(maps))
    # V4c-b1-F1 contract: currents.lines may be empty; keep other validation strict.
    errors = [e for e in errors if not (isinstance(e, str) and e.startswith("currents.lines: пустые features"))]
    if errors:
        raise ValueError("overlay manifest validation failed: " + "; ".join(errors))
    target = Path(maps) / "overlays.json"
    text = json.dumps(manifest, ensure_ascii=False, indent=2) + "\n"
    target.write_text(text, encoding="utf-8", newline="\n")
    return {"file": str(target), "bytes": len(text.encode("utf-8")), "layers": len(manifest.get("layers", [])), "engine": "vector"}


def _nearest_domain_for_grid(graph, lats, lons):
    """Nearest domain index per grid point (small canonical grids only)."""

    lat_r = np.radians(np.asarray(lats))
    lon_r = np.radians(np.asarray(lons))
    dclat = np.radians(np.asarray([d.centroid_lat for d in graph.domains]))
    dclon = np.radians(np.asarray([d.centroid_lon for d in graph.domains]))
    idx = np.zeros((len(lats), len(lons)), dtype=np.int64)
    for iy, la in enumerate(lat_r):
        dlat = la - dclat
        coslat = math.cos(float(lats[iy]) * math.pi / 180.0)
        dlon = ((lon_r - dclon[:, None] + np.pi) % (2*np.pi) - np.pi)

        dlon2 = ((lon_r - dclon.reshape(-1,1) + np.pi) % (2*np.pi) - np.pi)
        dist2 = (dlat.reshape(-1,1) ** 2) + (coslat * dlon2) ** 2
        idx[iy, :] = np.argmin(dist2, axis=0)
    return idx


def write_vector_temperature_annual_json(maps: Path, graph, vector_result: dict) -> dict | None:
    """Write planet.temperature/1 compatible JSON by sampling domain values to canonical 72x37.
    NOTE: this uses nearest-domain sampling to preserve the legacy JSON contract; the
    GeoJSON polygons are produced vector-natively separately.
    """
    maps = Path(maps)
    fields = _as_mapping(vector_result.get("fields"))
    temp = _domain_values(graph, fields.get("temperature"), default=np.nan, dtype=float)
    if not np.any(np.isfinite(temp)):
        return None
    # canonical grid (matches artifacts.py)
    LAT_MIN, LON_MIN, LAT_STEP, LON_STEP, LAT_COUNT, LON_COUNT = -90.0, -180.0, 5.0, 5.0, 37, 72
    lats = LAT_MIN + np.arange(LAT_COUNT, dtype=float) * LAT_STEP
    lons = LON_MIN + np.arange(LON_COUNT, dtype=float) * LON_STEP
    idx = _nearest_domain_for_grid(graph, lats, lons)
    grid = temp[idx]
    points = []
    for iy, lat in enumerate(lats):
        for ix, lon in enumerate(lons):
            points.append({"lon": round(float(lon), 2), "lat": round(float(lat), 2), "tempC": round(float(grid[iy, ix]), 3)})
    data = {
        "schema": "planet.temperature/1",
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP, "lonCount": LON_COUNT, "latMin": LAT_MIN, "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg", "tempC": "°C"},
        "source": {"model": "vector-pipeline", "stage": "CLIMATE", "engine": "vector", "sampling": "nearest-domain-centroid-to-canonical-grid (contract-compat)"},
        "months": {"jan": 0, "feb": 1, "mar": 2, "apr": 3, "may": 4, "jun": 5, "jul": 6, "aug": 7, "sep": 8, "oct": 9, "nov": 10, "dec": 11},
        "points": points,
    }
    nbytes = _write_json(maps / "climate/temperature-annual.json", data)
    flat = [p["tempC"] for p in points if math.isfinite(p["tempC"])]
    return {
        "schema": "planet.temperature/1",
        "file": "maps/climate/temperature-annual.json",
        "points": len(points),
        "stepDeg": LON_STEP,
        "units": dict(data["units"]),
        "source": dict(data["source"]),
        "globalMeanC": round(sum(flat) / len(flat), 2) if flat else None,
        "minC": round(min(flat), 2) if flat else None,
        "maxC": round(max(flat), 2) if flat else None,
        "bytes": nbytes,
        "engine": "vector",
    }
def _write_layers_json(maps: Path, manifest: dict) -> dict:
    """Write maps/layers.json from overlays manifest (contract compat)."""
    layers = []
    for item in manifest.get("layers", []) or []:
        if not isinstance(item, dict):
            continue
        layers.append({
            "id": item.get("id"),
            "label": item.get("label"),
            "file": f"maps/{item.get('file')}" if item.get("file") else None,
            "group": item.get("group"),
            "order": item.get("order"),
            "default": bool(((item.get("button") or {}).get("default"))),
        })
    payload = {"schema": "planet.layers/1", "layers": layers}
    nbytes = _write_json(Path(maps) / "layers.json", payload)
    return {"file": "maps/layers.json", "bytes": nbytes, "layers": len(layers)}


def write_vector_pipeline_artifacts(maps: Path, *, vector_result: dict, seed, rng: str, currents_seed_step: float | None = None) -> dict:
    """Vector-native maps/overlay writer. No grid projection / no legacy writers."""
    maps = Path(maps)
    graph = vector_result.get("graph")
    if graph is None:
        raise ValueError("write_vector_pipeline_artifacts: vector_result.graph is required")

    climate_layers, climate_blocks = write_vector_climate_polygons(maps, graph, vector_result)
    wind_block, wind_layers = write_vector_wind(maps, graph, vector_result)
    currents_block, currents_layer = write_vector_currents_lines(maps, graph, vector_result, currents_seed_step=currents_seed_step)
    temp_json = write_vector_temperature_annual_json(maps, graph, vector_result)

    extra = []
    extra.extend(climate_layers)
    extra.extend(wind_layers)
    if currents_layer is not None:
        extra.append(currents_layer)

    overlays = write_vector_overlays(maps, seed=seed, rng=rng, layers=extra)
    # also emit layers.json for contract-compat viewers
    manifest = build_manifest(str(seed), str(rng), Path(maps), extra=extra)
    layers_json = _write_layers_json(maps, manifest)

    result = {
        "engine": "vector",
        "version": VECTOR_WRITERS_VERSION,
        "windField": wind_block,
        "climatePolygons": climate_blocks,
        "currentsLines": currents_block,
        "overlays": overlays,
        "layersJson": layers_json,
        "layers": [l.get("id") for l in extra],
    }
    if temp_json is not None:
        # keep compatibility name used by report consumers
        result["temperatureField"] = temp_json
        # also attach geojson ref if present
        for b in climate_blocks:
            if b.get("variable") == "temperature":
                temp_json["geojson"] = {"file": b.get("file"), "features": b.get("features"), "bytes": b.get("bytes")}
                break
    return result
