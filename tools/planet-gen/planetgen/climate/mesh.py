"""Полигональная сетка климата (контракт `planet.climate-mesh/1`).

Реализация T02: генератор адаптивной икосаэдрической геосетки, граф соседей,
барицентрические двойники-полигоны (с разрезкой по шву ±180°), площади и центры,
поиск ячейки по (lat, lon), сериализация npz/JSON, поля по ячейкам и валидация.

Стратегия сетки (решение спайка T01, см. `docs/contracts/climate-mesh-contract.md`
§1): база — триангуляция икосаэдра частоты `freq` (~1° при 64), сгущение —
красно-зелёное уточнение треугольников (`refine_levels`, `refine_threshold`) по
скору `refine_scores`/`refine_field`, без T-стыков.

- Ячейки — барицентрические двойники вершин триангуляции: граница проходит по
  серединам рёбер и центроидам треугольников попеременно; центр = вершина.
- Площадь ячейки = 1/3 суммы телесных углов инцидентных треугольников; сумма
  по всем ячейкам точно равна 4π·R².
- Рёбра графа двойника нормализованы `a < b`, знак потока «от a к b».

Слой не знает о стадиях климата и не считает поля; допустимые зависимости —
только stdlib и numpy. Выбор решателя T06 зафиксирован контрактом:
собственный CG на numpy (`SOLVER_DECISION = "own-cg"`), без scipy.
"""

from __future__ import annotations

import json
import math
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Mapping

import numpy as np

# ── константы формата и стратегии (контракт §3) ─────────────────────────────
SCHEMA = "planet.climate-mesh/1"
VERSION = 1

GRID_STRATEGY = "icosahedral_geodesic"  # выбор спайка T01
DEFAULT_RADIUS_KM = 6371.0
DEFAULT_FREQ = 64
DEFAULT_REFINE_LEVELS = 2
DEFAULT_REFINE_THRESHOLD = 0.85

LOOKUP_METHOD = "spherical-point-in-polygon"
NEAREST_METHOD = "nearest-center"
TIE_RULE = "min-cell-id"
INDEX_BIN_DEG = 5.0
AREA_REL_TOL = 1e-9

SOLVER_DECISION = "own-cg"  # T06: собственный CG на numpy, без scipy

FIELD_DTYPES = ("float64", "uint8")

_FOUR_PI = 4.0 * math.pi
_DEG = math.pi / 180.0
_FIELD_NAME_RE = re.compile(r"^[a-z0-9_]+$")
_BOUNDARY_EPS = 1e-9  # рад, порог «точка на границе» (контракт §3.1)


@dataclass(frozen=True)
class Cell:
    """Ячейка-полигон меша (`planet.climate-mesh/1`, контракт §2.1).

    Поля:
    - `id`: индекс ячейки 0..N−1 (стабилен в рамках меша);
    - `center_lon`, `center_lat`: центр (вершина триангуляции) в градусах,
      `lon ∈ [-180, 180)`, `lat ∈ [-90, 90]`, внутри полигона ячейки;
    - `area_m2`: площадь сферической ячейки, м² (> 0);
    - `polygon`: координаты GeoJSON `MultiPolygon` (список кусков-полигонов
      `[[[ring]]]`, каждый кусок — один замкнутый внешний контур
      `ring = [[lon, lat], ...]` без дыр; куски при пересечении шва ±180°
      лежат в `lon ∈ [-180, 180]`);
    - `neighbors`: индексы смежных ячеек, отсортированы по возрастанию,
      без дублей и без собственного `id` (длина ≥ 3).
    """

    id: int
    center_lon: float
    center_lat: float
    area_m2: float
    polygon: list = field(default_factory=list)
    neighbors: list[int] = field(default_factory=list)


@dataclass(frozen=True)
class Edge:
    """Ребро графа двойника между ячейками `a < b` (контракт §2.2).

    - `length_m`: расстояние между центрами ячеек по большой окружности, м;
    - `shared_length_m`: длина общей дуальной границы ячеек (середина ребра →
      центроид 1 + середина ребра → центроид 2), м.
    Знак потока по ребру фиксирован: положителен «от a к b».
    """

    a: int
    b: int
    length_m: float
    shared_length_m: float


