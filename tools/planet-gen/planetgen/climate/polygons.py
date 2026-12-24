"""Полигональные карты климата (полигоны регионов Mesh или изополя сетки).

Два источника слоёв контракта `planet.climate-map/1`:

1. **Полигональный меш (`mesh`, T12, основной путь `--climate-mesh polygon`):**
   * `koppen` — категориальная карта: по фиче на код Кёппена, геометрия —
     MultiPolygon **регионов** `regions.build_regions` (связные компоненты
     ячеек одного кода по графу соседей `Mesh`), без изополос; обрезка по
     суше — по ячейкам (`is_water == False`), вода в классы не попадает;
   * `biomes` — то же для биомов CLASSIFY;
   * `precipitation-annual` — полосатый слой годовых осадков: значение
     ячейки = `moisture.precip_mm_year`, полоса по значению в центре ячейки,
     геометрия — MultiPolygon регионов ячеек одной полосы (только суша);
     свойства полосы — как у растрового слоя (`level`, `high`, `label`,
     `color`, `unit`);
   * `climate-points.json` — обязательная таблица `planet.climate-points/1`
     в grid-форме (nearest-center проекция по сетке источника; канон точечного
     запроса контракта). Mesh-форма с кодами по ячейкам и `cell_index` — только
     в отдельном опциональном файле `climate-points-mesh.json`.
   * `layers.json` — записи слоёв для `maps/overlays.json` (те же id/order).

2. **Растровая сетка (`grid`, совместимость и `--climate-mesh grid`):**
   прежний путь: изополосы `isobands.build_bands` по узловой сетке
   (`categorical_collection`, `banded_collection`), таблица
   `planet.climate-points/1` на сетке центров ячеек. Не изменён.

Геометрия — MultiPolygon в координатах (lon, lat): куски-ячейки меша уже
разрезаны по шву ±180° T02 (`Cell.polygon`); полярная ячейка (кольцо через
полюс с вершинами на lon = ±180 при lat = ±90) дополнительно режется на две
половины по меридиану 0° (`_antimeridian_safe_pieces`) — объединение половин
равно ячейке на сфере, а скачка долготы > 180° в кольце нет (проверка
валидатора оверлеев).
"""
from __future__ import annotations

import colorsys
import json
import math
from pathlib import Path

import numpy as np

from .. import isobands as _isobands
from ..overlays import _sha256_file
from .classify import koppen_str, biome_name

PALETTE = [
    "#2b6cb0", "#2f855a", "#b7791f", "#c53030", "#6b46c1",
    "#319795", "#975a16", "#4a5568", "#dd6b20", "#38a169",
]

POINTS_SCHEMA = "planet.climate-points/1"


def _color(index: int, total: int) -> str:
    """Цвет по кругу оттенков в формате #rrggbb (требование валидатора оверлеев)."""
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


# ── растровый путь (совместимость, не меняется) ─────────────────────────────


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


# ── полигональный путь: регионы Mesh (T12) ─────────────────────────────────


def _ring_jumps(ring: list) -> bool:
    """Есть ли в замкнутом кольце скачок долготы > 180° (антимеридиан)."""
    for i in range(len(ring) - 1):
        if abs(float(ring[i + 1][0]) - float(ring[i][0])) > 180.0:
            return True
    return False


