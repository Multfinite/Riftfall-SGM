"""Слияние связных ячеек одного класса в регионы (T05, полигональный меш).

Зона модуля (карта ПВУ §3, `docs/plans/polygonal-climate-transition-map.md`):
нативные полигоны классов климата без изополос — связные компоненты ячеек с
одинаковым кодом по графу соседей `Mesh` (`Cell.neighbors`). Модуль не считает
климатические поля (это `classify.py`) и не меняет геометрию меша: он читает
`Cell.id/neighbors/area_m2/center_lon/center_lat/polygon` и возвращает регионы.

## Конвенции (детерминизм)

1. **Порядок обхода.** Ячейки `0..N−1` просматриваются по возрастанию; при
   встрече непосещённой ячейки запускается обход (стек) её связной компоненты
   по рёбрам графа, проходя только по соседям с тем же целым кодом класса.
   Соседи в строке могут быть в любом порядке — множество компоненты от этого
   не зависит; список `cells` региона сортируется по возрастанию.
2. **Порядок регионов.** Регионы упорядочены по минимальному `cell_id`
   (он же порядок обнаружения при обходе `0..N−1`); `id` региона —
   последовательный `0..R−1`. При `min_cells > 1` компоненты меньше порога
   отбрасываются, оставшиеся перенумеровываются в том же порядке.
3. **Площадь.** `area_m2` = сумма `Cell.area_m2` ячеек региона (порядок
   суммирования — возрастание `cell_id`, `math.fsum`).
4. **Центр.** `center = {"lon", "lat"}` — нормированное среднее единичных
   векторов центров ячеек с весами площадей (сферический центроид); для
   региона на шве ±180° долгота нормализуется в `[-180, 180)`.
5. **Полигон.** `polygon` — GeoJSON `MultiPolygon` региона: куски-полигоны
   его ячеек (`Cell.polygon`) в порядке возрастания `cell_id` и порядке кусков
   меша. Внутренние границы соседних ячеек не растворяются: кольца берутся
   из меша без изменений, поэтому сохраняются точная разрезка шва ±180° и
   полярные замыкания T02, а сумма площадей кусков равна площади региона.
   `cells` — логический состав региона (round-trip регион → множество ячеек).
6. **Идемпотентность.** Повторный вызов на тех же входных данных даёт равный
   результат; если развернуть `class_code` регионов обратно в поле ячеек и
   вызвать `build_regions` снова, разбиение и порядок регионов совпадут.

## Основные функции

- `build_regions(mesh, codes, *, include_polygons=True, min_cells=1)` —
  список регионов-словарей `{"id", "class_code", "min_cell_id", "cells",
  "n_cells", "area_m2", "center": {"lon", "lat"}, "polygon"}`.
- `merge_regions` — псевдоним `build_regions`.
- `region_labels(regions, n_cells)` — обратное разворачивание: массив
  `(N,) int64` с `id` региона для каждой ячейки (`-1` — не покрыта, возможно
  только при `min_cells > 1`).

Зависимости — stdlib + numpy (инвариант проекта, контракт §5).
"""

from __future__ import annotations

import math

import numpy as np

REGIONS_SCHEMA = "planet.climate-regions/1"
REGIONS_VERSION = 1

__all__ = [
    "REGIONS_SCHEMA", "REGIONS_VERSION",
    "build_regions", "merge_regions", "region_labels",
]


def _mesh_cells(mesh) -> list:
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("regions: mesh без атрибута cells")
    cells = list(cells)
    if not cells:
        raise ValueError("regions: список ячеек меша пуст")
    for i, cell in enumerate(cells):
        cid = getattr(cell, "id", None)
        if cid != i:
            raise ValueError(
                f"regions: mesh.cells[{i}].id={cid!r} != {i} "
                "(контракт: id = индекс ячейки)")
    return cells


def _mesh_neighbors(cells: list) -> list[list[int]]:
    """Соседи ячеек как список отсортированных списков; проверка графа."""
    n = len(cells)
    rows: list[list[int]] = []
    for i, cell in enumerate(cells):
        try:
            raw_row = list(cell.neighbors)
        except (TypeError, AttributeError) as exc:
            raise ValueError(
                f"regions: mesh.cells[{i}].neighbors некорректен") from exc
        seen: set[int] = set()
        row: list[int] = []
        for raw in raw_row:
            try:
                j = int(raw)
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    f"regions: neighbors[{i}] содержит нецелое {raw!r}") from exc
            if j != raw or j < 0 or j >= n:
                raise ValueError(
                    f"regions: neighbors[{i}] индекс {raw!r} вне [0, {n - 1}]")
            if j == i:
                raise ValueError(
                    f"regions: neighbors[{i}] содержит собственный id {i}")
            if j in seen:
                raise ValueError(
                    f"regions: neighbors[{i}] содержит дубль {j}")
            seen.add(j)
            row.append(j)
        row.sort()
        rows.append(row)
    for i, row in enumerate(rows):
        for j in row:
            if i not in rows[j]:
                raise ValueError(
                    f"regions: граф соседей несимметричен: ({i}, {j})")
    return rows