@dataclass
class Mesh:
    """Полигональная сетка климата (`planet.climate-mesh/1`)."""

    radius_m: float
    strategy: str = GRID_STRATEGY
    params: dict = field(default_factory=dict)
    cells: list[Cell] = field(default_factory=list)
    edges: list[Edge] = field(default_factory=list)
    # (N,3) единичные векторы центров — кэш; может быть None до сборки/загрузки.
    centers_xyz: np.ndarray | None = None
    # Кэш индекса поиска (бины/bbox); не сериализуется.
    _index: Any = field(default=None, repr=False, compare=False)

    # ── тривиальные аксессоры ───────────────────────────────────────────────
    @property
    def n_cells(self) -> int:
        """Число ячеек N = len(cells)."""
        return len(self.cells)

    @property
    def n_edges(self) -> int:
        """Число рёбер E = len(edges)."""
        return len(self.edges)

    def neighbors(self, i: int) -> list[int]:
        """Соседи ячейки `i` (копия списка; порядок возрастающий, §2.1)."""
        return list(self.cells[i].neighbors)

    # ── геометрия/поиск (контракт §3.1) ─────────────────────────────────────
    def _ensure_centers_xyz(self) -> np.ndarray:
        if self.centers_xyz is None:
            if self.cells:
                lon = np.array([c.center_lon for c in self.cells], dtype=np.float64)
                lat = np.array([c.center_lat for c in self.cells], dtype=np.float64)
                self.centers_xyz = _xyz_from_lonlat(lon, lat)
            else:
                self.centers_xyz = np.zeros((0, 3), dtype=np.float64)
        return self.centers_xyz

    def _ensure_index(self) -> dict:
        idx = self._index
        if idx is None:
            idx = _build_lookup_index(self)
            self._index = idx
        return idx

    def cell_index(self, lat: float, lon: float) -> int:
        """Ячейка, содержащая точку (lat, lon), градусы (контракт §3.1).

        Семантика: нормализация lon в [-180, 180), полюса ±90 и шов ±180 —
        одна физическая точка; сферический point-in-polygon по кольцу
        ячейки с ускорением по бинам; граница/ничья → минимальный `id`;
        fallback — `nearest_center_index`. Детерминирован.
        """
        if not self.cells:
            raise ValueError("cell_index: пустой меш")
        lat = float(lat)
        lon = float(lon)
        if not math.isfinite(lat) or not math.isfinite(lon):
            raise ValueError("cell_index: lat/lon должны быть конечными")
        if lat < -90.0 or lat > 90.0:
            raise ValueError(f"cell_index: lat вне [-90, 90]: {lat}")
        lon = _normalize_lon(lon)
        q = _xyz_scalar(lon, lat)

        idx = self._ensure_index()
        lat_i = int(math.floor((max(-90.0, min(90.0, lat)) + 90.0)
                               / INDEX_BIN_DEG))
        lat_i = max(0, min(idx["n_lat"] - 1, lat_i))
        lon_i = int(math.floor((lon + 180.0) / INDEX_BIN_DEG))
        lon_i = max(0, min(idx["n_lon"] - 1, lon_i))
        entry = idx["bins"].get((lat_i, lon_i))
        if entry is not None:
            hit = _lookup_in_bin(entry, idx, q)
            if hit is not None:
                return hit
        # численный fallback (не должен срабатывать на корректном меше)
        return self.nearest_center_index(lat, lon)

    def nearest_center_index(self, lat: float, lon: float) -> int:
        """Ячейка с ближайшим центром (контракт §3.1).

        Максимум скалярного произведения единичного вектора точки на центры;
        ничья → меньший `id`. Быстрый вспомогательный путь для сэмплирования
        T03 и fallback `cell_index`.
        """
        if not self.cells:
            raise ValueError("nearest_center_index: пустой меш")
        lat = float(lat)
        lon = float(lon)
        if not math.isfinite(lat) or not math.isfinite(lon):
            raise ValueError("nearest_center_index: lat/lon должны быть конечными")
        if lat < -90.0 or lat > 90.0:
            raise ValueError(f"nearest_center_index: lat вне [-90, 90]: {lat}")
        q = _xyz_scalar(_normalize_lon(lon), lat)
        dots = self._ensure_centers_xyz() @ q
        return int(np.argmax(dots))  # первый максимум = меньший id

    # ── сериализация (контракт §4.1) ────────────────────────────────────────
    def to_dict(self, *, include_polygons: bool = True,
                fields: Mapping[str, np.ndarray] | None = None) -> dict:
        """Логическое JSON-представление `planet.climate-mesh/1` (§4.1)."""
        n = len(self.cells)
        e = len(self.edges)
        field_doc: dict = {}
        if fields:
            for name, arr in fields.items():
                a = _validate_field_array(name, arr, n)
                field_doc[name] = {
                    "dtype": str(a.dtype),
                    "values": a.tolist(),
                }
        cells_doc = []
        for c in self.cells:
            item: dict[str, Any] = {
                "id": int(c.id),
                "center": {"lon": float(c.center_lon),
                           "lat": float(c.center_lat)},
                "areaM2": float(c.area_m2),
            }
            if include_polygons:
                item["polygon"] = _polygon_to_json(c.polygon)
            item["neighbors"] = [int(v) for v in c.neighbors]
            cells_doc.append(item)
        edges_doc = [
            {"a": int(ed.a), "b": int(ed.b),
             "lengthM": float(ed.length_m),
             "sharedLengthM": float(ed.shared_length_m)}
            for ed in self.edges
        ]
        body: dict[str, Any] = {"radiusKm": float(self.radius_m) / 1000.0}
        if self.strategy:
            body["strategy"] = self.strategy
        if self.params:
            body["params"] = _jsonable(self.params)
        return {
            "schema": SCHEMA,
            "version": VERSION,
            "body": body,
            "counts": {"cells": n, "edges": e,
                       "faces": _n_faces(n)},
            "cells": cells_doc,
            "edges": edges_doc,
            "index": {"method": LOOKUP_METHOD, "binDeg": INDEX_BIN_DEG},
            "fields": field_doc,
        }

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> "Mesh":
        """Обратное чтение логического JSON-представления (§4.1)."""
        if not isinstance(data, Mapping):
            raise ValueError("from_dict: ожидается отображение")
        if data.get("schema") != SCHEMA:
            raise ValueError(
                f"from_dict: schema должна быть {SCHEMA!r}, "
                f"получено {data.get('schema')!r}")
        if "version" not in data:
            raise ValueError("from_dict: отсутствует обязательное поле version")
        version = data.get("version")
        if not isinstance(version, (int, np.integer)) or int(version) != VERSION:
            raise ValueError(
                f"from_dict: неподдерживаемая версия {version!r}")
        body = data.get("body")
        if not isinstance(body, Mapping) or "radiusKm" not in body:
            raise ValueError("from_dict: отсутствует body.radiusKm")
        radius_km = float(body["radiusKm"])
        if not math.isfinite(radius_km) or radius_km <= 0.0:
            raise ValueError("from_dict: body.radiusKm должно быть > 0")
        cells_raw = data.get("cells")
        edges_raw = data.get("edges")
        if not isinstance(cells_raw, list):
            raise ValueError("from_dict: отсутствует список cells")
        if not isinstance(edges_raw, list):
            raise ValueError("from_dict: отсутствует список edges")

        cells: list[Cell] = []
        for pos, raw in enumerate(cells_raw):
            if not isinstance(raw, Mapping):
                raise ValueError(f"from_dict: cells[{pos}] не объект")
            for key in ("id", "center", "areaM2", "neighbors"):
                if key not in raw:
                    raise ValueError(
                        f"from_dict: cells[{pos}] без обязательного поля {key!r}")
            center = raw["center"]
            if (not isinstance(center, Mapping)
                    or "lon" not in center or "lat" not in center):
                raise ValueError(f"from_dict: cells[{pos}].center без lon/lat")
            # F01/V01: polygon опционален при include_polygons=False (round-trip);
            # отсутствие полигона допустимо (nearest-center всё ещё работает).
            poly = _polygon_from_json(raw["polygon"], pos) if "polygon" in raw else []
            nbrs = [int(v) for v in raw["neighbors"]]
            cells.append(Cell(
                id=int(raw["id"]),
                center_lon=float(center["lon"]),
                center_lat=float(center["lat"]),
                area_m2=float(raw["areaM2"]),
                polygon=poly,
                neighbors=nbrs,
            ))
        edges: list[Edge] = []
        for pos, raw in enumerate(edges_raw):
            if not isinstance(raw, Mapping):
                raise ValueError(f"from_dict: edges[{pos}] не объект")
            for key in ("a", "b", "lengthM", "sharedLengthM"):
                if key not in raw:
                    raise ValueError(
                        f"from_dict: edges[{pos}] без обязательного поля {key!r}")
            edges.append(Edge(
                a=int(raw["a"]), b=int(raw["b"]),
                length_m=float(raw["lengthM"]),
                shared_length_m=float(raw["sharedLengthM"]),
            ))
        mesh = cls(
            radius_m=radius_km * 1000.0,
            strategy=str(body.get("strategy", GRID_STRATEGY)),
            params=dict(body.get("params", {}) or {}),
            cells=cells,
            edges=edges,
        )
        mesh._ensure_centers_xyz()
        return mesh

    # ── валидация (контракт §3.2) ───────────────────────────────────────────
    def validate(self) -> dict:
        """Отчёт проверки инвариантов меша (контракт §3.2)."""
        n = len(self.cells)
        e = len(self.edges)
        ids_ok = all(isinstance(c.id, (int, np.integer)) and int(c.id) == i
                     for i, c in enumerate(self.cells))
        # размеры и соседи
        nb_counts = [len(c.neighbors) for c in self.cells]
        neighbors_min = min(nb_counts) if nb_counts else 0
        neighbors_max = max(nb_counts) if nb_counts else 0
        neighbors_mean = (float(sum(nb_counts)) / n) if n else 0.0
        cells_lt3 = sum(1 for k in nb_counts if k < 3)

        neighbors_symmetric = True
        pair_set: set[tuple[int, int]] = set()
        for i, c in enumerate(self.cells):
            nbrs = list(c.neighbors)
            if any((not isinstance(v, (int, np.integer))) for v in nbrs):
                neighbors_symmetric = False
                continue
            nbrs_i = [int(v) for v in nbrs]
            if nbrs_i != sorted(set(nbrs_i)) or i in nbrs_i:
                neighbors_symmetric = False
            for j in nbrs_i:
                if j < 0 or j >= n:
                    neighbors_symmetric = False
                    continue
                pair_set.add((i, j) if i < j else (j, i))
        if neighbors_symmetric:
            for i, c in enumerate(self.cells):
                for j in c.neighbors:
                    if int(i) not in self.cells[int(j)].neighbors:
                        neighbors_symmetric = False
                        break
                if not neighbors_symmetric:
                    break

        # рёбра
        edge_orientation_ok = True
        edge_pairs: list[tuple[int, int]] = []
        prev_pair = None
        for ed in self.edges:
            try:
                a, b = int(ed.a), int(ed.b)
            except Exception:
                edge_orientation_ok = False
                continue
            if not (0 <= a < b < n):
                edge_orientation_ok = False
            pair = (a, b)
            if prev_pair is not None and pair <= prev_pair:
                edge_orientation_ok = False
            prev_pair = pair
            edge_pairs.append(pair)
        if len(set(edge_pairs)) != len(edge_pairs):
            edge_orientation_ok = False
        edge_set = set(edge_pairs)
        edges_match_cells = (edge_set == pair_set
                             and len(edge_pairs) == len(pair_set))
        if edges_match_cells:
            # длины должны быть положительными и конечными
            for ed in self.edges:
                try:
                    l_m = float(ed.length_m)
                    sh_m = float(ed.shared_length_m)
                except Exception:
                    edges_match_cells = False
                    break
                if (not math.isfinite(l_m) or not math.isfinite(sh_m)
                        or l_m <= 0.0 or sh_m <= 0.0):
                    edges_match_cells = False
                    break

        # площади
        try:
            area_sum = float(sum(float(c.area_m2) for c in self.cells))
            areas_ok = all(math.isfinite(float(c.area_m2))
                           and float(c.area_m2) > 0.0 for c in self.cells)
        except Exception:
            area_sum = float("nan")
            areas_ok = False
        sphere_area = _FOUR_PI * float(self.radius_m) ** 2
        area_rel_error = (abs(area_sum - sphere_area) / sphere_area
                          if (sphere_area > 0 and math.isfinite(area_sum))
                          else float("inf"))

        # полигоны и центры
        polygons_ok = True
        centers_inside = True
        sample_step = 1 if n <= 3000 else max(1, n // 3000)
        for i, c in enumerate(self.cells):
            if i % sample_step == 0:
                if not _center_inside_polygon(c, check_valid=areas_ok):
                    centers_inside = False
        polygons_ok = True
        if areas_ok:
            for c in self.cells:
                ok_poly, _ring_area_sr = _check_cell_polygon(c, self.radius_m)
                if not ok_poly:
                    polygons_ok = False
                    break
        else:
            polygons_ok = False

        area_ok = (math.isfinite(area_rel_error)
                   and area_rel_error <= AREA_REL_TOL)
        ok = bool(ids_ok and area_ok and cells_lt3 == 0
                  and neighbors_symmetric and edge_orientation_ok
                  and edges_match_cells and polygons_ok and centers_inside)
        return {
            "ok": ok,
            "schema": SCHEMA,
            "n_cells": n,
            "n_edges": e,
            "n_faces": _n_faces(n),
            "area_sum_m2": area_sum,
            "sphere_area_m2": sphere_area,
            "area_rel_error": area_rel_error,
            "neighbors_min": int(neighbors_min),
            "neighbors_mean": float(neighbors_mean),
            "neighbors_max": int(neighbors_max),
            "cells_lt3": int(cells_lt3),
            "ids_ok": bool(ids_ok),
            "neighbors_symmetric": bool(neighbors_symmetric),
            "edge_orientation_ok": bool(edge_orientation_ok),
            "edges_match_cells": bool(edges_match_cells),
            "polygons_ok": bool(polygons_ok),
            "centers_inside": bool(centers_inside),
        }


# ═══════════════════════════════════════════════════════════════════════════
# Геометрия сферы
# ═══════════════════════════════════════════════════════════════════════════

def _normalize_lon(lon: float) -> float:
    """Нормализация долготы в [-180, 180)."""
    v = (float(lon) + 180.0) % 360.0 - 180.0
    if v == 180.0:  # не должно случаться после % 360, страховка
        v = -180.0
    return v


def _xyz_scalar(lon_deg: float, lat_deg: float) -> np.ndarray:
    """Одна точка (lon, lat) градусы → единичный вектор (3,)."""
    lon = lon_deg * _DEG
    lat = lat_deg * _DEG
    cl = math.cos(lat)
    return np.array([cl * math.cos(lon), cl * math.sin(lon),
                     math.sin(lat)], dtype=np.float64)


def _xyz_from_lonlat(lon_deg, lat_deg) -> np.ndarray:
    """(lon, lat) градусы → единичные векторы (…, 3)."""
    lon = np.asarray(lon_deg, dtype=np.float64) * _DEG
    lat = np.asarray(lat_deg, dtype=np.float64) * _DEG
    cl = np.cos(lat)
    out = np.empty(lon.shape + (3,), dtype=np.float64)
    out[..., 0] = cl * np.cos(lon)
    out[..., 1] = cl * np.sin(lon)
    out[..., 2] = np.sin(lat)
    return out


def _lonlat_from_xyz(xyz: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Единичные векторы (…, 3) → (lon, lat) в градусах; lon ∈ [-180, 180)."""
    p = np.asarray(xyz, dtype=np.float64)
    lon = np.degrees(np.arctan2(p[..., 1], p[..., 0]))
    lon = (lon + 180.0) % 360.0 - 180.0
    lat = np.degrees(np.arcsin(np.clip(p[..., 2], -1.0, 1.0)))
    return lon, lat


def _normalize_rows(v: np.ndarray) -> np.ndarray:
    norms = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.where(norms > 0.0, norms, 1.0)


def _cross3(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """Векторное произведение 3-векторов по последней оси (без np.cross)."""
    out = np.empty(np.broadcast_shapes(a.shape, b.shape), dtype=np.float64)
    out[..., 0] = a[..., 1] * b[..., 2] - a[..., 2] * b[..., 1]
    out[..., 1] = a[..., 2] * b[..., 0] - a[..., 0] * b[..., 2]
    out[..., 2] = a[..., 0] * b[..., 1] - a[..., 1] * b[..., 0]
    return out


def _dot3(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    return (a[..., 0] * b[..., 0] + a[..., 1] * b[..., 1]
            + a[..., 2] * b[..., 2])


def _tri_solid_angle(a: np.ndarray, b: np.ndarray, c: np.ndarray) -> np.ndarray:
    """Телесный угол сферического треугольника (формула Ван Остерома)."""
    cx = b[..., 1] * c[..., 2] - b[..., 2] * c[..., 1]
    cy = b[..., 2] * c[..., 0] - b[..., 0] * c[..., 2]
    cz = b[..., 0] * c[..., 1] - b[..., 1] * c[..., 0]
    num = np.abs(a[..., 0] * cx + a[..., 1] * cy + a[..., 2] * cz)
    den = (1.0 + _dot3(a, b) + _dot3(b, c) + _dot3(c, a))
    return 2.0 * np.arctan2(num, den)


def _signed_fan_angle(q: np.ndarray, a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """Знаковый телесный угол треугольника (q, a, b) на единичной сфере."""
    cx = a[..., 1] * b[..., 2] - a[..., 2] * b[..., 1]
    cy = a[..., 2] * b[..., 0] - a[..., 0] * b[..., 2]
    cz = a[..., 0] * b[..., 1] - a[..., 1] * b[..., 0]
    det = q[..., 0] * cx + q[..., 1] * cy + q[..., 2] * cz
    den = (1.0 + _dot3(q, a) + _dot3(a, b) + _dot3(b, q))
    return 2.0 * np.arctan2(det, den)


def _arc_angle(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    cx = a[..., 1] * b[..., 2] - a[..., 2] * b[..., 1]
    cy = a[..., 2] * b[..., 0] - a[..., 0] * b[..., 2]
    cz = a[..., 0] * b[..., 1] - a[..., 1] * b[..., 0]
    return np.arctan2(np.sqrt(cx * cx + cy * cy + cz * cz), _dot3(a, b))


def _n_faces(n_cells: int) -> int:
    """Число треугольников триангуляции замкнутой сферы: F = 2N − 4."""
    return 2 * int(n_cells) - 4 if int(n_cells) >= 2 else 0


# ═══════════════════════════════════════════════════════════════════════════
# Икосаэдрическая геосетка и красно-зелёное уточнение
# ═══════════════════════════════════════════════════════════════════════════

def _icosahedron() -> tuple[np.ndarray, np.ndarray]:
    phi = (1.0 + math.sqrt(5.0)) / 2.0
    v = np.array([
        (-1, phi, 0), (1, phi, 0), (-1, -phi, 0), (1, -phi, 0),
        (0, -1, phi), (0, 1, phi), (0, -1, -phi), (0, 1, -phi),
        (phi, 0, -1), (phi, 0, 1), (-phi, 0, -1), (-phi, 0, 1),
    ], dtype=np.float64)
    v /= np.linalg.norm(v, axis=1, keepdims=True)
    f = np.array([
        (0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11),
        (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8),
        (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9),
        (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1),
    ], dtype=np.int64)
    f = _orient_tris(v, f)
    return v, f


def _orient_tris(verts: np.ndarray, tris: np.ndarray) -> np.ndarray:
    """Ориентирует треугольники наружу (нормаль по направлению от центра)."""
    t = np.asarray(tris, dtype=np.int64).copy()
    a = verts[t[:, 0]]
    b = verts[t[:, 1]]
    c = verts[t[:, 2]]
    n = np.cross(b - a, c - a)
    out = a + b + c
    flip = np.einsum("ij,ij->i", n, out) < 0.0
    if flip.any():
        t[flip] = t[flip][:, [0, 2, 1]]
    return t


def _icosa_grid(freq: int) -> tuple[np.ndarray, np.ndarray]:
    """Равномерная триангуляция икосаэдра частоты freq (чистый numpy)."""
    if int(freq) < 1:
        raise ValueError("freq должен быть >= 1")
    freq = int(freq)
    base_v, base_f = _icosahedron()
    ii, jj = np.meshgrid(np.arange(freq + 1), np.arange(freq + 1),
                         indexing="ij")
    keep = (ii + jj) <= freq
    ii = ii[keep]
    jj = jj[keep]
    kk = freq - ii - jj
    m = len(ii)
    w = np.stack([ii, jj, kk], axis=1).astype(np.float64) / float(freq)
    all_pts = []
    for fi in range(20):
        A, B, C = base_v[base_f[fi]]
        pts = w[:, [0]] * A + w[:, [1]] * B + w[:, [2]] * C
        pts /= np.linalg.norm(pts, axis=1, keepdims=True)
        all_pts.append(pts)
    pts = np.concatenate(all_pts, axis=0)
    q = np.rint(pts * 1e6).astype(np.int64) + 1_000_000
    keys = (q[:, 0] * 2_000_001 + q[:, 1]) * 2_000_001 + q[:, 2]
    _, first, inverse = np.unique(keys, return_index=True, return_inverse=True)
    verts = pts[first]
    verts /= np.linalg.norm(verts, axis=1, keepdims=True)
    gid_all = inverse.reshape(20, m)

    lut = -np.ones((freq + 1, freq + 1), dtype=np.int64)
    lut[ii, jj] = np.arange(m)
    up_m = (ii + jj) <= freq - 1
    dn_m = (ii + jj) <= freq - 2
    up_i, up_j = ii[up_m], jj[up_m]
    dn_i, dn_j = ii[dn_m], jj[dn_m]
    idx_up = (lut[up_i, up_j], lut[up_i + 1, up_j],
              lut[up_i, up_j + 1])
    idx_dn = (lut[dn_i + 1, dn_j], lut[dn_i, dn_j + 1],
              lut[dn_i + 1, dn_j + 1])
    tri_list = []
    for fi in range(20):
        g = gid_all[fi]
        tri_list.append(np.stack([g[idx_up[0]], g[idx_up[1]],
                                  g[idx_up[2]]], axis=1))
        tri_list.append(np.stack([g[idx_dn[0]], g[idx_dn[1]],
                                  g[idx_dn[2]]], axis=1))
    tris = np.concatenate(tri_list, axis=0)
    tris = _orient_tris(verts, tris)
    return verts, tris


def _refine_triangles(
    verts: np.ndarray,
    tris: np.ndarray,
    marked: np.ndarray,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Красно-зелёное уточнение помеченных треугольников (без T-стыков).

    Возвращает `(new_verts, new_tris, new_edge_pairs)`: новые вершины —
    нормированные середины помеченных рёбер; `new_edge_pairs` — пары
    индексов старых вершин для каждой добавленной вершины (в порядке
    индексов новых вершин).
    """
    m_tri = len(tris)
    e = np.stack([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]], axis=1)
    e_sorted = np.sort(e, axis=2)
    flat = e_sorted.reshape(-1, 2)
    keys, inv = np.unique(flat, axis=0, return_inverse=True)
    inv = inv.reshape(m_tri, 3)
    n_edges = len(keys)

    marked = np.asarray(marked, dtype=bool)
    if marked.shape != (m_tri,):
        raise ValueError("marked: неверная форма")
    mark_e = np.zeros(n_edges, dtype=bool)
    if marked.any():
        mark_e[inv[marked].ravel()] = True
    if not mark_e.any():
        return verts, tris, np.zeros((0, 2), dtype=np.int64)

    marked_keys = keys[mark_e]
    mid_pts = verts[marked_keys[:, 0]] + verts[marked_keys[:, 1]]
    mid_pts /= np.linalg.norm(mid_pts, axis=1, keepdims=True)
    n_v = len(verts)
    mid_of_edge = -np.ones(n_edges, dtype=np.int64)
    mid_of_edge[mark_e] = n_v + np.arange(int(mark_e.sum()), dtype=np.int64)
    new_verts = np.concatenate([verts, mid_pts], axis=0)

    edge_marked = mark_e[inv]
    mids = mid_of_edge[inv]
    cnt = edge_marked.sum(axis=1)
    out = []

    keep = cnt == 0
    if keep.any():
        out.append(tris[keep])

    sel = cnt == 3
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m01, m12, m20 = mids[sel, 0], mids[sel, 1], mids[sel, 2]
        out.append(np.stack([a, m01, m20], axis=1))
        out.append(np.stack([m01, b, m12], axis=1))
        out.append(np.stack([m20, m12, c], axis=1))
        out.append(np.stack([m01, m12, m20], axis=1))

    for k in range(3):
        sel = (cnt == 1) & edge_marked[:, k]
        if not sel.any():
            continue
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m = mids[sel, k]
        if k == 0:
            out.append(np.stack([a, m, c], axis=1))
            out.append(np.stack([m, b, c], axis=1))
        elif k == 1:
            out.append(np.stack([a, b, m], axis=1))
            out.append(np.stack([a, m, c], axis=1))
        else:
            out.append(np.stack([a, b, m], axis=1))
            out.append(np.stack([b, c, m], axis=1))

    sel = (cnt == 2) & (~edge_marked[:, 2])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m01, m12 = mids[sel, 0], mids[sel, 1]
        out.append(np.stack([a, m01, c], axis=1))
        out.append(np.stack([m01, m12, c], axis=1))
        out.append(np.stack([m01, b, m12], axis=1))
    sel = (cnt == 2) & (~edge_marked[:, 0])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m12, m20 = mids[sel, 1], mids[sel, 2]
        out.append(np.stack([b, m12, a], axis=1))
        out.append(np.stack([m12, m20, a], axis=1))
        out.append(np.stack([m12, c, m20], axis=1))
    sel = (cnt == 2) & (~edge_marked[:, 1])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m20, m01 = mids[sel, 2], mids[sel, 0]
        out.append(np.stack([c, m20, b], axis=1))
        out.append(np.stack([m20, m01, b], axis=1))
        out.append(np.stack([m20, a, m01], axis=1))

    new_tris = np.concatenate(out, axis=0)
    new_tris = _orient_tris(new_verts, new_tris)
    return new_verts, new_tris, marked_keys


# ═══════════════════════════════════════════════════════════════════════════
# Двойники: полигоны ячеек, разрезка шва ±180°, полярные ячейки
# ═══════════════════════════════════════════════════════════════════════════

def _arc_lon_delta(p0: np.ndarray, p1: np.ndarray) -> float:
    """Непрерывное приращение долготы вдоль короткой дуги p0→p1 (рад→градусы)."""
    mid = p0 + p1
    n = float(np.linalg.norm(mid))
    if n > 0.0:
        mid = mid / n
    lon0 = math.degrees(math.atan2(float(p0[1]), float(p0[0])))
    lonm = math.degrees(math.atan2(float(mid[1]), float(mid[0])))
    lon1 = math.degrees(math.atan2(float(p1[1]), float(p1[0])))
    d0 = (lonm - lon0 + 180.0) % 360.0 - 180.0
    d1 = (lon1 - lonm + 180.0) % 360.0 - 180.0
    return d0 + d1


def _dual_centroids(verts: np.ndarray, tris: np.ndarray,
                    max_iter: int = 4, tol: float = 1e-11) -> np.ndarray:
    """Точки-центроиды треугольников, дающие равные по площади 1/3 двойники.

    Для сферического треугольника `(a,b,c)` ищем точку `G` внутри, для
    которой площади трёх четырёхугольников двойника
    (`a, mid(a,b), G, mid(a,c)` и циклически) равны `area(a,b,c)/3`.
    Тогда площадь ячейки-двойника вершины точно равна `1/3` суммы площадей
    инцидентных треугольников, а полигоны ячеек точно покрывают сферу.
    """
    a = verts[tris[:, 0]]
    b = verts[tris[:, 1]]
    c = verts[tris[:, 2]]
    face_area = _tri_solid_angle(a, b, c)
    m_ab = _normalize_rows(a + b)
    m_bc = _normalize_rows(b + c)
    m_ca = _normalize_rows(c + a)
    base = _normalize_rows(a + b + c)
    ref = np.where(np.abs(base[:, 2:3]) < 0.9,
                   np.array([0.0, 0.0, 1.0]),
                   np.array([1.0, 0.0, 0.0]))
    e1 = _normalize_rows(np.cross(ref, base))
    e2 = np.cross(base, e1)
    s = np.zeros(len(tris), dtype=np.float64)
    t = np.zeros(len(tris), dtype=np.float64)
    target = face_area / 3.0

    def eval_point(sv: np.ndarray, tv: np.ndarray):
        g = _normalize_rows(base + sv[:, None] * e1 + tv[:, None] * e2)
        qa = (_tri_solid_angle(a, m_ab, g)
              + _tri_solid_angle(a, g, m_ca))
        qb = (_tri_solid_angle(b, m_bc, g)
              + _tri_solid_angle(b, g, m_ab))
        return qa, qb, g

    for _ in range(max_iter):
        qa, qb, g = eval_point(s, t)
        ra = qa - target
        rb = qb - target
        err = max(float(np.max(np.abs(ra / face_area))),
                  float(np.max(np.abs(rb / face_area))))
        if err <= tol:
            return g
        h = 1e-5
        qa1, qb1, _ = eval_point(s + h, t)
        qa2, qb2, _ = eval_point(s, t + h)
        j11 = (qa1 - qa) / h
        j21 = (qb1 - qb) / h
        j12 = (qa2 - qa) / h
        j22 = (qb2 - qb) / h
        det = j11 * j22 - j12 * j21
        safe_det = np.where(np.abs(det) > 1e-30, det, 1.0)
        ds = -(j22 * ra - j12 * rb) / safe_det
        dt = -(-j21 * ra + j11 * rb) / safe_det
        step = np.hypot(ds, dt)
        scale = np.minimum(1.0, 0.2 / np.maximum(step, 1e-30))
        s = s + ds * scale
        t = t + dt * scale
    _, _, g = eval_point(s, t)
    return g


def _meridian_crossing(p0: np.ndarray, p1: np.ndarray) -> np.ndarray | None:
    """Точка пересечения короткой дуги p0→p1 с антимеридианом (x<0, y=0)."""
    n = np.cross(p0, p1)
    d = np.array([-n[2], 0.0, n[1]], dtype=np.float64)
    nd = float(np.linalg.norm(d))
    if nd < 1e-15:
        return None
    d /= nd
    if d[0] > 0.0:
        d = -d
    if d[0] >= -1e-15:
        return None
    a0 = _angle(p0, d)
    a1 = _angle(d, p1)
    tot = _angle(p0, p1)
    if abs((a0 + a1) - tot) > 1e-7:
        return None
    return d


def _angle(a: np.ndarray, b: np.ndarray) -> float:
    c = float(np.linalg.norm(np.cross(a, b)))
    d = float(np.dot(a, b))
    return math.atan2(c, d)


def _ring_to_pieces(
    ring_xyz: np.ndarray,
    center_lat: float,
) -> list:
    """Кольцо двойника (xyz, без повтора) → куски MultiPolygon в lon/lat.

    Обычная ячейка даёт 1 кусок; пересекающая шов ±180° — несколько;
    полярная (охватывающая полюс) — 1 кусок с замыканием по широте ±90°.
    Координаты кусков: `[[[lon, lat], ...]]` (один замкнутый контур).
    """
    ring_xyz = np.asarray(ring_xyz, dtype=np.float64)
    m = len(ring_xyz)
    if m < 3:
        return []
    lon = np.degrees(np.arctan2(ring_xyz[:, 1], ring_xyz[:, 0]))
    lon = (lon + 180.0) % 360.0 - 180.0
    lat = np.degrees(np.arcsin(np.clip(ring_xyz[:, 2], -1.0, 1.0)))

    # Быстрый путь: нет скачков через шов и нет обхода полюса.
    raw_diff = np.roll(lon, -1) - lon
    raw_diff[-1] = lon[0] - lon[-1]
    wrapped = (raw_diff + 180.0) % 360.0 - 180.0
    total_wrap = float(wrapped.sum())
    crossing = bool(np.any(np.abs(raw_diff) > 180.0))
    if not crossing and abs(total_wrap) < 1.0:
        ring = [[float(lon[k]), float(lat[k])] for k in range(m)]
        ring.append([ring[0][0], ring[0][1]])
        return [[ring]]

    # Медленный путь: непрерывная развёртка долготы по дугам.
    pole_mask = np.abs(np.abs(lat) - 90.0) <= 1e-9
    if pole_mask.any() and abs(abs(center_lat) - 90.0) > 1e-9:
        return _ring_touch_pole_to_pieces(ring_xyz, lon, lat, pole_mask)
    u = np.empty(m, dtype=np.float64)
    u[0] = float(lon[0])
    for k in range(1, m):
        u[k] = u[k - 1] + _arc_lon_delta(ring_xyz[k - 1], ring_xyz[k])
    u_close = u[-1] + _arc_lon_delta(ring_xyz[-1], ring_xyz[0])
    total = u_close - u[0]

    if abs(abs(center_lat) - 90.0) <= 1e-9 and abs(abs(total) - 360.0) < 1.0:
        return _polar_piece(ring_xyz, u, center_lat)
    return _split_ring_pieces(ring_xyz, u)


def _ring_touch_pole_to_pieces(ring_xyz: np.ndarray, lon: np.ndarray,
                               lat: np.ndarray,
                               pole_mask: np.ndarray) -> list:
    """Ячейка, касающаяся полюса вершиной границы (неполярная).

    В плоскости lon/lat дуга через полюс раскрывается отрезком по широте ±90°
    между долготами соседних вершин; иначе получается ложный обход полюса.
    """
    m = len(ring_xyz)
    # стартуем с неполюсной вершины
    start = next((k for k in range(m) if not pole_mask[k]), 0)
    order = [(start + t) % m for t in range(m)]
    entries = []  # (u, xyz, lat)
    prev_xyz = None
    cur_u = None
    skip_delta = False
    for pos, idx in enumerate(order):
        if pole_mask[idx]:
            pole_lat = 90.0 if ring_xyz[idx, 2] > 0 else -90.0
            pole_xyz = np.array([0.0, 0.0, 1.0 if pole_lat > 0 else -1.0])
            u_prev = cur_u
            # следующая неполюсная вершина в кольце
            nxt_idx = order[(pos + 1) % m]
            lon_next = float(lon[nxt_idx])
            delta = (lon_next - u_prev + 180.0) % 360.0 - 180.0
            if abs(abs(delta) - 180.0) < 1e-9:
                # ничья ±180°: выбираем сторону, ведущую в [-180, 180]
                cand_plus = u_prev + 180.0
                cand_minus = u_prev - 180.0
                delta = 180.0 if (abs(cand_plus) <= abs(cand_minus)) else -180.0
            u_next = u_prev + delta
            entries.append((u_prev, pole_xyz.copy(), pole_lat))
            entries.append((u_next, pole_xyz.copy(), pole_lat))
            cur_u = u_next
            skip_delta = True
            prev_xyz = pole_xyz
            continue
        if cur_u is None:
            cur_u = float(lon[idx])
        elif not skip_delta:
            cur_u = cur_u + _arc_lon_delta(prev_xyz, ring_xyz[idx])
        skip_delta = False
        entries.append((cur_u, ring_xyz[idx].copy(), float(lat[idx])))
        prev_xyz = ring_xyz[idx]
    # замыкание на первую вершину (та же точка физически)
    first_u, first_xyz, first_lat = entries[0]
    if abs(prev_xyz[2]) < 1.0 - 1e-12:
        delta_close = _arc_lon_delta(prev_xyz, first_xyz)
        cur_u = cur_u + delta_close
    return _clip_nodes(entries)


def _clip_nodes(nodes: list) -> list:
    """Разрезает развёрнутый узел-полигон по окнам долготы [-180,180]+360k."""
    m = len(nodes)
    u_all = [float(nd[0]) for nd in nodes]
    u_min = min(u_all)
    u_max = max(u_all)
    pieces = []
    m_lo = int(math.floor((u_min - 180.0) / 360.0))
    m_hi = int(math.ceil((u_max + 180.0) / 360.0))
    for m_shift in range(m_lo, m_hi + 1):
        L = -180.0 + 360.0 * m_shift
        R = 180.0 + 360.0 * m_shift
        if u_max < L - 1e-12 or u_min > R + 1e-12:
            continue
        clipped = _clip_u(nodes, L, +1)
        if len(clipped) < 3:
            continue
        clipped = _clip_u(clipped, R, -1)
        if len(clipped) < 3:
            continue
        ring = []
        for (uval, xyz, latv) in clipped:
            lon_v = max(-180.0, min(180.0, uval - 360.0 * m_shift))
            if abs(lon_v + 180.0) < 1e-12:
                lon_v = -180.0
            elif abs(lon_v - 180.0) < 1e-12:
                lon_v = 180.0
            if (not ring) or (abs(ring[-1][0] - lon_v) > 1e-13
                              or abs(ring[-1][1] - latv) > 1e-13):
                ring.append([float(lon_v), float(latv)])
        if len(ring) < 3:
            continue
        if abs(ring[0][0] - ring[-1][0]) > 1e-13 or \
                abs(ring[0][1] - ring[-1][1]) > 1e-13:
            ring.append([ring[0][0], ring[0][1]])
        if abs(_planar_area(ring)) <= 1e-12:
            continue
        pieces.append([ring])
    return pieces


def _polar_piece(ring_xyz: np.ndarray, u: np.ndarray,
                 center_lat: float) -> list:
    """Полярная ячейка: разрез по антимеридиану + замыкание через полюс."""
    m = len(ring_xyz)
    u_close = u[-1] + _arc_lon_delta(ring_xyz[-1], ring_xyz[0])
    found = False
    cross_edge = -1
    cross_point = None
    for k in range(m):
        k2 = (k + 1) % m
        a_u = float(u[k])
        b_u = float(u_close) if k2 == 0 else float(u[k2])
        p0 = ring_xyz[k]
        p1 = ring_xyz[k2]
        lo, hi = (a_u, b_u) if a_u <= b_u else (b_u, a_u)
        k0 = int(math.floor((lo - 180.0) / 360.0))
        candidates = [180.0 + 360.0 * kk for kk in (k0, k0 + 1, k0 + 2)]
        for boundary in candidates:
            if lo < boundary < hi:
                pt = _meridian_crossing(p0, p1)
                if pt is not None:
                    cross_edge = k
                    cross_point = pt
                    found = True
                    break
            elif abs(a_u - boundary) <= 1e-10 or abs(b_u - boundary) <= 1e-10:
                cross_edge = k
                cross_point = p0 if abs(a_u - boundary) <= 1e-10 else p1
                found = True
                break
        if found:
            break
    if not found or cross_point is None:
        return _split_ring_pieces(ring_xyz, u)

    # Цепочка вперёд по кольцу от точки пересечения до неё же.
    xyz = np.asarray(cross_point, dtype=np.float64)
    lat_c = float(math.degrees(math.asin(max(-1.0, min(1.0, xyz[2])))))
    chain_xyz = [xyz]
    chain_u = [0.0]
    prev = xyz
    for t in range(m):
        v = ring_xyz[(cross_edge + 1 + t) % m]
        chain_u.append(chain_u[-1] + _arc_lon_delta(prev, v))
        chain_xyz.append(v)
        prev = v
    chain_u.append(chain_u[-1] + _arc_lon_delta(prev, xyz))
    chain_xyz.append(xyz)
    total_chain = chain_u[-1]
    s = 1.0 if total_chain > 0 else -1.0
    ring_pts = []
    last_idx = len(chain_xyz) - 1
    for k in range(len(chain_xyz)):
        if k == 0:
            lon_k = -180.0 if s > 0 else 180.0
            lat_k = lat_c
        elif k == last_idx:
            lon_k = 180.0 if s > 0 else -180.0
            lat_k = lat_c
        else:
            u_k = (-180.0 if s > 0 else 180.0) + chain_u[k]
            lon_k = max(-180.0, min(180.0, u_k))
            p = chain_xyz[k]
            lat_k = float(math.degrees(math.asin(
                max(-1.0, min(1.0, float(p[2]))))))
        ring_pts.append([float(lon_k), float(lat_k)])
    pole_lat = 90.0 if center_lat >= 0.0 else -90.0
    last = ring_pts[-1]
    first = ring_pts[0]
    # убираем совпадающие подряд вершины (замыкание на старой вершине)
    cleaned = []
    for p in ring_pts:
        if not cleaned or abs(p[0] - cleaned[-1][0]) > 1e-12 or \
                abs(p[1] - cleaned[-1][1]) > 1e-12:
            cleaned.append(p)
    ring_pts = cleaned
    last = ring_pts[-1]
    first = ring_pts[0]
    ring_pts.append([last[0], pole_lat])
    ring_pts.append([first[0], pole_lat])
    ring_pts.append([first[0], first[1]])
    return [[ring_pts]]


def _split_ring_pieces(ring_xyz: np.ndarray, u: np.ndarray) -> list:
    """Разрезка обычного кольца плоскостями долготы lon=±180+360k."""
    lat = np.degrees(np.arcsin(np.clip(ring_xyz[:, 2], -1.0, 1.0)))
    nodes = [(float(u[k]), ring_xyz[k], float(lat[k]))
             for k in range(len(ring_xyz))]
    return _clip_nodes(nodes)


def _clip_u(nodes: list, bound: float, direction: int) -> list:
    """Отсечение многоугольника по u >= bound (direction=+1) / u <= bound (-1)."""
    if not nodes:
        return []
    out = []
    n = len(nodes)
    for k in range(n):
        prev = nodes[k - 1]
        cur = nodes[k]
        in_prev = (prev[0] >= bound - 1e-13) if direction > 0 else (
            prev[0] <= bound + 1e-13)
        in_cur = (cur[0] >= bound - 1e-13) if direction > 0 else (
            cur[0] <= bound + 1e-13)
        if in_cur:
            if not in_prev:
                inter = _intersect_boundary(prev, cur, bound)
                if inter is not None:
                    out.append(inter)
            out.append(cur)
        elif in_prev:
            inter = _intersect_boundary(prev, cur, bound)
            if inter is not None:
                out.append(inter)
    return out


def _intersect_boundary(prev: tuple, cur: tuple, bound: float) -> tuple | None:
    p0, p1 = prev[1], cur[1]
    pt = _meridian_crossing(p0, p1)
    if pt is None:
        # конец на границе или очень короткий отрезок
        if abs(prev[0] - bound) <= 1e-10:
            return (bound, p0, float(prev[2]))
        if abs(cur[0] - bound) <= 1e-10:
            return (bound, p1, float(cur[2]))
        # линейная интерполяция lat по u (крайний случай)
        du = cur[0] - prev[0]
        if abs(du) < 1e-15:
            return None
        t = (bound - prev[0]) / du
        t = max(0.0, min(1.0, t))
        xyz = p0 * (1.0 - t) + p1 * t
        xyz /= np.linalg.norm(xyz)
        latv = float(math.degrees(math.asin(max(-1.0, min(1.0, xyz[2])))))
        return (bound, xyz, latv)
    latv = float(math.degrees(math.asin(max(-1.0, min(1.0, float(pt[2]))))))
    return (bound, pt, latv)


def _planar_area(ring: list) -> float:
    s = 0.0
    for k in range(len(ring) - 1):
        x0, y0 = ring[k]
        x1, y1 = ring[k + 1]
        s += x0 * y1 - x1 * y0
    return 0.5 * s


# ═══════════════════════════════════════════════════════════════════════════
# Генератор меша
# ═══════════════════════════════════════════════════════════════════════════

def build_mesh(
    radius_km: float = DEFAULT_RADIUS_KM,
    *,
    freq: int = DEFAULT_FREQ,
    refine_levels: int = DEFAULT_REFINE_LEVELS,
    refine_threshold: float = DEFAULT_REFINE_THRESHOLD,
    refine_scores: np.ndarray | None = None,
    refine_field: Callable[[np.ndarray], np.ndarray] | None = None,
    seed: int = 0,
) -> Mesh:
    """Генератор полигональной сетки (T02; контракт §6)."""
    if int(freq) < 1:
        raise ValueError("freq должен быть >= 1")
    if int(refine_levels) < 0:
        raise ValueError("refine_levels должен быть >= 0")
    if not math.isfinite(float(radius_km)) or float(radius_km) <= 0.0:
        raise ValueError("radius_km должен быть > 0")
    if refine_scores is not None and refine_field is not None:
        raise ValueError("refine_scores и refine_field взаимоисключающие")
    if refine_field is not None and not callable(refine_field):
        raise ValueError("refine_field должен быть callable")
    freq = int(freq)
    refine_levels = int(refine_levels)
    radius_m = float(radius_km) * 1000.0

    verts, tris = _icosa_grid(freq)
    vertex_scores = None
    if refine_scores is not None:
        arr = np.asarray(refine_scores, dtype=np.float64)
        if arr.shape != (len(verts),):
            raise ValueError(
                f"refine_scores: форма {arr.shape}, ожидалось ({len(verts)},)")
        if not np.all(np.isfinite(arr)):
            raise ValueError("refine_scores содержит NaN/inf")
        vertex_scores = arr.copy()

    for _level in range(refine_levels):
        if refine_scores is None and refine_field is None:
            break
        centroids = _normalize_rows(verts[tris].mean(axis=1))
        if vertex_scores is not None:
            sc = (vertex_scores[tris[:, 0]] + vertex_scores[tris[:, 1]]
                  + vertex_scores[tris[:, 2]]) / 3.0
        else:
            sc = np.asarray(refine_field(centroids), dtype=np.float64)
            if sc.shape != (len(tris),):
                raise ValueError(
                    f"refine_field: форма {sc.shape}, ожидалось ({len(tris)},)")
            if not np.all(np.isfinite(sc)):
                raise ValueError("refine_field вернул NaN/inf")
        marked = sc >= float(refine_threshold)
        if not marked.any():
            break
        if vertex_scores is not None:
            verts, tris, new_edges = _refine_triangles(verts, tris, marked)
            if len(new_edges):
                new_scores = 0.5 * (vertex_scores[new_edges[:, 0]]
                                    + vertex_scores[new_edges[:, 1]])
                vertex_scores = np.concatenate([vertex_scores, new_scores])
        else:
            verts, tris, _ = _refine_triangles(verts, tris, marked)

    verts = _normalize_rows(np.asarray(verts, dtype=np.float64))
    tris = _orient_tris(verts, tris)
    n = len(verts)
    f = len(tris)

    # ── площади: телесный угол треугольников; ячейка = 1/3 суммы ───────────
    ta, tb, tc = verts[tris[:, 0]], verts[tris[:, 1]], verts[tris[:, 2]]
    face_area_sr = _tri_solid_angle(ta, tb, tc)
    cell_area_sr = np.zeros(n, dtype=np.float64)
    np.add.at(cell_area_sr, tris.ravel(),
              np.repeat(face_area_sr / 3.0, 3))
    areas_m2 = cell_area_sr * (radius_m * radius_m)

    # ── центры ──────────────────────────────────────────────────────────────
    centers_lon, centers_lat = _lonlat_from_xyz(verts)
    centers_lon = np.asarray(centers_lon, dtype=np.float64)
    centers_lat = np.asarray(centers_lat, dtype=np.float64)

    # ── рёбра триангуляции ────────────────────────────────────────────────
    raw_edges = np.concatenate([
        tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]],
    ], axis=0)
    raw_edges.sort(axis=1)
    edges_ab, inv = np.unique(raw_edges, axis=0, return_inverse=True)
    edges_ab = edges_ab.astype(np.int64)
    e = len(edges_ab)
    f = len(tris)

    mid = _normalize_rows(verts[edges_ab[:, 0]] + verts[edges_ab[:, 1]])
    cen = _dual_centroids(verts, tris)
    edge_length_sr = _arc_angle(verts[edges_ab[:, 0]], verts[edges_ab[:, 1]])
    edge_length_m = edge_length_sr * radius_m

    # общая дуальная граница: сумма двух дуг «середина -> центроид»
    flat_eid = inv.reshape(-1)
    flat_face = np.tile(np.arange(f, dtype=np.int64), 3)
    flat_ang = _arc_angle(mid[flat_eid], cen[flat_face])
    shared_sr = np.bincount(flat_eid, weights=flat_ang, minlength=e)
    shared_length_m = shared_sr * radius_m

    # ── соседи (CSR, сортировка по возрастанию) ──────────────────────────
    row = np.concatenate([edges_ab[:, 0], edges_ab[:, 1]])
    col = np.concatenate([edges_ab[:, 1], edges_ab[:, 0]])
    order = np.lexsort((col, row))
    row_s = row[order]
    col_s = col[order]
    counts = np.bincount(row_s, minlength=n)
    offsets = np.concatenate([[0], np.cumsum(counts)]).astype(np.int64)
    neighbors_all = col_s.tolist()

    # ── полигоны двойника: отсортированные по углу граничные точки ────────
    cell_all = np.concatenate([
        edges_ab[:, 0], edges_ab[:, 1],
        tris[:, 0], tris[:, 1], tris[:, 2],
    ])
    point_all = np.concatenate([
        mid, mid, cen, cen, cen,
    ], axis=0)
    center_all = verts[cell_all]
    ref = np.where(np.abs(center_all[:, 2:3]) < 0.9,
                   np.array([0.0, 0.0, 1.0]),
                   np.array([1.0, 0.0, 0.0]))
    e1 = np.cross(ref, center_all)
    e1 = _normalize_rows(e1)
    e2 = np.cross(center_all, e1)
    uu = np.einsum("ij,ij->i", point_all, e1)
    vv = np.einsum("ij,ij->i", point_all, e2)
    ang = np.arctan2(vv, uu)
    ord_b = np.lexsort((ang, cell_all))
    cell_s = cell_all[ord_b]
    point_s = point_all[ord_b]
    counts_b = np.bincount(cell_s, minlength=n)
    offsets_b = np.concatenate([[0], np.cumsum(counts_b)]).astype(np.int64)

    # Векторная классификация колец: обычные (быстрый путь) vs пересекающие
    # шов ±180°/полярные (медленный путь с разрезкой).
    lon_s, lat_s = _lonlat_from_xyz(point_s)
    m_entries = len(point_s)
    next_idx = np.empty(m_entries, dtype=np.int64)
    if m_entries:
        next_idx[:] = np.arange(1, m_entries + 1, dtype=np.int64)
        last_pos = offsets_b[1:] - 1
        next_idx[last_pos] = offsets_b[:-1]
        raw_diff = lon_s[next_idx] - lon_s
        wrapped = (raw_diff + 180.0) % 360.0 - 180.0
        total_w = np.add.reduceat(wrapped, offsets_b[:-1])
        max_abs_raw = np.maximum.reduceat(np.abs(raw_diff), offsets_b[:-1])
        is_slow = (max_abs_raw > 180.0) | (
            np.abs(np.abs(total_w) - 360.0) < 1.0)
    else:
        is_slow = np.zeros(0, dtype=bool)

    cells: list[Cell] = []
    for i in range(n):
        sl = slice(int(offsets_b[i]), int(offsets_b[i + 1]))
        if is_slow[i]:
            ring_xyz = point_s[sl]
            pieces = _ring_to_pieces(ring_xyz, float(centers_lat[i]))
        else:
            lons = lon_s[sl].tolist()
            lats = lat_s[sl].tolist()
            ring = [[lons[k], lats[k]] for k in range(len(lons))]
            ring.append([ring[0][0], ring[0][1]])
            pieces = [[ring]]
        nbrs = neighbors_all[int(offsets[i]):int(offsets[i + 1])]
        cells.append(Cell(
            id=i,
            center_lon=float(centers_lon[i]),
            center_lat=float(centers_lat[i]),
            area_m2=float(areas_m2[i]),
            polygon=pieces,
            neighbors=[int(v) for v in nbrs],
        ))

    edges = [
        Edge(a=int(edges_ab[k, 0]), b=int(edges_ab[k, 1]),
             length_m=float(edge_length_m[k]),
             shared_length_m=float(shared_length_m[k]))
        for k in range(e)
    ]

    mesh = Mesh(
        radius_m=radius_m,
        strategy=GRID_STRATEGY,
        params={
            "freq": freq,
            "refineLevels": refine_levels,
            "refineThreshold": float(refine_threshold),
            "seed": int(seed),
        },
        cells=cells,
        edges=edges,
        centers_xyz=verts.copy(),
    )
    mesh._index = _build_lookup_index(mesh)
    return mesh


