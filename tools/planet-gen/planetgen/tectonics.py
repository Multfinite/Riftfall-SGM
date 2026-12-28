"""Тектоника во времени: шаги движения плит вперёд и возобновление с момента.

Плита движется по модели Эйлера: поворот вокруг своего полюса на `omega·dt`.
Один шаг симуляции = повернуть зёрна всех плит, пересчитать векторные
ячейки и контуры, сохранить снимок `riftfall.tectonics-step/1` с моментом `t_my`.
Возобновление читает последний снимок из каталога и продолжает с него.

В конце (по желанию) экспортируется ресурс `planet.plate-history/1`
(manifest + кадры) — его читает симуляция как внешнюю историю плит.
"""
from __future__ import annotations

import json
import math
from dataclasses import replace
from pathlib import Path

from .plates import (
    Plate, _map_cell_ring, _map_of, _unit_of,
)

STEP_SCHEMA = "riftfall.tectonics-step/1"
SECONDS_PER_YEAR = 31_557_600.0


def _rotate(v, axis, angle):
    """Формула Родрига: поворот вектора вокруг оси на угол (радианы)."""
    ax, ay, az = axis
    cross = (ay * v[2] - az * v[1], az * v[0] - ax * v[2], ax * v[1] - ay * v[0])
    dot = ax * v[0] + ay * v[1] + az * v[2]
    c, s = math.cos(angle), math.sin(angle)
    return (v[0] * c + cross[0] * s + ax * dot * (1 - c),
            v[1] * c + cross[1] * s + ay * dot * (1 - c),
            v[2] * c + cross[2] * s + az * dot * (1 - c))


