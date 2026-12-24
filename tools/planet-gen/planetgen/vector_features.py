"""Vector-first слой: векторные объекты состояния, GeoJSON-экспорт, L1.

Переход от grid-first хранения к vector-first (см.
docs/plans/vector-first-transition-plan.md, фазы V1–V6):

* контуры плит (``Plate.outline`` уже вычислены в plates.build_plates)
  сериализуются как vector-feature records, а не выбрасываются (V1);
* маски литосферных особенностей векторизуются один раз при генерации
  (точки -> MultiPoint, остальное -> MultiPolygon) и хранятся в state (V2/V3);
* просмотрщик рендерит вектор напрямую, без повторного контурирования (V4);
* внешние GeoJSON-карты сохраняются как векторные записи (V5, тип
  ``litoform_external``);
* экспорт ``planet.topology-l1/1`` для SGM (V6, Python-сторона; C++ импортёр —
  отдельная стадия C2 контракта planet-map-l1-l2-l3).

Формат record: ``planet.geology/vector-feature/1`` (расширение
``planet.geology/record/1`` с обязательным ``geometry`` GeoJSON).

Координаты: lon/lat WGS84-подобные градусы. Контуры плит приходят в map-пространстве
``x∈[0,360], y∈[0,180]`` (``_map_of``), откуда ``lon=x-180, lat=90-y``.
Шов (antimeridian, VF-Q2): кольца с прыжком ``|Δlon|>180`` разбиваются на части;
части у шва хранятся как отдельные полигоны (MultiPolygon), без флага crossesSeam.
"""
from __future__ import annotations

import json
import math
from pathlib import Path
from typing import Any, Iterable

from .vector_index import VectorIndex  # noqa: F401  (реэкспорт для VF-Q5)

VECTOR_RECORD_SCHEMA = "planet.geology/vector-feature/1"
PRODUCER_PLATES = "lithosphere.plates@0.2.0"
PRODUCER_FEATURES = "lithosphere.features@0.2.0"
PRODUCER_EXTERNAL = "external.gplates@0.2.0"

# Поле state -> (имя litoform для просмотрщика, способ геометрии).
# point: центры клеток (MultiPoint); polygon: контур маски (MultiPolygon).
FEATURE_VECTOR_SPEC: dict[str, tuple[str, str]] = {
    "lithosphere.volcano_id": ("Volcano", "point"),
    "lithosphere.hot_spot_id": ("HotSpot", "point"),
    "lithosphere.seamount_id": ("Seamount", "point"),
    "lithosphere.hot_spot_trail_id": ("HotSpotTrail", "polygon"),
    "lithosphere.aseismic_ridge": ("AseismicRidge", "polygon"),
    "lithosphere.island_arc_id": ("IslandArc", "polygon"),
    "lithosphere.slab_edge": ("SlabEdge", "polygon"),
    "lithosphere.ophiolite_id": ("Ophiolite", "polygon"),
    "lithosphere.pluton_id": ("Pluton", "polygon"),
    "lithosphere.large_igneous_province_id": ("LargeIgneousProvince", "polygon"),
    "lithosphere.terrane_boundary": ("TerraneBoundary", "polygon"),
    "lithosphere.terrane_id": ("ContinentalFragment", "polygon"),
    "lithosphere.craton_province_id": ("Craton", "polygon"),
    "lithosphere.fault_mask": ("Fault", "line"),
    "lithosphere.coastline": ("Coastline", "line"),
    "lithosphere.isochron": ("Isochron", "line"),
    "lithosphere.transitional_crust": ("TransitionalCrust", "polygon"),
    "lithosphere.transform_boundary": ("Transform", "polygon"),
    "lithosphere.orogenic_belt": ("OrogenicBelt", "polygon"),
    "lithosphere.passive_margin": ("PassiveContinentalBoundary", "polygon"),
    "lithosphere.extended_continental_crust": ("ExtendedContinentalCrust", "polygon"),
    "lithosphere.mid_ocean_ridge": ("MidOceanRidge", "line"),
    "lithosphere.continental_rift": ("ContinentalRift", "line"),
    "lithosphere.fracture_zone_line": ("FractureZone", "line"),
    "lithosphere.suture_line": ("Suture", "line"),
    "lithosphere.subduction_line": ("SubductionZone", "line"),
}


# ───────────────────────────── координаты и шов ─────────────────────────────

def map_xy_to_lonlat(x: float, y: float) -> tuple[float, float]:
    """Map-координаты генератора ([0,360]×[0,180]) -> (lon, lat) в градусах."""
    lon = float(x) - 180.0
    lat = 90.0 - float(y)
    if lon > 180.0:
        lon -= 360.0
    if lon < -180.0:
        lon += 360.0
    return lon, lat


