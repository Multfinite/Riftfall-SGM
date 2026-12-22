"""РўРµРєС‚РѕРЅРёРєР° РІРѕ РІСЂРµРјРµРЅРё: С€Р°РіРё РґРІРёР¶РµРЅРёСЏ РїР»РёС‚ РІРїРµСЂС‘Рґ Рё РІРѕР·РѕР±РЅРѕРІР»РµРЅРёРµ СЃ РјРѕРјРµРЅС‚Р°.

РџР»РёС‚Р° РґРІРёР¶РµС‚СЃСЏ РїРѕ РјРѕРґРµР»Рё Р­Р№Р»РµСЂР°: РїРѕРІРѕСЂРѕС‚ РІРѕРєСЂСѓРі СЃРІРѕРµРіРѕ РїРѕР»СЋСЃР° РЅР° `omegaВ·dt`.
РћРґРёРЅ С€Р°Рі СЃРёРјСѓР»СЏС†РёРё = РїРѕРІРµСЂРЅСѓС‚СЊ Р·С‘СЂРЅР° РІСЃРµС… РїР»РёС‚, РїРµСЂРµСЃС‡РёС‚Р°С‚СЊ РєР°СЂС‚Сѓ РјРµС‚РѕРє Рё
РєРѕРЅС‚СѓСЂС‹, СЃРѕС…СЂР°РЅРёС‚СЊ СЃРЅРёРјРѕРє `riftfall.tectonics-step/1` СЃ РјРѕРјРµРЅС‚РѕРј `t_my`.
Р’РѕР·РѕР±РЅРѕРІР»РµРЅРёРµ С‡РёС‚Р°РµС‚ РїРѕСЃР»РµРґРЅРёР№ СЃРЅРёРјРѕРє РёР· РєР°С‚Р°Р»РѕРіР° Рё РїСЂРѕРґРѕР»Р¶Р°РµС‚ СЃ РЅРµРіРѕ.

Р’ РєРѕРЅС†Рµ (РїРѕ Р¶РµР»Р°РЅРёСЋ) СЌРєСЃРїРѕСЂС‚РёСЂСѓРµС‚СЃСЏ СЂРµСЃСѓСЂСЃ `planet.plate-history/1`
(manifest + РєР°РґСЂС‹) вЂ” РµРіРѕ С‡РёС‚Р°РµС‚ СЃРёРјСѓР»СЏС†РёСЏ РєР°Рє РІРЅРµС€РЅСЋСЋ РёСЃС‚РѕСЂРёСЋ РїР»РёС‚.
"""
from __future__ import annotations

import json
import math
from dataclasses import replace
from pathlib import Path

from .plates import (
    Plate, _areas, _cells_from_labels, _label_grid, _map_of, _rescue_small_plates,
    _unit_of, trace_outlines,
)

STEP_SCHEMA = "riftfall.tectonics-step/1"
SECONDS_PER_YEAR = 31_557_600.0


def _rotate(v, axis, angle):
    """Р¤РѕСЂРјСѓР»Р° Р РѕРґСЂРёРіР°: РїРѕРІРѕСЂРѕС‚ РІРµРєС‚РѕСЂР° РІРѕРєСЂСѓРі РѕСЃРё РЅР° СѓРіРѕР» (СЂР°РґРёР°РЅС‹)."""
    ax, ay, az = axis
    cross = (ay * v[2] - az * v[1], az * v[0] - ax * v[2], ax * v[1] - ay * v[0])
    dot = ax * v[0] + ay * v[1] + az * v[2]
    c, s = math.cos(angle), math.sin(angle)
    return (v[0] * c + cross[0] * s + ax * dot * (1 - c),
            v[1] * c + cross[1] * s + ay * dot * (1 - c),
            v[2] * c + cross[2] * s + az * dot * (1 - c))