def advance_plates(plates: list[Plate], dt_my: float, *,
                   width: float = 360.0, height: float = 180.0,
                   warp=None) -> list[Plate]:
    """Сдвинуть все плиты на `dt_my` млн лет и пересчитать их геометрию.

    Ячейки, площади и контуры строятся векторно (степенная диаграмма +
    сферические площади); карта меток не нужна.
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
    from .vector_voronoi import (build_vector_coverage, coverage_cell_areas,
                                 power_weights_from_sphere, vector_voronoi)
    sites_ll = []
    for su in seeds:
        x, y, z = su
        sites_ll.append((math.degrees(math.atan2(y, x)),
                         math.degrees(math.asin(max(-1.0, min(1.0, z))))))
    cells_vv, _edges_vv = vector_voronoi(sites_ll, weights=power_weights_from_sphere(weights))
    # Векторный rescue (упрощённый build_plates): задавленная после поворота
    # плита получает минимальный вес, при котором её seed принадлежит ей;
    # роста до номинальной шапки здесь нет (только непустота ячейки).
    # REMAINDER (PARK/deep production [А b0140b4]): полный паритет с
    # build_plates (ветка `small`, spherical_ring_area_fraction и доводка до
    # 0.25 * номинальной шапки, plates.py) в эволюции не портирован; это не
    # регрессия, а задокументированное расхождение rescue на шагах t>0.
    for _ in range(10):
        empty = [i for i in range(count) if not cells_vv.get(i)]
        if not empty:
            break
        for i in empty:
            si = seeds[i]
            need = max((weights[j] - 1.0 + (si[0] * seeds[j][0] + si[1] * seeds[j][1] + si[2] * seeds[j][2])
                        for j in range(count) if j != i), default=0.0)
            weights[i] = max(weights[i], need) + 1e-3
        cells_vv, _edges_vv = vector_voronoi(
            sites_ll, weights=power_weights_from_sphere(weights))
    # Та же деформация, что в build_plates (warp): форма плит невыпуклая,
    # общие рёбра соседей совпадают точно.
    from .plates import _deform_cell_rings
    map_cells, deformed_rings = _deform_cell_rings(cells_vv, warp)
    areas_frac = coverage_cell_areas(deformed_rings)
    areas = [areas_frac.get(i, 0.0) * width * height for i in range(count)]
    cells = [list(map_cells.get(i, [])) for i in range(count)]
    outlines = build_vector_coverage(seeds, weights, width=width, height=height,
                                    plate_count=count, warp=warp)

    out = []
    for index, plate in enumerate(plates):
        out.append(replace(
            plate,
            seed_point=_map_of(seeds[index], width, height),
            cells=[list(piece) for piece in cells[index]],
            outline=[list(piece) for piece in outlines[index]],
            area_value=areas[index],
            weight=weights[index],
        ))
    return out


def classify_boundaries_vector(plates: list[Plate], *, width: float = 360.0,
                               height: float = 180.0,
                               grid=(720, 360)) -> list[dict]:
    """Типы границ из ВЕКТОРНЫХ общих рёбер покрытия (без карты меток).

    Каждое общее ребро planar Voronoi ``(i, j, [a, b])`` принадлежит паре
    соседних плит. Для пары суммируется угловая длина рёбер; средняя точка
    (на сфере) даёт нормаль/касательную относительной скорости Эйлера, как в
    :func:`classify_boundaries`. Площадь границы = длина (град) × ширина пояса
    (``height/rows``, эквивалент растровой ячейки), поэтому бюджет коры
    сохраняет прежнюю единицу deg².
    """
    from .vector_voronoi import vector_voronoi

    rows = int(grid[1]) if grid else 360
    belt_deg = float(height) / max(1, rows)
    sites = [((x / width) * 360.0 - 180.0, 90.0 - (y / height) * 180.0)
             for x, y in (p.seed_point for p in plates)]
    from .vector_voronoi import power_weights_from_sphere
    _cells, edges = vector_voronoi(
        sites, weights=power_weights_from_sphere([p.weight for p in plates]))

    def ang_between(a, b):
        va = _unit_of(a[0] + 180.0, 90.0 - a[1], width, height)
        vb = _unit_of(b[0] + 180.0, 90.0 - b[1], width, height)
        dot = sum(x * y for x, y in zip(va, vb))
        return math.degrees(math.acos(max(-1.0, min(1.0, dot))))

    pairs: dict[tuple[int, int], dict] = {}
    for (i, j, pts) in edges:
        a, b = pts[0], pts[1]
        key = (min(i, j), max(i, j))
        rec = pairs.setdefault(key, {"lengthDeg": 0.0, "lon": 0.0, "lat": 0.0})
        length = ang_between(a, b)
        rec["lengthDeg"] += length
        # Середина дуги на сфере (устойчиво к шву через единичные векторы).
        ua = _unit_of(a[0] + 180.0, 90.0 - a[1], width, height)
        ub = _unit_of(b[0] + 180.0, 90.0 - b[1], width, height)
        mid = tuple(x + y for x, y in zip(ua, ub))
        norm = math.sqrt(sum(v * v for v in mid)) or 1.0
        mid = tuple(v / norm for v in mid)
        # Вес середины дуги = её угловая длина: ниже делим на сумму полных
        # длин (rec["lengthDeg"]), поэтому half-length здесь сдвинул бы
        # центроид ровно вдвое ближе к (0, 0) и исказил нормаль/скорость.
        rec["lon"] += math.degrees(math.atan2(mid[1], mid[0])) * length
        rec["lat"] += math.degrees(math.asin(max(-1.0, min(1.0, mid[2])))) * length

    # Индексы рёбер 0-based; plate_id = index + 1, поэтому ищем по позиции.
    by_id = {index: p for index, p in enumerate(plates)}
    out = []
    for (a, b), rec in sorted(pairs.items()):
        if a not in by_id or b not in by_id:
            continue
        total_len = rec["lengthDeg"] or 1.0
        lon = rec["lon"] / total_len
        lat = rec["lat"] / total_len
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
            style = "collision" if (pa.crust == "continental" and pb.crust == "continental") else "subduction"
        elif kind == "divergent":
            style = "spreading"
        # cells-эквивалент: площадь полосы границы / площадь ячейки сетки.
        cells = int(round(total_len * belt_deg / ((width / grid[0]) * (height / grid[1])))) if grid else 0
        out.append({
            "plateA": a, "plateB": b, "kind": kind, "style": style,
            "cells": max(1, cells), "lat": round(lat, 3), "lon": round(lon, 3),
            "relativeDegMy": round(math.degrees(total), 6),
            "normalDegMy": round(math.degrees(normal), 6),
            "tangentialDegMy": round(math.degrees(tangential), 6),
            "lengthDeg": round(total_len, 6),
        })
    return out

def classify_boundaries(plates: list[Plate], labels, *, width: float = 360.0,
                        height: float = 180.0) -> list[dict]:
    """Типы границ между соседними плитами по относительной скорости.

    Скорость точки границы от вращения плиты: ``v = omega × r`` (ω в радианах за
    млн лет). Нормаль границы направлена от плиты A к плите B, поэтому
    положительная нормальная составляющая относительной скорости означает
    сближение (конвергенция), отрицательная — расхождение (дивергенция),
    а малая нормальная при большой касательной — трансформный сдвиг.

    Для конвергенции уточняется вид: субдукция (хотя бы одна плита
    океаническая), коллизия (обе континентальные); для дивергенции на
    океанической коре это спрединг. Это классификация кинематики, НЕ модель
    изъятия/создания коры.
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
        # нормаль: от A к B в касательной плоскости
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
    """Счёт по видам и стилям границ для отчёта/снимка."""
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
    """Бюджет коры шага по классифицированным границам, в квадратных градусах.

    Площадь границы = ``cells * cell_area``, где ``cell_area`` — площадь
    ячейки сетки меток ``(width/cols)*(height/rows)``. Конвергенция изымает
    кору при субдукции (consumed) и утолщает её при коллизии (thickened),
    дивергенция создаёт новую кору (created), трансформный сдвиг площадь
    не меняет. Замыкание: ``netArea == createdArea - consumedArea -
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
        # transform: площадь коры сохраняется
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
    """Восстановить кинематику плит и момент t_my из снимка шага.

    Контракт `riftfall.tectonics-step/1` хранит только seed/полюс/omega/вес
    плит; `cells`, `outline` и `area_value` намеренно остаются значениями по
    умолчанию и пересчитываются векторно при следующем `advance_plates` /
    `classify_boundaries_vector` из сохранённых зёрен и весов.
    """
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
                        export_history: bool = True, world_id: str = "earth-0",
                        warp=None) -> dict:
    """Пройти `steps` шагов по `dt_my` млн лет, сохраняя снимки и историю плит.

    Resume: если `resume_dir` задан и содержит снимок, старт берётся с его
    момента `t_my` и состояния плит; новые шаги дописываются в `out_dir`.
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
    bounds = classify_boundaries_vector(plates, width=width, height=height, grid=grid)
    if out is not None:
        save_snapshot(out, plates, t_my, grid, boundaries=bounds,
                      width=width, height=height)

    history_frames = []
    if export_history:
        history_frames.append(_history_frame(plates, t_my, width, height, boundaries=bounds))
    for _ in range(steps):
        plates = advance_plates(plates, dt_my, width=width, height=height, warp=warp)
        t_my = round(t_my + dt_my, 6)
        bounds = classify_boundaries_vector(plates, width=width, height=height, grid=grid)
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
    """Кадр planet.plate-history/1: плита -> широта/долгота (latlon) и границы."""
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
    """Записать ресурс `planet.plate-history/1`: manifest.json + frames/*.json."""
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
    # Контракт требует строго возрастающих t_s: равные моменты схлопываются.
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