def _clip_ring_half(ring: list, *, left: bool) -> list:
    """Отсечение кольца полуплоскостью `lon <= 0` (left) или `lon >= 0`.

    Планарный Sutherland–Hodgman по долготе: разрезает полярную ячейку
    (кольцо через полюс с вершинами на ±180°) на две половины, каждая в
    пределах 180° долготы — в них скачок > 180° невозможен. Возврат —
    замкнутое кольцо или `[]`, если кусок вырожден.
    """
    def inside(pt) -> bool:
        return float(pt[0]) <= 0.0 if left else float(pt[0]) >= 0.0

    out: list = []
    for i in range(len(ring) - 1):
        cur = ring[i]
        nxt = ring[i + 1]
        cin = inside(cur)
        nin = inside(nxt)
        if cin:
            out.append([float(cur[0]), float(cur[1])])
        if cin != nin:
            x0, y0 = float(cur[0]), float(cur[1])
            x1, y1 = float(nxt[0]), float(nxt[1])
            t = (0.0 - x0) / (x1 - x0)
            out.append([0.0, y0 + t * (y1 - y0)])
    dedup: list = []
    for pt in out:
        if (not dedup or abs(pt[0] - dedup[-1][0]) > 1e-12
                or abs(pt[1] - dedup[-1][1]) > 1e-12):
            dedup.append(pt)
    if len(dedup) >= 2 and abs(dedup[0][0] - dedup[-1][0]) <= 1e-12 \
            and abs(dedup[0][1] - dedup[-1][1]) <= 1e-12:
        dedup.pop()
    if len(dedup) < 3:
        return []
    dedup.append([dedup[0][0], dedup[0][1]])
    # ненулевая планарная площадь (вырожденные куски-точки отбрасываются)
    area = 0.0
    for i in range(len(dedup) - 1):
        area += (dedup[i][0] * dedup[i + 1][1]
                 - dedup[i + 1][0] * dedup[i][1])
    if abs(area) <= 1e-12:
        return []
    return dedup


def _antimeridian_safe_pieces(piece: list) -> list:
    """Куски-полигоны ячейки без скачков долготы > 180° (для валидатора).

    Обычный кусок (кольцо без скачка) возвращается как есть. Полярная ячейка
    T02 (кольцо проходит через полюс: вершины на `lon = ±180` при `lat = ±90`)
    режется на две половины по меридиану 0° — объединение половин равно
    исходной ячейке на сфере, а каждая половина лежит в ±180° по долготе и
    проходит проверку антимеридиана валидатора оверлеев.
    """
    rings = [r for r in piece]
    if not any(_ring_jumps(r) for r in rings):
        return [piece]
    out: list = []
    for ring in rings:
        if not _ring_jumps(ring):
            out.append([ring])
            continue
        for left in (True, False):
            clipped = _clip_ring_half(ring, left=left)
            if clipped:
                out.append([clipped])
    return out or [piece]


def _precip_band_step(precip: np.ndarray, land_mask: np.ndarray | None) -> tuple[float, float, float, float, float]:
    """Границы полос осадков: `(lo, hi, step, t_lo, t_hi)` по суше.

    Шаг — как у растрового слоя: `max(50, round(span/8/50)*50)` мм/год
    (span = диапазон по суше); `lo = floor(vmin/step)*step`,
    `hi = ceil(vmax/step)*step`. Пустая суша → пустой слой.
    """
    values = np.asarray(precip, dtype=float)
    base = values[land_mask] if land_mask is not None and land_mask.any() else values
    if base.size == 0:
        return 0.0, 0.0, 0.0, 0.0, 0.0
    vmin = float(base.min())
    vmax = float(base.max())
    span = vmax - vmin
    step = max(50.0, round(span / 8.0 / 50.0) * 50.0)
    if vmax > vmin and vmax - vmin < step:
        # как у растрового слоя: широкий шаг сжимается до диапазона/4,
        # иначе слои схлопывались бы в одну полосу
        step = max(1e-6, (vmax - vmin) / 4.0)
    lo = math.floor(vmin / step) * step
    hi = math.ceil(vmax / step) * step
    return lo, hi, step, vmin, vmax