def advance_plates(plates: list[Plate], dt_my: float, *, grid=(720, 360),
                   width: float = 360.0, height: float = 180.0,
                   points_range: tuple[int, int] = (24, 160),
                   vector_coverage: bool = True,
                   labels_out: list | None = None) -> list[Plate]:
    """РЎРґРІРёРЅСѓС‚СЊ РІСЃРµ РїР»РёС‚С‹ РЅР° `dt_my` РјР»РЅ Р»РµС‚ Рё РїРµСЂРµСЃС‡РёС‚Р°С‚СЊ РёС… РіРµРѕРјРµС‚СЂРёСЋ.

    Р•СЃР»Рё РїРµСЂРµРґР°РЅ `labels_out`, РІ РЅРµРіРѕ РєРѕРїРёСЂСѓРµС‚СЃСЏ РєР°СЂС‚Р° РјРµС‚РѕРє С€Р°РіР° вЂ”
    РѕРЅР° РЅСѓР¶РЅР° РєР»Р°СЃСЃРёС„РёРєР°С‚РѕСЂСѓ РіСЂР°РЅРёС†.
    """
    count = len(plates)
    seeds = []
    for plate in plates:
        x, y = plate.seed_point
        unit = _unit_of(x, y, width, height)
        axis = _unit_of(plate.pole_lon + 180.0, 90.0 - plate.pole_lat, width, height)
        moved = _rotate(unit, axis, math.radians(plate.omega_deg_my * dt_my))
        norm = math.sqrt(sum(v * v for v in moved)) or 1.0
        seeds.append(tuple(v / norm for v in moved))

    weights = [plate.weight for plate in plates]
    radii = [plate.radius_deg for plate in plates]
    if vector_coverage:
        from .vector_voronoi import vector_voronoi, build_vector_coverage, coverage_cell_areas
        sites_ll = []
        for su in seeds:
            x, y, z = su
            lon = math.degrees(math.atan2(y, x))
            lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
            sites_ll.append((lon, lat))
        cells_vv, _edges_vv = vector_voronoi(sites_ll)
        areas_frac = coverage_cell_areas(cells_vv)
        areas = [areas_frac.get(i, 0.0) * width * height for i in range(count)]
        cells = []
        for i in range(count):
            poly = cells_vv.get(i, [])
            if not poly:
                cells.append([])
                continue
            ring = list(poly)
            if ring and ring[0] != ring[-1]:
                ring.append(ring[0])
            map_poly = [(lon + 180.0, 90.0 - lat) for lon, lat in ring]
            cells.append([map_poly] if len(map_poly) >= 3 else [])
        from .vector_voronoi import build_vector_coverage
        outlines = build_vector_coverage(seeds, weights, width=width, height=height,
                                        plate_count=count)
        if labels_out is not None:
            labels_out.extend([[] for _ in range(count)])
    else:
        cols, rows = grid
        labels = _label_grid(seeds, weights, cols, rows, radii)
        if labels_out is not None:
            labels_out.extend(labels)
        areas = _areas(labels, count, width, height)
        areas = _rescue_small_plates(labels, seeds, radii, areas, count, width, height)
        cells = _cells_from_labels(labels, count, width, height)
        outlines = trace_outlines(labels, count, width, height, points_range[0], points_range[1])

    out = []
    for index, plate in enumerate(plates):
        out.append(replace(
            plate,
            seed_point=_map_of(seeds[index], width, height),
            cells=[list(piece) for piece in cells[index]],
            outline=[list(piece) for piece in outlines[index]],
            area_value=areas[index],
        ))
    return out


def _labels_of(plates: list[Plate], grid, width: float, height: float):
    """РљР°СЂС‚Р° РјРµС‚РѕРє С‚РµРєСѓС‰РµРіРѕ РїРѕР»РѕР¶РµРЅРёСЏ РїР»РёС‚ (РґР»СЏ СЃРЅРёРјРєР° t0)."""
    seeds = [_unit_of(x, y, width, height) for x, y in (p.seed_point for p in plates)]
    weights = [p.weight for p in plates]
    radii = [p.radius_deg for p in plates]
    return _label_grid(seeds, weights, grid[0], grid[1], radii)