def split_ring_antimeridian(ring: list) -> list[list[list[float]]]:
    """Разбить кольцо lon/lat по шву ±180 (VF-Q2).

    Возвращает список замкнутых частей-кольц. Если прыжков через шов нет,
    возвращает исходное кольцо (замкнутое) как единственную часть.
    """
    pts = [[float(p[0]), float(p[1])] for p in ring]
    if len(pts) < 3:
        return [pts] if len(pts) >= 3 else []
    if pts[0] == pts[-1]:
        pts = pts[:-1]
    n = len(pts)
    jumps: set[int] = set()
    for i in range(n):
        a = pts[i]
        b = pts[(i + 1) % n]
        if abs(b[0] - a[0]) > 180.0:
            jumps.add(i)
    if not jumps:
        return [pts + [pts[0]]]
    parts: list[list[list[float]]] = []
    start = (min(jumps) + 1) % n
    run: list[list[float]] = []
    idx = start
    for _ in range(n):
        run.append(pts[idx])
        edge_from = idx
        idx = (idx + 1) % n
        if edge_from in jumps:
            if len(run) >= 3:
                parts.append(run + [run[0]])
            run = []
    if len(run) >= 3:
        parts.append(run + [run[0]])
    return parts


def _outline_pieces_to_geometry(pieces: Iterable) -> dict | None:
    """Куски контура плиты (map xy) -> GeoJSON Polygon/MultiPolygon (lon/lat)."""
    rings: list[list[list[float]]] = []
    for piece in pieces or []:
        if not piece or len(piece) < 3:
            continue
        lonlat = [list(map_xy_to_lonlat(x, y)) for x, y in piece]
        for part in split_ring_antimeridian(lonlat):
            if len(part) >= 4:
                rings.append(part)
    if not rings:
        return None
    if len(rings) == 1:
        return {"type": "Polygon", "coordinates": [rings[0]]}
    return {"type": "MultiPolygon", "coordinates": [[r] for r in rings]}


# ───────────────────────────── растровые маски → вектор ─────────────────────────────

def _node_grid(mask: list[list]) -> list[list[float]]:
    ny = len(mask)
    nx = len(mask[0]) if ny else 0
    node = [[0.0] * (nx + 1) for _ in range(ny + 1)]
    for j in range(ny + 1):
        for i in range(nx + 1):
            vals = [
                float(mask[j + dj][i + di])
                for dj, di in ((-1, -1), (-1, 0), (0, -1), (0, 0))
                if 0 <= j + dj < ny and 0 <= i + di < nx
            ]
            node[j][i] = sum(vals) / len(vals) if vals else 0.0
    return node


def mask_grid_to_geometry(grid: list[list], ny: int, nx: int) -> dict | None:
    """Контур маски 0/1 через isobands (та же геометрия, что в просмотрщике).

    Возвращает MultiPolygon/Polygon в lon/lat или None, если нет площади.
    Маршевые квадраты вызываются один раз при генерации, а не при рендере (V3/V4).
    """
    try:
        from .isobands import build_bands
    except Exception:
        return None
    if not grid or not ny or not nx:
        return None
    try:
        node = _node_grid(grid)
        bands = build_bands(node, nx, ny, [0.0, 0.5, 1.0],
                            step=1, tolerance_deg=0.02)
    except Exception:
        return None
    polygons: list[list[list[list[float]]]] = []
    for low, _high, polys in bands:
        if low < 0.5:
            continue
        for poly in polys or []:
            rings: list[list[list[float]]] = []
            for ring in poly:
                if len(ring) < 3:
                    continue
                coords = [[float(x), float(y)] for x, y in ring]
                for part in split_ring_antimeridian(coords):
                    if len(part) >= 4:
                        rings.append(part)
            if rings:
                polygons.append(rings)
    if not polygons:
        return None
    if len(polygons) == 1:
        return {"type": "Polygon", "coordinates": polygons[0]}
    return {"type": "MultiPolygon", "coordinates": polygons}


def mask_grid_to_lines(grid: list[list], ny: int, nx: int) -> dict | None:
    """Тонкая линейная граница (1-клеточная маска) -> GeoJSON Line/MultiLineString.

    Центры соседних True-клеток соединяются отрезками и сшиваются в цепочки
    (`vector.chain`). Это даёт осевую линию границы, а не ленту-контур. Шов
    ±180 не перекидывается длинным сегментом: линия у края карты заканчивается
    и продолжается у другого края (две части MultiLineString). Для широких
    зон/блобов цепочки могут быть неполными — тогда вызывающий откатывается
    на полигон-ленту (`mask_grid_to_geometry`).
    """
    from . import vector as _vector

    if not grid or not ny or not nx:
        return None
    cells: set[tuple[int, int]] = set()
    for j in range(ny):
        row = grid[j] if j < len(grid) else []
        for i in range(nx):
            v = row[i] if i < len(row) else 0
            if v:
                cells.add((j, i))
    if not cells:
        return None

    segments = []
    for j, i in cells:
        x, y = i + 0.5, j + 0.5
        if (j, i + 1) in cells:  # вправо, без перекидывания шва
            segments.append(((x, y), (i + 1.5, y)))
        if (j + 1, i) in cells:  # вниз
            segments.append(((x, y), (x, j + 1.5)))
    if not segments:
        # одиночные клетки — точками не линия; возвращаем None (фолбэк на ленту)
        return None

    try:
        chains = _vector.chain(segments)
    except Exception:
        return None

    parts: list[list[list[float]]] = []

    def cell_to_lonlat(x: float, y: float) -> list[float]:
        # x,y — в единицах клеток сетки (0..nx, 0..ny), НЕ градусы карты.
        return [-180.0 + 360.0 * x / nx, 90.0 - 180.0 * y / ny]

    for chain in chains:
        if not chain or len(chain) < 2:
            continue
        lonlat = [cell_to_lonlat(float(x), float(y)) for x, y in chain]
        for piece in split_line_antimeridian(lonlat):
            if len(piece) >= 2:
                parts.append(piece)
    if not parts:
        return None
    if len(parts) == 1:
        return {"type": "LineString", "coordinates": parts[0]}
    return {"type": "MultiLineString", "coordinates": parts}