def mesh_regions_collection(mesh, codes: np.ndarray, *, labeler,
                            is_water: np.ndarray | None = None,
                            precipitation: np.ndarray | None = None,
                            units: str = "мм/год") -> dict:
    """Категориальная карта кодов на меше: одна фича на код, полигоны — регионы.

    `codes` — целочисленное поле `(N,)` (коды Кёппена или id биомов) по
    ячейкам `Mesh`. Ячейки с `is_water == True` исключаются из регионов
    (обрезка по суше: климатические полигоны не покрывают океан/моря/озёра);
    коды воды остаются в таблице точек `climate-points.json`.

    Если задан `precipitation` (годовые осадки, мм/год, `(N,)`), вместо
    кодов классом считается **полоса** осадков с границами
    `_precip_band_step` (шаг `max(50, round(span/8/50)*50)`): так
    `precipitation-annual.geojson` строится той же геометрией регионов, а не
    изополями; свойства фичи — полосатые (`level`, `high`, `label`, `color`,
    `unit`), как у растрового слоя. Иначе — категориальные свойства
    (`code`, `label`, `color`, `level`).

    Возврат — FeatureCollection (`MultiPolygon`): `[[[[lon, lat], ...]]]`
    из `Cell.polygon` ячеек региона (внутренние границы ячеек не
    растворяются — конвенция `regions.py` T05); полярные ячейки режутся на
    две половины по меридиану 0° (`_antimeridian_safe_pieces`, без скачка
    ±180°); цвет — уникальный оттенок на класс HLS→hex; детерминированный
    порядок фич: по возрастанию key.
    """
    from . import regions as _regions

    mesh_obj = mesh
    cells = list(getattr(mesh_obj, "cells", []))
    n = len(cells)
    if n == 0:
        raise ValueError("mesh_regions_collection: пустой меш")

    water = None
    if is_water is not None:
        water = np.asarray(is_water, dtype=bool)
        if water.shape != (n,):
            raise ValueError(
                f"is_water: ожидается форма ({n},), получено {water.shape}")

    if precipitation is not None:
        values = np.asarray(precipitation, dtype=float)
        if values.shape != (n,):
            raise ValueError(
                f"precipitation: ожидается форма ({n},), получено {values.shape}")
        land = ~water if water is not None else None
        lo, hi, step, _vmin, _vmax = _precip_band_step(values, land)
        if step <= 0.0:
            return {"type": "FeatureCollection", "features": []}
        n_bands = max(1, int(round((hi - lo) / step)))
        # границы полос — как у `banded_collection`: levels = round(lo+i*step, 6);
        # ячейка попадает в полосу [levels[k], levels[k+1]).
        levels = [round(lo + i * step, 6) for i in range(n_bands + 1)]
        edges = np.asarray(levels, dtype=float)
        # поиск полосы: последний k с edges[k] <= value (clamp в [0, n_bands-1])
        raw = np.searchsorted(edges, values, side="right") - 1
        raw = np.clip(raw, 0, n_bands - 1).astype(np.int64)
        # вода: -1 (не попадает в регионы и не классифицируется)
        key_codes = np.where(water, -1, raw).astype(np.int64) if water is not None else raw
        categories = True
    else:
        arr = np.asarray(codes)
        if arr.shape != (n,):
            raise ValueError(f"codes: ожидается форма ({n},), получено {arr.shape}")
        if not np.issubdtype(arr.dtype, np.integer):
            raise ValueError(f"codes: ожидается целочисленный dtype, получено {arr.dtype}")
        key_codes = arr.astype(np.int64)
        if water is not None:
            key_codes = np.where(water, -1, key_codes)
        categories = False

    regions = _regions.build_regions(mesh_obj, key_codes, include_polygons=True)
    regions = [r for r in regions if int(r["class_code"]) >= 0]
    # цвет — по порядку классов среди фактически встреченных (детерминизм)
    keys = sorted({int(r["class_code"]) for r in regions})
    color_of = {k: _color(i, len(keys)) for i, k in enumerate(keys)}

    # группируем регионы по классу в порядке ключей/регионов (min_cell_id)
    by_class: dict[int, list] = {}
    for region in regions:
        by_class.setdefault(int(region["class_code"]), []).append(region)

    features = []
    for k in keys:
        polygons: list = []
        cell_total = 0
        area_total = 0.0
        for region in by_class[k]:
            for piece in region["polygon"]:
                polygons.extend(_antimeridian_safe_pieces(piece))
            cell_total += int(region["n_cells"])
            area_total += float(region["area_m2"])
        if not polygons:
            continue
        color = color_of[k]
        if categories:
            low = float(levels[k])
            high_band = float(levels[k + 1])
            props = {
                "level": round(low, 4), "high": round(high_band, 4),
                "label": f"{low:g}...{high_band:g} {units}",
                "color": _band_color((low - float(levels[0]))
                                     / max(1e-9, float(levels[-1]) - float(levels[0]))),
                "unit": "mm/year",
                "band": int(k),
            }
        else:
            props = {"code": int(k), "label": labeler(int(k)),
                     "color": color, "level": int(k)}
        props["regions"] = len(by_class[k])
        props["cells"] = int(cell_total)
        props["areaKm2"] = round(area_total / 1.0e6, 1)
        features.append(_feature(polygons, props))
    return {"type": "FeatureCollection", "features": features}