def classify_boundaries(plates: list[Plate], labels, *, width: float = 360.0,
                        height: float = 180.0) -> list[dict]:
    """РўРёРїС‹ РіСЂР°РЅРёС† РјРµР¶РґСѓ СЃРѕСЃРµРґРЅРёРјРё РїР»РёС‚Р°РјРё РїРѕ РѕС‚РЅРѕСЃРёС‚РµР»СЊРЅРѕР№ СЃРєРѕСЂРѕСЃС‚Рё.

    РЎРєРѕСЂРѕСЃС‚СЊ С‚РѕС‡РєРё РіСЂР°РЅРёС†С‹ РѕС‚ РІСЂР°С‰РµРЅРёСЏ РїР»РёС‚С‹: ``v = omega Г— r`` (П‰ РІ СЂР°РґРёР°РЅР°С… Р·Р°
    РјР»РЅ Р»РµС‚). РќРѕСЂРјР°Р»СЊ РіСЂР°РЅРёС†С‹ РЅР°РїСЂР°РІР»РµРЅР° РѕС‚ РїР»РёС‚С‹ A Рє РїР»РёС‚Рµ B, РїРѕСЌС‚РѕРјСѓ
    РїРѕР»РѕР¶РёС‚РµР»СЊРЅР°СЏ РЅРѕСЂРјР°Р»СЊРЅР°СЏ СЃРѕСЃС‚Р°РІР»СЏСЋС‰Р°СЏ РѕС‚РЅРѕСЃРёС‚РµР»СЊРЅРѕР№ СЃРєРѕСЂРѕСЃС‚Рё РѕР·РЅР°С‡Р°РµС‚
    СЃР±Р»РёР¶РµРЅРёРµ (РєРѕРЅРІРµСЂРіРµРЅС†РёСЏ), РѕС‚СЂРёС†Р°С‚РµР»СЊРЅР°СЏ вЂ” СЂР°СЃС…РѕР¶РґРµРЅРёРµ (РґРёРІРµСЂРіРµРЅС†РёСЏ),
    Р° РјР°Р»Р°СЏ РЅРѕСЂРјР°Р»СЊРЅР°СЏ РїСЂРё Р±РѕР»СЊС€РѕР№ РєР°СЃР°С‚РµР»СЊРЅРѕР№ вЂ” С‚СЂР°РЅСЃС„РѕСЂРјРЅС‹Р№ СЃРґРІРёРі.

    Р”Р»СЏ РєРѕРЅРІРµСЂРіРµРЅС†РёРё СѓС‚РѕС‡РЅСЏРµС‚СЃСЏ РІРёРґ: СЃСѓР±РґСѓРєС†РёСЏ (С…РѕС‚СЏ Р±С‹ РѕРґРЅР° РїР»РёС‚Р°
    РѕРєРµР°РЅРёС‡РµСЃРєР°СЏ), РєРѕР»Р»РёР·РёСЏ (РѕР±Рµ РєРѕРЅС‚РёРЅРµРЅС‚Р°Р»СЊРЅС‹Рµ); РґР»СЏ РґРёРІРµСЂРіРµРЅС†РёРё РЅР°
    РѕРєРµР°РЅРёС‡РµСЃРєРѕР№ РєРѕСЂРµ СЌС‚Рѕ СЃРїСЂРµРґРёРЅРі. Р­С‚Рѕ РєР»Р°СЃСЃРёС„РёРєР°С†РёСЏ РєРёРЅРµРјР°С‚РёРєРё, РќР• РјРѕРґРµР»СЊ
    РёР·СЉСЏС‚РёСЏ/СЃРѕР·РґР°РЅРёСЏ РєРѕСЂС‹.
    """
    if not labels or not labels[0]:
        return []
    rows, cols = len(labels), len(labels[0])
    pairs: dict[tuple[int, int], dict] = {}
    for j in range(rows):
        lat = 90.0 - 180.0 * (j + 0.5) / rows
        for i in range(cols):
            a = int(labels[j][i])
            for dj, di in ((0, 1), (1, 0)):
                jj, ii = j + dj, (i + di) % cols
                if jj >= rows:
                    continue
                b = int(labels[jj][ii])
                if a == b:
                    continue
                lon = -180.0 + 360.0 * (i + 0.5) / cols
                key = (min(a, b), max(a, b))
                rec = pairs.setdefault(key, {"cells": 0, "lon": 0.0, "lat": 0.0})
                rec["cells"] += 1
                rec["lon"] += lon
                rec["lat"] += lat
    by_id = {int(p.plate_id): p for p in plates}
    out = []
    for (a, b), rec in sorted(pairs.items()):
        if a not in by_id or b not in by_id:
            continue
        lon = rec["lon"] / rec["cells"]
        lat = rec["lat"] / rec["cells"]
        r = _unit_of(lon + 180.0, 90.0 - lat, width, height)
        pa, pb = by_id[a], by_id[b]

        def vel(plate):
            axis = _unit_of(plate.pole_lon + 180.0, 90.0 - plate.pole_lat, width, height)
            omega = math.radians(plate.omega_deg_my)
            cross = (axis[1] * r[2] - axis[2] * r[1],
                     axis[2] * r[0] - axis[0] * r[2],
                     axis[0] * r[1] - axis[1] * r[0])
            return tuple(omega * c for c in cross)

        va, vb = vel(pa), vel(pb)
        rel = tuple(x - y for x, y in zip(va, vb))
        # РЅРѕСЂРјР°Р»СЊ: РѕС‚ A Рє B РІ РєР°СЃР°С‚РµР»СЊРЅРѕР№ РїР»РѕСЃРєРѕСЃС‚Рё
        ca = _unit_of(pa.seed_point[0], pa.seed_point[1], width, height)
        cb = _unit_of(pb.seed_point[0], pb.seed_point[1], width, height)
        d = tuple(y - x for x, y in zip(ca, cb))
        dot = sum(x * y for x, y in zip(d, r))
        n = tuple(x - dot * y for x, y in zip(d, r))
        norm = math.sqrt(sum(x * x for x in n)) or 1.0
        n = tuple(x / norm for x in n)
        normal = sum(x * y for x, y in zip(rel, n))
        total = math.sqrt(sum(x * x for x in rel))
        tangential = math.sqrt(max(0.0, total * total - normal * normal))
        if total < 1e-9:
            kind = "transform"
        elif abs(normal) >= 0.5 * total:
            kind = "convergent" if normal > 0 else "divergent"
        else:
            kind = "transform"
        style = None
        if kind == "convergent":
            if pa.crust == "continental" and pb.crust == "continental":
                style = "collision"
            else:
                style = "subduction"
        elif kind == "divergent":
            style = "spreading"
        out.append({
            "plateA": a, "plateB": b, "kind": kind, "style": style,
            "cells": rec["cells"], "lat": round(lat, 3), "lon": round(lon, 3),
            "relativeDegMy": round(math.degrees(total), 6),
            "normalDegMy": round(math.degrees(normal), 6),
            "tangentialDegMy": round(math.degrees(tangential), 6),
        })
    return out


