"""Канонические артефакты климата из полей конвейера §7.10 (CLIMATE-07).

Канон [А] (SW-0034) не меняется: `maps/climate/temperature-annual.json`
(схема `planet.temperature/1`, сетка 72×37, шаг 5°) с дериватом
`temperature-annual.geojson` (fill-изогипсы, легенда °C) и
`maps/wind-field.json` (схема `planet.wind/1`) с дериватом
`wind-arrows.geojson` (глиф «стержень + круг», полярные ряды 85…90° с
маркером `polar:true`). Источник теперь — полный конвейер, поэтому
`producer.stage`: `SURFACE_CORRECTIONS` у температуры (итоговая T_sfc) и
`WIND` у ветра.

Поле конвейера — центры ячеек (ny, nx); выборка в узлы/точки канона —
билинейная с замыканием по долготе и зажимом по широте (крайние строки
повторяются у полюсов) [Г]. Узловая сетка (ny+1)×(nx+1) для изогипс
строится той же выборкой.

Справочные писатели MVP (`temperature.py`, `wind.py`) не используются и не
меняются; отсюда импортируются только константы схем и хелперы дериватов.
"""

from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np

from .. import geojson as _geojson
from .. import isobands as _isobands
from .. import palette as _palette
from .. import wind as _mvp_wind
from ..temperature import (
    BAND_STEP_C, CLIMATE_MONTHS, FIELD_FILE as TEMP_FIELD_FILE,
    GEOJSON_FILE as TEMP_GEOJSON_FILE, LON_COUNT, LON_MIN, LON_STEP,
    LAT_COUNT, LAT_MIN, LAT_STEP, SCHEMA as TEMP_SCHEMA,
    _cap_temperature_bands, band_levels_for, temp_color,
    temperature_collection, temperature_grid_points,
)
from ..overlays import _sha256_file

WIND_SCHEMA = _mvp_wind.SCHEMA
WIND_FIELD_FILE = _mvp_wind.FIELD_FILE      # wind-field.json
WIND_ARROWS_FILE = _mvp_wind.ARROWS_FILE    # wind-arrows.geojson

TEMP_STAGE = "SURFACE_CORRECTIONS"
WIND_STAGE = "WIND"


def _sample_points(field2d: np.ndarray, lat_pts: np.ndarray,
                   lon_pts: np.ndarray) -> np.ndarray:
    """Билинейная выборка поля центров ячеек в точках (lat, lon) [Г].

    lat_pts/lon_pts — одномерные массивы; результат (len(lat), len(lon)).
    Долгота замкнута (тор), широта зажата: у полюсов крайние строки
    повторяются, значения точны для строк центров и не выходят за поле.
    """
    src = np.asarray(field2d, dtype=float)
    ny, nx = src.shape
    fy = np.clip((90.0 - np.asarray(lat_pts, dtype=float)) / 180.0 * ny - 0.5,
                 0.0, ny - 1.0)
    fx = ((np.asarray(lon_pts, dtype=float) + 180.0) / 360.0 * nx - 0.5) % nx
    j0 = np.floor(fy).astype(np.int64)
    i0 = np.floor(fx).astype(np.int64)
    aj = (fy - j0)[:, None]
    ai = (fx - i0)[None, :]
    j1 = np.minimum(j0 + 1, ny - 1)
    i1 = (i0 + 1) % nx
    f00 = src[np.ix_(j0, i0)]
    f10 = src[np.ix_(j1, i0)]
    f01 = src[np.ix_(j0, i1)]
    f11 = src[np.ix_(j1, i1)]
    return ((1.0 - aj) * (1.0 - ai) * f00 + aj * (1.0 - ai) * f10
            + (1.0 - aj) * ai * f01 + aj * ai * f11)


def _canonical_lats() -> np.ndarray:
    return LAT_MIN + np.arange(LAT_COUNT, dtype=float) * LAT_STEP


def _canonical_lons() -> np.ndarray:
    return LON_MIN + np.arange(LON_COUNT, dtype=float) * LON_STEP


def node_grid(field2d: np.ndarray) -> list[list[float]]:
    """Узловая сетка (ny+1)×(nx+1): узел j — широта 90° − 180°·j/ny.

    Источник — поле центров ячеек; узлы стоят между центрами, поэтому
    узел = билинейная выборка (шов долготы замкнут, полюса — крайние
    строки) [Г]. Сетка нужна `isobands.build_bands` и полярным капам.
    """
    src = np.asarray(field2d)
    ny, nx = src.shape
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    return _sample_points(src, lats, lons).tolist()