def mesh_points_doc(mesh, climate: dict) -> dict:
    """Опциональная mesh-таблица точек (отдельный файл `climate-points-mesh.json`).

    Не заменяет обязательный `climate-points.json`, который в polygon-режиме
    пишется в grid-форме `planet.climate-points/1` (`_mesh_points_grid_doc`).
    Поля: `schema`, `grid` — `{"mode": "mesh", "nCells", "nEdges", "schema":
    "planet.climate-mesh/1"}` (сетки nx/ny нет — запрос в точке идёт через
    `Mesh.cell_index(lat, lon)`), `centers` — `[lon, lat]` центров ячеек,
    `legend` (код Кёппена → строка), `koppen`, `biome_id`, `is_water` —
    массивы длины `N` (индекс = `cell_id`).
    """
    cls = climate.get("classify") or {}
    koppen = cls.get("koppen")
    if koppen is None:
        return {}
    codes = np.asarray(koppen)
    n = len(codes)
    biome = cls.get("biome_id")
    water = climate.get("is_water")
    if water is not None and len(np.asarray(water)) == n:
        is_water = np.asarray(water, dtype=bool)
    else:
        is_water = np.zeros(n, dtype=bool)
    mesh_obj = mesh if mesh is not None else climate.get("mesh")
    cells = list(getattr(mesh_obj, "cells", []))
    centers = [[round(float(c.center_lon), 4), round(float(c.center_lat), 4)]
               for c in cells]
    uniq = sorted({int(v) for v in np.unique(codes)})
    # Точные полигоны ячеек (полная точность double) — для cell_index в точке;
    # опциональный ключ mesh-формы, без него клиент отвечает nearest-center.
    cells_doc = [{"center": {"lon": float(c.center_lon),
                             "lat": float(c.center_lat)},
                  "areaM2": float(c.area_m2),
                  "polygon": [[[[float(pt[0]), float(pt[1])] for pt in ring]
                               for ring in piece] for piece in c.polygon],
                  "neighbors": [int(v) for v in c.neighbors]}
                 for c in cells]
    return {
        "schema": POINTS_SCHEMA,
        "grid": {"mode": "mesh", "nCells": int(n),
                 "nEdges": int(getattr(mesh_obj, "n_edges", 0)),
                 "meshSchema": "planet.climate-mesh/1"},
        "centers": centers,
        "cells": cells_doc,
        "legend": {str(c): koppen_str(c) for c in uniq},
        "legendBiomes": {str(int(b)): biome_name(int(b))
                         for b in np.unique(np.asarray(biome))
                         if biome is not None and len(np.asarray(biome)) == n},
        "koppen": codes.astype(int).tolist(),
        "biome_id": (np.asarray(biome).astype(int).tolist()
                     if biome is not None and np.asarray(biome).shape == codes.shape else []),
        "is_water": is_water.astype(int).tolist(),
    }


def write_climate_points_mesh(maps, mesh, climate: dict) -> dict:
    """Пишет mesh-форму таблицы точек как ОПЦИОНАЛЬНЫЙ файл (не контрактный).

    F01/R-1: обязательный `climate-points.json` — grid-форма (см.
    write_climate_polygons_mesh / _mesh_points_grid_doc). Mesh-форма
    сохраняется отдельно для отладки/точного cell_index-запроса.
    """
    data = mesh_points_doc(mesh, climate)
    if not data:
        return {}
    target = Path(maps) / "climate" / "climate-points-mesh.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    payload = json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n"
    target.write_text(payload, encoding="utf-8", newline="\n")
    return {"file": "maps/climate/climate-points-mesh.json",
            "bytes": len(payload.encode("utf-8")),
            "mode": "mesh", "nCells": int(data["grid"]["nCells"])}