def boundary_summary(boundaries: list[dict]) -> dict:
    """РЎС‡С‘С‚ РїРѕ РІРёРґР°Рј Рё СЃС‚РёР»СЏРј РіСЂР°РЅРёС† РґР»СЏ РѕС‚С‡С‘С‚Р°/СЃРЅРёРјРєР°."""
    kinds: dict[str, int] = {}
    styles: dict[str, int] = {}
    cells: dict[str, int] = {}
    for rec in boundaries:
        kinds[rec["kind"]] = kinds.get(rec["kind"], 0) + 1
        if rec.get("style"):
            styles[rec["style"]] = styles.get(rec["style"], 0) + 1
        cells[rec["kind"]] = cells.get(rec["kind"], 0) + int(rec["cells"])
    return {"kinds": kinds, "styles": styles, "cells": cells, "total": len(boundaries)}


def crust_budget(boundaries: list[dict], grid, *, width: float = 360.0,
                 height: float = 180.0) -> dict:
    """Р‘СЋРґР¶РµС‚ РєРѕСЂС‹ С€Р°РіР° РїРѕ РєР»Р°СЃСЃРёС„РёС†РёСЂРѕРІР°РЅРЅС‹Рј РіСЂР°РЅРёС†Р°Рј, РІ РєРІР°РґСЂР°С‚РЅС‹С… РіСЂР°РґСѓСЃР°С….

    РџР»РѕС‰Р°РґСЊ РіСЂР°РЅРёС†С‹ = ``cells * cell_area``, РіРґРµ ``cell_area`` вЂ” РїР»РѕС‰Р°РґСЊ
    СЏС‡РµР№РєРё СЃРµС‚РєРё РјРµС‚РѕРє ``(width/cols)*(height/rows)``. РљРѕРЅРІРµСЂРіРµРЅС†РёСЏ РёР·С‹РјР°РµС‚
    РєРѕСЂСѓ РїСЂРё СЃСѓР±РґСѓРєС†РёРё (consumed) Рё СѓС‚РѕР»С‰Р°РµС‚ РµС‘ РїСЂРё РєРѕР»Р»РёР·РёРё (thickened),
    РґРёРІРµСЂРіРµРЅС†РёСЏ СЃРѕР·РґР°С‘С‚ РЅРѕРІСѓСЋ РєРѕСЂСѓ (created), С‚СЂР°РЅСЃС„РѕСЂРјРЅС‹Р№ СЃРґРІРёРі РїР»РѕС‰Р°РґСЊ
    РЅРµ РјРµРЅСЏРµС‚. Р—Р°РјС‹РєР°РЅРёРµ: ``netArea == createdArea - consumedArea -
    thickenedArea``.
    """
    cols, rows = grid
    cell_area = (width / cols) * (height / rows)
    per_style: dict[str, dict] = {}
    for rec in boundaries:
        area = int(rec["cells"]) * cell_area
        style = rec.get("style") or rec["kind"]
        bucket = per_style.setdefault(style, {
            "cells": 0,
            "createdArea": 0.0,
            "consumedArea": 0.0,
            "thickenedArea": 0.0,
        })
        bucket["cells"] += int(rec["cells"])
        if rec["kind"] == "convergent":
            if rec.get("style") == "collision":
                bucket["thickenedArea"] += area
            else:
                bucket["consumedArea"] += area
        elif rec["kind"] == "divergent":
            bucket["createdArea"] += area
        # transform: РїР»РѕС‰Р°РґСЊ РєРѕСЂС‹ СЃРѕС…СЂР°РЅСЏРµС‚СЃСЏ
    created = sum(b["createdArea"] for b in per_style.values())
    consumed = sum(b["consumedArea"] for b in per_style.values())
    thickened = sum(b["thickenedArea"] for b in per_style.values())
    return {
        "units": "deg2",
        "createdArea": created,
        "consumedArea": consumed,
        "thickenedArea": thickened,
        "netArea": created - consumed - thickened,
        "perStyle": per_style,
    }