def boundary_centroid_regression() -> list[dict]:
    """Регрессия High: центроид границы взвешен ПОЛНОЙ длиной каждой дуги.

    Три площадки на осях (1,0,0), (0,1,0), (0,0,1) при равных весах дают
    аналитическую границу (0,1) по меридиану lon=0 с серединой (45, 0).
    До исправления вес `length/2` при делении на сумму полных длин давал
    (22.5, 0) — центроид вдвое ближе к началу координат.
    """
    from .vector_voronoi import power_weights_from_sphere, vector_voronoi

    width, height = 360.0, 180.0
    seeds = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))
    plates = [
        Plate(plate_id=i + 1, seed_point=_map_of(s, width, height),
              crust="continental", pole_lat=90.0, pole_lon=0.0,
              omega_deg_my=0.2 * (i + 1), weight=0.0, radius_deg=10.0)
        for i, s in enumerate(seeds)
    ]
    recs = classify_boundaries_vector(plates, width=width, height=height, grid=(90, 45))
    sites = [((x / width) * 360.0 - 180.0, 90.0 - (y / height) * 180.0)
             for x, y in (p.seed_point for p in plates)]
    _cells, edges = vector_voronoi(
        sites, weights=power_weights_from_sphere([p.weight for p in plates]))
    expected: dict[tuple[int, int], dict] = {}
    for (i, j, pts) in edges:
        a, b = pts[0], pts[1]
        ua = _unit_of(a[0] + 180.0, 90.0 - a[1], width, height)
        ub = _unit_of(b[0] + 180.0, 90.0 - b[1], width, height)
        length = math.degrees(math.acos(max(-1.0, min(1.0, sum(x * y for x, y in zip(ua, ub))))))
        mid = tuple(x + y for x, y in zip(ua, ub))
        norm = math.sqrt(sum(v * v for v in mid)) or 1.0
        mid = tuple(v / norm for v in mid)
        rec = expected.setdefault((min(i, j), max(i, j)), {"lengthDeg": 0.0, "lon": 0.0, "lat": 0.0})
        rec["lengthDeg"] += length
        rec["lon"] += math.degrees(math.atan2(mid[1], mid[0])) * length
        rec["lat"] += math.degrees(math.asin(max(-1.0, min(1.0, mid[2])))) * length
    assert len(recs) == len(expected) == 3, (len(recs), len(expected))
    for rec in recs:
        exp = expected[(rec["plateA"], rec["plateB"])]
        assert abs(rec["lon"] - exp["lon"] / exp["lengthDeg"]) < 1e-3, rec
        assert abs(rec["lat"] - exp["lat"] / exp["lengthDeg"]) < 1e-3, rec
        assert abs(rec["lengthDeg"] - exp["lengthDeg"]) < 1e-3, rec
    pair01 = next(r for r in recs if (r["plateA"], r["plateB"]) == (0, 1))
    assert abs(pair01["lon"] - 45.0) < 1e-3 and abs(pair01["lat"]) < 1e-3, pair01
    return recs


def main(argv=None) -> int:
    """CLI-снимок уже сохранённой траектории: проверка и сводка без пересчёта."""
    import argparse
    from .params import PlanetParams

    ap = argparse.ArgumentParser(description="Inspect saved tectonic trajectory")
    ap.add_argument("--dir")
    ap.add_argument("--self-test", action="store_true",
                    help="проверить взвешивание центроида границ по полной длине дуги")
    args = ap.parse_args(argv)
    if args.self_test:
        recs = boundary_centroid_regression()
        print(json.dumps({"status": "ok", "pairs": len(recs),
                          "pair01": {"lon": recs[0]["lon"], "lat": recs[0]["lat"]}},
                         ensure_ascii=False))
        return 0
    if not args.dir:
        ap.error("--dir required unless --self-test is given")
    loaded = latest_snapshot(args.dir)
    if loaded is None:
        print(json.dumps({"status": "empty", "dir": args.dir}))
        return 0
    plates, t_my, path = loaded
    print(json.dumps({"status": "ok", "tMy": t_my, "plates": len(plates), "file": path}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