def _mesh_points_grid_doc(climate: dict, *, nx: int, ny: int) -> dict:
    """Таблица `planet.climate-points/1` в контрактной grid-форме для polygon-режима.

    F01/R-1: обязательный артефакт `climate-points.json` остаётся grid-формой
    (planet.climate-points/1, без изменения схемы: grid nx/ny/lonMin/latMax/
    lonStep/latStep, row0 север, lon wrap, legend, koppen/biome_id/is_water).
    Значения берутся из mesh-полей по nearest-center проекции на сетку центров
    (детерминированно). Mesh-форма может сохраняться отдельно как опциональный
    файл (climate-points-mesh.json), не подменяя контрактный.
    """
    cls = climate.get("classify") or {}
    koppen = cls.get("koppen")
    if koppen is None:
        return {}
    mesh_obj = climate.get("mesh")
    if mesh_obj is None:
        return {}
    from . import weather as _weather

    n = len(np.asarray(koppen))
    lat_c = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon_c = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    ids = _weather.project_mesh_field_to_grid(mesh_obj, np.arange(n, dtype=np.int64), lat_c, lon_c)

    def proj1(arr, dtype=int):
        a = np.asarray(arr)
        if a.shape != (n,):
            return None
        return a[ids].astype(dtype)

    koppen_g = proj1(koppen, int)
    biome = cls.get("biome_id")
    biome_g = proj1(biome, int) if biome is not None and np.asarray(biome).shape == (n,) else None
    water = climate.get("is_water")
    if water is not None and np.asarray(water).shape == (n,):
        is_water = np.asarray(water, dtype=bool)[ids]
    else:
        is_water = np.zeros((ny, nx), dtype=bool)

    uniq = sorted({int(v) for v in np.unique(koppen_g)})
    return {
        "schema": POINTS_SCHEMA,
        "grid": {"nx": int(nx), "ny": int(ny), "lonMin": -180.0, "latMax": 90.0,
                 "lonStep": 360.0 / nx, "latStep": 180.0 / ny},
        "legend": {str(c): koppen_str(c) for c in uniq},
        "koppen": koppen_g.astype(int).tolist(),
        "biome_id": (biome_g.astype(int).tolist() if biome_g is not None else []),
        "is_water": is_water.astype(int).tolist(),
    }