def to_snapshot(plates: list[Plate], t_my: float, grid, boundaries=None, *,
                width: float = 360.0, height: float = 180.0) -> dict:
    doc = {
        "schema": STEP_SCHEMA,
        "t_my": round(float(t_my), 6),
        "grid": [int(grid[0]), int(grid[1])],
        "boundaries": boundaries or [],
        "boundarySummary": boundary_summary(boundaries or []),
        "crustBudget": crust_budget(boundaries or [], grid,
                                    width=width, height=height),
        "plates": [
            {
                "plateId": int(p.plate_id),
                "seedX": round(float(p.seed_point[0]), 6),
                "seedY": round(float(p.seed_point[1]), 6),
                "poleLat": round(float(p.pole_lat), 6),
                "poleLon": round(float(p.pole_lon), 6),
                "omegaDegMy": round(float(p.omega_deg_my), 6),
                "crust": p.crust,
                "radiusDeg": round(float(p.radius_deg), 6),
                "weight": float(p.weight),
                "targetPoints": int(p.target_points),
                "age": float(p.age),
                "meanHeightM": float(p.mean_height_m),
            }
            for p in plates
        ],
    }
    return doc


def from_snapshot(doc: dict) -> tuple[list[Plate], float]:
    if doc.get("schema") != STEP_SCHEMA:
        raise ValueError(f"unsupported snapshot schema: {doc.get('schema')!r}")
    plates = [
        Plate(
            plate_id=int(r["plateId"]),
            seed_point=(float(r["seedX"]), float(r["seedY"])),
            crust=str(r.get("crust") or "mixed"),
            pole_lat=float(r.get("poleLat") or 0.0),
            pole_lon=float(r.get("poleLon") or 0.0),
            omega_deg_my=float(r.get("omegaDegMy") or 0.0),
            weight=float(r.get("weight") or 0.0),
            target_points=int(r.get("targetPoints") or 0),
            radius_deg=float(r.get("radiusDeg") or 1.0),
            age=float(r.get("age") or 0.0),
            mean_height_m=float(r.get("meanHeightM") or 0.0),
        )
        for r in doc.get("plates", [])
    ]
    return plates, float(doc.get("t_my") or 0.0)


