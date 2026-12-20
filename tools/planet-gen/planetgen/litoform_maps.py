"""Литосферные особенности (litoform) как карты: каталог, растеризация GeoJSON, врезка в state.

Все релевантные нашей геологии литосферные особенности (litoform; входной
формат GeoJSON может нести свойства `gpml:type` из GPlates), описаны одной таблицей :data:`LITOFORM_TYPES` (порядок = приоритет наложения). Для каждого типа:

* строится маска по клеткам планеты (полигоны, линии, точки);
* маска пишется файлом (если задан каталог) — тип «по сути тоже карта»;
* если у типа есть целевое поле state, маска накладывается на него по режимам
  ``strict|soft|seed`` (та же семантика, что у внешних карт, см. external_maps);
* в ``static.lithosphere.plates`` добавляется запись-сводка, а в
  ``provenance.externalRefs`` — запись со статусом (пропуск не молчит).

Вход GeoJSON: FeatureCollection/Feature/список Feature; тип берётся из свойств
``gpml:type`` / ``type`` / ``featureType`` (без префикса пространства имён).
Геометрия: Polygon/MultiPolygon, LineString/MultiLineString, Point/MultiPoint.
"""
from __future__ import annotations

import json
import math
from pathlib import Path
from typing import Any

from .external_maps import (
    ExternalMapError, MapOverride, apply_state_grid, register_target,
)
from .torus import point_in_polygon

PROVINCE_CODES = {"undifferentiated": 0, "craton": 1, "terrane": 2, "other": 3}
CRUST_CODES = {"oceanic": 0, "continental": 1, "mixed": 2}
# Перечни совпадают с state_export.BOUNDARY_TYPE_NAMES / FAULT_TYPE_NAMES.
BOUNDARY_CODES = {
    "undefined": 0, "divergent": 1, "convergent": 2, "subduction": 3, "collision": 4,
    "transform": 5, "passive": 6, "fracture_zone": 7, "triple_junction": 8,
    "intraplate": 9, "accretionary": 10, "back_arc": 11, "other": 12,
}
FAULT_CODES = {
    "unknown": 0, "normal": 1, "reverse": 2, "thrust": 3, "strike_slip": 4,
    "strike_slip_normal": 5, "strike_slip_reverse": 6, "oblique": 7, "detachment": 8,
    "listric": 9, "transform_fault": 10, "other": 11,
}

# Особенность -> куда она ложится. `target=None` значит «карта без поля state»:
# маска и запись-сводка остаются (см. описание модуля).
LITOFORM_TYPES: dict[str, dict[str, Any]] = {
    # кора: определяет тип коры
    "OceanicCrust": {"role": "plate_part", "target": ("static", "lithosphere.crust_type"), "code": CRUST_CODES["oceanic"], "valueKind": "categorical"},
    "ContinentalCrust": {"role": "plate_part", "target": ("static", "lithosphere.crust_type"), "code": CRUST_CODES["continental"], "valueKind": "categorical"},
    "TransitionalCrust": {"role": "plate_part", "target": ("static", "lithosphere.crust_type"), "code": CRUST_CODES["mixed"], "valueKind": "categorical"},
    "ExtendedContinentalCrust": {"role": "plate_part", "target": ("static", "lithosphere.crust_type"), "code": CRUST_CODES["continental"], "valueKind": "categorical"},
    # провинции (кратоны и т.п.)
    "Craton": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["craton"], "valueKind": "categorical"},
    "ContinentalFragment": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["terrane"], "valueKind": "categorical"},
    "IslandArc": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["terrane"], "valueKind": "categorical"},
    "OrogenicBelt": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["terrane"], "valueKind": "categorical"},
    "LargeIgneousProvince": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["other"], "valueKind": "categorical"},
    "Pluton": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["terrane"], "valueKind": "categorical"},
    "Ophiolite": {"role": "plate_part", "target": ("static", "lithosphere.province_type"), "code": PROVINCE_CODES["terrane"], "valueKind": "categorical"},
    # бассейны
    "Basin": {"role": "plate_part", "target": ("static", "lithosphere.basin_id"), "code": None, "valueKind": "categorical"},
    # границы и разломы
    "ContinentalRift": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["divergent"], "valueKind": "categorical"},
    "MidOceanRidge": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["divergent"], "valueKind": "categorical"},
    "SubductionZone": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["subduction"], "valueKind": "categorical"},
    "SlabEdge": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["subduction"], "valueKind": "categorical"},
    "Transform": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["transform"], "valueKind": "categorical"},
    "FractureZone": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["fracture_zone"], "valueKind": "categorical"},
    "PassiveContinentalBoundary": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["passive"], "valueKind": "categorical"},
    "Suture": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["collision"], "valueKind": "categorical"},
    "TerraneBoundary": {"role": "plate_boundary", "target": ("diagnostic", "lithosphere.boundary_type"), "code": BOUNDARY_CODES["other"], "valueKind": "categorical"},
    "Fault": {"role": "intraplate_structure", "target": ("static", "lithosphere.fault_id"), "code": None, "valueKind": "categorical"},
    # возраст коры из изохрон (значение берётся из свойств фичи)
    "Isochron": {"role": "age_band", "target": ("static", "lithosphere.crust_age_s"), "code": None, "valueKind": "numeric"},
    # типы без поля state: маска + запись-сводка
    "Coastline": {"role": "surface_line", "target": None, "code": None},
    "HotSpot": {"role": "surface_point", "target": None, "code": None},
    "HotSpotTrail": {"role": "surface_point", "target": None, "code": None},
    "Volcano": {"role": "surface_point", "target": None, "code": None},
    "Seamount": {"role": "surface_point", "target": None, "code": None},
    "AseismicRidge": {"role": "surface_point", "target": None, "code": None},
}