def write_climate_polygons_mesh(maps, params, climate: dict) -> tuple[dict, list]:
    """Нативные полигональные слои из регионов `Mesh` (T12, polygon-режим).

    Возвращает `(block, layers)`: `block` — для `report.climatePolygons`,
    `layers` — записи для `maps/overlays.json`. Слои и порядок те же, что в
    растровом пути (`climate.koppen` 311, `climate.biomes` 312,
    `climate.precipitation` 313); в `climatePolygons` — дополнительный блок
    `layers.json` (сводка id/order/файл).
    """
    maps = Path(maps)
    mesh_obj = climate.get("mesh")
    if mesh_obj is None:
        raise ValueError("write_climate_polygons_mesh: в climate нет mesh")
    cls = climate.get("classify") or {}
    is_water = climate.get("is_water")
    block: dict = {}
    layers: list = []

    def _save(name: str, collection: dict, layer_id: str, label: str,
              order: int) -> None:
        target = maps / "climate" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        payload = json.dumps(collection, ensure_ascii=False, separators=(",", ":")) + "\n"
        target.write_text(payload, encoding="utf-8", newline="\n")
        block[name] = {"file": "maps/climate/" + name,
                       "features": len(collection["features"]),
                       "bytes": len(payload.encode("utf-8")),
                       "source": "mesh-regions"}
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
            "producer": {"stage": "CLASSIFY",
                         "inputsDigest": _sha256_file(target), "epoch": 0},
        })

    koppen = cls.get("koppen")
    if koppen is not None:
        coll = mesh_regions_collection(
            mesh_obj, np.asarray(koppen), labeler=koppen_str, is_water=is_water)
        _save("koppen.geojson", coll, "climate.koppen", "Климат Кёппена", 311)

    biome = cls.get("biome_id")
    if biome is not None:
        coll = mesh_regions_collection(
            mesh_obj, np.asarray(biome), labeler=biome_name, is_water=is_water)
        _save("biomes.geojson", coll, "climate.biomes", "Биомы", 312)

    moist = climate.get("moisture") or {}
    precip = moist.get("precip_mm_year")
    if precip is not None:
        coll = mesh_regions_collection(
            mesh_obj, np.zeros(len(np.asarray(precip)), dtype=np.int64),
            labeler=lambda c: "", is_water=is_water,
            precipitation=np.asarray(precip, dtype=float))
        _save("precipitation-annual.geojson", coll, "climate.precipitation",
              "Осадки, годовые", 313)

    # F01/R-1: обязательный climate-points.json — контрактная grid-форма.
    # Сетка по умолчанию = сетка источника nx×ny конвейера (params.grid).
    if params is not None and getattr(params, "grid", None):
        nx, ny = int(params.grid[0]), int(params.grid[1])
    else:
        g = climate.get("grid") or [360, 180]
        nx, ny = int(g[0]), int(g[1])
    points_data = _mesh_points_grid_doc(climate, nx=nx, ny=ny)
    if points_data:
        target = Path(maps) / "climate" / "climate-points.json"
        target.parent.mkdir(parents=True, exist_ok=True)
        payload = json.dumps(points_data, ensure_ascii=False, separators=(",", ":")) + "\n"
        target.write_text(payload, encoding="utf-8", newline="\n")
        block["climate-points.json"] = {
            "file": "maps/climate/climate-points.json",
            "bytes": len(payload.encode("utf-8")),
            "mode": "grid", "nx": nx, "ny": ny,
            "source": "mesh-nearest-center"}
    # Опционально: mesh-форма отдельно (не подменяет контрактный файл).
    mesh_points_block = write_climate_points_mesh(maps, mesh_obj, climate)
    if mesh_points_block:
        block["climate-points-mesh.json"] = mesh_points_block

    # Сводка слоёв (id/order/файл) для отчёта и воспроизводимости overlay-записей.
    layers_doc = {"schema": "planet.climate-layers/1", "mode": "mesh",
                  "layers": [{k: layer[k] for k in
                              ("id", "label", "group", "order", "file")}
                             for layer in layers]}
    layers_target = maps / "climate" / "layers.json"
    layers_text = json.dumps(layers_doc, ensure_ascii=False, separators=(",", ":")) + "\n"
    layers_target.write_text(layers_text, encoding="utf-8", newline="\n")
    block["layers.json"] = {"file": "maps/climate/layers.json",
                            "bytes": len(layers_text.encode("utf-8")),
                            "layers": len(layers)}
    return block, layers


# ── растровый путь: запись файлов и слоёв (совместимость) ───────────────────


def write_climate_polygons(maps, params, climate: dict, palette=None) -> tuple[dict, list]:
    """Записывает полигональные слои климата и возвращает (блок отчёта, слои).

    Если `climate["mesh_mode"] == "polygon"` (вход — mesh-выход конвейера),
    работает нативный путь `write_climate_polygons_mesh` (регионы Mesh).
    Иначе — прежний растровый путь по сетке центров ячеек.
    """
    if isinstance(climate, dict) and climate.get("mesh_mode") == "polygon":
        return write_climate_polygons_mesh(maps, params, climate)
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
    океане/море), когда карта климата обрезана по суше. Растровая форма.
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
        "schema": POINTS_SCHEMA,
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


def _sample_points(field2d: np.ndarray, lat_pts: np.ndarray, lon_pts: np.ndarray) -> np.ndarray:
    """Bilinear-sample a regular lat/lon field at given latitude/longitude points.

    Args:
        field2d: 2D array shaped (ny, nx) on a regular equirectangular grid.
        lat_pts: 1D latitudes in degrees.
        lon_pts: 1D longitudes in degrees.

    Returns:
        2D array shaped (len(lat_pts), len(lon_pts)) with sampled values.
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


def node_grid(field2d: np.ndarray) -> list[list[float]]:
    """Return field values sampled at regular grid-node corners.

    Produces an (ny+1) x (nx+1) node lattice aligned to the source field,
    used by contour/mesh helpers that need cell-corner values.
    """
    src = np.asarray(field2d)
    ny, nx = src.shape
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    return _sample_points(src, lats, lons).tolist()