def _cell_metrics(cells: list) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Проверенные площади и центры ячеек: `(areas, lats, lons)`."""
    n = len(cells)
    areas = np.empty(n, dtype=float)
    lats = np.empty(n, dtype=float)
    lons = np.empty(n, dtype=float)
    for i, cell in enumerate(cells):
        try:
            a = float(cell.area_m2)
            lat = float(cell.center_lat)
            lon = float(cell.center_lon)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(
                f"regions: mesh.cells[{i}] area_m2/center_lat/center_lon "
                "некорректны") from exc
        if not math.isfinite(a) or a <= 0.0:
            raise ValueError(
                f"regions: mesh.cells[{i}].area_m2={a}: ожидается конечное > 0")
        if not (math.isfinite(lat) and math.isfinite(lon)):
            raise ValueError(
                f"regions: mesh.cells[{i}] center_lat/center_lon не конечны")
        if lat < -90.0 or lat > 90.0:
            raise ValueError(
                f"regions: mesh.cells[{i}].center_lat={lat} вне [-90, 90]")
        areas[i] = a
        lats[i] = lat
        lons[i] = lon
    return areas, lats, lons


def _copy_polygon(polygon, cell_id: int) -> list:
    """Глубокая копия MultiPolygon-координат ячейки с проверкой структуры."""
    if not isinstance(polygon, list) or not polygon:
        raise ValueError(
            f"regions: mesh.cells[{cell_id}].polygon пуст/не список")
    out = []
    for piece in polygon:
        if not isinstance(piece, list) or not piece:
            raise ValueError(
                f"regions: mesh.cells[{cell_id}].polygon — пустой кусок")
        out_piece = []
        for ring in piece:
            if not isinstance(ring, list) or len(ring) < 4:
                raise ValueError(
                    f"regions: mesh.cells[{cell_id}].polygon — контур короче 4")
            out_ring = []
            for pt in ring:
                if not isinstance(pt, (list, tuple)) or len(pt) < 2:
                    raise ValueError(
                        f"regions: mesh.cells[{cell_id}].polygon — точка "
                        "не [lon, lat]")
                lon = float(pt[0])
                lat = float(pt[1])
                if not (math.isfinite(lon) and math.isfinite(lat)):
                    raise ValueError(
                        f"regions: mesh.cells[{cell_id}].polygon — "
                        "неконечные координаты")
                out_ring.append([lon, lat])
            if (out_ring[0][0] != out_ring[-1][0]
                    or out_ring[0][1] != out_ring[-1][1]):
                raise ValueError(
                    f"regions: mesh.cells[{cell_id}].polygon — контур "
                    "не замкнут")
            out_piece.append(out_ring)
        out.append(out_piece)
    return out


def _normalize_lon(lon: float) -> float:
    v = (float(lon) + 180.0) % 360.0 - 180.0
    if v == 180.0:
        v = -180.0
    return v


def _region_center(cell_ids: list[int], areas: np.ndarray,
                   lats: np.ndarray, lons: np.ndarray) -> dict:
    """Сферический центроид региона (среднее единичных векторов, вес — площадь)."""
    sx = sy = sz = 0.0
    for i in cell_ids:
        lat_r = math.radians(float(lats[i]))
        lon_r = math.radians(float(lons[i]))
        cl = math.cos(lat_r)
        w = float(areas[i])
        sx += w * cl * math.cos(lon_r)
        sy += w * cl * math.sin(lon_r)
        sz += w * math.sin(lat_r)
    norm = math.sqrt(sx * sx + sy * sy + sz * sz)
    if norm <= 0.0:
        # вырожденный случай: противоположные векторы — берём первую ячейку
        first = cell_ids[0]
        return {"lon": _normalize_lon(float(lons[first])),
                "lat": float(lats[first])}
    x, y, z = sx / norm, sy / norm, sz / norm
    lon = _normalize_lon(math.degrees(math.atan2(y, x)))
    lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
    return {"lon": float(lon), "lat": float(lat)}


def build_regions(mesh, codes, *, include_polygons: bool = True,
                  min_cells: int = 1) -> list[dict]:
    """Слить связные ячейки одного класса в регионы по графу соседей Mesh.

    Параметры:
    - `mesh` — `Mesh` (или совместимый объект с `cells: Cell`);
    - `codes` — целочисленное поле классов `(N,)` (например, коды Кёппена
      `classify.classify_cells(...)["koppen"]` или `biome_id`);
    - `include_polygons` — включать в регион `polygon` (MultiPolygon из
      `Cell.polygon` ячеек); при `False` ключ `polygon` опускается;
    - `min_cells` — минимальное число ячеек региона (компоненты меньше
      отбрасываются; `id` оставшихся перенумеровываются `0..R−1`).

    Возврат: список словарей региона в детерминированном порядке по
    минимальному `cell_id`:
    `id`, `class_code`, `min_cell_id`, `cells` (возрастающий список id),
    `n_cells`, `area_m2`, `center` (`{"lon", "lat"}`, градусы), `polygon`
    (GeoJSON MultiPolygon `[[[[lon, lat], ...]]]`, если включён).
    Входные данные и `Mesh` не изменяются.
    """
    cells = _mesh_cells(mesh)
    n = len(cells)
    if not isinstance(min_cells, (int, np.integer)) or int(min_cells) < 1:
        raise ValueError(f"min_cells={min_cells!r}: ожидается целое >= 1")
    min_cells = int(min_cells)
    code_arr = np.asarray(codes)
    if code_arr.ndim != 1 or code_arr.shape[0] != n:
        raise ValueError(
            f"codes: ожидается форма ({n},), получено {code_arr.shape}")
    if not np.issubdtype(code_arr.dtype, np.integer):
        raise ValueError(
            f"codes: ожидается целочисленный dtype, получено {code_arr.dtype}")
    code_list = [int(v) for v in code_arr.tolist()]
    neighbors = _mesh_neighbors(cells)
    areas, lats, lons = _cell_metrics(cells)

    polygons: list | None = None
    if include_polygons:
        polygons = [_copy_polygon(cell.polygon, i)
                    for i, cell in enumerate(cells)]

    regions: list[dict] = []
    visited = np.zeros(n, dtype=bool)
    for start in range(n):
        if visited[start]:
            continue
        klass = code_list[start]
        visited[start] = True
        stack = [start]
        comp: list[int] = []
        while stack:
            u = stack.pop()
            comp.append(u)
            for v in neighbors[u]:
                if not visited[v] and code_list[v] == klass:
                    visited[v] = True
                    stack.append(v)
        comp.sort()
        if len(comp) < min_cells:
            continue
        region_id = len(regions)
        region = {
            "id": int(region_id),
            "class_code": int(klass),
            "min_cell_id": int(comp[0]),
            "cells": [int(c) for c in comp],
            "n_cells": int(len(comp)),
            "area_m2": float(math.fsum(float(areas[i]) for i in comp)),
            "center": _region_center(comp, areas, lats, lons),
        }
        if include_polygons:
            poly: list = []
            assert polygons is not None
            for cid in comp:
                poly.extend(polygons[cid])
            region["polygon"] = poly
        regions.append(region)
    return regions


merge_regions = build_regions


def region_labels(regions, n_cells: int) -> np.ndarray:
    """Развернуть регионы обратно в поле `id` региона по ячейкам `(N,) int64`.

    Ячейка получает `id` региона; ячейки, не покрытые регионами (например,
    отброшенные `min_cells > 1`), получают `-1`. Дубли/выход за границы —
    `ValueError`. Обратная операция к `build_regions(..., include_polygons=False)`.
    """
    if not isinstance(n_cells, (int, np.integer)) or int(n_cells) < 0:
        raise ValueError(f"n_cells={n_cells!r}: ожидается целое >= 0")
    n = int(n_cells)
    out = np.full(n, -1, dtype=np.int64)
    seen_ids: set[int] = set()
    for pos, region in enumerate(regions):
        try:
            rid = int(region["id"])
            cells = list(region["cells"])
        except (KeyError, TypeError, ValueError) as exc:
            raise ValueError(
                f"regions[{pos}]: ожидается словарь с id и cells") from exc
        if rid in seen_ids:
            raise ValueError(f"regions[{pos}]: дубль id региона {rid}")
        seen_ids.add(rid)
        for raw in cells:
            try:
                cid = int(raw)
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    f"regions[{pos}].cells содержит нецелое {raw!r}") from exc
            if cid != raw or cid < 0 or cid >= n:
                raise ValueError(
                    f"regions[{pos}].cells: id {raw!r} вне [0, {n - 1}]")
            if out[cid] != -1:
                raise ValueError(
                    f"regions[{pos}].cells: ячейка {cid} уже в другом регионе")
            out[cid] = rid
    return out