def split_line_antimeridian(coords: list[list[float]]) -> list[list[list[float]]]:
    """Разбить ломаную lon/lat в местах прыжка через шов ±180 (VF-Q2)."""
    if len(coords) < 2:
        return [coords] if coords else []
    parts: list[list[list[float]]] = [[coords[0]]]
    for prev, cur in zip(coords, coords[1:]):
        if abs(cur[0] - prev[0]) > 180.0:
            parts.append([cur])
        else:
            parts[-1].append(cur)
    return [p for p in parts if len(p) >= 2]


def _chaikin_open(points: list, iterations: int = 2) -> list:
    """Сглаживание разомкнутой ломаной алгоритмом Чайкина (концы сохраняются)."""
    pts = [(float(x), float(y)) for x, y in points]
    for _ in range(max(0, iterations)):
        if len(pts) < 3:
            break
        out = [pts[0]]
        for i in range(len(pts) - 1):
            p0, p1 = pts[i], pts[i + 1]
            out.append((0.75 * p0[0] + 0.25 * p1[0], 0.75 * p0[1] + 0.25 * p1[1]))
            out.append((0.25 * p0[0] + 0.75 * p1[0], 0.25 * p0[1] + 0.75 * p1[1]))
        out.append(pts[-1])
        pts = out
    return pts


def trace_typed_boundaries(labels: Any, classify: Any, *,
                           smooth_iterations: int = 2) -> dict[str, dict]:
    """Гладкие типизированные границы плит на карте меток высокого разрешения.

    Маршевые квадраты по сетке, но каждый сегмент
    типизируется по паре соседних плит через ``pair_info`` (код/кора из
    попарной классификации ``_plate_geo_inputs``). Сегменты одного типа
    сшиваются (``vector.chain``), сглаживаются Чайкиным и переводятся в
    lon/lat. Возвращает ``{litoform: GeoJSON Line/MultiLineString}``.

    В отличие от центрлайнов из растровой сетки 64×32, линии строятся на
    полном разрешении меток (например 720×360) и идут по реальным границам
    плит произвольной формы, а не по ортогональным центрам клеток.
    """
    import numpy as _np
    from . import vector as _vector

    arr = _np.asarray(labels)
    if arr.ndim != 2 or arr.size == 0 or not callable(classify):
        return {}
    rows, cols = int(arr.shape[0]), int(arr.shape[1])

    def cell_to_lonlat(x: float, y: float) -> list[float]:
        return [-180.0 + 360.0 * x / cols, 90.0 - 180.0 * y / rows]

    groups: dict[str, list] = {}
    for j in range(rows):
        j1 = (j + 1) % rows
        for i in range(cols):
            i1 = (i + 1) % cols
            a = int(arr[j, i]); b = int(arr[j, i1])
            c = int(arr[j1, i1]); d = int(arr[j1, i])
            if a == b == c == d:
                continue
            mids = ((i + 0.5, j), (i + 1.0, j + 0.5),
                    (i + 0.5, j + 1.0), (i, j + 0.5))
            edges = ((a, b), (b, c), (d, c), (a, d))
            active = [k for k, (p, q) in enumerate(edges) if p != q]
            if not active:
                continue

            if len(active) == 2:
                k1, k2 = active
                labs: set[int] = set()
                for k in (k1, k2):
                    p, q = edges[k]
                    labs.add(int(p)); labs.add(int(q))
                if len(labs) == 2:
                    X, Y = sorted(labs)
                    mx = 0.5 * (mids[k1][0] + mids[k2][0])
                    my = 0.5 * (mids[k1][1] + mids[k2][1])
                    mlon, mlat = cell_to_lonlat(mx, my)
                    lito = classify(X, Y, mlon, mlat)
                    if lito:
                        groups.setdefault(lito, []).append((mids[k1], mids[k2]))
            else:
                centre = (i + 0.5, j + 0.5)
                for k in active:
                    p, q = edges[k]
                    if p == q:
                        continue
                    mx = 0.5 * (mids[k][0] + centre[0])
                    my = 0.5 * (mids[k][1] + centre[1])
                    mlon, mlat = cell_to_lonlat(mx, my)
                    lito = classify(int(p), int(q), mlon, mlat)
                    if lito:
                        groups.setdefault(lito, []).append((mids[k], centre))

    result: dict[str, dict] = {}
    for lito, segments in groups.items():
        if not segments:
            continue
        try:
            chains = _vector.chain(segments)
        except Exception:
            continue
        lines: list[list[list[float]]] = []
        for chain in chains:
            if not chain or len(chain) < 2:
                continue
            pts = _chaikin_open(chain, smooth_iterations)
            lonlat = [cell_to_lonlat(float(x), float(y)) for x, y in pts]
            for part in split_line_antimeridian(lonlat):
                if len(part) >= 2:
                    lines.append(part)
        if not lines:
            continue
        if len(lines) == 1:
            result[lito] = {"type": "LineString", "coordinates": lines[0]}
        else:
            result[lito] = {"type": "MultiLineString", "coordinates": lines}
    return result


