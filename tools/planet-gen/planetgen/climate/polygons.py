"""Полигональные карты климата (изогипсы/изополя) из полей конвейера.

Модель климата считает поля на сетке, но для карт климат должен быть
полигонами — как температура (`maps/climate/temperature-annual.geojson`).
Этот модуль строит такие же слои для:

* `koppen` — категориальная карта: по полигону на каждую группу Кёппена;
* `biomes` — категориальная карта биомов CLASSIFY;
* `precipitation-annual` — полосатые изополя годовых осадков (мм/год).

Геометрия — MultiPolygon в координатах (lon, lat), как у температуры;
упрощение и обрезка по широте те же (`band_tolerance_deg`,
`vector_lat_clamp_deg`).
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np

from .. import isobands as _isobands
from ..overlays import _sha256_file
from .artifacts import node_grid
from .classify import koppen_str, biome_name

PALETTE = [
    "#2b6cb0", "#2f855a", "#b7791f", "#c53030", "#6b46c1",
    "#319795", "#975a16", "#4a5568", "#dd6b20", "#38a169",
]


def _color(index: int, total: int) -> str:
    """Цвет по кругу оттенков в формате #rrggbb (требование валидатора оверлеев)."""
    import colorsys
    hue = (index / max(1, total)) % 1.0
    r, g, b = colorsys.hls_to_rgb(hue, 0.5, 0.6)
    return f"#{round(r * 255):02x}{round(g * 255):02x}{round(b * 255):02x}"


def _feature(polygons, props: dict) -> dict:
    return {
        "type": "Feature",
        "geometry": {
            "type": "MultiPolygon",
            "coordinates": [
                [[[round(max(-180.0, min(180.0, float(pt[0]))), 4),
                   round(max(-90.0, min(90.0, float(pt[1]))), 4)]
                  for pt in ring] for ring in polygon]
                for polygon in polygons
            ],
        },
        "properties": props,
    }


def categorical_collection(codes: np.ndarray, *, labeler, tolerance_deg: float = 0.06,
                           lat_limit_deg: float = 90.0,
                           land_mask: np.ndarray | None = None) -> dict:
    """Категориальная карта кодов → по MultiPolygon на каждый встреченный код.

    land_mask (bool, True=суша): полигоны обрезаются по суше, чтобы климат не
    выходил за пределы рельефа; океан на карту климата не попадает (его климат
    доступен через таблицу точек climate-points).
    """
    grid = np.asarray(codes)
    ny, nx = grid.shape
    values = sorted({int(v) for v in np.unique(grid)})
    features = []
    for idx, code in enumerate(values):
        mask_bool = grid == code
        if land_mask is not None:
            mask_bool = mask_bool & np.asarray(land_mask, dtype=bool)
        mask = mask_bool.astype(float)
        if not mask.any():
            continue
        node = node_grid(mask)
        # Узловая сетка даёт ровно 0.5 на границе маски: контур на уровне 0.5
        # вырождается (сравнение strict), поэтому порог сдвинут на эпсилон —
        # граница полигона проходит через те же узлы, но без равенства level.
        threshold = 0.5 - 1e-9
        bands = _isobands.build_bands(
            node, nx, ny, [-1.0, threshold, 2.0], tolerance_deg=tolerance_deg,
            step=2, fine_levels=(threshold,), lat_limit_deg=lat_limit_deg)
        polygons = []
        for low, _high, polys in bands:
            if low >= threshold:
                polygons.extend(polys)
        if not polygons:
            continue
        name = labeler(code)
        features.append(_feature(polygons, {
            "code": code, "label": name, "color": _color(idx, len(values)),
            "level": code,
        }))
    return {"type": "FeatureCollection", "features": features}


def _band_color(t: float) -> str:
    """Градиент для непрерывного поля: синий → зелёный → жёлтый → красный."""
    t = min(1.0, max(0.0, t))
    stops = [(43, 108, 176), (49, 151, 107), (214, 197, 72), (197, 48, 48)]
    x = t * (len(stops) - 1)
    i = min(len(stops) - 2, int(x))
    f = x - i
    a, b = stops[i], stops[i + 1]
    r = round(a[0] + (b[0] - a[0]) * f)
    g = round(a[1] + (b[1] - a[1]) * f)
    bl = round(a[2] + (b[2] - a[2]) * f)
    return f"#{r:02x}{g:02x}{bl:02x}"