def _register_targets() -> None:
    from .external_maps import MAP_TARGETS
    for gtype, meta in LITOFORM_TYPES.items():
        kind = f"litoform.{gtype}"
        if kind in MAP_TARGETS or meta.get("target") is None:
            continue
        layer, field = meta["target"]
        register_target(kind, valueKind=meta["valueKind"], role="state",
                        layer=layer, field=field, source=f"gplates:{gtype}")


_register_targets()


def parse_litoform_spec(spec: str) -> MapOverride:
    """``PATH[:MODE[:MAX_DELTA]]`` -> MapOverride вида ``gpml`` (общий разбор)."""
    from .external_maps import parse_map_spec
    ov = parse_map_spec("gpml=" + spec)
    return MapOverride(kind="gpml", path=ov.path, mode=ov.mode, max_delta=ov.max_delta)


def _normalize_type(name: Any) -> str:
    text = str(name or "").strip()
    if ":" in text:
        text = text.split(":", 1)[1]
    text = text.replace(" ", "")
    for gtype in LITOFORM_TYPES:
        if gtype.lower() == text.lower():
            return gtype
    return text


def load_features(path: str | Path) -> list[dict]:
    """Прочитать GeoJSON и нормализовать фичи: {type, id, properties, geometry}."""
    doc = json.loads(Path(path).read_text(encoding="utf-8"))
    if isinstance(doc, dict) and doc.get("type") == "FeatureCollection":
        raw = doc.get("features") or []
    elif isinstance(doc, dict) and doc.get("type") == "Feature":
        raw = [doc]
    elif isinstance(doc, list):
        raw = doc
    else:
        raise ExternalMapError(f"{path}: expected GeoJSON FeatureCollection/Feature")
    out = []
    for index, feat in enumerate(raw):
        if not isinstance(feat, dict):
            continue
        props = feat.get("properties") or {}
        gtype = _normalize_type(props.get("gpml:type") or props.get("type")
                                or props.get("featureType") or feat.get("type"))
        geom = feat.get("geometry") or {}
        if not gtype or not geom:
            continue
        out.append({"type": gtype,
                    "id": str(props.get("id") or props.get("gpml:featureId") or f"f{index}"),
                    "properties": props, "geometry": geom})
    return out


def _rings(geometry: dict):
    """Геометрия -> (вид, список фигур). Фигура: список колец [(lon, lat)] для площади,
    список линий для линии, список точек для точки."""
    gtype = geometry.get("type")
    coords = geometry.get("coordinates") or []
    if gtype == "Polygon":
        return "area", [[[(float(x), float(y)) for x, y in ring] for ring in coords]]
    if gtype == "MultiPolygon":
        return "area", [[[(float(x), float(y)) for x, y in ring] for ring in poly] for poly in coords]
    if gtype == "LineString":
        return "line", [[(float(x), float(y)) for x, y in coords]]
    if gtype == "MultiLineString":
        return "line", [[(float(x), float(y)) for x, y in line] for line in coords]
    if gtype == "Point":
        return "point", [[(float(coords[0]), float(coords[1]))]]
    if gtype == "MultiPoint":
        return "point", [[(float(x), float(y)) for x, y in coords]]
    return None, []