# ═══════════════════════════════════════════════════════════════════════════
# Поиск ячейки: бины + сферический point-in-polygon
# ═══════════════════════════════════════════════════════════════════════════

def _polygon_to_json(polygon: list) -> list:
    """Копия MultiPolygon-координат как вложенных списков float."""
    out = []
    for piece in polygon:
        out_piece = []
        for ring in piece:
            out_piece.append([[float(p[0]), float(p[1])] for p in ring])
        out.append(out_piece)
    return out


def _polygon_from_json(polygon: Any, pos: int) -> list:
    if not isinstance(polygon, list) or not polygon:
        raise ValueError(f"from_dict: cells[{pos}].polygon пуст/не список")
    out = []
    for piece in polygon:
        if not isinstance(piece, list) or not piece:
            raise ValueError(f"from_dict: cells[{pos}].polygon — пустой кусок")
        out_piece = []
        for ring in piece:
            if not isinstance(ring, list):
                raise ValueError(f"from_dict: cells[{pos}].polygon — контур не список")
            pts = []
            for pt in ring:
                if not isinstance(pt, (list, tuple)) or len(pt) < 2:
                    raise ValueError(
                        f"from_dict: cells[{pos}].polygon — точка не [lon,lat]")
                pts.append([float(pt[0]), float(pt[1])])
            out_piece.append(pts)
        out.append(out_piece)
    return out


