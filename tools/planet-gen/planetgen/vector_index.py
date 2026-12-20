"""Пространственный индекс векторных объектов (VF-Q5).

Сеточный пространственный хэш без внешних зависимостей (только stdlib + numpy):
корзина по грубой lon/lat сетке -> список featureId; точный point-in-polygon
тест выполняется только по кандидатам из корзины. Для грубых полигонов
дополнительно используется bbox-фильтр.

Это прагматичная замена R-tree: на масштабе планеты с шагом корзины ~4°
даёт O(1) кандидатов на запрос и точный ответ. R-tree можно добавить позже,
если сеточный хэш перестанет успевать (VF-Q5, решение владельца 2026-12-20).
"""
from __future__ import annotations

import math
from typing import Any, Iterable

CELL_DEG = 4.0  # размер корзины в градусах


def _lonlat_bbox(geometry: dict) -> tuple[float, float, float, float] | None:
    """bbox геометрии в lon/lat: (minlon, minlat, maxlon, maxlat)."""
    coords: list[tuple[float, float]] = []

    def walk(node: Any) -> None:
        if isinstance(node, (list, tuple)):
            if (len(node) >= 2 and isinstance(node[0], (int, float))
                    and isinstance(node[1], (int, float))):
                coords.append((float(node[0]), float(node[1])))
            else:
                for item in node:
                    walk(item)

    walk(geometry.get("coordinates"))
    if not coords:
        return None
    lons = [c[0] for c in coords]
    lats = [c[1] for c in coords]
    return min(lons), min(lats), max(lons), max(lats)


def _point_in_ring(lon: float, lat: float, ring: list) -> bool:
    """Луч-пересечение (ray casting) для одного кольца [[lon,lat], ...]."""
    inside = False
    n = len(ring)
    if n < 3:
        return False
    j = n - 1
    for i in range(n):
        xi, yi = float(ring[i][0]), float(ring[i][1])
        xj, yj = float(ring[j][0]), float(ring[j][1])
        if ((yi > lat) != (yj > lat)) and \
                (lon < (xj - xi) * (lat - yi) / ((yj - yi) or 1e-12) + xi):
            inside = not inside
        j = i
    return inside


def _ring_contains(lon: float, lat: float, ring: list) -> bool:
    if not ring or len(ring) < 3:
        return False
    if not _point_in_ring(lon, lat, ring):
        return False
    return True


def geometry_contains_point(geometry: dict, lon: float, lat: float) -> bool:
    """Содержит ли GeoJSON-геометрия точку (lon, lat).

    Полигоны: внешнее кольцо содержит и ни одно внутреннее (дырка) — нет.
    MultiPolygon: любой полигон. Линии/точки: точное совпадение не ищется
    (для них пространственный запрос по близости делает bbox-корзина).
    """
    gtype = geometry.get("type")
    coords = geometry.get("coordinates") or []
    if gtype == "Polygon":
        if not coords:
            return False
        if not _ring_contains(lon, lat, coords[0]):
            return False
        for hole in coords[1:]:
            if _ring_contains(lon, lat, hole):
                return False
        return True
    if gtype == "MultiPolygon":
        for polygon in coords:
            if not polygon:
                continue
            if _ring_contains(lon, lat, polygon[0]):
                in_hole = any(_ring_contains(lon, lat, h) for h in polygon[1:])
                if not in_hole:
                    return True
        return False
    if gtype == "Point":
        return bool(coords) and abs(float(coords[0]) - lon) < 1e-9 and abs(float(coords[1]) - lat) < 1e-9
    if gtype == "MultiPoint":
        return any(abs(float(p[0]) - lon) < 1e-9 and abs(float(p[1]) - lat) < 1e-9 for p in coords)
    # LineString / MultiLineString: попадание в корзину уже достаточно для кандидата;
    # точное расстояние до линии здесь не считается — возвращаем False, чтобы не было
    # ложных срабатываний «точка внутри линии».
    return False


class VectorIndex:
    """Сеточный пространственный индекс по vector-feature records."""

    def __init__(self, cell_deg: float = CELL_DEG):
        self.cell_deg = cell_deg
        self._buckets: dict[tuple[int, int], list[str]] = {}
        self._bbox: dict[str, tuple[float, float, float, float]] = {}
        self._geometry: dict[str, dict] = {}

    def _cells_for_bbox(self, bbox: tuple[float, float, float, float]) -> Iterable[tuple[int, int]]:
        minlon, minlat, maxlon, maxlat = bbox
        step = self.cell_deg
        i0 = int(math.floor((minlon + 180.0) / step))
        i1 = int(math.floor((maxlon + 180.0) / step))
        j0 = int(math.floor((minlat + 90.0) / step))
        j1 = int(math.floor((maxlat + 90.0) / step))
        for j in range(j0, j1 + 1):
            for i in range(i0, i1 + 1):
                yield (i, j)

    def add(self, record: dict) -> None:
        rid = record.get("recordId")
        geom = record.get("geometry")
        if not rid or not isinstance(geom, dict):
            return
        bbox = _lonlat_bbox(geom)
        if bbox is None:
            return
        self._bbox[rid] = bbox
        self._geometry[rid] = geom
        for cell in self._cells_for_bbox(bbox):
            self._buckets.setdefault(cell, []).append(rid)

    def build(self, records: Iterable[dict]) -> "VectorIndex":
        for record in records:
            self.add(record)
        return self

    def query_candidates(self, lon: float, lat: float) -> list[str]:
        """featureId-кандидаты из корзины точки (без точной проверки)."""
        i = int(math.floor((lon + 180.0) / self.cell_deg))
        j = int(math.floor((lat + 90.0) / self.cell_deg))
        return list(self._buckets.get((i, j), ()))

    def query_point(self, lon: float, lat: float) -> list[str]:
        """featureId, чья геометрия содержит точку (lon, lat)."""
        out: list[str] = []
        seen: set[str] = set()
        for rid in self.query_candidates(lon, lat):
            if rid in seen:
                continue
            seen.add(rid)
            bbox = self._bbox.get(rid)
            if bbox and not (bbox[0] <= lon <= bbox[2] and bbox[1] <= lat <= bbox[3]):
                continue
            geom = self._geometry.get(rid)
            if geom and geometry_contains_point(geom, lon, lat):
                out.append(rid)
        return out