def _weighted_mean(node: list[list[float]]) -> float:
    """Средневзвешенное по cos φ среднее узловой сетки (как у MVP)."""
    ny = len(node) - 1
    weights = [max(math.cos(math.radians(90.0 - 180.0 * j / ny)), 1e-6)
               for j in range(ny + 1)]
    total = sum(w * len(row) for w, row in zip(weights, node))
    return (sum(w * sum(row) for w, row in zip(weights, node)) / total
            if total else 0.0)


# ── температура: канон + дериват ────────────────────────────────────────────

def temperature_source_block(config: dict) -> dict:
    """Блок `source` канона температуры: параметры конвейера + формула."""
    return {
        "s0Wm2": config["s0Wm2"],
        "tiltDeg": config["tiltDeg"],
        "eccentricity": config["eccentricity"],
        "landAlbedo": config["landAlbedo"],
        "albedoPasses": 2,
        "model": "climate-pipeline-v1",
        "stage": TEMP_STAGE,
        "formula": ("T_sfc = T_EBM − 6.5 K/км·max(0, h) (§7.4); T_EBM — "
                    "энергобаланс §7.3 (600 шагов) от годовой инсоляции "
                    "§7.1; альбедо §7.2 — 2 фиксированных прохода с ледяной "
                    "сигмоидой 2,5 K и облачностью из прошлой итерации"),
    }


def write_temperature_annual(maps, params, out: dict) -> tuple[dict, dict]:
    """Канон `planet.temperature/1` + fill-изогипсы из T_sfc конвейера.

    Возвращает `(block, layer)` — блок `report["temperatureField"]` и
    запись манифеста `temperature.annual` (order 310, как у MVP).
    """
    maps = Path(maps)
    nx, ny = out["nx"], out["ny"]
    node = node_grid(out["surface"]["t_sfc"])
    flat = [value for row in node for value in row]
    levels = band_levels_for(flat, step=BAND_STEP_C)
    points = temperature_grid_points(node, nx, ny)

    data = {
        "schema": TEMP_SCHEMA,
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP,
                 "lonCount": LON_COUNT, "latMin": LAT_MIN,
                 "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg", "tempC": "°C"},
        "source": temperature_source_block(out["config"]),
        "months": dict(CLIMATE_MONTHS),
        "points": points,
    }
    text = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    target = maps / TEMP_FIELD_FILE
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding="utf-8", newline="\n")

    bands = _isobands.build_bands(
        node, nx, ny, levels, width=360.0, height=180.0,
        tolerance_deg=params.band_tolerance_deg, step=2,
        fine_levels=(0.0,), lat_limit_deg=params.vector_lat_clamp_deg)
    collection = temperature_collection(bands)

    legend = {"kind": "bands", "unit": "°C", "items": [
        {"label": feature["properties"]["label"],
         "color": feature["properties"]["color"]}
        for feature in collection["features"]]}

    # Полярные продолжения 85..90° — тот же источник, маркер polar:true.
    for north in (True, False):
        cap_bands = _cap_temperature_bands(
            node, nx, ny, levels, north=north,
            tolerance_deg=params.band_tolerance_deg)
        for low, high, polygons in cap_bands:
            if not polygons:
                continue
            mid = (low + high) / 2.0
            collection["features"].append({
                "type": "Feature",
                "geometry": {"type": "MultiPolygon",
                             "coordinates": [[[list(pt) for pt in ring]
                                              for ring in polygon]
                                             for polygon in polygons]},
                "properties": {
                    "color": temp_color(low),
                    "level": round(low, 1),
                    "tempC": round(mid, 1),
                    "unit": "°C",
                    "label": f"{low:g}...{high:g} °C",
                    "polar": True,
                },
            })

    geo_target = maps / TEMP_GEOJSON_FILE
    geo_bytes = _geojson.write_collection(geo_target, collection)

    t_sfc = np.asarray(out["surface"]["t_sfc"], dtype=float)
    block = {"schema": TEMP_SCHEMA,
             "file": "maps/" + TEMP_FIELD_FILE,
             "points": len(points),
             "stepDeg": LON_STEP,
             "units": dict(data["units"]),
             "source": dict(data["source"]),
             "globalMeanC": round(_weighted_mean(node), 2),
             "minC": round(float(t_sfc.min()), 2),
             "maxC": round(float(t_sfc.max()), 2),
             "bytes": len(text.encode("utf-8")),
             "geojson": {"file": "maps/" + TEMP_GEOJSON_FILE,
                         "features": len(collection["features"]),
                         "bands": len(collection["features"]),
                         "bytes": geo_bytes}}
    layer = {
        "id": "temperature.annual",
        "label": "Температура, годовая",
        "group": "climate",
        "order": 310,
        "file": TEMP_GEOJSON_FILE,
        "style": {"type": "fill", "colorProperty": "color",
                  "sortBy": "level", "opacity": 0.45,
                  "outlineColor": "#0d141c"},
        "properties": {"color": "color", "level": "level",
                       "value": "tempC", "unit": "unit", "label": "label"},
        "button": {"kind": "toggle", "default": True},
        "legend": legend,
        "producer": {"stage": TEMP_STAGE,
                     "inputsDigest": _sha256_file(geo_target),
                     "epoch": 0},
    }
    return block, layer


