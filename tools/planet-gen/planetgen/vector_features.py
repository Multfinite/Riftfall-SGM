"""Vector-first слой: векторные объекты состояния, GeoJSON-экспорт, L1.

Переход от grid-first хранения к vector-first (см.
docs/plans/vector-first-transition-plan.md, фазы V1–V6):

* контуры плит (``Plate.outline`` уже вычислены в plates.trace_outlines)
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


# Коды границ по BOUNDARY_CODES (state_export.BOUNDARY_TYPE_NAMES), без импорта state_export.
_CODE_DIVERGENT = 1
_CODE_SUBDUCTION = 3
_CODE_COLLISION = 4
_CODE_FRACTURE = 7


def _info_litoform(info: dict | None) -> str | None:
    """Пара плит (из pair_info) -> имя litoform панели или None."""
    if not info:
        return None
    code = int(info.get("code", 0) or 0)
    kind = str(info.get("kind", "") or "")
    ch = str(info.get("crust_h", "") or "").lower()
    co = str(info.get("crust_o", "") or "").lower()
    if code == _CODE_DIVERGENT or kind == "divergent":
        # дивергент на океанической коре — срединный хребет; с континентальной — рифт
        if ch == "oceanic" and co == "oceanic":
            return "MidOceanRidge"
        return "ContinentalRift"
    if code == _CODE_SUBDUCTION or kind == "subduction":
        return "SubductionZone"
    if code == _CODE_COLLISION:
        return "Suture"
    if code == _CODE_FRACTURE:
        return "FractureZone"
    return None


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


def trace_typed_boundaries(labels: Any, pair_info: dict, *,
                           smooth_iterations: int = 2) -> dict[str, dict]:
    """Гладкие типизированные границы плит на карте меток высокого разрешения.

    Маршевые квадраты (как ``plates.trace_outlines``), но каждый сегмент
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
    if arr.ndim != 2 or arr.size == 0 or not pair_info:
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

            def pair_lito(p: int, q: int) -> str | None:
                if p == q:
                    return None
                key = (min(int(p), int(q)), max(int(p), int(q)))
                return _info_litoform(pair_info.get(key))

            if len(active) == 2:
                k1, k2 = active
                labs: set[int] = set()
                for k in (k1, k2):
                    p, q = edges[k]
                    labs.add(int(p)); labs.add(int(q))
                if len(labs) == 2:
                    X, Y = sorted(labs)
                    lito = _info_litoform(pair_info.get((X, Y)))
                    if lito:
                        groups.setdefault(lito, []).append((mids[k1], mids[k2]))
            else:
                centre = (i + 0.5, j + 0.5)
                for k in active:
                    p, q = edges[k]
                    lito = pair_lito(p, q)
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
                                 overrides: dict | None = None) -> list[dict]:
    """V3: маски литосферных особенностей -> vector-feature records.

    ``features`` — словарь fieldId -> geo_field dict (результат
    ``_lithosphere_features``), с ключом ``data`` (сетка).
    """
    records: list[dict] = []
    for field_id, (litoform, kind) in FEATURE_VECTOR_SPEC.items():
        card = features.get(field_id)
        if not isinstance(card, dict):
            continue
        grid = card.get("data")
        if not grid:
            continue
        short = field_id.split(".")[-1]
        override_geom = (overrides or {}).get(litoform)
        geom = override_geom if override_geom else None
        try:
            if geom is not None:
                pass  # высокоразрешенная гладкая типизированная граница уже задана
            elif kind == "point":
                geom = mask_grid_to_points(grid, ny, nx)
            elif kind == "line":
                # осевая линия; для широких/ветвистых зон — фолбэк на ленту-полигон
                geom = mask_grid_to_lines(grid, ny, nx)
                if geom is None:
                    geom = mask_grid_to_geometry(grid, ny, nx)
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