def _flatten_polygons(mesh: Mesh):
    """Плоское представление полигонов: CSR ячеек/кусков и вершины [lon,lat]."""
    n = len(mesh.cells)
    cell_offsets = [0]
    piece_offsets = [0]
    ring_sizes: list[int] = []
    flat: list[list[float]] = []
    for c in mesh.cells:
        poly = c.polygon
        if not isinstance(poly, list):
            raise ValueError("полигон ячейки должен быть списком")
        for piece in poly:
            if not isinstance(piece, list) or len(piece) != 1:
                raise ValueError("кусок полигона должен иметь один контур")
            ring = piece[0]
            if not isinstance(ring, list):
                raise ValueError("контур полигона должен быть списком")
            ring_sizes.append(len(ring))
            flat.extend(ring)
            piece_offsets.append(len(flat))
        cell_offsets.append(len(ring_sizes))
    lonlat = (np.asarray(flat, dtype=np.float64) if flat
              else np.zeros((0, 2), dtype=np.float64))
    return {
        "cell_offsets": np.asarray(cell_offsets, dtype=np.int32),
        "piece_offsets": np.asarray(piece_offsets, dtype=np.int32),
        "ring_sizes": np.asarray(ring_sizes, dtype=np.int32),
        "lonlat": lonlat,
    }