# ── ветер: канон + стрелки ──────────────────────────────────────────────────

def wind_source_block(config: dict) -> dict:
    """Блок `source` канона ветра: параметры конвейера + формула."""
    return {
        "tiltDeg": config["tiltDeg"],
        "periodSeconds": config["periodSeconds"],
        "retrograde": bool(config.get("retrograde", False)),
        "model": "thermal-wind-v1",
        "stage": WIND_STAGE,
        "formula": ("u, v — термический ветер §7.5 от T_sfc: геострофический "
                    "шаг 3 (зажим |f| ≥ 2Ω·sin 15°, Экман 15°/25°) → "
                    "бездивергентная проекция через функцию тока (FFT на "
                    "торе) → зональный профиль ū = −U0·sin(6|φ|); "
                    "предел |V| ≤ 25 м/с"),
    }


def _canonical_wind_points(u: np.ndarray, v: np.ndarray) -> list[dict]:
    """Канон 72×37: u, v, speed в узлах сетки 5° из полей центров ячеек."""
    u_field = _sample_points(u, _canonical_lats(), _canonical_lons())
    v_field = _sample_points(v, _canonical_lats(), _canonical_lons())
    points = []
    for iy, lat in enumerate(_canonical_lats()):
        for ix, lon in enumerate(_canonical_lons()):
            uu = float(u_field[iy, ix])
            vv = float(v_field[iy, ix])
            points.append({"lon": round(lon, 2), "lat": round(lat, 2),
                           "u": round(uu, 3), "v": round(vv, 3),
                           "speed": round(math.hypot(uu, vv), 3)})
    return points


def _arrow_bearing(u: float, v: float) -> float:
    """Пеленг глифа 0…360° (0 — север, 90 — восток) по (u, v) [Г]."""
    return math.degrees(math.atan2(u, v)) % 360.0


def wind_arrows_collection(u: np.ndarray, v: np.ndarray,
                           palette: dict | None = None) -> dict:
    """Дериват-стрелки из полей конвейера: глиф как у MVP [А].

    Стержень kind=wstem от точки по локальному ветру, круг kind=whead на
    конце; глобальные ряды ±85° (шаг 10°, долготы −175…175 — стержни не
    рвутся через шов), полярные 85…90° с маркером polar:true (фиксированная
    длина 0.004°, яркость ≥ 0.65 vmax). Пеленг — по (u, v); длина линейна
    по speed/vmax с полярным сжатием cos(lat).
    """
    points = _canonical_wind_points(u, v)
    vmax = max((p["speed"] for p in points), default=0.0)
    lats_global = _mvp_wind._arrow_rows()
    lons_global = _mvp_wind._arrow_lons()
    u_g = _sample_points(u, np.array(lats_global), np.array(lons_global))
    v_g = _sample_points(v, np.array(lats_global), np.array(lons_global))

    features = []
    for iy, lat in enumerate(lats_global):
        for ix, lon in enumerate(lons_global):
            uu = float(u_g[iy, ix])
            vv = float(v_g[iy, ix])
            speed = math.hypot(uu, vv)
            if speed > 0.0 and vmax > 0.0:
                bearing = _arrow_bearing(uu, vv)
                length = (_mvp_wind.ARROW_MAX_LEN_DEG * speed / vmax
                          * math.cos(math.radians(lat)))
            else:
                bearing, length = 90.0, 0.0
            features.extend(_arrow_pair(
                lon, lat, bearing, length, speed, vmax, palette, uu))
    # Полярные ряды 85..90° — тот же источник, marker polar:true.
    lats_polar = _mvp_wind._WIND_POLAR_LATS
    lons_polar = _mvp_wind._polar_lons()
    u_p = _sample_points(u, np.array(lats_polar), np.array(lons_polar))
    v_p = _sample_points(v, np.array(lats_polar), np.array(lons_polar))
    for iy, lat in enumerate(lats_polar):
        for ix, lon in enumerate(lons_polar):
            uu = float(u_p[iy, ix])
            vv = float(v_p[iy, ix])
            speed = math.hypot(uu, vv)
            if speed > 0.0 and vmax > 0.0:
                bearing = _arrow_bearing(uu, vv)
                length = 0.004
            else:
                bearing, length = 90.0, 0.0
            features.extend(_arrow_pair(
                lon, lat, bearing, length, speed, vmax, palette, uu,
                bright_floor=0.65, polar=True))
    return {"type": "FeatureCollection", "features": features}