def snapshot_name(t_my: float) -> str:
    return f"tectonic-step-{int(round(t_my * 1000)):012d}.json"


def save_snapshot(directory, plates: list[Plate], t_my: float, grid,
                  boundaries=None, *, width: float = 360.0,
                  height: float = 180.0) -> str:
    out = Path(directory)
    out.mkdir(parents=True, exist_ok=True)
    path = out / snapshot_name(t_my)
    path.write_text(json.dumps(to_snapshot(plates, t_my, grid, boundaries,
                                          width=width, height=height),
                               ensure_ascii=False) + "\n",
                    encoding="utf-8", newline="\n")
    return str(path)


def latest_snapshot(directory) -> tuple[list[Plate], float, str] | None:
    out = Path(directory)
    if not out.is_dir():
        return None
    files = sorted(out.glob("tectonic-step-*.json"))
    if not files:
        return None
    path = files[-1]
    doc = json.loads(path.read_text(encoding="utf-8"))
    plates, t_my = from_snapshot(doc)
    return plates, t_my, str(path)


def run_steps(plates: list[Plate], steps: int, dt_my: float, out_dir, *,
              resume_dir=None, grid=(720, 360), width: float = 360.0,
              height: float = 180.0, points_range: tuple[int, int] = (24, 160),
              vector_coverage: bool = True,
              export_history: bool = True, world_id: str = "earth-0") -> dict:
    """РџСЂРѕР№С‚Рё `steps` С€Р°РіРѕРІ РїРѕ `dt_my` РјР»РЅ Р»РµС‚, СЃРѕС…СЂР°РЅСЏСЏ СЃРЅРёРјРєРё Рё РёСЃС‚РѕСЂРёСЋ РїР»РёС‚.

    Resume: РµСЃР»Рё `resume_dir` Р·Р°РґР°РЅ Рё СЃРѕРґРµСЂР¶РёС‚ СЃРЅРёРјРѕРє, СЃС‚Р°СЂС‚ Р±РµСЂС‘С‚СЃСЏ СЃ РµРіРѕ
    РјРѕРјРµРЅС‚Р° `t_my` Рё СЃРѕСЃС‚РѕСЏРЅРёСЏ РїР»РёС‚; РЅРѕРІС‹Рµ С€Р°РіРё РґРѕРїРёСЃС‹РІР°СЋС‚СЃСЏ РІ `out_dir`.
    """
    if steps < 0:
        raise ValueError("tectonic steps must be >= 0")
    if dt_my <= 0:
        raise ValueError("tectonic step (Myr) must be > 0")
    out = Path(out_dir) if out_dir else None
    t_my = 0.0
    resumed_from = None
    if resume_dir:
        loaded = latest_snapshot(resume_dir)
        if loaded is not None:
            plates, t_my, resumed_from = loaded
            if out is None:
                out = Path(resume_dir)
    bounds = classify_boundaries(plates, _labels_of(plates, grid, width, height),
                                 width=width, height=height)
    if out is not None:
        save_snapshot(out, plates, t_my, grid, boundaries=bounds,
                      width=width, height=height)

    history_frames = []
    if export_history:
        history_frames.append(_history_frame(plates, t_my, width, height, boundaries=bounds))
    for _ in range(steps):
        labels: list = []
        plates = advance_plates(plates, dt_my, grid=grid, width=width, height=height,
                                points_range=points_range,
                                vector_coverage=vector_coverage, labels_out=labels)
        t_my = round(t_my + dt_my, 6)
        bounds = classify_boundaries(plates, labels, width=width, height=height)
        if out is not None:
            save_snapshot(out, plates, t_my, grid, boundaries=bounds,
                          width=width, height=height)
        if export_history:
            history_frames.append(_history_frame(plates, t_my, width, height, boundaries=bounds))

    summary = {
        "status": "ok", "steps": steps, "stepMy": dt_my, "tMy": t_my,
        "resumedFrom": resumed_from, "dir": str(out) if out else None,
        "plateCount": len(plates),
        "boundarySummary": boundary_summary(bounds),
        "crustBudget": crust_budget(bounds, grid, width=width, height=height),
    }
    if export_history and history_frames and out is not None:
        summary["history"] = export_plate_history(out / "plate-history", history_frames, world_id=world_id)
    return {"plates": plates, "t_my": t_my, "summary": summary}