def derive_boundaries_from_outlines(outlines: dict, classify, *,
                                    cell_deg: float = 4.0,
                                    max_neighbor_dist_deg: float = 3.0,
                                    search_radius: int = 2) -> dict[str, dict]:
    """Чистый vector-to-vector вывод границ из колец плит и их движения.

    Вход — ТОЛЬКО векторные плиты: ``outlines[pid] = [кольцо lon/lat, ...]``
    (уже сглаженные ``Plate.outline``) и колбэк
    ``classify(pid_a, pid_b, lon, lat) -> litoform | None``, который по
    относительному Эйлерову движению двух плит вдоль точки границы возвращает
    тип (ridge/rift/subduction/suture/transform/fracture). Никаких растров,
    ny/nx, масок и маршевых квадратов: сетка Вороного была лишь одноразовым
    импортом покрытия в кольца, дальше работают только векторные дуги.

    Соседняя плита для дуги находится векторно: пространственный хэш по
    сегментам колец + wrapped point-to-segment расстояние (шов ±180 и
    полярные сужения учтены локальной касательной рамкой). Общий край
    излучается один раз — стороной с ``pid < neighbor`` (две плиты рисуют
    одну и ту же дугу навстречу друг другу; ориентация движения инвариантна
    к перестановке, поэтому тип совпадает с обеих сторон).
    """
    import math

    def wrap_dx(d: float) -> float:
        while d > 180.0:
            d -= 360.0
        while d < -180.0:
            d += 360.0
        return d

    nb_x = max(1, int(round(360.0 / cell_deg)))
    nb_y = max(1, int(round(180.0 / cell_deg)))
    segments: list[tuple[int, tuple, tuple]] = []
    buckets: dict[tuple[int, int], list[int]] = {}

    def bucket_of(lon: float, lat: float) -> tuple[int, int]:
        i = int(math.floor((lon + 180.0) / cell_deg)) % nb_x
        j = max(0, min(nb_y - 1, int(math.floor((lat + 90.0) / cell_deg))))
        return i, j

    # 1) индекс всех сегментов площадок по бакетам. Длинные рёбра (после
    # перехода на точные кольца их стало много) режутся на куски <= 10 град:
    # пропускать их нельзя - именно на них лежат общие границы соседей.
    for pid, rings in (outlines or {}).items():
        for ring in rings or []:
            for k in range(len(ring) - 1):
                a, b = ring[k], ring[k + 1]
                if not a or not b or len(a) < 2 or len(b) < 2:
                    continue
                dlon = wrap_dx(float(b[0]) - float(a[0]))
                dlat = float(b[1]) - float(a[1])
                cl = math.cos(math.radians(max(-89.0, min(89.0, 0.5 * (a[1] + b[1])))))
                span = math.hypot(dlon * max(cl, 1e-6), dlat)
                pieces = max(1, int(math.ceil(span / 10.0)))
                for q in range(pieces):
                    t0 = q / pieces
                    t1 = (q + 1) / pieces
                    pa = (float(a[0]) + t0 * (float(b[0]) - float(a[0])),
                          float(a[1]) + t0 * (float(b[1]) - float(a[1])))
                    pb = (float(a[0]) + t1 * (float(b[0]) - float(a[0])),
                          float(a[1]) + t1 * (float(b[1]) - float(a[1])))
                    si = len(segments)
                    segments.append((int(pid), pa, pb))
                    bi, bj = bucket_of(pa[0], pa[1])
                    buckets.setdefault((bi, bj), []).append(si)

    def local_point_segment_dist(lon0: float, lat0: float, a, b) -> float:
        cl = math.cos(math.radians(max(-89.9, min(89.9, lat0)))) or 1e-6

        def loc(pt):
            return wrap_dx(pt[0] - lon0) * cl, pt[1] - lat0

        ax, ay = loc(a)
        bx, by = loc(b)
        dx, dy = bx - ax, by - ay
        l2 = dx * dx + dy * dy
        if l2 < 1e-12:
            cx, cy = ax, ay
        else:
            t = max(0.0, min(1.0, -(ax * dx + ay * dy) / l2))
            cx, cy = ax + t * dx, ay + t * dy
        return math.hypot(cx, cy)

    def neighbor_at(pid: int, lon: float, lat: float):
        bi, bj = bucket_of(lon, lat)
        best_d, best_q = max_neighbor_dist_deg, None
        for rj in range(-search_radius, search_radius + 1):
            for ri in range(-search_radius, search_radius + 1):
                key = ((bi + ri) % nb_x, max(0, min(nb_y - 1, bj + rj)))
                for si in buckets.get(key, ()):  # шов: i оборачивается по nb_x
                    q, a, b = segments[si]
                    if q == pid:
                        continue
                    d = local_point_segment_dist(lon, lat, a, b)
                    if d <= best_d:
                        best_d, best_q = d, q
        return best_q

    # 2) обход колец: сосед + движение -> типизированные дуги, дедуп по pid<q
    parts_by_lito: dict[str, list[list[list[float]]]] = {}
    for pid, rings in (outlines or {}).items():
        pid = int(pid)
        for ring in rings or []:
            if len(ring) < 3:
                continue
            run_lito = run_q = None
            coords: list[list[float]] = []

            def flush():
                nonlocal coords
                if run_lito and pid < (run_q if run_q is not None else pid + 1) and len(coords) >= 2:
                    for part in split_line_antimeridian(coords):
                        if len(part) >= 2:
                            parts_by_lito.setdefault(run_lito, []).append(part)
                coords = []

            # Ребро длиннее 10 град режется на куски: точные кольца имеют
            # длинные рёбра, и именно на них лежат общие границы соседей.
            walk = [ring[0]]
            for k in range(len(ring) - 1):
                a, b = ring[k], ring[k + 1]
                dlon = wrap_dx(float(b[0]) - float(a[0]))
                dlat = float(b[1]) - float(a[1])
                cl = math.cos(math.radians(max(-89.0, min(89.0, 0.5 * (a[1] + b[1])))))
                span = math.hypot(dlon * max(cl, 1e-6), dlat)
                pieces = max(1, int(math.ceil(span / 10.0)))
                for q_i in range(1, pieces + 1):
                    t = q_i / pieces
                    walk.append((float(a[0]) + t * (float(b[0]) - float(a[0])),
                                 float(a[1]) + t * (float(b[1]) - float(a[1]))))
            for k in range(len(walk) - 1):
                a, b = walk[k], walk[k + 1]
                dlon = wrap_dx(float(b[0]) - float(a[0]))
                mlon = a[0] + 0.5 * dlon
                if mlon > 180.0:
                    mlon -= 360.0
                elif mlon < -180.0:
                    mlon += 360.0
                mlat = 0.5 * (a[1] + b[1])
                q = neighbor_at(pid, mlon, mlat)
                lito = classify(pid, q, mlon, mlat) if q is not None else None
                key = (lito, q)
                if lito and q is not None and key == (run_lito, run_q):
                    if not coords:
                        coords = [[float(a[0]), float(a[1])]]
                    coords.append([float(b[0]), float(b[1])])
                else:
                    flush()
                    if lito and q is not None:
                        run_lito, run_q = lito, q
                        coords = [[float(a[0]), float(a[1])], [float(b[0]), float(b[1])]]
                    else:
                        run_lito = run_q = None
            flush()

    result: dict[str, dict] = {}
    for lito, parts in parts_by_lito.items():
        if not parts:
            continue
        result[lito] = ({"type": "LineString", "coordinates": parts[0]}
                        if len(parts) == 1 else
                        {"type": "MultiLineString", "coordinates": parts})
    return result