def _build_lookup_index(mesh: Mesh) -> dict:
    """Индекс поиска: бины 5°×(lat,lon) и сгруппированные рёбра полигонов."""
    n = len(mesh.cells)
    flat = _flatten_polygons(mesh)
    lonlat = flat["lonlat"]
    ring_sizes = flat["ring_sizes"].astype(np.int64)
    cell_offsets = flat["cell_offsets"].astype(np.int64)
    piece_offsets = flat["piece_offsets"].astype(np.int64)
    p_count = len(ring_sizes)
    xyz = _xyz_from_lonlat(lonlat[:, 0], lonlat[:, 1]) if len(lonlat) else np.zeros((0, 3))

    # рёбра по кольцам (каждое кольцо замкнуто: first == last)
    pieces_edge_counts = np.maximum(ring_sizes - 1, 0)
    total_edges = int(pieces_edge_counts.sum())
    edge_piece = np.repeat(np.arange(p_count, dtype=np.int64),
                           pieces_edge_counts)
    starts_rep = np.repeat(
        np.cumsum(pieces_edge_counts) - pieces_edge_counts,
        pieces_edge_counts)
    edge_local = np.arange(total_edges, dtype=np.int64) - starts_rep
    v0_idx = piece_offsets[edge_piece] + edge_local
    v1_idx = v0_idx + 1
    edges_a = xyz[v0_idx] if total_edges else np.zeros((0, 3))
    edges_b = xyz[v1_idx] if total_edges else np.zeros((0, 3))
    piece_to_cell = np.repeat(np.arange(n, dtype=np.int64),
                              np.diff(cell_offsets))
    edge_cell = piece_to_cell[edge_piece] if total_edges else np.zeros(0, dtype=np.int64)
    cell_edge_counts = np.bincount(edge_cell, minlength=n)
    cell_edge_starts = np.concatenate([[0], np.cumsum(cell_edge_counts)]).astype(np.int64)

    normals = _cross3(edges_a, edges_b) if total_edges else np.zeros((0, 3))
    boundary_len = np.sqrt(_dot3(normals, normals)) if total_edges else np.zeros(0)
    valid_edge = boundary_len > 1e-15
    boundary_ok = valid_edge.copy()
    if total_edges and len(lonlat):
        is_pole_vert = np.abs(np.abs(lonlat[:, 1]) - 90.0) <= 1e-12
        pole_a = is_pole_vert[v0_idx]
        pole_b = is_pole_vert[v1_idx]
        pp_edges = pole_a & pole_b
        if pp_edges.any():
            piece_edge_starts = np.concatenate(
                [[0], np.cumsum(pieces_edge_counts)[:-1]]).astype(np.int64)
            for p_idx in np.unique(edge_piece[pp_edges]):
                p_idx = int(p_idx)
                v0 = int(piece_offsets[p_idx])
                n_pts = int(ring_sizes[p_idx])
                if n_pts < 4:
                    continue
                seg = lonlat[v0:v0 + n_pts]
                pole_loc = np.abs(np.abs(seg[:, 1]) - 90.0) <= 1e-12
                for k in range(n_pts - 2):
                    if not (pole_loc[k] and pole_loc[k + 1]):
                        continue
                    prev_pos = k - 1 if k > 0 else n_pts - 2
                    next_pos = k + 2
                    if next_pos >= n_pts:
                        continue
                    p_prev = seg[prev_pos]
                    p_next = seg[next_pos]
                    x_prev = _xyz_scalar(float(p_prev[0]), float(p_prev[1]))
                    x_next = _xyz_scalar(float(p_next[0]), float(p_next[1]))
                    if float(np.dot(x_prev, x_next)) > 1.0 - 1e-18:
                        base = int(piece_edge_starts[p_idx])
                        artificial_loc = {k}
                        if prev_pos <= n_pts - 2:
                            artificial_loc.add(prev_pos)
                        if next_pos <= n_pts - 2:
                            artificial_loc.add(next_pos)
                        for loc in artificial_loc:
                            gi = base + loc
                            if 0 <= gi < len(boundary_ok):
                                boundary_ok[gi] = False

    # bbox кусков (по координатам lon/lat)
    if p_count:
        starts_p = piece_offsets[:-1]
        pmin_lon = np.minimum.reduceat(lonlat[:, 0], starts_p)
        pmax_lon = np.maximum.reduceat(lonlat[:, 0], starts_p)
        pmin_lat = np.minimum.reduceat(lonlat[:, 1], starts_p)
        pmax_lat = np.maximum.reduceat(lonlat[:, 1], starts_p)
    else:
        pmin_lon = pmax_lon = pmin_lat = pmax_lat = np.zeros(0)

    n_lat = int(math.ceil(180.0 / INDEX_BIN_DEG))
    n_lon = int(math.ceil(360.0 / INDEX_BIN_DEG))
    pad = 0.05
    bin_cells: dict[tuple[int, int], set[int]] = {}
    for p in range(p_count):
        if not math.isfinite(float(pmin_lat[p])):
            continue
        cid = int(piece_to_cell[p])
        lat_lo = max(-90.0, float(pmin_lat[p]) - pad)
        lat_hi = min(90.0, float(pmax_lat[p]) + pad)
        lon_lo = max(-180.0, float(pmin_lon[p]) - pad)
        lon_hi = min(180.0, float(pmax_lon[p]) + pad)
        i_lat0 = max(0, min(n_lat - 1, int(math.floor((lat_lo + 90.0) / INDEX_BIN_DEG))))
        i_lat1 = max(0, min(n_lat - 1, int(math.floor((lat_hi + 90.0) / INDEX_BIN_DEG))))
        i_lon0 = max(0, min(n_lon - 1, int(math.floor((lon_lo + 180.0) / INDEX_BIN_DEG))))
        i_lon1 = max(0, min(n_lon - 1, int(math.floor((lon_hi + 180.0) / INDEX_BIN_DEG))))
        for il in range(i_lat0, i_lat1 + 1):
            for io in range(i_lon0, i_lon1 + 1):
                bin_cells.setdefault((il, io), set()).add(cid)

    bins: dict[tuple[int, int], dict] = {}
    for key, cset in bin_cells.items():
        cells_b = np.array(sorted(cset), dtype=np.int64)
        counts_b = cell_edge_counts[cells_b]
        starts_b = cell_edge_starts[cells_b]
        total_b = int(counts_b.sum())
        if total_b == 0:
            continue
        rep_starts = np.repeat(starts_b, counts_b)
        rep_local = (np.arange(total_b, dtype=np.int64)
                     - np.repeat(np.cumsum(counts_b) - counts_b, counts_b))
        edge_idx = rep_starts + rep_local
        offsets_b = np.concatenate([[0], np.cumsum(counts_b)]).astype(np.int64)
        areas_sr = np.array([mesh.cells[int(c)].area_m2
                             for c in cells_b], dtype=np.float64) / (
            float(mesh.radius_m) ** 2)
        bins[key] = {
            "cells": cells_b,
            "edge_idx": edge_idx.astype(np.int64),
            "offsets": offsets_b,
            "areas_sr": areas_sr,
        }

    return {
        "n_lat": n_lat,
        "n_lon": n_lon,
        "bin_deg": INDEX_BIN_DEG,
        "bins": bins,
        "edges_a": edges_a,
        "edges_b": edges_b,
        "edge_normals": normals,
        "valid_edge": valid_edge,
        "boundary_ok": boundary_ok,
        "boundary_len": boundary_len,
    }