def _arrow_pair(lon: float, lat: float, bearing: float, length: float,
                speed: float, vmax: float, palette: dict | None,
                u: float, bright_floor: float = 0.0,
                polar: bool = False) -> list[dict]:
    """Пара фич «стержень + круг» с общими свойствами (глиф MVP)."""
    if bright_floor > 0.0 and vmax > 0.0:
        color = _palette.field_color("wind", max(speed, vmax * bright_floor),
                                     vmax, palette)
    else:
        color = _palette.field_color("wind", speed, vmax, palette)
    props = {"color": color,
             "field": "wind",
             "speed": round(speed, 3),
             "level": round(speed, 3),
             "bearing": round(bearing, 2),
             "sign": 1 if u >= 0 else -1,
             "lon": round(lon, 2), "lat": round(lat, 2)}
    if polar:
        props["polar"] = True
    lon2, lat2 = _mvp_wind._destination(lon, lat, bearing, length)
    return [
        {"type": "Feature",
         "properties": {"kind": "wstem", **props},
         "geometry": {"type": "LineString",
                      "coordinates": [[round(lon, 4), round(lat, 4)],
                                      [lon2, lat2]]}},
        {"type": "Feature",
         "properties": {"kind": "whead", **props},
         "geometry": {"type": "Point", "coordinates": [lon2, lat2]}},
    ]


def write_wind_annual(maps, out: dict,
                      palette: dict | None = None) -> tuple[dict, list]:
    """Канон `planet.wind/1` + стрелки из годового ветра конвейера.

    Возвращает `(block, layers)` — блок `report["windField"]` и две записи
    манифеста (`wind.stems`, `wind.heads`), как у MVP, с stage WIND.
    """
    maps = Path(maps)
    u = np.asarray(out["wind"]["u"], dtype=float)
    v = np.asarray(out["wind"]["v"], dtype=float)
    points = _canonical_wind_points(u, v)

    data = {
        "schema": WIND_SCHEMA,
        "grid": {"lonMin": LON_MIN, "lonStep": LON_STEP,
                 "lonCount": LON_COUNT, "latMin": LAT_MIN,
                 "latStep": LAT_STEP, "latCount": LAT_COUNT},
        "units": {"lon": "deg", "lat": "deg",
                  "u": "m/s", "v": "m/s", "speed": "m/s"},
        "source": wind_source_block(out["config"]),
        "points": points,
    }
    text = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    field_target = maps / WIND_FIELD_FILE
    field_target.parent.mkdir(parents=True, exist_ok=True)
    field_target.write_text(text, encoding="utf-8", newline="\n")

    collection = wind_arrows_collection(u, v, palette)
    arrows_bytes = _geojson.write_collection(maps / WIND_ARROWS_FILE, collection)
    arrows = {"features": len(collection["features"]),
              "pairs": len(collection["features"]) // 2,
              "bytes": arrows_bytes}

    block = {"schema": WIND_SCHEMA,
             "file": "maps/" + WIND_FIELD_FILE,
             "points": len(points),
             "stepDeg": LON_STEP,
             "units": dict(data["units"]),
             "source": dict(data["source"]),
             "maxSpeedMS": round(max((p["speed"] for p in points),
                                     default=0.0), 3),
             "bytes": len(text.encode("utf-8")),
             "arrows": {"file": "maps/" + WIND_ARROWS_FILE, **arrows}}

    digest = _sha256_file(maps / WIND_ARROWS_FILE)
    layers = []
    for entry in _mvp_wind.wind_layer_entries():
        item = dict(entry)
        item["style"] = dict(entry["style"])
        item["properties"] = dict(entry["properties"])
        item["filter"] = dict(entry["filter"])
        item["button"] = dict(entry["button"])
        item["producer"] = {"stage": WIND_STAGE,
                            "inputsDigest": digest,
                            "epoch": 0}
        layers.append(item)
    return block, layers


def write_pipeline_artifacts(maps, params, out: dict,
                             palette: dict | None = None) -> tuple:
    """Все канонические артефакты конвейера: (wind_block, temp_block, layers)."""
    temp_block, temp_layer = write_temperature_annual(maps, params, out)
    wind_block, wind_layers = write_wind_annual(maps, out, palette)
    return wind_block, temp_block, wind_layers + [temp_layer]