def _history_frame(plates: list[Plate], t_my: float, width: float, height: float,
                   boundaries: list[dict] | None = None) -> dict:
    """РљР°РґСЂ planet.plate-history/1: РїР»РёС‚Р° -> С€РёСЂРѕС‚Р°/РґРѕР»РіРѕС‚Р° (latlon) Рё РіСЂР°РЅРёС†С‹."""
    records = []
    for plate in plates:
        x, y = plate.seed_point
        lon = (x / width) * 360.0 - 180.0
        lat = 90.0 - (y / height) * 180.0
        records.append({
            "id": f"plate-{int(plate.plate_id)}",
            "lon": round(lon, 6),
            "lat": round(max(-90.0, min(90.0, lat)), 6),
            "crust_type": plate.crust,
        })
    edges = [
        {
            "plateA": int(rec["plateA"]),
            "plateB": int(rec["plateB"]),
            "kind": rec["kind"],
            "style": rec.get("style"),
            "relativeDegMy": rec["relativeDegMy"],
        }
        for rec in boundaries or []
    ]
    return {"t_my": round(float(t_my), 6), "plates": records, "boundaries": edges}


def export_plate_history(directory, frames: list[dict], *, world_id: str = "earth-0") -> dict:
    """Р—Р°РїРёСЃР°С‚СЊ СЂРµСЃСѓСЂСЃ `planet.plate-history/1`: manifest.json + frames/*.json."""
    out = Path(directory)
    (out / "frames").mkdir(parents=True, exist_ok=True)
    entries = []
    for index, frame in enumerate(frames):
        t_s = int(round(float(frame["t_my"]) * 1_000_000.0 * SECONDS_PER_YEAR))
        name = f"frames/frame_{index:04d}.json"
        (out / name).write_text(
            json.dumps({"t_s": t_s, "plates": frame["plates"],
                        "boundaries": frame.get("boundaries", [])},
                       ensure_ascii=False) + "\n",
            encoding="utf-8", newline="\n")
        entries.append({"t_s": t_s, "file": name})
    # РљРѕРЅС‚СЂР°РєС‚ С‚СЂРµР±СѓРµС‚ СЃС‚СЂРѕРіРѕ РІРѕР·СЂР°СЃС‚Р°СЋС‰РёС… t_s: СЂР°РІРЅС‹Рµ РјРѕРјРµРЅС‚С‹ СЃС…Р»РѕРїС‹РІР°СЋС‚СЃСЏ.
    deduped = []
    for entry in entries:
        if deduped and entry["t_s"] <= deduped[-1]["t_s"]:
            deduped[-1] = entry
        else:
            deduped.append(entry)
    manifest = {
        "schema": "planet.plate-history/1",
        "id": world_id,
        "grid": "latlon",
        "time_unit": "s",
        "mode": "linear" if len(deduped) > 1 else "static",
        "frames": deduped,
    }
    (out / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                                       encoding="utf-8", newline="\n")
    return {"manifest": str(out / "manifest.json"), "frameCount": len(deduped),
            "mode": manifest["mode"], "tSpanMy": frames[-1]["t_my"] - frames[0]["t_my"] if frames else 0}


def main(argv=None) -> int:
    """CLI-СЃРЅРёРјРѕРє СѓР¶Рµ СЃРѕС…СЂР°РЅС‘РЅРЅРѕР№ С‚СЂР°РµРєС‚РѕСЂРёРё: РїСЂРѕРІРµСЂРєР° Рё СЃРІРѕРґРєР° Р±РµР· РїРµСЂРµСЃС‡С‘С‚Р°."""
    import argparse
    from .params import PlanetParams

    ap = argparse.ArgumentParser(description="Inspect saved tectonic trajectory")
    ap.add_argument("--dir", required=True)
    args = ap.parse_args(argv)
    loaded = latest_snapshot(args.dir)
    if loaded is None:
        print(json.dumps({"status": "empty", "dir": args.dir}))
        return 0
    plates, t_my, path = loaded
    print(json.dumps({"status": "ok", "tMy": t_my, "plates": len(plates), "file": path}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