def _lookup_in_bin(entry: dict, idx: dict, q: np.ndarray) -> int | None:
    """Точное попадание по кандидатам бина: граница → min id, иначе внутри."""
    ei = entry["edge_idx"]
    a = idx["edges_a"][ei]
    b = idx["edges_b"][ei]
    normals = idx["edge_normals"][ei]
    valid = idx["valid_edge"][ei]
    bl = idx["boundary_len"][ei]
    # winding number через гномоническую проекцию в касательную плоскость q:
    # ячейка содержит q, если проекция её границы обходит начало координат.
    if abs(float(q[2])) < 0.9:
        ref = np.array([0.0, 0.0, 1.0])
    else:
        ref = np.array([1.0, 0.0, 0.0])
    e1 = np.array([ref[1] * q[2] - ref[2] * q[1],
                   ref[2] * q[0] - ref[0] * q[2],
                   ref[0] * q[1] - ref[1] * q[0]])
    e1 /= math.sqrt(float(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]))
    e2 = np.array([q[1] * e1[2] - q[2] * e1[1],
                   q[2] * e1[0] - q[0] * e1[2],
                   q[0] * e1[1] - q[1] * e1[0]])
    basis = np.empty((3, 3), dtype=np.float64)
    basis[:, 0] = q
    basis[:, 1] = e1
    basis[:, 2] = e2
    m_edges = len(ei)
    ab = np.concatenate([a, b], axis=0) @ basis
    qa = ab[:m_edges, 0]
    qb = ab[m_edges:, 0]
    good = valid & (qa > 1e-12) & (qb > 1e-12)
    safe_qa = np.where(good, qa, 1.0)
    safe_qb = np.where(good, qb, 1.0)
    ax = ab[:m_edges, 1] / safe_qa
    ay = ab[:m_edges, 2] / safe_qa
    bx = ab[m_edges:, 1] / safe_qb
    by = ab[m_edges:, 2] / safe_qb
    ang = np.arctan2(ax * by - ay * bx, ax * bx + ay * by)
    if not good.all():
        ang = np.where(good, ang, 0.0)
    offsets = entry["offsets"]
    wind = np.add.reduceat(ang, offsets[:-1]) / (2.0 * math.pi)
    inside = np.abs(wind) > 0.5

    # граница: расстояние до дуги <= 1e-9 рад (искусственные замыкания
    # полярных ячеек через полюс не считаются границей)
    det = normals @ q
    boundary = np.zeros(len(ei), dtype=bool)
    bvalid = idx["boundary_ok"][ei]
    near = bvalid & (np.abs(det) <= _BOUNDARY_EPS * bl)
    if near.any():
        pos = np.nonzero(near)[0]
        aa = a[pos]
        bb = b[pos]
        nn = normals[pos]
        nn_len2 = bl[pos] * bl[pos]
        c = q[None, :] - ((nn @ q) / nn_len2)[:, None] * nn
        cn = np.linalg.norm(c, axis=1)
        c = c / np.where(cn > 0, cn, 1.0)[:, None]
        ab_dot = np.einsum("ij,ij->i", aa, bb)
        on_arc = ((np.einsum("ij,ij->i", c, aa) >= ab_dot - 1e-12)
                  & (np.einsum("ij,ij->i", c, bb) >= ab_dot - 1e-12))
        boundary[pos[on_arc]] = True
        bcount = np.add.reduceat(boundary.astype(np.int64), offsets[:-1])
        cells = entry["cells"]
        if (bcount > 0).any():
            return int(cells[int(np.argmax(bcount > 0))])
    cells = entry["cells"]
    if inside.any():
        return int(cells[int(np.argmax(inside))])
    return None