def _is_lonlat_point(item) -> bool:
    return (isinstance(item, (list, tuple)) and len(item) >= 2
            and isinstance(item[0], (int, float)) and isinstance(item[1], (int, float)))


def _shared_edge_parts(pts) -> list[list[list[float]]]:
    """Геометрия общего ребра -> части lon/lat без прыжков через шов ±180.

    Принимает одну полилинию ``[(lon, lat), ...]`` (включая planar-ребро из
    двух точек), список частей или GeoJSON LineString/MultiLineString.
    """
    if isinstance(pts, dict):
        coords = pts.get("coordinates") or []
        if pts.get("type") == "LineString":
            raw_parts = [coords]
        elif pts.get("type") == "MultiLineString":
            raw_parts = coords
        else:
            return []
    elif not pts:
        return []
    elif _is_lonlat_point(pts[0]):
        raw_parts = [pts]
    else:
        raw_parts = pts

    parts: list[list[list[float]]] = []
    for raw in raw_parts:
        part = []
        for p in raw or []:
            if p is None or len(p) < 2:
                continue
            part.append([float(p[0]), float(p[1])])
        if len(part) >= 2:
            parts.extend(split_line_antimeridian(part))
    return parts


def _polyline_midpoint(part: list[list[float]]) -> tuple[float, float, float]:
    """Representative point: length-weighted midpoint по ВСЕЙ полилинии + её длина.

    Длина сегмента считается в локальной метрике lon/lat с короткой разностью
    долгот (wrap), чтобы не искажать представительную точку на шве.
    """
    segs = []
    total = 0.0
    for a, b in zip(part, part[1:]):
        dlon = float(b[0]) - float(a[0])
        while dlon > 180.0:
            dlon -= 360.0
        while dlon < -180.0:
            dlon += 360.0
        cl = math.cos(math.radians(max(-89.0, min(89.0, 0.5 * (a[1] + b[1])))))
        d = math.hypot(dlon * max(cl, 1e-6), float(b[1]) - float(a[1]))
        segs.append((a, b, dlon, d))
        total += d
    if total <= 0.0:
        return float(part[0][0]), float(part[0][1]), 0.0
    acc = 0.0
    for a, b, dlon, d in segs:
        if acc + d >= 0.5 * total:
            t = (0.5 * total - acc) / d if d > 0.0 else 0.0
            lon = float(a[0]) + t * dlon
            while lon > 180.0:
                lon -= 360.0
            while lon < -180.0:
                lon += 360.0
            return lon, float(a[1]) + t * (float(b[1]) - float(a[1])), total
        acc += d
    return float(part[-1][0]), float(part[-1][1]), total