def banded_collection(grid: np.ndarray, *, step: float, units: str,
                      tolerance_deg: float = 0.06, lat_limit_deg: float = 90.0,
                      land_mask: np.ndarray | None = None) -> dict:
    """Непрерывное поле → полосатые полигональные изополя с шагом `step`.

    land_mask (bool, True=суша): полосы строятся только по суше — клетки воды
    получают значение далеко ниже всех уровней и в полигоны не попадают.
    """
    values = np.asarray(grid, dtype=float)
    ny, nx = values.shape
    if land_mask is not None:
        land = np.asarray(land_mask, dtype=bool)
        land_vals = values[land]
        if land_vals.size:
            vmin = float(land_vals.min())
            vmax = float(land_vals.max())
        else:
            return {"type": "FeatureCollection", "features": []}
    else:
        land = None
        vmin = float(values.min())
        vmax = float(values.max())
    if step <= 0 or vmax - vmin < step:
        step = max(1e-6, (vmax - vmin) / 4.0)
    lo = math.floor(vmin / step) * step
    hi = math.ceil(vmax / step) * step
    levels = [round(lo + i * step, 6) for i in range(int(round((hi - lo) / step)) + 1)]
    work = values
    if land is not None:
        sentinel = lo - max(1.0, (hi - lo)) * 4.0
        work = values.copy()
        work[~land] = sentinel
    node = node_grid(work)
    bands = _isobands.build_bands(
        node, nx, ny, levels, tolerance_deg=tolerance_deg, step=2,
        fine_levels=(), lat_limit_deg=lat_limit_deg)
    features = []
    for low, high, polygons in bands:
        if not polygons:
            continue
        t = (low - lo) / max(1e-9, hi - lo)
        features.append(_feature(polygons, {
            "level": round(low, 4), "high": round(high, 4),
            "label": f"{low:g}...{high:g} {units}",
            "color": _band_color(t), "unit": units,
        }))
    return {"type": "FeatureCollection", "features": features}