def _point_in_ring_xyz(q: np.ndarray, ring_xyz: np.ndarray) -> bool:
    """Точка q внутри сферического кольца (winding через гномон. проекцию)."""
    ref = np.array([0.0, 0.0, 1.0]) if abs(float(q[2])) < 0.9 else np.array(
        [1.0, 0.0, 0.0])
    e1 = np.cross(ref, q)
    n1 = float(np.linalg.norm(e1))
    if n1 <= 0.0:
        return False
    e1 /= n1
    e2 = np.cross(q, e1)
    a = ring_xyz[:-1]
    b = ring_xyz[1:]
    qa = a @ q
    qb = b @ q
    good = (qa > 1e-12) & (qb > 1e-12)
    if not good.any():
        return False
    safe_qa = np.where(good, qa, 1.0)
    safe_qb = np.where(good, qb, 1.0)
    ax = (a @ e1) / safe_qa
    ay = (a @ e2) / safe_qa
    bx = (b @ e1) / safe_qb
    by = (b @ e2) / safe_qb
    ang = np.arctan2(ax * by - ay * bx, ax * bx + ay * by)
    ang = np.where(good, ang, 0.0)
    wind = float(ang.sum()) / (2.0 * math.pi)
    return abs(wind) > 0.5


# ═══════════════════════════════════════════════════════════════════════════
# Сериализация: npz (save_mesh/load_mesh), поля (save_fields/load_fields)
# ═══════════════════════════════════════════════════════════════════════════

def _validate_field_array(name: str, arr: Any, n_cells: int) -> np.ndarray:
    if not isinstance(name, str) or not _FIELD_NAME_RE.match(name):
        raise ValueError(f"недопустимое имя поля: {name!r}")
    a = np.asarray(arr)
    if a.ndim != 1:
        raise ValueError(f"поле {name!r}: ожидается одномерный массив")
    if str(a.dtype) not in FIELD_DTYPES:
        raise ValueError(
            f"поле {name!r}: dtype {a.dtype} не допустим (нужен float64/uint8)")
    if a.shape[0] != n_cells:
        raise ValueError(
            f"поле {name!r}: длина {a.shape[0]} != числа ячеек {n_cells}")
    if str(a.dtype) == "float64" and not np.all(np.isfinite(a)):
        raise ValueError(f"поле {name!r}: NaN/inf не допускаются")
    return a