def _wrap_lon(lon: float, ref: float) -> float:
    while lon - ref > 180.0:
        lon -= 360.0
    while ref - lon > 180.0:
        lon += 360.0
    return lon


def _inside(rings: list[list[tuple[float, float]]], lon: float, lat: float) -> bool:
    inside = False
    for ring in rings:
        if len(ring) < 3:
            continue
        ref = sum(p[0] for p in ring) / len(ring)
        shifted = [(_wrap_lon(x, ref), y) for x, y in ring]
        if point_in_polygon(_wrap_lon(lon, ref), lat, shifted):
            inside = not inside
    return inside


def _seg_distance(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    dx, dy = bx - ax, by - ay
    length2 = dx * dx + dy * dy
    if length2 <= 1e-12:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / length2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def rasterize_type(features: list[dict], ny: int, nx: int) -> list[list[int]]:
    """Маска 0/1 типа на сетке планеты (клетки, центр внутри фигуры)."""
    grid = [[0] * nx for _ in range(ny)]
    lat_rows = [90.0 - 180.0 * (j + 0.5) / ny for j in range(ny)]
    lon_cols = [-180.0 + 360.0 * (i + 0.5) / nx for i in range(nx)]
    cell_h = 180.0 / ny
    cell_w = 360.0 / nx
    for feat in features:
        shape, figures = _rings(feat["geometry"])
        if shape is None:
            continue
        for j in range(ny):
            lat = lat_rows[j]
            # порог для линий: половина диагонали клетки в градусах
            threshold = 0.5 * math.hypot(cell_w * max(0.05, math.cos(math.radians(lat))), cell_h)
            for i in range(nx):
                if grid[j][i]:
                    continue
                lon = lon_cols[i]
                if shape == "area":
                    hit = any(_inside(poly, lon, lat) for poly in figures)
                elif shape == "line":
                    hit = False
                    for line in figures:
                        for k in range(len(line) - 1):
                            ax, ay = line[k]
                            bx, by = line[k + 1]
                            ref = (ax + bx) / 2.0
                            if _seg_distance(_wrap_lon(lon, ref), lat, ax, ay, bx, by) <= threshold:
                                hit = True
                                break
                        if hit:
                            break
                else:  # point
                    hit = False
                    for pt in figures:
                        for x, y in pt:
                            ref = x
                            if (abs(_wrap_lon(lon, ref) - x) <= cell_w / 2.0
                                    and abs(lat - y) <= cell_h / 2.0):
                                hit = True
                                break
                        if hit:
                            break
                if hit:
                    grid[j][i] = 1
    return grid


def _value_grid(mask: list[list[int]], value) -> list[list[Any]]:
    return [[(value if cell else None) for cell in row] for row in mask]


def _bbox(mask: list[list[int]]):
    cells = [(j, i) for j, row in enumerate(mask) for i, v in enumerate(row) if v]
    if not cells:
        return None
    js = [c[0] for c in cells]
    is_ = [c[1] for c in cells]
    return [min(is_), min(js), max(is_), max(js)], len(cells)


def apply_litoforms(state: dict, source_path: str, *, mode: str = "soft",
                  max_delta: float | None = None,
                  masks_dir: str | Path | None = None) -> dict:
    """Растеризовать все типы GeoJSON и врезать их в state по каталогу.

    Возвращает сводку: сколько фич, какие типы, сколько клеток и где записано.
    """
    ny = int((state.get("grid") or {}).get("ny") or 0)
    nx = int((state.get("grid") or {}).get("nx") or 0)
    if ny <= 0 or nx <= 0:
        raise ExternalMapError("state.grid must have nx and ny to rasterize GPlates features")
    features = load_features(source_path)
    by_type: dict[str, list[dict]] = {}
    for feat in features:
        by_type.setdefault(feat["type"], []).append(feat)

    plates_layer = state.setdefault("layers", {}).setdefault("static", {})
    plates = plates_layer.get("lithosphere.plates")
    if not isinstance(plates, dict) or not isinstance(plates.get("data"), list):
        plates = {"kind": "table", "units": "1", "source": "imported",
                  "recordSchema": "planet.geology/record/1", "appendOnly": True,
                  "tier": "must", "data": []}
        plates_layer["lithosphere.plates"] = plates

    out_dir = Path(masks_dir) if masks_dir else None
    if out_dir is not None:
        out_dir.mkdir(parents=True, exist_ok=True)

    summary = {"sourcePath": source_path, "mode": mode, "maxDelta": max_delta,
               "features": len(features), "types": {}, "unknownTypes": sorted(
                   t for t in by_type if t not in LITOFORM_TYPES)}
    for order, (gtype, meta) in enumerate(LITOFORM_TYPES.items()):
        feats = by_type.get(gtype)
        if not feats:
            continue
        mask = rasterize_type(feats, ny, nx)
        bbox = _bbox(mask)
        cells = bbox[1] if bbox else 0
        entry = {"features": len(feats), "cells": cells, "bbox": bbox[0] if bbox else None,
                 "target": ".".join(meta["target"]) if meta.get("target") else None}
        if out_dir is not None and cells:
            (out_dir / f"{gtype}.json").write_text(
                json.dumps({"type": gtype, "kind": "mask", "units": "1",
                            "values": mask}, ensure_ascii=False) + "\n",
                encoding="utf-8", newline="\n")
        if meta.get("target") is not None and cells:
            layer, field = meta["target"]
            if gtype == "Isochron":
                ages = []
                for feat in feats:
                    props = feat["properties"]
                    age = props.get("age_s", props.get("ageMa"))
                    if age is None:
                        continue
                    age = float(age) * (31_557_600 if "ageMa" in props else 1.0)
                    ages.append(int(round(age)))
                value = (sum(ages) / len(ages)) if ages else 0
            elif gtype == "Basin":
                value = 1
            elif gtype == "Fault":
                value = 1
            else:
                value = meta["code"]
            grid = _value_grid(mask, value)
            if mode == "strict":
                grid = [[(cell if cell is not None else 0) for cell in row] for row in grid]
            ov = MapOverride(kind=f"litoform.{gtype}", path=source_path,
                             mode=mode, max_delta=max_delta)
            ref = apply_state_grid(state, ov, grid)
            entry["status"] = ref.get("status")
            entry["reason"] = ref.get("reason")
        else:
            entry["status"] = "applied"
            entry["storedAs"] = "record+mask"
        plates["data"].append({
            "recordId": f"gpml:{gtype}:{len(plates['data'])}",
            "recordSchema": "planet.geology/record/1",
            "type": gtype, "source": "gplates", "order": order,
            "cellCount": cells, "bbox": entry["bbox"], "status": entry.get("status"),
        })
        summary["types"][gtype] = entry
    # Общая карта особенностей: код = номер типа в каталоге (приоритет — порядок),
    # в клетке побеждает первая (высокоприоритетная) особенность.
    combined = [[0] * nx for _ in range(ny)]
    legend = {}
    for code, (gtype, meta) in enumerate(LITOFORM_TYPES.items(), 1):
        if gtype not in by_type:
            continue
        mask = rasterize_type(by_type[gtype], ny, nx)
        legend[str(code)] = {"type": gtype, "role": meta.get("role")}
        for j in range(ny):
            for i in range(nx):
                if mask[j][i] and not combined[j][i]:
                    combined[j][i] = code
    if out_dir is not None:
        (out_dir / "litoforms.json").write_text(
            json.dumps({"schema": "planet.litoforms/1", "kind": "mask", "units": "code",
                        "legend": legend, "values": combined}, ensure_ascii=False) + "\n",
            encoding="utf-8", newline="\n")
        (out_dir / "litoforms-legend.json").write_text(
            json.dumps(legend, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8", newline="\n")
        summary["combined"] = str(out_dir / "litoforms.json")
        summary["masksDir"] = str(out_dir)

    # V5 (vector-first): исходные GeoJSON-фичи сохраняем как векторные записи
    # litoform_external, чтобы произвольные полигоны/линии/точки не терялись
    # (растровые маски — производное представление). Плюс GeoJSON-экспорт.
    try:
        from . import vector_features as _vf
        ext_records = _vf.external_feature_records(features, str(source_path))
        if ext_records:
            vf = plates_layer.get("lithosphere.vector_features")
            if not isinstance(vf, dict) or not isinstance(vf.get("data"), list):
                vf = {"kind": "table", "units": "1", "data": [],
                      "recordSchema": _vf.VECTOR_RECORD_SCHEMA, "appendOnly": False,
                      "source": "imported", "producer": _vf.PRODUCER_EXTERNAL}
                plates_layer["lithosphere.vector_features"] = vf
            vf["data"].extend(ext_records)
            summary["externalVectorFeatures"] = len(ext_records)
            if out_dir is not None:
                _vf.write_geojson(out_dir / "imported_features.geojson", ext_records)
    except Exception:
        pass

    return summary