def write_climate_polygons(maps, params, climate: dict, palette=None) -> tuple[dict, list]:
    """Записывает полигональные слои климата и возвращает (блок отчёта, слои)."""
    maps = Path(maps)
    cls = climate.get("classify") or {}
    tol = float(getattr(params, "band_tolerance_deg", 0.06))
    lat_limit = float(getattr(params, "vector_lat_clamp_deg", 90.0))
    block = {}
    layers = []

    def _save(name: str, collection: dict, layer_id: str, label: str, order: int,
              prop_key: str) -> None:
        target = maps / "climate" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        payload = json.dumps(collection, ensure_ascii=False, separators=(",", ":")) + "\n"
        target.write_text(payload, encoding="utf-8", newline="\n")
        block[name] = {"file": "maps/climate/" + name,
                       "features": len(collection["features"]),
                       "bytes": len(payload.encode("utf-8"))}
        layers.append({
            "id": layer_id, "label": label, "group": "climate", "order": order,
            "file": "climate/" + name,
            "style": {"type": "fill", "colorProperty": "color", "sortBy": "level",
                      "opacity": 0.45, "outlineColor": "#0d141c"},
            "properties": {"color": "color", "level": "level", "label": "label",
                           "unit": "unit", "code": "code"},
            "button": {"kind": "toggle", "default": False},
            "legend": {"kind": "bands", "items": [
                {"label": f["properties"].get("label", ""),
                 "color": f["properties"].get("color", "")}
                for f in collection["features"][:40]]},
            "producer": {"stage": "CLASSIFY", "inputsDigest": _sha256_file(target), "epoch": 0},
        })

    # Климат на карту кладётся только по суше (рельефу): океан и моря не
    # покрываются полигонами. Маска воды — из конвейера (is_water = вода).
    is_water = climate.get("is_water")
    land_mask = None
    koppen0 = cls.get("koppen")
    if is_water is not None and koppen0 is not None:
        water = np.asarray(is_water, dtype=bool)
        if water.shape == np.asarray(koppen0).shape:
            land_mask = ~water

    koppen = cls.get("koppen")
    if koppen is not None:
        coll = categorical_collection(
            np.asarray(koppen), labeler=koppen_str, tolerance_deg=tol,
            lat_limit_deg=lat_limit, land_mask=land_mask)
        _save("koppen.geojson", coll, "climate.koppen", "Климат Кёппена", 311, "code")

    biome = cls.get("biome_id")
    if biome is not None:
        coll = categorical_collection(
            np.asarray(biome), labeler=biome_name, tolerance_deg=tol,
            lat_limit_deg=lat_limit, land_mask=land_mask)
        _save("biomes.geojson", coll, "climate.biomes", "Биомы", 312, "code")

    moist = climate.get("moisture") or {}
    precip = moist.get("precip_mm_year")
    if precip is not None:
        arr = np.asarray(precip, dtype=float)
        land_for_precip = land_mask if land_mask is not None and land_mask.shape == arr.shape else None
        base = arr[land_for_precip] if land_for_precip is not None and land_for_precip.any() else arr
        span = float(base.max() - base.min())
        step = max(50.0, round(span / 8.0 / 50.0) * 50.0)
        coll = banded_collection(arr, step=step, units="мм/год",
                                 tolerance_deg=tol, lat_limit_deg=lat_limit,
                                 land_mask=land_for_precip)
        for f in coll["features"]:
            f["properties"]["unit"] = "mm/year"
        _save("precipitation-annual.geojson", coll, "climate.precipitation",
              "Осадки, годовые", 313, "level")

    # Компактная таблица климата для запроса по точке (включая океан/моря):
    # полигонов на море нет, но климат модели там определён — отвечает lookup.
    points_block = write_climate_points(maps, climate, land_mask=land_mask)
    if points_block:
        block["climate-points.json"] = points_block

    return block, layers


def write_climate_points(maps, climate: dict, *, land_mask=None) -> dict:
    """Компактная таблица климата «точка → класс» для запросов по координатам.

    Схема `planet.climate-points/1`: сетка центров ячеек (строка 0 — север),
    массивы koppen (коды), biome_id, is_water (0/1), плюс единицы и легенда
    Кёппена. Нужна, чтобы ответить «какой климат в точке» (в том числе в
    океане/море), когда карта климата обрезана по суше.
    """
    cls = climate.get("classify") or {}
    koppen = cls.get("koppen")
    if koppen is None:
        return {}
    codes = np.asarray(koppen)
    ny, nx = codes.shape
    biome = cls.get("biome_id")
    water = climate.get("is_water")
    if water is not None and np.asarray(water).shape == codes.shape:
        is_water = np.asarray(water, dtype=bool)
    elif land_mask is not None and np.asarray(land_mask).shape == codes.shape:
        is_water = ~np.asarray(land_mask, dtype=bool)
    else:
        is_water = np.zeros_like(codes, dtype=bool)
    uniq = sorted({int(v) for v in np.unique(codes)})
    data = {
        "schema": "planet.climate-points/1",
        "grid": {"nx": int(nx), "ny": int(ny), "lonMin": -180.0, "latMax": 90.0,
                 "lonStep": 360.0 / nx, "latStep": 180.0 / ny},
        "legend": {str(c): koppen_str(c) for c in uniq},
        "koppen": codes.astype(int).tolist(),
        "biome_id": (np.asarray(biome).astype(int).tolist()
                     if biome is not None and np.asarray(biome).shape == codes.shape else []),
        "is_water": is_water.astype(int).tolist(),
    }
    target = Path(maps) / "climate" / "climate-points.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    payload = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    target.write_text(payload, encoding="utf-8", newline="\n")
    return {"file": "maps/climate/climate-points.json", "bytes": len(payload.encode("utf-8")),
            "nx": int(nx), "ny": int(ny)}