def _jsonable(obj: Any) -> Any:
    if isinstance(obj, Mapping):
        return {str(k): _jsonable(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_jsonable(v) for v in obj]
    if isinstance(obj, (np.integer,)):
        return int(obj)
    if isinstance(obj, (np.floating,)):
        return float(obj)
    if isinstance(obj, (np.bool_,)):
        return bool(obj)
    return obj


def _mesh_meta(mesh: Mesh) -> dict:
    n = len(mesh.cells)
    e = len(mesh.edges)
    return {
        "schema": SCHEMA,
        "version": VERSION,
        "body": {
            "radiusKm": float(mesh.radius_m) / 1000.0,
            "strategy": mesh.strategy,
            "params": _jsonable(mesh.params),
        },
        "counts": {"cells": n, "edges": e, "faces": _n_faces(n)},
        "index": {"method": LOOKUP_METHOD, "binDeg": INDEX_BIN_DEG},
    }


def _pack_mesh_arrays(mesh: Mesh, fields: Mapping[str, np.ndarray] | None = None):
    n = len(mesh.cells)
    e = len(mesh.edges)
    flat = _flatten_polygons(mesh)
    cell_offsets = flat["cell_offsets"].astype(np.int32)
    piece_offsets = flat["piece_offsets"].astype(np.int32)
    ring_sizes = flat["ring_sizes"].astype(np.int32)
    lonlat = flat["lonlat"].astype(np.float64)

    centers_lonlat = np.empty((n, 2), dtype=np.float64)
    areas = np.empty(n, dtype=np.float64)
    nb_offsets = np.zeros(n + 1, dtype=np.int32)
    nb_ids: list[int] = []
    for i, c in enumerate(mesh.cells):
        centers_lonlat[i, 0] = float(c.center_lon)
        centers_lonlat[i, 1] = float(c.center_lat)
        areas[i] = float(c.area_m2)
        nb = [int(v) for v in c.neighbors]
        nb_ids.extend(nb)
        nb_offsets[i + 1] = len(nb_ids)
    neighbors_ids = np.asarray(nb_ids, dtype=np.int32)

    centers_xyz = mesh._ensure_centers_xyz().astype(np.float64, copy=True)
    edges_ab = np.empty((e, 2), dtype=np.int32)
    edges_len = np.empty(e, dtype=np.float64)
    edges_sh = np.empty(e, dtype=np.float64)
    for k, ed in enumerate(mesh.edges):
        edges_ab[k, 0] = int(ed.a)
        edges_ab[k, 1] = int(ed.b)
        edges_len[k] = float(ed.length_m)
        edges_sh[k] = float(ed.shared_length_m)

    meta = _mesh_meta(mesh)
    meta_str = json.dumps(meta, ensure_ascii=False, separators=(",", ":"))
    arrays = {
        "meta": np.array(meta_str),
        "centers_lonlat": centers_lonlat,
        "centers_xyz": centers_xyz,
        "areas_m2": areas,
        "neighbors_offsets": nb_offsets,
        "neighbors_ids": neighbors_ids,
        "edges_ab": edges_ab,
        "edges_length_m": edges_len,
        "edges_shared_length_m": edges_sh,
        "polygon_offsets": cell_offsets,
        "polygon_piece_offsets": piece_offsets,
        "polygon_ring_sizes": ring_sizes,
        "polygon_lonlat": lonlat,
    }
    if fields:
        fields_meta = {}
        for name, arr in fields.items():
            a = _validate_field_array(name, arr, n)
            arrays[f"fields/{name}"] = np.array(a, copy=True)
            fields_meta[name] = {"dtype": str(a.dtype)}
        arrays["fields_meta"] = np.array(
            json.dumps(fields_meta, ensure_ascii=False, separators=(",", ":")))
    return arrays


def save_mesh(mesh: Mesh, path: str | Path, *,
              fields: Mapping[str, np.ndarray] | None = None,
              compressed: bool = True) -> Path:
    """Запись меша в `.npz` (`planet.climate-mesh/1`, контракт §4.2)."""
    p = Path(path)
    if p.parent and not p.parent.exists():
        p.parent.mkdir(parents=True, exist_ok=True)
    arrays = _pack_mesh_arrays(mesh, fields)
    if compressed:
        np.savez_compressed(p, **arrays)
    else:
        np.savez(p, **arrays)
    return p


def load_mesh(path: str | Path) -> Mesh:
    """Чтение меша из `.npz` (контракт §4.2); проверяет `meta.schema`."""
    p = Path(path)
    if not p.is_file():
        raise FileNotFoundError(str(p))
    with np.load(p, allow_pickle=False) as z:
        names = set(z.files)
        required = {
            "meta", "centers_lonlat", "areas_m2", "neighbors_offsets",
            "neighbors_ids", "edges_ab", "edges_length_m",
            "edges_shared_length_m", "polygon_offsets",
            "polygon_piece_offsets", "polygon_ring_sizes", "polygon_lonlat",
        }
        missing = sorted(required - names)
        if missing:
            raise ValueError(f"load_mesh: в архиве нет ключей {missing}")
        meta_raw = z["meta"]
        try:
            meta_text = str(meta_raw.item()) if meta_raw.ndim == 0 else str(meta_raw)
            meta = json.loads(meta_text)
        except Exception as exc:
            raise ValueError(f"load_mesh: нечитаемая meta: {exc}") from exc
        if meta.get("schema") != SCHEMA:
            raise ValueError(
                f"load_mesh: schema {meta.get('schema')!r} != {SCHEMA!r}")
        if int(meta.get("version", VERSION)) != VERSION:
            raise ValueError(
                f"load_mesh: неподдерживаемая версия {meta.get('version')!r}")
        body = meta.get("body", {})
        radius_km = float(body.get("radiusKm", DEFAULT_RADIUS_KM))
        counts = meta.get("counts", {})
        centers_lonlat = np.asarray(z["centers_lonlat"], dtype=np.float64)
        areas = np.asarray(z["areas_m2"], dtype=np.float64)
        nb_offsets = np.asarray(z["neighbors_offsets"], dtype=np.int64)
        nb_ids = np.asarray(z["neighbors_ids"], dtype=np.int64)
        edges_ab = np.asarray(z["edges_ab"], dtype=np.int64)
        edges_len = np.asarray(z["edges_length_m"], dtype=np.float64)
        edges_sh = np.asarray(z["edges_shared_length_m"], dtype=np.float64)
        cell_offsets = np.asarray(z["polygon_offsets"], dtype=np.int64)
        piece_offsets = np.asarray(z["polygon_piece_offsets"], dtype=np.int64)
        ring_sizes = np.asarray(z["polygon_ring_sizes"], dtype=np.int64)
        lonlat = np.asarray(z["polygon_lonlat"], dtype=np.float64)
        centers_xyz = (np.asarray(z["centers_xyz"], dtype=np.float64)
                       if "centers_xyz" in names else None)

    n = int(counts.get("cells", centers_lonlat.shape[0]))
    e = int(counts.get("edges", edges_ab.shape[0]))
    if centers_lonlat.shape != (n, 2) or areas.shape != (n,):
        raise ValueError("load_mesh: несовпадение размеров centers/areas")
    if edges_ab.shape != (e, 2):
        raise ValueError("load_mesh: несовпадение формы edges_ab")
    if nb_offsets.shape != (n + 1,) or nb_offsets[0] != 0:
        raise ValueError("load_mesh: некорректные neighbors_offsets")
    if int(nb_offsets[-1]) != len(nb_ids):
        raise ValueError("load_mesh: neighbors_ids не соответствует offsets")
    if cell_offsets.shape != (n + 1,) or cell_offsets[0] != 0:
        raise ValueError("load_mesh: некорректные polygon_offsets")
    p_count = int(cell_offsets[-1])
    if ring_sizes.shape != (p_count,):
        raise ValueError("load_mesh: некорректные polygon_ring_sizes")
    if piece_offsets.shape != (p_count + 1,) or piece_offsets[0] != 0:
        raise ValueError("load_mesh: некорректные polygon_piece_offsets")
    if int(piece_offsets[-1]) != len(lonlat):
        raise ValueError("load_mesh: polygon_lonlat не соответствует offsets")
    if not np.array_equal(np.diff(piece_offsets), ring_sizes):
        raise ValueError("load_mesh: ring_sizes не согласованы с offsets")

    cells: list[Cell] = []
    for i in range(n):
        pieces = []
        p0 = int(cell_offsets[i])
        p1 = int(cell_offsets[i + 1])
        for pp in range(p0, p1):
            v0 = int(piece_offsets[pp])
            v1 = int(piece_offsets[pp + 1])
            ring = [[float(lonlat[k, 0]), float(lonlat[k, 1])]
                    for k in range(v0, v1)]
            pieces.append([ring])
        n0 = int(nb_offsets[i])
        n1 = int(nb_offsets[i + 1])
        cells.append(Cell(
            id=i,
            center_lon=float(centers_lonlat[i, 0]),
            center_lat=float(centers_lonlat[i, 1]),
            area_m2=float(areas[i]),
            polygon=pieces,
            neighbors=[int(v) for v in nb_ids[n0:n1]],
        ))
    edges = [
        Edge(a=int(edges_ab[k, 0]), b=int(edges_ab[k, 1]),
             length_m=float(edges_len[k]),
             shared_length_m=float(edges_sh[k]))
        for k in range(e)
    ]
    mesh = Mesh(
        radius_m=radius_km * 1000.0,
        strategy=str(body.get("strategy", GRID_STRATEGY)),
        params=dict(body.get("params", {}) or {}),
        cells=cells,
        edges=edges,
        centers_xyz=centers_xyz,
    )
    if mesh.centers_xyz is None:
        mesh._ensure_centers_xyz()
    return mesh


def save_fields(path: str | Path, fields: Mapping[str, np.ndarray], *,
                meta: Mapping[str, Any] | None = None) -> Path:
    """Запись полей по ячейкам в npz (контракт §4.3)."""
    if not isinstance(fields, Mapping) or not fields:
        raise ValueError("save_fields: fields должен быть непустым словарём")
    lengths = set()
    prepared: dict[str, np.ndarray] = {}
    fields_meta: dict[str, Any] = {}
    for name, arr in fields.items():
        a = np.asarray(arr)
        if not _FIELD_NAME_RE.match(str(name)):
            raise ValueError(f"недопустимое имя поля: {name!r}")
        if a.ndim != 1:
            raise ValueError(f"поле {name!r}: ожидается одномерный массив")
        if str(a.dtype) not in FIELD_DTYPES:
            raise ValueError(
                f"поле {name!r}: dtype {a.dtype} не допустим")
        if str(a.dtype) == "float64" and not np.all(np.isfinite(a)):
            raise ValueError(f"поле {name!r}: NaN/inf не допускаются")
        lengths.add(a.shape[0])
        prepared[str(name)] = a
        fm = dict(meta.get(name, {})) if isinstance(meta, Mapping) else {}
        fm["dtype"] = str(a.dtype)
        fields_meta[str(name)] = fm
    if len(lengths) != 1:
        raise ValueError("save_fields: поля разной длины")
    n = int(next(iter(lengths)))
    p = Path(path)
    if p.parent and not p.parent.exists():
        p.parent.mkdir(parents=True, exist_ok=True)
    arrays: dict[str, np.ndarray] = {}
    for name, a in prepared.items():
        arrays[f"fields/{name}"] = np.array(a, copy=True)
    arrays["fields_meta"] = np.array(
        json.dumps(fields_meta, ensure_ascii=False, separators=(",", ":")))
    # meta для проверки длины при load_fields (контракт §4.3)
    arrays["meta"] = np.array(json.dumps(
        {"schema": SCHEMA, "version": VERSION,
         "counts": {"cells": n}},
        ensure_ascii=False, separators=(",", ":")))
    np.savez_compressed(p, **arrays)
    return p


def load_fields(path: str | Path) -> dict[str, np.ndarray]:
    """Чтение полей по ячейкам из npz (контракт §4.3)."""
    p = Path(path)
    if not p.is_file():
        raise FileNotFoundError(str(p))
    out: dict[str, np.ndarray] = {}
    expected_n: int | None = None
    with np.load(p, allow_pickle=False) as z:
        if "meta" in z.files:
            try:
                meta_raw = z["meta"]
                meta_text = (str(meta_raw.item())
                             if meta_raw.ndim == 0 else str(meta_raw))
                meta = json.loads(meta_text)
                counts = meta.get("counts", {})
                if "cells" in counts:
                    expected_n = int(counts["cells"])
            except Exception as exc:
                raise ValueError(f"load_fields: нечитаемая meta: {exc}") from exc
        for key in z.files:
            if not key.startswith("fields/"):
                continue
            name = key.split("/", 1)[1]
            if not _FIELD_NAME_RE.match(name):
                raise ValueError(f"load_fields: недопустимое имя поля {name!r}")
            arr = np.asarray(z[key])
            if arr.ndim != 1:
                raise ValueError(f"load_fields: поле {name!r} не одномерное")
            if str(arr.dtype) not in FIELD_DTYPES:
                raise ValueError(
                    f"load_fields: поле {name!r} dtype {arr.dtype} не допустим")
            if str(arr.dtype) == "float64" and not np.all(np.isfinite(arr)):
                raise ValueError(f"load_fields: поле {name!r} содержит NaN/inf")
            if expected_n is not None and arr.shape[0] != expected_n:
                raise ValueError(
                    f"load_fields: поле {name!r} длины {arr.shape[0]}, "
                    f"ожидалось {expected_n}")
            out[name] = np.array(arr, copy=True)
    if not out:
        raise ValueError("load_fields: в файле нет полей fields/*")
    lengths = {a.shape[0] for a in out.values()}
    if len(lengths) != 1:
        raise ValueError("load_fields: поля разной длины")
    return out


# ═══════════════════════════════════════════════════════════════════════════
# Проверки для validate()
# ═══════════════════════════════════════════════════════════════════════════

def _check_cell_polygon(c: Cell, radius_m: float) -> tuple[bool, float]:
    """Проверка полигона ячейки и его сферической площади (стерад.)."""
    try:
        poly = c.polygon
        if not isinstance(poly, list) or not poly:
            return False, 0.0
        clon = float(c.center_lon)
        clat = float(c.center_lat)
        if not (math.isfinite(clon) and math.isfinite(clat)):
            return False, 0.0
        if clat < -90.0 or clat > 90.0 or clon < -180.0 or clon > 180.0:
            return False, 0.0
        total_area = 0.0
        for piece in poly:
            if not isinstance(piece, list) or len(piece) != 1:
                return False, 0.0
            ring = piece[0]
            if not isinstance(ring, list) or len(ring) < 4:
                return False, 0.0
            arr = np.asarray(ring, dtype=np.float64)
            if arr.ndim != 2 or arr.shape[1] != 2:
                return False, 0.0
            if not np.all(np.isfinite(arr)):
                return False, 0.0
            if (np.any(arr[:, 0] < -180.0 - 1e-12)
                    or np.any(arr[:, 0] > 180.0 + 1e-12)
                    or np.any(arr[:, 1] < -90.0 - 1e-12)
                    or np.any(arr[:, 1] > 90.0 + 1e-12)):
                return False, 0.0
            arr[:, 0] = np.clip(arr[:, 0], -180.0, 180.0)
            arr[:, 1] = np.clip(arr[:, 1], -90.0, 90.0)
            if not (arr[0, 0] == arr[-1, 0] and arr[0, 1] == arr[-1, 1]):
                return False, 0.0
            xyz = _xyz_from_lonlat(arr[:, 0], arr[:, 1])
            # Площадь куска: знаковый веер из первой вершины контура
            # (сферическая формула корректна для простого контура).
            piece_area = float(_signed_fan_angle(
                xyz[0], xyz[1:-2], xyz[2:-1]).sum())
            if not math.isfinite(piece_area) or piece_area <= 0.0:
                return False, 0.0
            total_area += piece_area
        return True, total_area
    except Exception:
        return False, 0.0


def _center_inside_polygon(c: Cell, *, check_valid: bool = True) -> bool:
    """Центр ячейки внутри её полигона (хотя бы в одном куске)."""
    try:
        if check_valid:
            ok, _ = _check_cell_polygon(c, 1.0)
            if not ok:
                return False
        center = _xyz_scalar(float(c.center_lon), float(c.center_lat))
        for piece in c.polygon:
            ring = np.asarray(piece[0], dtype=np.float64)
            xyz = _xyz_from_lonlat(ring[:, 0], ring[:, 1])
            if _point_in_ring_xyz(center, xyz):
                return True
        # Центр на шве ±180° (искусственный разрез внутри ячейки): проверяем
        # небольшим сдвигом по долготе в обе стороны от меридиана.
        if abs(float(c.center_lon) + 180.0) < 1e-9 and len(c.polygon) > 1:
            for shift in (-1e-6, 1e-6):
                lon_p = _normalize_lon(float(c.center_lon) + shift)
                q = _xyz_scalar(lon_p, float(c.center_lat))
                for piece in c.polygon:
                    ring = np.asarray(piece[0], dtype=np.float64)
                    xyz = _xyz_from_lonlat(ring[:, 0], ring[:, 1])
                    if _point_in_ring_xyz(q, xyz):
                        return True
    except Exception:
        return False
    return False


__all__ = [
    "SCHEMA", "VERSION", "GRID_STRATEGY", "DEFAULT_RADIUS_KM",
    "DEFAULT_FREQ", "DEFAULT_REFINE_LEVELS", "DEFAULT_REFINE_THRESHOLD",
    "LOOKUP_METHOD", "NEAREST_METHOD", "TIE_RULE", "INDEX_BIN_DEG",
    "AREA_REL_TOL", "SOLVER_DECISION", "FIELD_DTYPES",
    "Cell", "Edge", "Mesh",
    "build_mesh", "save_mesh", "load_mesh", "save_fields", "load_fields",
]