def typed_lines_from_shared_edges(edges, classify) -> dict[str, dict]:
    """Чистый vector-to-vector вывод типизированных границ и фаултов.

    Вход — общие рёбра векторного покрытия ``vector_voronoi``:
    ``(plate_a, plate_b, pts)``, где ``pts`` — две точки planar-ребра либо
    полная multi-point дуга / список частей (включая seam-разрыв). Это векторная
    топология с точным соседством, БЕЗ растра, label-сетки, ny/nx и центрлайнов.

    ``classify(pid_a, pid_b, lon, lat) -> litoform | None`` — типизация дуги
    вдоль её representative-точки относительным Эйлеровым движением плит (в
    боевом пути — замыкание ``state_export.classify_boundary`` на
    PlateMotion/_boundary_kind): ridge/rift/subduction/suture;
    transform/fracture — векторные фаулты. Representative-точка — length-weighted
    midpoint по всей (самой длинной при multi-part) части: для planar-ребра из
    двух точек совпадает с прежним простым midpoint.

    Возвращает ``{litoform: LineString|MultiLineString}`` в lon/lat с ПОЛНОЙ
    геометрией дуги (все точки всех частей); выходной контракт не меняется.
    REMAINDER: для seam MultiLineString глобальная шов-осознанная точка и
    типизация по каждому сегменту не вычисляются — используется midpoint
    самой длинной части, части не склеиваются координатно через ±180.
    """
    groups: dict[str, list] = {}
    for edge in edges or []:
        try:
            i, j, pts = edge
        except (TypeError, ValueError, IndexError):
            continue
        parts = _shared_edge_parts(pts)
        if not parts:
            continue
        # Representative point самой длинной части (детерминированный выбор при
        # равной длине — первая часть); не усредняем через разрыв ±180.
        mid_lon, mid_lat = parts[0][0][0], parts[0][0][1]
        best_len = -1.0
        for part in parts:
            p_lon, p_lat, length = _polyline_midpoint(part)
            if length > best_len:
                best_len, mid_lon, mid_lat = length, p_lon, p_lat
        lito = None
        try:
            lito = classify(int(i), int(j), mid_lon, mid_lat)
        except Exception:
            lito = None
        if not lito:
            continue
        groups.setdefault(str(lito), []).extend(parts)
    result: dict[str, dict] = {}
    for lito, segs in groups.items():
        if not segs:
            continue
        result[lito] = (
            {"type": "LineString", "coordinates": segs[0]} if len(segs) == 1
            else {"type": "MultiLineString", "coordinates": segs})
    return result


def mask_grid_to_points(grid: list[list], ny: int, nx: int) -> dict | None:
    """Центры клеток с mask>0 как MultiPoint (id в properties.ids)."""
    pts: list[list[float]] = []
    ids: list[int] = []
    for j in range(ny):
        row = grid[j] if j < len(grid) else []
        for i in range(nx):
            v = row[i] if i < len(row) else 0
            if v:
                lon = -180.0 + 360.0 * (i + 0.5) / nx
                lat = 90.0 - 180.0 * (j + 0.5) / ny
                pts.append([round(lon, 4), round(lat, 4)])
                ids.append(int(v))
    if not pts:
        return None
    if len(pts) == 1:
        return {"type": "Point", "coordinates": pts[0], "_ids": ids}
    return {"type": "MultiPoint", "coordinates": pts, "_ids": ids}


# ───────────────────────────── records ─────────────────────────────

def vector_record(record_id: str, ftype: str, litoform: str,
                  geometry: dict | None, properties: dict | None = None,
                  producer: str = PRODUCER_FEATURES) -> dict | None:
    if not geometry:
        return None
    geom = {k: v for k, v in geometry.items() if not k.startswith("_")}
    props = {"litoform": litoform}
    ids = geometry.get("_ids")
    if ids is not None:
        props["ids"] = ids
    if properties:
        props.update(properties)
    return {
        "recordId": record_id,
        "recordSchema": VECTOR_RECORD_SCHEMA,
        "type": ftype,
        "featureType": geom.get("type"),
        "geometry": geom,
        "properties": props,
        "source": "generated",
        "producer": producer,
    }


def outline_records(plate_outlines: Iterable[tuple]) -> list[dict]:
    """V1: Plate.outline -> vector-feature records (сохранение, не потеря).

    Каждый элемент — (plate_id, pieces) или (plate_id, crust, pieces).
    По типу коры контур получает litoform ContinentalCrust/OceanicCrust,
    чтобы просмотрщик рендерил сушу/океан напрямую из гладких векторов,
    а не переконтуривал грубую сетку (V4).
    """
    out: list[dict] = []
    for item in plate_outlines or []:
        crust: str | None = None
        if len(item) == 3:
            plate_id, crust, pieces = item
        else:
            plate_id, pieces = item
        geom = _outline_pieces_to_geometry(pieces)
        if crust == "continental":
            lito = "ContinentalCrust"
        elif crust == "oceanic":
            lito = "OceanicCrust"
        else:
            lito = "PlateOutline"
        rec = vector_record(
            f"plate-outline:{int(plate_id)}", "plate_outline", lito,
            geom, properties={"plateId": int(plate_id), "crust": crust},
            producer=PRODUCER_PLATES)
        if rec:
            out.append(rec)
    return out


def vector_records_from_features(features: dict, ny: int, nx: int,
                                 overrides: dict | None = None, *,
                                 exclude_field_ids: Iterable[str] | None = None) -> list[dict]:
    """V3: маски литосферных особенностей -> vector-feature records.

    ``features`` — словарь fieldId -> geo_field dict (результат
    ``_lithosphere_features``), с ключом ``data`` (сетка).

    ``exclude_field_ids`` — опциональный набор fieldId, которые этот нижний
    proxy-слой НЕ строит: ими в живой сборке ``state_export`` владеет offline
    ETL ``intraplate_sources`` (13 внутриплитных типов, provenance
    ``etl:mask-vectorize@<ver>``). По умолчанию ``None`` — обратная
    совместимость: standalone-вызовы и старые state/тесты получают инлайн
    mask proxy ровно как раньше. ``intraplate_sources`` здесь НЕ импортируется
    (нет цикла: ETL -> vector_features односторонний); ETL вызывается из
    state_export, а vector_features остаётся нижним слоем конвертеров.
    """
    excluded = set(exclude_field_ids) if exclude_field_ids else None
    records: list[dict] = []
    for field_id, (litoform, kind) in FEATURE_VECTOR_SPEC.items():
        if excluded is not None and field_id in excluded:
            # C2a: field принадлежит offline ETL (общий recordId feat:<short>);
            # proxy не дублирует его запись. Motion-дуги (line/transform) сюда
            # не входят — они остаются на overrides/typed_geoms ниже.
            continue
        card = features.get(field_id)
        if not isinstance(card, dict):
            continue
        grid = card.get("data")
        if not grid:
            continue
        short = field_id.split(".")[-1]
        override_geom = (overrides or {}).get(litoform) or (overrides or {}).get(str(litoform).lower()) or (overrides or {}).get(str(litoform).capitalize())
        geom = override_geom if override_geom else None
        # Межплитные границы и фаулты (kind == "line") — ТОЛЬКО векторные дуги
        # относительного движения плит. Растровый центрлайн/контур как откат
        # запрещён: нет векторной дуги — нет записи (честный пропуск), а не
        # пиксельная маска, выдаваемая за вектор. Растровые proxy сохраняются
        # лишь для точечных/площадных ВНУТРИПЛИТНЫХ объектов (volcano/LIP/
        # hotspot/...), у которых ещё нет собственного векторного источника;
        # это не граничные/фаултовые производные движения.
        if geom is None and kind in ("point", "polygon"):
            try:
                if kind == "point":
                    geom = mask_grid_to_points(grid, ny, nx)
                else:
                    geom = mask_grid_to_geometry(grid, ny, nx)
            except Exception:
                geom = None
        rec = vector_record(
            f"feat:{short}", "lithosphere_feature", litoform, geom,
            properties={"fieldId": field_id, "geometryKind": kind},
            producer=PRODUCER_FEATURES)
        if rec:
            records.append(rec)
    return records


def external_feature_records(features: Iterable[dict], source_path: str) -> list[dict]:
    """V5: импортированные GeoJSON-фичи (litoform_external) как векторные записи."""
    out: list[dict] = []
    for idx, feat in enumerate(features or []):
        geom = feat.get("geometry") if isinstance(feat, dict) else None
        if not isinstance(geom, dict) or not geom.get("coordinates"):
            continue
        ftype = feat.get("type") or "litoform_external"
        props = dict(feat.get("properties") or {})
        props["sourcePath"] = source_path
        rec = vector_record(
            f"ext:{ftype}:{idx}", "litoform_external", str(ftype),
            geom, properties=props, producer=PRODUCER_EXTERNAL)
        if rec:
            out.append(rec)
    return out


# ───────────────────────────── GeoJSON / L1 экспорт ─────────────────────────────

def to_feature_collection(records: Iterable[dict]) -> dict:
    feats: list[dict] = []
    for r in records:
        geom = r.get("geometry")
        if not isinstance(geom, dict):
            continue
        props = {"recordId": r.get("recordId"), "type": r.get("type")}
        props.update(r.get("properties") or {})
        feats.append({"type": "Feature", "geometry": geom, "properties": props})
    return {"type": "FeatureCollection", "features": feats}


def write_geojson(path: str | Path, records: Iterable[dict]) -> int:
    records = list(records)
    doc = to_feature_collection(records)
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n",
                encoding="utf-8", newline="\n")
    return len(doc["features"])


def records_from_state(state: dict) -> tuple[list[dict], list[dict]]:
    """Извлечь (plate_outline records, feature records) из planet.state/1."""
    static = (state.get("layers", {}).get("static", {}) or {})

    def table(field: str) -> list[dict]:
        obj = static.get(field)
        if isinstance(obj, dict) and isinstance(obj.get("data"), list):
            return [r for r in obj["data"] if isinstance(r, dict) and r.get("geometry")]
        return []

    outlines = table("lithosphere.plate_outlines")
    features = table("lithosphere.vector_features")
    return outlines, features


# Маппинг vector type/litoform -> L1 kind (planet.topology-l1/1 §2.2).
L1_KIND = {
    "PlateOutline": "CONTINENT",
    "ExtendedContinentalCrust": "CONTINENT",
    "Craton": "CONTINENT",
    "ContinentalFragment": "CONTINENT",
    "TerraneBoundary": "ANOMALY_ZONE",
    "OrogenicBelt": "MOUNTAIN_RANGE",
    "IslandArc": "MOUNTAIN_RANGE",
    "Volcano": "ANOMALY_ZONE",
    "HotSpot": "ANOMALY_ZONE",
    "Seamount": "OCEAN_BASIN",
    "Basin": "OCEAN_BASIN",
    "PassiveContinentalBoundary": "CONTINENT",
    "SubductionZone": "MOUNTAIN_RANGE",
    "MidOceanRidge": "MOUNTAIN_RANGE",
}


def export_l1_topology(state: dict, out_path: str | Path, *,
                       world_ref: str = "riftfall:world:0") -> dict:
    """V6: vector-feature state -> planet.topology-l1/1-подобный документ.

    Python-сторона контракта L1 (полигоны с vertices [[x,z]]=[[lon,lat]],
    kind, medium). Импорт в SGM C++ — отдельная стадия C2
    (planet-map-l1-l2-l3.md §6); здесь только артефакт обмена.
    """
    outlines, features = records_from_state(state)
    nodes: list[dict] = []
    polygons: list[dict] = []
    edges: list[dict] = []

    def add_polygon(rec: dict, kind: str, medium: str = "LAND") -> None:
        geom = rec.get("geometry") or {}
        rid = rec.get("recordId")
        props = rec.get("properties") or {}
        ref = f"riftfall:region:{rid}"
        nodes.append({
            "ref": ref, "shortRef": rid, "parentRef": world_ref,
            "level": 2, "kind": kind, "name": props.get("litoform") or rec.get("type"),
            "medium": medium, "priority": 10, "yMin": 0, "yMax": 256,
            "centerX": 0, "centerZ": 0,
        })
        gtype = geom.get("type")
        coords = geom.get("coordinates") or []
        rings: list[list[list[float]]] = []
        if gtype == "Polygon":
            rings = [coords[0]] if coords else []
        elif gtype == "MultiPolygon":
            rings = [poly[0] for poly in coords if poly]
        for ring in rings:
            vertices = [[round(float(lon), 3), round(float(lat), 3)] for lon, lat in ring]
            if len(vertices) < 3:
                continue
            polygons.append({
                "ref": ref, "name": props.get("litoform") or rid,
                "kind": kind, "medium": medium, "priority": 10,
                "yMin": 0, "yMax": 256, "blendThickness": 0,
                "crossesSeam": False, "vertices": vertices,
            })

    for rec in outlines:
        add_polygon(rec, "CONTINENT", "LAND")
    for rec in features:
        lito = (rec.get("properties") or {}).get("litoform") or rec.get("type")
        kind = L1_KIND.get(lito, "ANOMALY_ZONE")
        medium = "WATER_SURFACE" if lito in ("Seamount", "HotSpotTrail", "MidOceanRidge") else "LAND"
        add_polygon(rec, kind, medium)

    doc = {
        "schema": "planet.topology-l1/1",
        "world": world_ref,
        "source": "vector-first export from planet.state/1",
        "nodes": nodes, "edges": edges, "polygons": polygons,
        "corridors": [], "excessMarkers": [],
    }
    p = Path(out_path)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n",
                 encoding="utf-8", newline="\n")
    return {"out": str(p), "nodes": len(nodes), "polygons": len(polygons)}


# ───────────────────────────── CLI: экспорт из state ─────────────────────────────

def main(argv: list[str] | None = None) -> int:
    import argparse
    ap = argparse.ArgumentParser(description="Vector-first GeoJSON/L1 export from planet.state/1")
    ap.add_argument("--state", required=True)
    ap.add_argument("--outdir", required=True)
    args = ap.parse_args(argv)

    state = json.loads(Path(args.state).read_text(encoding="utf-8"))
    outdir = Path(args.outdir)
    outlines, features = records_from_state(state)

    n1 = write_geojson(outdir / "plate_outlines.geojson", outlines)
    n2 = write_geojson(outdir / "lithosphere_features.geojson", features)
    l1 = export_l1_topology(state, outdir / "topology-l1.json")
    print(json.dumps({
        "outdir": str(outdir),
        "plate_outlines": n1,
        "features": n2,
        "l1_polygons": l1["polygons"],
    }, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
