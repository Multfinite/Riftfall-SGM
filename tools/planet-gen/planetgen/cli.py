"""Генератор карт планеты: идемпотентен по сиду (Спека Г, `P-0018`).

Сейчас реализована первая стадия — тектоника: зёрна плит, их полюса и ячейки
Вороного на торе. Стадии рельефа, воды и рек добавляются поверх той же сетки
плит, поэтому сид остаётся единственным входом.

Запуск:

    python -m planetgen.cli --seed 0x5eed --out <каталог> [--plates 12]

Код возврата 0 — карты записаны и покрытие проверено; 1 — проверка не прошла.
"""

from __future__ import annotations

import argparse
import os
import json
import math
import sys
import time
from pathlib import Path

from . import svgout
from . import geojson, isobands
from .bands import band_levels, bands_from_cells
from . import hydro, vector
from .field import land_fraction_of, solve_planet
from .params import PlanetParams
from .plates import Plate, build_plates
from .poles import write_cap, write_cap_relief, write_pole_coasts
from .capvector import write_cap_vectors
from .hillshade import (
    shade_grid, smooth_shade, write_hillshade_png, write_hillshade_vector,
    write_pole_hillshades,
)
from .preview import plate_png, write_png
from .spin import write_spin_json
from .temperature import CLIMATE_MONTHS
from .palette import palette_from_params
from .velocity import write_velocity_artifacts
from .climate.mesh_pipeline import mesh_map_report
from .climate.pipeline import (cache_climate_fields, cache_pipeline_fields,
                               run_pipeline)
from .climate.artifacts import write_pipeline_artifacts
from .climate.currents_lines import (SEED_STEP_DEG, validate_seed_step_deg,
                                     write_currents_lines,
                                     write_currents_overlay)
from .climate.polygons import write_climate_polygons as write_climate_polygon_layers
from . import field_export
from .overlays import write_overlays
from .rng import DEFAULT_ALGORITHM, algorithms
from .torus import area, point_in_polygon

from .progress import ProgressReporter
from .checkpoint import (
    compute_inputs_digest,
    load_checkpoint,
    load_stage_artifact,
    mark_stage_done,
    mark_stage_failed,
    mark_stage_running,
    new_checkpoint,
    save_checkpoint,
    save_stage_artifact,
    clear_stage_artifact,
    should_run_stage,
)

DEFAULT_WIDTH = 360.0
DEFAULT_HEIGHT = 180.0


def _positive_finite_float(raw: str) -> float:
    """argparse-тип: конечное число > 0 (для --currents-seed-step)."""
    try:
        value = float(raw)
    except ValueError as err:
        raise argparse.ArgumentTypeError(
            f"ожидается число (градусы), получено {raw!r}") from err
    if not math.isfinite(value) or value <= 0.0:
        raise argparse.ArgumentTypeError(
            f"ожидается конечное число > 0 (градусы), получено {raw!r}")
    return value


def _resolve_currents_seed_step(value: float | None) -> float:
    """T14: шаг сетки затравок течений; None → константа SEED_STEP_DEG (25°)."""
    if value is None:
        return float(SEED_STEP_DEG)
    return validate_seed_step_deg(value)


def parse_seed(text: str) -> int:
    """Сид как hex или десятичное: `0x5eed`, `feed`, `12345`."""
    cleaned = text.strip().lower()
    if cleaned.startswith("0x"):
        return int(cleaned[2:], 16)
    try:
        return int(cleaned, 10)
    except ValueError:
        return int(cleaned, 16)


def coverage(plates: list[Plate], width: float, height: float, samples: int = 90) -> dict:
    """Доля точек карты, покрытых ровно одной плитой.

    Точки берутся в центрах мелкой сетки; попадание ровно на границу даёт
    неоднозначность из-за плавающей точки, поэтому такие случаи считаются
    отдельно и не считаются ошибкой, если их мало.
    """
    total = samples * samples
    exact = 0
    ambiguous = 0
    missing = 0
    for iy in range(samples):
        y = (iy + 0.5) * height / samples
        for ix in range(samples):
            x = (ix + 0.5) * width / samples
            hits = [
                plate.plate_id
                for plate in plates
                for cell in plate.cells
                if point_in_polygon(x, y, cell)
            ]
            if len(hits) == 1:
                exact += 1
            elif hits:
                ambiguous += 1
            else:
                missing += 1
    return {
        "samples": total,
        "exact": exact,
        "ambiguous": ambiguous,
        "missing": missing,
        "fraction": exact / total if total else 0.0,
    }


def build_tectonics_svg(seed: int, plates: list[Plate], width: float, height: float,
                        algorithm: str = "") -> str:
    title = f"Riftfall — tectonics, {seed:#x}"
    if algorithm:
        title += f", {algorithm}"
    chunks = [svgout.header(width, height, title, seed, algorithm)]
    for plate in plates:
        chunks.append(svgout.plate_group(plate))
    chunks.append(svgout.footer())
    return "\n".join(chunks)


def render_preview_only(out_dir: Path, params: PlanetParams | None = None) -> int:
    """Страница превью вынесена в отдельный проект topology_preview_old.

    Браузерный интерфейс (showcase.py) больше не входит в генератор; перерисовка
    превью из кэша — из архива: W:/Repositories/topology_preview_old/
    planetgen_preview/planet-gen, `python -m planetgen.cli --preview-only`.
    Здесь остаются только данные: геометрия, карты, отчёт и кэш прогона.
    """
    print("страница превью вынесена в topology_preview_old (planetgen_preview);")
    print("перерисовка: python -m planetgen.cli --preview-only --out <snapshot>")
    print("из W:/Repositories/topology_preview_old/planetgen_preview/planet-gen")
    return 2


def write_geojson_maps(maps: Path, plates: list[Plate], bands, coast, lakes, rivers,
                       params: PlanetParams, width: float, height: float) -> dict:
    """Пишет карты GeoJSON: плиты, пояса высот, берег, вода.

    Источник тот же, что у SVG, поэтому слои совпадают по геометрии: это не
    экспорт картинки, а те же полигоны и линии в другом формате.
    """
    nx, ny = params.grid
    total_area = width * height
    files = {}

    files["plates"] = geojson.write_collection(
        maps / "plates.geojson", geojson.plates_collection(plates, total_area)
    )

    files["platePoles"] = geojson.write_collection(
        maps / "plate-poles.geojson", geojson.plate_poles_collection(plates)
    )

    if bands:
        colors = [svgout.band_color(low) for low, _high, _polygons in bands]
        files["relief"] = geojson.write_collection(
            maps / "relief.geojson", geojson.relief_collection(bands, colors)
        )

    files["coast"] = geojson.write_collection(
        maps / "coast.geojson", geojson.coast_collection(coast)
    )

    # Суша — ровно область «выше нуля»: пояс с нижней границей 0. Из него же
    # берутся дырки для океана.
    land_polygons = [
        polygon
        for band_low, _band_high, polygons in (bands or [])
        if abs(band_low) < 1e-9
        for polygon in polygons
    ]
    rivers_geo = vector.river_lines(rivers, nx, ny, width, height,
                                    tolerance_deg=params.river_simplify_deg)
    files["water"] = geojson.write_collection(
        maps / "water.geojson",
        geojson.water_collection(land_polygons, lakes, rivers_geo, nx, ny, width, height),
    )
    return files


def build_relief_svg(seed: int, plates: list[Plate], field, width: float, height: float,
                     algorithm: str, params: PlanetParams,
                     bands=None) -> tuple[str, dict]:
    """Карта поясов высот: поле из границ плит, затем пояса."""
    nx, ny = params.grid
    band_step = params.band_step_m
    low = min(min(row) for row in field)
    high = max(max(row) for row in field)
    levels = band_levels(params.band_range_low_m, params.band_range_high_m, band_step)

    title = f"Riftfall — relief, {seed:#x}, {algorithm}"
    chunks = [svgout.header(width, height, title, seed, algorithm)]
    if params.band_geometry == "rectangles":
        bands, rect_count = bands_from_cells(field, nx, ny, levels)
        for band_low, band_high, rects in bands:
            group = svgout.band_group(
                band_low, band_high, rects, width / nx, height / ny
            )
            if group:
                chunks.append(group)
        polygons_total = 0
    else:
        bands = isobands.build_bands(
            field, nx, ny, levels, width, height,
            tolerance_deg=params.band_tolerance_deg,
            step=params.band_grid_step,
            blur_passes=2,
            upsample=2,
        )
        rect_count = 0
        polygons_total = 0
        for band_low, band_high, polygons in bands:
            polygons_total += len(polygons)
            group = svgout.band_polygons_group(band_low, band_high, polygons)
            if group:
                chunks.append(group)
        # Береговая линия (уровень моря): по ней видно, где кончается вода.
        try:
            padded = ([[-1e9] * (nx + 2)]
                      + [[-1e9] + list(field[j][:nx]) + [-1e9] for j in range(ny)]
                      + [[-1e9] * (nx + 2)])
            coast_segs = vector.segments_for_levels(padded, nx + 1, ny + 1, [0.0])
            step_x = width / nx
            step_y = height / ny
            d_parts = []
            for points in vector.chain(coast_segs.get(0.0, [])):
                if len(points) < 2:
                    continue
                coords = [((x - 1) * step_x, (y - 1) * step_y) for x, y in points]
                d_parts.append("M " + " L ".join(f"{svgout.num(u)},{svgout.num(v)}"
                                                 for u, v in coords))
            if d_parts:
                chunks.append(f'  <path d="{" ".join(d_parts)}" fill="none" '
                              f'stroke="#0b3d66" stroke-width="0.3" opacity="0.9"/>')
        except Exception:
            pass
    chunks.append(svgout.footer())

    info = {
        "fieldMinM": round(low, 1),
        "fieldMaxM": round(high, 1),
        "bands": len(bands),
        "rectangles": rect_count,
        "polygons": polygons_total,
        "grid": [nx, ny],
        "bandStepM": band_step,
        "bandGeometry": params.band_geometry,
        "bandToleranceDeg": params.band_tolerance_deg,
        "bandGridStep": params.band_grid_step,
    }
    return "\n".join(chunks), info


def _field_and_grad(field, u: float, v: float, nx: int, ny: int):
    """Значение и градиент (du, dv) билинейной интерполяции узловой сетки."""
    u = max(0.0, min(nx - 1e-9, u))
    v = max(0.0, min(ny - 1e-9, v))
    i0 = int(u)
    j0 = int(v)
    i1 = min(i0 + 1, nx)
    j1 = min(j0 + 1, ny)
    tu = u - i0
    tv = v - j0
    f00 = field[j0][i0]
    f01 = field[j0][i1]
    f10 = field[j1][i0]
    f11 = field[j1][i1]
    value = (f00 * (1 - tu) * (1 - tv) + f01 * tu * (1 - tv)
             + f10 * (1 - tu) * tv + f11 * tu * tv)
    du = (f01 - f00) * (1 - tv) + (f11 - f10) * tv
    dv = (f10 - f00) * (1 - tu) + (f11 - f01) * tu
    return value, du, dv


def _analog_streamline(field, chain, nx: int, ny: int, step: float = 0.15):
    """Непрерывная трасса вдоль стока: шаги по антиградиенту, не по сетке.

    Между узлами дискретной цепочки точка движется по гладкому полю высот
    (билинейная интерполяция), поэтому направления - произвольные углы.
    На плоских участках (озёра, залитые впадины) градиент нулевой - там
    трасса перескакивает к следующему узлу цепочки.
    """
    pts = []
    u, v = chain[0][0] + 0.5, chain[0][1] + 0.5
    pts.append((u, v))
    for k in range(1, len(chain)):
        tu = chain[k][0] + 0.5
        tv = chain[k][1] + 0.5
        for _ in range(120):
            if (u - tu) ** 2 + (v - tv) ** 2 < 0.09:
                break
            _val, du, dv = _field_and_grad(field, u, v, nx, ny)
            norm = math.hypot(du, dv)
            if norm < 1e-9:
                break  # плоский участок: переходим к следующему узлу
            u = (u - du / norm * step) % nx
            v = v - dv / norm * step
            if v < 0.0 or v > ny:
                v = max(0.0, min(float(ny), v))
                pts.append((u, v))
                break  # вышли за полюс - дальше не рисуем
            pts.append((u, v))
        # если проскочили/застряли — продолжаем от узла цепочки
        if (u - tu) ** 2 + (v - tv) ** 2 >= 0.09:
            u, v = tu, tv
            pts.append((u, v))
    # Финальное лёгкое сглаживание: стыки между участками интеграции
    # перестают быть изломами, коридор исходной трассы сохраняется.
    for _ in range(1):
        if len(pts) < 3:
            break
        sm = [pts[0]]
        for a, b in zip(pts, pts[1:]):
            sm.append((a[0] + (b[0] - a[0]) * 0.25, a[1] + (b[1] - a[1]) * 0.25))
            sm.append((a[0] + (b[0] - a[0]) * 0.75, a[1] + (b[1] - a[1]) * 0.75))
        sm.append(pts[-1])
        pts = sm
    return [(u % nx, max(0.0, min(float(ny), v))) for u, v in pts]


def build_water_svg(seed: int, plates: list[Plate], field, width: float, height: float,
                    algorithm: str, params: PlanetParams):
    """Карта воды: океан, озёра во впадинах и реки по стоку.

    Всё выводится из рельефа: уровень озера — точка перелива из приоритетного
    затопления, река — линия стока с шириной по площади водосбора. Ни одного
    порога «на глаз» в данных нет.
    """
    nx, ny = params.grid
    fill = hydro.priority_flood(field, nx, ny)

    deepest = (0, 0, field[0][0])
    for j in range(ny):
        for i in range(nx):
            if field[j][i] < deepest[2]:
                deepest = (i, j, field[j][i])
    oi, oj, ovalue = deepest
    ocean_x = (oi + 0.5) * width / nx
    ocean_y = (oj + 0.5) * height / ny
    ocean_above = -ovalue

    lakes = hydro.find_lakes(
        field, fill, nx, ny,
        depth_min_m=params.lake_depth_min_m,
        depth_max_m=params.lake_depth_max_m,
    )
    total_cells = nx * ny
    min_lake_cells = max(2, total_cells // max(1, params.lake_min_area_divisor))
    big_lakes = [lake for lake in lakes if lake["area_cells"] >= min_lake_cells][
        :params.max_lakes
    ]

    cos_lat = [max(math.cos(math.radians(90.0 - 180.0 * j / ny)), 1e-6) for j in range(ny)]
    planet_area_km2 = 4.0 * math.pi * (params.planet_radius_km ** 2)
    cell_area = planet_area_km2 / total_cells

    receiver, area = hydro.flow_directions(field, fill, nx, ny, cos_lat)
    rivers = hydro.trace_rivers(
        receiver, area, field, fill, nx, ny, cos_lat, cell_area,
        min_area_km2=params.min_river_area_km2,
        width_coeff=params.river_width_coeff,
        depth_coeff=params.river_depth_coeff,
    )

    chunks = [svgout.header(
        width, height, f"Riftfall — water, {seed:#x}, {algorithm}", seed, algorithm
    )]

    # Фон: изолинии рельефа без раскраски, чтобы реки читались по рельефу.
    try:
        low = min(min(row) for row in field[:ny])
        high = max(max(row) for row in field[:ny])
        levels = [low + (high - low) * k / 8.0 for k in range(1, 8)]
        padded = ([[-1e9] * (nx + 2)]
                  + [[-1e9] + list(field[j][:nx]) + [-1e9] for j in range(ny)]
                  + [[-1e9] * (nx + 2)])
        # padded: (ny+2) x (nx+2) узлов -> число клеток nx+1, ny+1
        segs = vector.segments_for_levels(padded, nx + 1, ny + 1, levels)
        step_x = width / nx
        step_y = height / ny
        for level in levels:
            chains = vector.chain(segs.get(level, []))
            d_parts = []
            for points in chains:
                if len(points) < 2:
                    continue
                coords = [((x - 1) * step_x, (y - 1) * step_y) for x, y in points]
                d_parts.append("M " + " L ".join(f"{svgout.num(u)},{svgout.num(v)}"
                                                 for u, v in coords))
            if d_parts:
                chunks.append(f'  <path d="{" ".join(d_parts)}" fill="none" '
                              f'stroke="#9fb0c3" stroke-width="0.18" opacity="0.35"/>')
        # Береговая линия (уровень моря) - отдельно и заметно: по ней видно,
        # откуда начинается земля.
        coast_segs = vector.segments_for_levels(padded, nx + 1, ny + 1, [0.0])
        d_parts = []
        for points in vector.chain(coast_segs.get(0.0, [])):
            if len(points) < 2:
                continue
            coords = [((x - 1) * step_x, (y - 1) * step_y) for x, y in points]
            d_parts.append("M " + " L ".join(f"{svgout.num(u)},{svgout.num(v)}"
                                             for u, v in coords))
        if d_parts:
            chunks.append(f'  <path d="{" ".join(d_parts)}" fill="none" '
                          f'stroke="#0b3d66" stroke-width="0.45" opacity="0.9"/>')
    except Exception:
        pass  # фон не обязателен - карта воды строится и без него

    # Водоёмы - точками: закрытые бассейны воды заливаются по точкам
    # (Спека Г §5.2), это каноническое представление.
    chunks.append(svgout.water_body("ocean", ocean_x, ocean_y, ocean_above))
    for lake in big_lakes:
        cx, cy = lake["center"]
        depth = lake["level"] - field[int(round(cy))][int(round(cx))]
        # Точка-маркер (каноническая заливка бассейна) + полигон реального
        # размера озера из его клеток, чтобы озеро было видно.
        chunks.append(svgout.water_body(
            "lake", (cx + 0.5) * width / nx, (cy + 0.5) * height / ny, max(depth, 0.1)
        ))
        lake_cells = set(lake.get("cells") or [])
        if lake_cells:
            lake_mask = [[1.0 if (min(i, nx - 1), min(j, ny - 1)) in lake_cells else 0.0
                          for i in range(nx + 1)] for j in range(ny + 1)]
            bands = isobands.build_bands(
                lake_mask, nx, ny, [0.5, 1.5], width, height,
                tolerance_deg=0.05, blur_passes=0,
                base_fallback=False)
            polys = bands[0][2] if bands else []
            if polys:
                # level_polygons отдаёт lon/lat - переводим в координаты карты.
                map_polys = [[[(lon + 180.0, 90.0 - lat) for lon, lat in ring]
                              for ring in poly] for poly in polys]
                chunks.append(svgout.water_polygon("lake", map_polys, "#2a6fae",
                                                   max(depth, 0.1)))

    # Реки - кубические Безье по узлам стока (кривая из данных, не лестница).
    shown = rivers[:params.max_rivers] if params.max_rivers > 0 else rivers
    river_specs = []
    for chain in shown:
        total_area = area[chain[-1][1]][chain[-1][0]] * cell_area
        width_m = max(params.river_min_width_m,
                      params.river_width_coeff * math.sqrt(max(total_area, 1.0)))
        depth_m = max(params.river_min_depth_m,
                      params.river_depth_coeff * width_m ** params.river_depth_exponent)
        river_specs.append((chain, width_m, depth_m))
    # Ширина в градусах карты: метры / длина градуса на экваторе.
    deg_per_m = 180.0 / (math.pi * params.planet_radius_km * 1000.0)
    max_w = max((w for _c, w, _d in river_specs), default=1.0) or 1.0
    for chain, width_m, depth_m in river_specs:
        # Аналоговая трасса: непрерывный спуск по градиенту поля высот.
        analog = _analog_streamline(field, chain, nx, ny)
        # Реальная полуширина ~0.008 град - невидима при любом разрешении.
        # Рисуем с явным преувеличением (оно в атрибутах): 0.12 град у самой
        # малой реки до 1.1 град у самой крупной, по sqrt отношения ширин.
        real_half = width_m * deg_per_m / 2.0
        half_deg = max(real_half, 0.14 + 1.6 * math.sqrt(max(width_m, 0.0) / max_w))
        chunks.append(svgout.river_ribbon(analog, half_deg, width_m))

    chunks.append(svgout.footer())

    info = {
        "ocean": {
            "seedX": round(ocean_x, 3),
            "seedY": round(ocean_y, 3),
            "heightAboveGroundM": round(ocean_above, 1),
        },
        "lakes": len(big_lakes),
        "lakesTotal": len(lakes),
        "rivers": len(rivers),
        "largestLakeCells": lakes[0]["area_cells"] if lakes else 0,
    }
    return "\n".join(chunks), info, big_lakes, rivers



def coast_lines_from_geojson(path: Path) -> list:
    """Береговые линии из `maps/coast.geojson`: список линий `[(lon, lat)]`.

    Источник обводок шапок — тот же файл, что рисует векторный слой: линия
    на диске совпадает с линией на карте по построению. Нет файла или нет
    линий — пустой список и полностью прозрачная текстура (graceful skip
    на странице уже реализован через `onerror`).
    """
    try:
        collection = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return []
    lines = []
    for feature in collection.get("features", []):
        # Полярные фичи единого источника идут в кастомный слой капа,
        # а не в растровую обводку (иначе лучи через полюс — 29e5806).
        if (feature.get("properties") or {}).get("polar"):
            continue
        geometry = feature.get("geometry", {})
        if geometry.get("type") == "LineString":
            lines.append([(float(x), float(y))
                          for x, y in geometry.get("coordinates", [])])
    return lines


def climate_months_block() -> dict:
    """Месяцы климата [А] (SW-0034): астрономические секторы + календарь."""
    return {"months": dict(CLIMATE_MONTHS)}


# ── отчёт орбиты и морского льда (контракты planet.orbit/1, planet.sea-ice/1) ─

SEA_ICE_REPORT_SCHEMA = "planet.sea-ice/1"
SEA_ICE_REPORT_MONTHS = 12
_ORBIT_REPORT_FIELDS = (
    "eccentricity", "obliquityDeg", "perihelionLongitudeDeg", "periodDays",
    "months", "monthBoundariesDays", "monthWeights", "solarConstantWm2",
    "timeWeighted",
)
_SEA_ICE_REPORT_PARAMS = (
    "sea_ice_enabled", "sea_ice_freeze_temp_c", "sea_ice_growth_m_per_day_k",
    "sea_ice_melt_m_per_day_k", "sea_ice_max_thickness_m",
    "sea_ice_full_fraction_thickness_m", "ice_bridge_enabled",
    "ice_bridge_fraction_threshold", "ice_bridge_thickness_threshold_m",
    "ice_albedo_passes", "ice_ocean_passes", "ice_albedo",
)
ORBIT_REPORT_MISSING_REASON = (
    "climate.orbit отсутствует (старый кэш/артефакт или --export-only без "
    "орбитальных полей)")
SEA_ICE_REPORT_MISSING_REASON = (
    "climate.ice отсутствует (старый кэш/артефакт или --export-only без "
    "полей морского льда)")


def _report_json_native(value):
    """numpy-значения → встроенные типы JSON (рекурсивно по контейнерам)."""
    import numpy as np

    if isinstance(value, np.ndarray):
        return [_report_json_native(item) for item in value.tolist()]
    if isinstance(value, np.generic):
        return value.item()
    if isinstance(value, dict):
        return {str(key): _report_json_native(item)
                for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [_report_json_native(item) for item in value]
    return value


def _ice_field_summary(value) -> dict:
    """Краткая сводка поля льда для report.seaIce.fields: форма/тип/счётчики."""
    import numpy as np

    arr = np.asarray(value)
    summary: dict = {
        "shape": [int(size) for size in arr.shape],
        "dtype": str(arr.dtype),
        "size": int(arr.size),
    }
    if arr.size and arr.dtype.kind in "biuf":
        summary["min"] = float(arr.min())
        summary["max"] = float(arr.max())
        summary["nonzero"] = int(np.count_nonzero(arr))
    return summary


def orbit_ice_report_blocks(climate, params) -> tuple[dict | None, dict | None]:
    """report.orbit (planet.orbit/1) и report.seaIce (planet.sea-ice/1).

    Берёт готовые `climate["orbit"]`/`climate["ice"]` (R1a/R1b/R2a/R2b) без
    пересчёта. Если их нет (старый кэш, --export-only без льда) — `None`:
    фальшивые поля не выдумываются.
    """
    source = climate if isinstance(climate, dict) else {}
    orbit = source.get("orbit")
    orbit_block = None
    if isinstance(orbit, dict) and orbit:
        native = _report_json_native(orbit)
        orbit_block = {key: native[key] for key in _ORBIT_REPORT_FIELDS
                       if key in native}
        # Будущие поля контракта сохраняются как есть, а не отбрасываются.
        for key, value in native.items():
            orbit_block.setdefault(key, value)
    ice = source.get("ice")
    sea_ice_block = None
    if isinstance(ice, dict) and ice:
        sea_ice_block = {
            "schema": SEA_ICE_REPORT_SCHEMA,
            "months": SEA_ICE_REPORT_MONTHS,
            "fields": {str(name): _ice_field_summary(value)
                       for name, value in ice.items()},
            "params": {
                name: _report_json_native(getattr(params, name))
                for name in _SEA_ICE_REPORT_PARAMS if hasattr(params, name)
            },
        }
    return orbit_block, sea_ice_block


def fill_orbit_ice_report(report: dict, climate, params) -> None:
    """Добавляет report.orbit/report.seaIce; при отсутствии источника — null+причина.

    Существующие блоки report (например, перенесённые из исходного
    report.json при --export-only) не затираются пустотой.
    """
    orbit_block, sea_ice_block = orbit_ice_report_blocks(climate, params)
    if orbit_block is not None:
        report["orbit"] = orbit_block
        report.pop("orbitUnavailableReason", None)
    elif "orbit" not in report:
        report["orbit"] = None
        report["orbitUnavailableReason"] = ORBIT_REPORT_MISSING_REASON
    if sea_ice_block is not None:
        report["seaIce"] = sea_ice_block
        report.pop("seaIceUnavailableReason", None)
    elif "seaIce" not in report:
        report["seaIce"] = None
        report["seaIceUnavailableReason"] = SEA_ICE_REPORT_MISSING_REASON

def _pipeline_stage_weights() -> dict[str, float]:
    # Coarse weights; used only for percent display.
    return {"source": 8.0, "relief": 16.0, "climate": 60.0, "artifacts": 10.0, "finalize": 6.0}


def _build_inputs_digest(*, seed: int, width: float, height: float, algorithm: str,
                         params: PlanetParams, export_fields: str, field_format: str,
                         mesh_mode: str = "grid", mesh_freq: int | None = None,
                         mesh_refine_levels: int | None = None,
                         mesh_refine_threshold: float | None = None,
                         mesh_steps: dict | None = None) -> str:
    payload = {
        "seed": int(seed), "width": float(width), "height": float(height),
        "rng": str(algorithm), "params": params.to_dict(),
        "exportFields": str(export_fields), "fieldFormat": str(field_format),
        "pipelineVersion": 1, "climateVersion": 1,
        "climateMesh": str(mesh_mode),
        "meshFreq": mesh_freq,
        "meshRefineLevels": mesh_refine_levels,
        "meshRefineThreshold": mesh_refine_threshold,
        "meshSteps": dict(mesh_steps or {}),
    }
    return compute_inputs_digest(payload)



def write_pole_caps(maps: Path, field, nx: int, ny: int,
                    params: PlanetParams, shade=None) -> dict:
    """Пишет шапки из того же field/shade, что и основная карта.

    Кап — это то же поле высот с поясами `band_color` и та же тень, что у
    `relief.geojson` / `relief-hillshade.geojson`, но без обрезки по ±85°:
    изогипсы и склоны доходят до полюса и читаются в любом ракурсе.
    """
    if shade is None:
        shade = smooth_shade(
            shade_grid(field, nx, ny,
                       (params.hillshade_azimuth_deg, params.hillshade_zenith_deg),
                       params.planet_radius_km),
            nx, ny, params.hillshade_vector_smoothing_cells)
    info = {}
    for name, north in (("north", True), ("south", False)):
        target = maps / f"pole-{name}.png"
        painted = write_cap_relief(
            target, field, shade, nx, ny,
            limit_deg=params.pole_cap_limit_deg(), step_m=params.band_step_m,
            north=north, size=params.pole_cap_texture,
        )
        info[name] = {
            "file": str(target),
            "bytes": target.stat().st_size,
            "size": [params.pole_cap_texture, params.pole_cap_texture],
            "painted": painted,
        }
        print(f"шапка {name}: {painted} пикселей")
    return info


def polar_profile(field, nx: int, ny: int, limit_deg: float,
                  rings: int = 10, sectors: int = 48) -> dict:
    """Высоты в полярных шапках по кольцам и секторам.

    Проекция не рисует широты за ±85, а шапку всё равно надо показать — и
    показать тем, что там на самом деле. Ряды сетки у полюса выровнены по
    долготе, поэтому шапка читается как набор колец: от края к полюсу берётся
    `rings` колец по `sectors` секторов.
    """
    depth = 90.0 - limit_deg

    def sample(lat: float, lon: float) -> float:
        col = int(round((lon + 180.0) / 360.0 * nx)) % nx
        row = int(round((90.0 - lat) / 180.0 * ny))
        row = max(0, min(ny, row))
        return float(field[row][col])

    profiles = {}
    for name, sign in (("north", 1.0), ("south", -1.0)):
        rings_out = []
        for ring in range(rings):
            radius = depth * (1.0 - ring / max(1, rings - 1))
            lat = sign * (90.0 - radius)
            values = [sample(lat, -180.0 + (sector + 0.5) * 360.0 / sectors)
                      for sector in range(sectors)]
            rings_out.append({"lat": round(lat, 3),
                              "heightsM": [round(value, 1) for value in values]})
        profiles[name] = rings_out
    return profiles


def generate(seed: int, out_dir: Path, params: PlanetParams,
             width: float = DEFAULT_WIDTH, height: float = DEFAULT_HEIGHT,
             algorithm: str = DEFAULT_ALGORITHM,
             export_fields: str = "annual",
             field_format: str = "json",
             export_on_ready: bool = False,
             *,
             progress_port: int = 0,
             checkpoint_every: int = 500,
             resume: bool = True,
             from_stage: str | None = None,
             rerun: str | None = None,
             progress_file: str | Path | None = None,
             checkpoint_file: str | Path | None = None,
             mesh_mode: str = "grid",
             climate_mesh: str | None = None,
             mesh_freq: int | None = None,
             mesh_refine_levels: int | None = None,
             mesh_refine_threshold: float | None = None,
             mesh_steps_moisture: int | None = None,
             mesh_steps_ebalance: int | None = None,
             mesh_steps_ocean: int | None = None,
             mesh_steps: int | None = None,
             currents_seed_step: float | None = None) -> dict:
    params.validate()
    # T14: шаг сетки затравок линий течений (None → 25°); проверяем до расчёта.
    currents_seed_step = _resolve_currents_seed_step(currents_seed_step)
    if climate_mesh is not None:
        mesh_mode = climate_mesh
    mesh_mode = str(mesh_mode).strip().lower()
    if mesh_mode not in ("grid", "polygon"):
        raise ValueError(
            f"mesh_mode={mesh_mode!r}: ожидается 'grid' или 'polygon'")
    # Сетка нужна и при возобновлении из контрольной точки (ветка артефактов пропускается).
    nx, ny = params.grid
    out_dir = Path(out_dir)
    # Каталог снимков тектоники живёт рядом с выводом генерации.
    if not getattr(params, "tectonic_dir", ""):
        params.tectonic_dir = str(out_dir / "tectonics-time")
    maps = out_dir / "maps"
    maps.mkdir(parents=True, exist_ok=True)

    rerun_set = {s.strip() for s in str(rerun or "").split(",") if s.strip()}
    from_stage_name = (from_stage or "").strip() or None
    stage_order = ["source", "relief", "climate", "artifacts", "finalize"]
    steps_override = {
        "moisture": mesh_steps_moisture if mesh_steps_moisture is not None else mesh_steps,
        "energy_balance": mesh_steps_ebalance if mesh_steps_ebalance is not None else mesh_steps,
        "ocean": mesh_steps_ocean if mesh_steps_ocean is not None else mesh_steps,
    }
    steps_digest = {k: int(v) for k, v in steps_override.items() if v is not None}
    inputs_digest = _build_inputs_digest(
        seed=seed, width=width, height=height, algorithm=algorithm,
        params=params, export_fields=export_fields, field_format=field_format,
        mesh_mode=mesh_mode, mesh_freq=mesh_freq,
        mesh_refine_levels=mesh_refine_levels,
        mesh_refine_threshold=mesh_refine_threshold,
        mesh_steps=steps_digest)
    checkpoint_path = Path(checkpoint_file) if checkpoint_file else (out_dir / "checkpoint.json")
    progress_path = Path(progress_file) if progress_file else (out_dir / "progress.json")

    ck = load_checkpoint(checkpoint_path) if resume else None
    if ck is None or ck.get("inputsDigest") != inputs_digest:
        ck = new_checkpoint(target="generator", seed=seed, epoch=f"{seed:#x}@c1",
                            rng=algorithm, inputs_digest=inputs_digest,
                            config_digest=inputs_digest,
                            pipeline_version=1, climate_version=1)
    else:
        ck["inputsDigest"] = inputs_digest
        ck.setdefault("schema", "planet.checkpoint/1")

    # Invalidate dependent stages for --from-stage / --rerun (downstream must rerun).
    invalidated: set[str] = set()
    if from_stage_name and from_stage_name in stage_order:
        idx = stage_order.index(from_stage_name)
        invalidated.update(stage_order[idx:])
    for _rs in rerun_set:
        if _rs in stage_order:
            invalidated.update(stage_order[stage_order.index(_rs):])
    if invalidated:
        stages = ck.setdefault("stages", {})
        for _sn in invalidated:
            stages.pop(_sn, None)
            clear_stage_artifact(out_dir, _sn)

    graph_viz = None
    _gv_url = os.environ.get("GRAPH_PROCESS_VIZ_URL") or os.environ.get("PLANETGEN_GRAPH_VIZ_URL")
    if _gv_url:
        try:
            from .graph_viz import GraphProcessVizSink
            _gv_id = os.environ.get("GRAPH_PROCESS_VIZ_PROCESS_ID") or os.environ.get("PLANETGEN_GRAPH_VIZ_ID") or f"planetgen-{seed:#x}"
            graph_viz = GraphProcessVizSink(_gv_url, _gv_id, name=f"planet-gen {seed:#x}")
            graph_viz.ensure_process(list(stage_order), direction="LR", meta={"seed": seed, "grid": [nx, ny]})
        except Exception:
            graph_viz = None
    reporter = ProgressReporter(
        out_dir=out_dir,
        target="generator",
        seed=seed,
        epoch=f"{seed:#x}@c1",
        progress_file=progress_path,
        port=(progress_port or None),
        stage_weights=_pipeline_stage_weights(),
    )
    if graph_viz is not None:
        _gv = graph_viz
        _orig_ss = reporter.stage_started
        _orig_st = reporter.stage_step
        _orig_sd = reporter.stage_done
        _orig_sf = reporter.stage_failed
        _orig_done = reporter.done
        _orig_fail = reporter.fail
        def _ss(name, *a, **k):
            r = _orig_ss(name, *a, **k)
            try: _gv.state(name, status="running", progress=0, message=k.get("message") or f"{name} started")
            except Exception: pass
            return r
        def _stp(name, *a, **k):
            r = _orig_st(name, *a, **k)
            step=k.get("step"); steps=k.get("steps") or 0
            pct = (100.0*float(step)/float(steps)) if steps else None
            try: _gv.state(name, status="running", progress=pct, message=k.get("message"))
            except Exception: pass
            return r
        def _sd(name, *a, **k):
            r = _orig_sd(name, *a, **k)
            try: _gv.mark_done(name, k.get("message") or "done")
            except Exception: pass
            return r
        def _sf(name, *a, **k):
            r = _orig_sf(name, *a, **k)
            try: _gv.mark_failed(name, k.get("error"))
            except Exception: pass
            return r
        def _dn(*a, **k):
            r = _orig_done(*a, **k)
            return r
        def _fl(*a, **k):
            r = _orig_fail(*a, **k)
            stg = k.get("stage")
            if stg:
                try: _gv.mark_failed(stg, k.get("error"))
                except Exception: pass
            return r
        reporter.stage_started = _ss
        reporter.stage_step = _stp
        reporter.stage_done = _sd
        reporter.stage_failed = _sf
        reporter.done = _dn
        reporter.fail = _fl
    reporter.start()
    for _sn in stage_order:
        reporter._state["stages"].setdefault(_sn, {"status": "pending"})  # noqa: SLF001
    reporter._write_locked()  # noqa: SLF001

    def _stage_start(name: str, *, message: str | None = None, steps: int | None = None):
        mark_stage_running(ck, name, inputs_digest=inputs_digest, steps=steps)
        save_checkpoint(checkpoint_path, ck)
        reporter.stage_started(name, steps=steps, message=message)

    def _stage_ok(name: str, *, seconds: float | None = None, artifacts: list[str] | None = None,
                  step: int | None = None, steps: int | None = None):
        mark_stage_done(ck, name, inputs_digest=inputs_digest, seconds=seconds,
                        artifacts=artifacts, step=step, steps=steps)
        save_checkpoint(checkpoint_path, ck)
        reporter.stage_done(name, seconds=seconds, artifacts=artifacts)

    def _stage_err(name: str, err: Exception):
        mark_stage_failed(ck, name, error=str(err), inputs_digest=inputs_digest)
        save_checkpoint(checkpoint_path, ck)
        reporter.stage_failed(name, error=str(err))
        reporter.fail(error=str(err), stage=name)

    def _should_run(name: str, artifacts: list[str] | None = None, *, force: bool = False) -> bool:
        if name in invalidated:
            return True
        if force:
            return True
        return should_run_stage(ck, name, inputs_digest=inputs_digest,
                                artifacts_base_dir=out_dir,
                                force=False, rerun=None)

    def _load_stage(name: str):
        return load_stage_artifact(out_dir, name, inputs_digest=inputs_digest)

    def _save_stage(name: str, payload: dict) -> str:
        p = save_stage_artifact(out_dir, name, payload, inputs_digest=inputs_digest)
        try:
            return str(p.relative_to(out_dir))
        except Exception:
            return str(p)

    final_artifacts = ["report.json", "cache.pkl"]
    if (resume and not invalidated
            and not _should_run("finalize", final_artifacts)):
        report_path = out_dir / "report.json"
        if report_path.exists():
            try:
                report = json.loads(report_path.read_text(encoding="utf-8"))
                for _sn in stage_order:
                    reporter._state["stages"].setdefault(_sn, {"status": "done"})  # noqa: SLF001
                reporter.done(message="resume: all stages up-to-date")
                reporter.stop()
                return report
            except Exception:
                pass

    t0_total = time.monotonic()
    try:
        # --- source ---
        extras: dict = {}
        source_art_name = None
        if not _should_run("source"):
            _src = _load_stage("source")
            if isinstance(_src, dict) and "field" in _src and "plates" in _src:
                field = _src["field"]
                plates = _src["plates"]
                extras = _src.get("extras") or {}
                source_art_name = _src.get("_artifact")
                reporter._state["stages"]["source"] = {"status": "done"}  # noqa: SLF001
                reporter._write_locked()  # noqa: SLF001
            else:
                # stale/missing artifact -> recompute
                ck.setdefault("stages", {}).pop("source", None)
        if 'field' not in locals():
            _stage_start("source", message="solve planet field/plates")
            t0 = time.monotonic()
            plates, field = solve_planet(seed, width, height, params, algorithm, extras)
            field, _map_reports = _apply_elevation_maps(field, params)
            extras.setdefault("externalMaps", []).extend(_map_reports)
            source_art_name = _save_stage("source", {"field": field, "plates": plates, "extras": extras})
            _stage_ok("source", seconds=round(time.monotonic() - t0, 3),
                      artifacts=[source_art_name] if source_art_name else [])

        # --- eager layer export (source/spin ready) ---
        _ready_written: set[str] = set()
        if export_on_ready and export_fields and export_fields != "none":
            try:
                import numpy as _np
                _nx, _ny = params.grid
                _lat = 90.0 - (_np.arange(_ny, dtype=float) + 0.5) * 180.0 / _ny
                _lon = -180.0 + (_np.arange(_nx, dtype=float) + 0.5) * 360.0 / _nx
                _field_arr = _np.asarray(field, dtype=float)
                if _field_arr.shape == (_ny + 1, _nx + 1):
                    _hm = 0.25 * (_field_arr[:-1, :-1] + _field_arr[1:, :-1] + _field_arr[:-1, 1:] + _field_arr[1:, 1:])
                elif _field_arr.shape == (_ny, _nx):
                    _hm = _field_arr
                else:
                    _hm = _np.resize(_field_arr, (_ny, _nx))
                _stub = {"nx": _nx, "ny": _ny, "height_m": _hm, "is_water": (_hm <= 0.0), "lat": _lat, "lon": _lon}
                _ctx_early = field_export.FieldContext(_stub, params, field, seed, rng_algorithm=algorithm)
                _new = field_export.export_ready_fields(_ctx_early, export_fields, maps_dir=maps, fmt=field_format, already_written=_ready_written)
                if _new and reporter is not None:
                    reporter.stage_step("source", message=f"exported {len(_new)} layer(s) on-ready")
            except Exception:
                pass

        # --- relief ---
        relief_art_name = None
        _relief_loaded = False
        if not _should_run("relief"):
            _rel = _load_stage("relief")
            if isinstance(_rel, dict) and "report" in _rel and "coast" in _rel:
                # restore relief outputs
                coast = _rel["coast"]
                lakes = _rel["lakes"]
                rivers = _rel["rivers"]
                rivers_geo = _rel["rivers_geo"]
                mask = _rel["mask"]
                report = _rel["report"]
                textures = _rel["textures"]
                relief_art_name = _rel.get("_artifact")
                _relief_loaded = True
                reporter._state["stages"]["relief"] = {"status": "done"}  # noqa: SLF001
                reporter._write_locked()  # noqa: SLF001
            else:
                ck.setdefault("stages", {}).pop("relief", None)
        if not _relief_loaded:
            _stage_start("relief", message="maps/relief/water/geojson/hillshade")

            # Контуры плит уже посчитаны на сфере в `build_plates` (трассировка карты
            # меток), поэтому здесь их пересчитывать не нужно: иначе документ и рельеф
            # разойдутся по разным картам.

            # Векторные карты считаются по полю с зажатой широтой: дефолт 90° —
            # полная сфера [А] (FULLSPHERE-01), зажим no-op; --set
            # vectorLatClampDeg=85 возвращает старое поведение для потребителей,
            # не рисующих полюса. Обрезку делает только этот зажим: чем ниже,
            # тем больше строк поля копируется с кромки.
            vector_field = vector.clamp_latitudes(field, *params.grid,
                                                  clamp_deg=params.vector_lat_clamp_deg)
            # Берег нужен и в отчёт (метрика угловатости), и в превью.
            coast = vector.coastlines(vector_field, *params.grid, width, height,
                                      tolerance_deg=params.coast_simplify_deg)

            svg = build_tectonics_svg(seed, plates, width, height, algorithm)
            target = maps / "tectonics.svg"
            target.write_text(svg, encoding="utf-8", newline="\n")

            # Пояса высот считаются один раз: и в SVG, и в GeoJSON идёт один и тот же
            # набор полигонов, поэтому карты не могут разойтись.
            relief_bands = None
            if params.band_geometry != "rectangles":
                relief_bands = isobands.build_bands(
                    vector_field, *params.grid,
                    band_levels(params.band_range_low_m, params.band_range_high_m,
                                params.band_step_m),
                    width, height,
                    tolerance_deg=params.band_tolerance_deg,
                    step=params.band_grid_step,
                    lat_limit_deg=params.vector_lat_clamp_deg,
                )
            relief_svg, relief_info = build_relief_svg(
                seed, plates, field, width, height, algorithm, params, bands=relief_bands
            )
            # Высота ровно в полюсах и профиль шапки: строка поля в полюсе — точка,
            # край диска шапки на странице — pole_cap_limit_deg().
            relief_info["poleHeightsM"] = [round(field[0][0], 1), round(field[-1][0], 1)]
            relief_info["polarProfiles"] = polar_profile(
                field, *params.grid, limit_deg=params.pole_cap_limit_deg())
            pole_caps = write_pole_caps(maps, field, *params.grid, params=params)
            # Блок отчёта `poleRelief` собирается позже, после `report = {...}`:
            # векторы шапок требуют сглаженного поля тени, которое считается ниже.
            pole_relief_raster = {
                "source": "field+shade",
                "limitLatDeg": params.pole_cap_limit_deg(),
                "bandStepM": params.band_step_m,
                "palette": "svgout.band_color(level*step)",
                "shadeAlpha": 0.45,
                "north": pole_caps["north"],
                "south": pole_caps["south"],
            }
            relief_target = maps / "relief.svg"
            relief_target.write_text(relief_svg, encoding="utf-8", newline="\n")

            water_svg, water_info, lakes, rivers = build_water_svg(
                seed, plates, field, width, height, algorithm, params
            )
            water_target = maps / "water.svg"
            water_target.write_text(water_svg, encoding="utf-8", newline="\n")

            geojson_info = write_geojson_maps(
                maps, plates, relief_bands, coast, lakes, rivers, params, width, height
            )

            nx, ny = params.grid
            mask = [[0] * nx for _ in range(ny)]
            for lake in lakes:
                for ci, cj in lake["cells"]:
                    mask[cj][ci] = 1
            # Реки в растр не запекаются: одна клетка маски — это 0.5°, и линия
            # выглядит блочными штрихами. Они рисуются вектором на глобусе.
            relief_png = write_png(maps / "relief.png", *params.relief_texture, field, nx, ny, mask)
            hillshade_path = maps / "relief-hillshade.png"
            hillshade_info = {
                "file": str(hillshade_path),
                "bytes": write_hillshade_png(
                    hillshade_path, field, nx, ny, *params.relief_texture,
                    light=(params.hillshade_azimuth_deg, params.hillshade_zenith_deg),
                    planet_radius_km=params.planet_radius_km),
                "size": list(params.relief_texture),
                "light": [params.hillshade_azimuth_deg, params.hillshade_zenith_deg],
            }
            # Поле тени считается один раз: им пользуются и векторный слой, и шапки.
            shade = smooth_shade(
                shade_grid(field, nx, ny,
                           (params.hillshade_azimuth_deg, params.hillshade_zenith_deg),
                           params.planet_radius_km),
                nx, ny, params.hillshade_vector_smoothing_cells)
            hillshade_vector_info = write_hillshade_vector(
                maps / "relief-hillshade.geojson", field, nx, ny,
                levels=params.hillshade_levels,
                light=(params.hillshade_azimuth_deg, params.hillshade_zenith_deg),
                planet_radius_km=params.planet_radius_km,
                lat_limit_deg=params.vector_lat_clamp_deg,
                grid_step=params.hillshade_vector_grid_step,
                smoothing_cells=params.hillshade_vector_smoothing_cells,
                tolerance_deg=params.band_tolerance_deg,
                shade=shade,
            )
            pole_hillshade_info = write_pole_hillshades(
                maps, shade, nx, ny,
                limit_deg=params.pole_cap_limit_deg(),
                size=params.pole_cap_texture,
                light=(params.hillshade_azimuth_deg, params.hillshade_zenith_deg),
            )
            pole_coast_info = write_pole_coasts(
                maps, coast_lines_from_geojson(maps / "coast.geojson"),
                limit_deg=params.pole_cap_limit_deg(),
                size=params.pole_cap_texture,
            )
            # Векторные шапки из тех же field/shade, что глобальные слои: пояса 250 м
            # с band_color, тени по shade_levels, берег (юг — окно 82..90° по данным).
            cap_levels = band_levels(params.band_range_low_m, params.band_range_high_m,
                                     params.band_step_m)
            pole_relief_raster["vectors"] = write_cap_vectors(
                maps, field, shade, nx, ny, cap_levels,
                band_tolerance_deg=params.band_tolerance_deg,
                coast_tolerance_deg=params.coast_simplify_deg,
                hillshade_levels_count=params.hillshade_levels,
            )

            total_area = width * height
            covered = sum(plate.area() for plate in plates)
            check = coverage(plates, width, height)
            areas = [plate.area() for plate in plates]
            spread_ratio = (max(areas) / min(areas)) if areas and min(areas) > 0 else None
            points = [max((len(piece) for piece in (plate.outline or plate.cells)), default=0)
                      for plate in plates]
            traced = sum(1 for plate in plates if plate.outline)
            report = {
                "seed": f"{seed:#x}",
                "rng": algorithm,
                "params": params.to_dict(),
                "plates": [
                    {
                        "plateId": plate.plate_id,
                        "crust": plate.crust,
                        "poleLat": round(plate.pole_lat, 3),
                        "poleLon": round(plate.pole_lon, 3),
                        "omegaDegMy": round(plate.omega_deg_my, 3),
                        "areaFraction": round(plate.area() / total_area, 4),
                        "points": plate.target_points,
                    }
                    for plate in plates
                ],
                "plateCount": len(plates),
                "plateAreaSpread": {
                    "requested": [params.plate_area_spread_min, params.plate_area_spread_max],
                    "achievedRatio": round(spread_ratio, 3) if spread_ratio is not None else None,
                },
                "platePoints": {
                    "requested": [params.plate_points_min, params.plate_points_max],
                    "min": min(points) if points else 0,
                    "max": max(points) if points else 0,
                },
                "areaFraction": round(covered / total_area, 6),
                "landFraction": round(land_fraction_of(field), 4),
                "plateGeometry": ("traced" if traced >= max(1, int(0.9 * len(plates))) else
                                  "raster" if sum(len(p.cells) for p in plates) > len(plates) * 4
                                  else "analytic"),
                "tracedPlates": traced,
                "coast": vector.coast_statistics(coast),
                "plugins": extras.get("pluginsApplied", []),
                "pluginSummaries": extras.get("pluginSummaries", []),
                "landFreeboardM": round(extras.get("landFreeboardM", 0.0), 1),
                "coverage": check,
                "file": str(target),
                "bytes": len(svg.encode("utf-8")),
                "relief": {**relief_info, "file": str(relief_target),
                           "bytes": len(relief_svg.encode("utf-8"))},
                "water": {**water_info, "file": str(water_target),
                          "bytes": len(water_svg.encode("utf-8"))},
                "hillshade": hillshade_info,
                "hillshadeVector": hillshade_vector_info,
                "poleHillshade": pole_hillshade_info,
                "poleCoast": pole_coast_info,
                "poleRelief": pole_relief_raster,
                "platePoles": {
                    "file": str(maps / "plate-poles.geojson"),
                    "bytes": geojson_info["platePoles"],
                    "features": len(plates),
                },
            }
            if isinstance(extras.get("tectonics"), dict):
                report["tectonics"] = extras["tectonics"]
            textures = {
                "relief": relief_png,
                "tectonics": plate_png(
                    *params.plate_texture,
                    [plate.seed_point for plate in plates],
                    [plate.crust for plate in plates],
                    width, height,
                    labels=extras.get("labels"),
                ),
            }
            with open(maps / "tectonics.png", "wb") as handle:
                handle.write(textures["tectonics"])
            # Берег в вектор: на глобусе он рисуется геометрией и не мылится при
            # приближении, в отличие от текстуры.
            rivers_geo = vector.river_lines(rivers, nx, ny, width, height,
                                            tolerance_deg=params.river_simplify_deg)
            spin_data = write_spin_json(maps / "spin.json", params)
            # Поле скоростей — жёсткое вращение (v = ω × r): сетка-канон + стрелки.
            report["velocityField"] = write_velocity_artifacts(
                maps, spin_data, params.planet_radius_km,
                palette_from_params(params))
            # Климат §7: полный конвейер (CLIMATE-07) вместо MVP. Порядок стадий —
            # таблица §7.10; канонические артефакты деривируются из новых полей.
            relief_art_name = _save_stage("relief", {
                "coast": coast, "lakes": lakes, "rivers": rivers,
                "rivers_geo": rivers_geo, "mask": mask, "report": report,
                "textures": textures,
            })
            _stage_ok("relief", seconds=None, artifacts=[
                "maps/tectonics.svg", "maps/relief.svg", "maps/water.svg",
                "maps/relief.geojson", "maps/coast.geojson", "maps/water.geojson",
            ] + ([relief_art_name] if relief_art_name else []))

        # Блок 7: базовая генерация (CLIMATE-07) поверх MVP.
        climate_art_name = None
        _climate_loaded = False
        if not _should_run("climate"):
            _cl = _load_stage("climate")
            if isinstance(_cl, dict) and "climate" in _cl:
                climate = _cl["climate"]
                climate_art_name = _cl.get("_artifact")
                _climate_loaded = True
                reporter._state["stages"]["climate"] = {"status": "done"}  # noqa: SLF001
                reporter._write_locked()  # noqa: SLF001
            else:
                ck.setdefault("stages", {}).pop("climate", None)
        if not _climate_loaded:
            _stage_start("climate", message="climate pipeline")
            t_climate = time.monotonic()
            _on_layer_ready = None
            if export_on_ready and export_fields and export_fields != "none":
                def _on_layer_ready(stage_name, partial_climate):
                    try:
                        _ctxp = field_export.FieldContext(partial_climate, params, field, seed, rng_algorithm=algorithm)
                        field_export.export_ready_fields(_ctxp, export_fields, maps_dir=maps, fmt=field_format, already_written=_ready_written)
                    except Exception:
                        pass
            climate = run_pipeline(params, field, seed, rng_algorithm=algorithm,
                                   lakes=lakes,
                                   reporter=reporter,
                                   checkpoint=ck,
                                   checkpoint_path=checkpoint_path,
                                   inputs_digest=inputs_digest,
                                   checkpoint_every=checkpoint_every,
                                   on_layer_ready=_on_layer_ready,
                                   mesh_mode=mesh_mode,
                                   mesh_freq=mesh_freq,
                                   mesh_refine_levels=mesh_refine_levels,
                                   mesh_refine_threshold=mesh_refine_threshold,
                                   steps_moisture=steps_override["moisture"],
                                   steps_energy_balance=steps_override["energy_balance"],
                                   steps_ocean=steps_override["ocean"])
            climate_art_name = _save_stage("climate", {"climate": climate})
            _stage_ok("climate", seconds=round(time.monotonic() - t_climate, 3),
                      artifacts=[climate_art_name] if climate_art_name else [])
        # T12: polygon-режим — нативные выходы. `climate_layers` (mesh-вид) даёт
        # регионы/поля для карт/таблицы точек; `climate_outputs` (сетка
        # источника nx×ny, явная проекция nearest-center) — для канона 72×37,
        # state/planet.field/1 и кэша. Растровый grid-режим не меняется.
        climate_outputs = climate
        climate_layers = climate
        if (isinstance(climate, dict)
                and climate.get("mesh_mode") == "polygon"):
            _map = mesh_map_report(climate, params)
            climate_outputs = _map["report_view"]
            climate_layers = _map["mesh_view"]
        _stage_start("artifacts", message="write climate artifacts/export/report")
        t_art = time.monotonic()
        wind_block, temp_block, climate_layers_list = write_pipeline_artifacts(
            maps, params, climate_outputs, palette_from_params(params))
        # Полигональные карты климата (Кёппен, биомы, осадки): polygon-режим —
        # регионы Mesh (нативные полигоны, без изополос); grid — изополосы.
        climate_polygons, climate_polygon_layers = write_climate_polygon_layers(
            maps, params, climate_layers)
        climate_layers_list = climate_layers_list + climate_polygon_layers
        # T13: векторная карта течений — линии токов из годовых ocean.u/v и
        # ocean.current_kind (grid — native срезы, polygon — report_view
        # nearest-center nx×ny). Пишется и при --export-fields none.
        currents_block, currents_layer = write_currents_lines(
            maps, params, climate_outputs,
            seed_step_deg=currents_seed_step)
        if currents_layer is not None:
            climate_layers_list = climate_layers_list + [currents_layer]
        report["currentsLines"] = currents_block
        report["climatePolygons"] = climate_polygons
        report["windField"] = wind_block
        report["temperatureField"] = temp_block
        report["climate"] = climate_months_block()
        report["climatePipeline"] = climate["diagnostics"]
        # R3: planet.orbit/1 и planet.sea-ice/1 в report.json из готовых
        # climate["orbit"]/climate["ice"] (без пересчёта; старые кэши — null+причина).
        fill_orbit_ice_report(report, climate_outputs, params)
        if climate.get("mesh_mode") == "polygon":
            _md = climate["diagnostics"].get("mesh", {})
            report["climateMesh"] = {
                "mode": "polygon",
                "schema": _md.get("schema"),
                "nCells": _md.get("nCells"),
                "nEdges": _md.get("nEdges"),
                "freq": _md.get("freq"),
                "refineLevels": _md.get("refineLevels"),
                "climatePoints": "grid",  # обязательный контрактный артефакт (F01/R-1)
                "pointsLookup": "nearest-center",
                "optionalMeshPoints": "maps/climate/climate-points-mesh.json",
                "artifactCompatProjection": "nearest-center",
                "sourceGrid": [int(params.grid[0]), int(params.grid[1])],
            }
        report["overlays"] = write_overlays(maps, report.get("seed", "?"),
                                            report.get("rng", "?"),
                                            extra=climate_layers_list)
        report["overlays"]["currentsLines"] = currents_block.get("overlay")
        # GEN-0 / C0: стартовое состояние мира (t=0) + бюджетный отчёт.
        # Строим state ДО экспорта срезов: geo/water-поля planet.field/1 читают
        # реальные значения из t0_state через FieldContext.state (W2-GEN).
        from . import state_export as _state_export
        from . import phenomenon_plugins as _phenom
        budget_report = _state_export.build_budget_report(climate=climate_outputs, t=0, dt_seconds=86400)
        report["budgets"] = budget_report
        epoch = f"{seed:#x}@c1"
        t0_state = _state_export.build_t0_state(
            seed=seed, epoch=epoch, params=params, field=field,
            climate=climate_outputs, report=report, mask=mask,
            plates=plates, lakes=lakes, rivers=rivers,
            labels=extras.get("labels") if isinstance(extras, dict) else None,
        )
        _state_map_reports = _apply_state_maps(t0_state, params)
        report["externalMaps"] = list(extras.get("externalMaps") or []) + _state_map_reports
        report["litoforms"] = _apply_litoforms(t0_state, params, out_dir / "maps" / "litoform-masks")
        # Явления/процессы начальных условий через плагинную регистрацию (GEN-0).
        phenom_registry = _phenom.PhenomenonRegistry()
        phenom_dir = Path(__file__).resolve().parents[1] / "phenomenon_plugins"
        try:
            phenom_loaded = _phenom.load_python_dir(phenom_registry, phenom_dir)
        except Exception:
            phenom_loaded = []
        phenom_results = _phenom.run_generation_plugins(
            t0_state,
            plugins=phenom_registry.list(phase=_phenom.PHASE_GENERATION),
            climate=climate_outputs,
            params=params,
            strict=False,
        )
        t0_state.setdefault("provenance", {})["phenomenonPlugins"] = [p.summary() for p in phenom_loaded]
        t0_state.setdefault("provenance", {})["phenomenonResults"] = phenom_results
        report["phenomenonPlugins"] = [r for r in phenom_results if r.get("status") in {"applied", "error"}]
        state_path = out_dir / "state.t000000.json"
        _state_export.write_t0_state(state_path, t0_state)
        (out_dir / "state.latest.json").write_text(state_path.read_text(encoding="utf-8"), encoding="utf-8", newline="\n")
        (out_dir / "budget-report.json").write_text(json.dumps(budget_report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
        report["state"] = {"schema": t0_state.get("schema"), "file": "state.t000000.json", "t": 0}
        report["budgetReportFile"] = "budget-report.json"

        # Экспорт климатических/гео полей (planet.field/1): после t=0 state, до cache.pkl.
        # `none` — без экспорта, но блок `fields` в отчёте фиксирует выбранный набор.
        fields_block: list[dict] = []
        skipped_fields: list[dict] = []
        if export_fields and export_fields != "none":
            # [А] Q9: state передаётся в контекст — срезы geo.*/water.* несут
            # реальные значения плит/границ/гидрологии из построенного t0_state.
            ctx = field_export.FieldContext(
                climate_outputs, params, field, seed, rng_algorithm=algorithm,
                state=t0_state)
            written: list[dict] = []
            if export_on_ready and '_ready_written' in locals() and _ready_written:
                # remaining layers ready after climate; export them now (geo — уже с state)
                written.extend(field_export.export_ready_fields(ctx, export_fields, maps_dir=maps, fmt=field_format, already_written=_ready_written, skipped=skipped_fields))
                # include already-exported early layers in report (deterministic order)
                for field_id in field_export.select_field_ids(export_fields):
                    filename = field_export.field_filename(field_id, ctx.epoch, field_format)
                    fpath = maps / field_export.FIELD_DIRECTORY / filename
                    if fpath.exists() and not any(w.get('fieldId') == field_id for w in written):
                        from .overlays import _sha256_file as _sha
                        written.append({"fieldId": field_id, "file": f"maps/{field_export.FIELD_DIRECTORY}/{filename}",
                                        "bytes": fpath.stat().st_size, "sha256": _sha(fpath)})
                _order = {fid: i for i, fid in enumerate(field_export.select_field_ids(export_fields))}
                written.sort(key=lambda e: _order.get(e.get('fieldId'), 10**9))
            else:
                # T12: поля реестра, честно недоступные на источнике (mesh:
                # currents.zetaTau_annual), не пишутся нулями — в fieldsSkipped.
                skipped_fields.extend(
                    field_export.unavailable_fields(ctx, export_fields))
                for field_id, doc in field_export.export_field_documents(ctx, export_fields):
                    filename = field_export.field_filename(field_id, ctx.epoch, field_format)
                    entry = field_export.write_field_document(
                        maps / field_export.FIELD_DIRECTORY / filename, doc, field_format)
                    written.append(entry)
            fields_block = field_export.build_fields_block(written)
        report["fields"] = fields_block
        if skipped_fields:
            # R-1/F01: поля реестра, честно недоступные на источнике mesh
            # (psi/zetaTau не вычисляются и не подменяются phi; phi — нативный
            # потенциал Гельмгольца, solver=helmholtz-phi) не пишутся нулями;
            # фиксируются в отчёте/манифесте (null+provenance по решению КВУ d).
            _skipped = sorted({str(fid) for fid in skipped_fields})
            report["fieldsSkipped"] = _skipped
            reasons: dict[str, str] = {}
            if "wind.psi_annual" in _skipped:
                reasons["wind.psi_annual"] = (
                    "mesh (R-1): psi не подменяется phi; нативный потенциал — wind.phi (helmholtz-phi), psi_annual отсутствует (null+provenance)")
            if "currents.psi_annual" in _skipped:
                reasons["currents.psi_annual"] = (
                    "mesh (R-1): psi не подменяется phi; нативный потенциал — ocean.phi (helmholtz-phi), psi_annual отсутствует (null+provenance)")
            if "currents.zetaTau_annual" in _skipped:
                reasons["currents.zetaTau_annual"] = (
                    "mesh (R-1): zeta_tau не вычисляется (потенциал Гельмгольца phi), zetaTau_annual отсутствует (null+provenance)")
            report["fieldsSkippedReasons"] = reasons

        # Полный манифест данных запуска: параметры + диагностика + перечень всех экспортированных слоёв.
        run_manifest = {
            "schema": "planet.run/1",
            "seed": f"{seed:#x}",
            "rng": algorithm,
            "epoch": epoch,
            "params": params.to_dict(),
            "inputsDigest": inputs_digest,
            "export": {
                "fields": str(export_fields),
                "format": str(field_format),
                "onReady": bool(export_on_ready),
            },
            "climatePipeline": report.get("climatePipeline"),
            "fields": fields_block,
            "state": report.get("state"),
            "budgets": {"schema": budget_report.get("schema"), "status": budget_report.get("status")},
        }
        if climate.get("mesh_mode") == "polygon":
            run_manifest["climateOutputs"] = report.get("climateMesh")
        (out_dir / "run-manifest.json").write_text(
            json.dumps(run_manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n"
        )
        (out_dir / "report.json").write_text(
            json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n"
        )

        # Кэш прогона: по нему превью можно перерисовать без пересчёта мира.
        import pickle

        with open(out_dir / "cache.pkl", "wb") as handle:
            pickle.dump({
                "report": report,
                "field": field,
                "grid": (nx, ny),
                "mask": mask,
                "contGrid": extras.get("contGrid"),
                "seeds": [plate.seed_point for plate in plates],
                "crusts": [plate.crust for plate in plates],
                "width": width,
                "height": height,
                "coast": coast,
                "river_lines": rivers_geo,
                "labels": extras.get("labels"),
                "textures": {
                    "relief": list(params.relief_texture),
                    "plates": list(params.plate_texture),
                },
                "params": params.to_dict(),
                # Поля конвейера климата (CLIMATE-07): по ним архивное превью
                # строит WeatherModel без пересчёта мира (сетка 1°, float32).
                "climate": cache_pipeline_fields(climate, seed, algorithm),
                # Полный результат конвейера для --export-only/--from-cache (MVP).
                # T12: в polygon-режиме это скомпилированные срезы сетки
                # источника (mesh_map_report -> report_view, nearest-center):
                # совместимы с field_export/state_export и cache_store;
                # сырой mesh-выход — в `climate_mesh` (полные поля по ячейкам).
                "climate_full": climate_outputs,
                **({"climate_mesh": climate}
                   if isinstance(climate_outputs, dict)
                   and climate_outputs is not climate else {}),
            }, handle, protocol=4)
        _stage_ok("artifacts", seconds=round(time.monotonic() - t_art, 3), artifacts=[
            "maps/climate/temperature-annual.json",
            "maps/wind-field.json",
            "maps/overlays.json",
        ])
        _stage_start("finalize", message="finalize")
        _stage_ok("finalize", seconds=round(time.monotonic() - t0_total, 3),
                  artifacts=["report.json", "cache.pkl"])
        reporter.done(message="done")
        return report
    except Exception as err:
        try:
            cur = reporter.snapshot().get("stage")
            if isinstance(cur, str) and cur:
                _stage_err(cur, err)
            else:
                reporter.fail(error=str(err))
        except Exception:
            pass
        raise
    finally:
        try:
            reporter.stop()
        except Exception:
            pass


def dump_params(params: PlanetParams) -> int:
    """Печатает все параметры с текущими значениями: полный список того, что можно менять."""
    import dataclasses

    for item in dataclasses.fields(params):
        print(f"{item.name} = {getattr(params, item.name)!r}")
    return 0


def _apply_set_args(parser: argparse.ArgumentParser, params: PlanetParams,
                     items: list[str]) -> None:
    """Применяет `--set ИМЯ=ЗНАЧЕНИЕ` к `params` (повторять можно).

    Неверный формат (`--set без '='`) и неизвестный/битый параметр дают
    `parser.error` (как и раньше); `plugin.*` идут в `plugin_overrides`.
    """
    for item in items:
        name, separator, raw = item.partition("=")
        if not separator:
            parser.error(f"--set: ожидается ИМЯ=ЗНАЧЕНИЕ, получено {item!r}")
        if name.strip().startswith("plugin."):
            # Параметры плагинов идут отдельным списком: их имена не поля
            # PlanetParams, но они должны попасть в плагин.
            params.plugin_overrides.append(item)
            continue
        try:
            params.set_field(name.strip(), raw)
        except ValueError as error:
            parser.error(str(error))


def export_only(out_dir: Path, *, source_dir: Path, export_fields: str,
                 field_format: str, export_on_ready: bool = False,
                 currents_seed_step: float | None = None) -> int:
    """Экспорт полей из готового cache.pkl без пересчёта конвейера (MVP)."""
    from .cache_store import CacheLoadError, load_export_source

    # T14: шаг сетки затравок линий течений (None → 25°) проверяем сразу;
    # невалидный аргумент даёт ValueError до чтения кэша.
    currents_seed_step = _resolve_currents_seed_step(currents_seed_step)
    out_dir = Path(out_dir)
    source_dir = Path(source_dir)
    try:
        src = load_export_source(source_dir)
    except CacheLoadError as err:
        print(f"ошибка export-only: {err}")
        return 2

    # T13: при --export-fields none карты (линии течений + манифест слоёв)
    # всё равно пишутся; поля planet.field/1 не экспортируются.
    if not export_fields:
        export_fields = "none"

    maps = out_dir / "maps"
    maps.mkdir(parents=True, exist_ok=True)

    climate = src["climate"]
    field = src["field"]
    params = src["params"]
    field, _map_reports = _apply_elevation_maps(field, params)
    seed = src["seed"]
    rng_algorithm = src["rng_algorithm"]
    if (isinstance(climate, dict) and climate.get("mesh_mode") == "polygon"
            and not climate.get("mesh_map")):
        # T12: экспорт из mesh-кэша — нативный компилятор выходов.
        # Новый кэш хранит скомпилированный report_view в `climate_full`
        # (mesh_map=True) и сырой mesh-выход в `climate_mesh`; старый кэш
        # (climate_full == сырой mesh) компилируется на месте.
        climate = mesh_map_report(climate, params)["report_view"]

    # Минимальный report: фиксируем источник и экспорт. Полный climate report
    # не пересчитывается (export-only). создаём до build_t0_state.
    report = {
        "seed": f"{seed:#x}",
        "rng": rng_algorithm,
        "params": params.to_dict(),
        "exportOnly": True,
        "sourceCacheDir": str(source_dir),
        "fields": [],
    }
    # Если есть исходный report — переносим полезные метаданные без пересчёта.
    src_report = src.get("report")
    if isinstance(src_report, dict):
        for key in ("climate", "climatePipeline", "grid", "width", "height",
                    "landFraction", "coverage", "relief", "water",
                    "orbit", "seaIce"):
            if key in src_report and key not in report:
                report[key] = src_report[key]
    # R3: блоки отчёта из загруженного climate (если он их несёт); иначе
    # сохраняется перенесённый блок или пишется null+причина, но не падение.
    fill_orbit_ice_report(report, climate, params)

    # GEN-0 / C0: state t=0 + budget report можно собрать из cache без пересчёта.
    # Строим state ДО экспорта срезов и передаём его в FieldContext (W2-GEN).
    from . import state_export as _state_export
    from . import phenomenon_plugins as _phenom
    budget_report = _state_export.build_budget_report(climate=climate, t=0, dt_seconds=86400)
    report["budgets"] = budget_report
    epoch = f"{seed:#x}@c1"
    cache = src.get("cache") if isinstance(src.get("cache"), dict) else {}
    t0_state = _state_export.build_t0_state(
        seed=seed, epoch=epoch, params=params, field=field, climate=climate,
        report=report, mask=cache.get("mask"), labels=cache.get("labels"))
    _state_map_reports = _apply_state_maps(t0_state, params)
    report["externalMaps"] = list(_map_reports or []) + _state_map_reports
    report["litoforms"] = _apply_litoforms(t0_state, params, out_dir / "maps" / "litoform-masks")
    phenom_registry = _phenom.PhenomenonRegistry()
    phenom_dir = Path(__file__).resolve().parents[1] / "phenomenon_plugins"
    try:
        phenom_loaded = _phenom.load_python_dir(phenom_registry, phenom_dir)
    except Exception:
        phenom_loaded = []
    phenom_results = _phenom.run_generation_plugins(
        t0_state,
        plugins=phenom_registry.list(phase=_phenom.PHASE_GENERATION),
        climate=climate,
        params=params,
        strict=False,
    )
    t0_state.setdefault("provenance", {})["phenomenonPlugins"] = [p.summary() for p in phenom_loaded]
    t0_state.setdefault("provenance", {})["phenomenonResults"] = phenom_results
    report["phenomenonPlugins"] = [r for r in phenom_results if r.get("status") in {"applied", "error"}]
    state_path = out_dir / "state.t000000.json"
    _state_export.write_t0_state(state_path, t0_state)
    (out_dir / "state.latest.json").write_text(state_path.read_text(encoding="utf-8"), encoding="utf-8", newline="\n")
    report["state"] = {"schema": t0_state.get("schema"), "file": "state.t000000.json", "t": 0}
    report["budgetReportFile"] = "budget-report.json"

    # Экспорт полей после построения state: geo.*/water.* получают реальные
    # значения из t0_state через FieldContext.state.
    ctx = field_export.FieldContext(climate, params, field, seed,
                                    rng_algorithm=rng_algorithm, state=t0_state)
    written: list[dict] = []
    if export_fields and export_fields != "none":
        for field_id, doc in field_export.export_field_documents(ctx, export_fields):
            filename = field_export.field_filename(field_id, ctx.epoch, field_format)
            entry = field_export.write_field_document(
                maps / field_export.FIELD_DIRECTORY / filename, doc, field_format)
            written.append(entry)
    fields_block = field_export.build_fields_block(written)
    report["fields"] = fields_block

    # T13: векторная карта течений и запись слоя currents.lines в манифесте
    # (экспорт из кэша даёт те же байты, что generate; --export-fields none
    # не отменяет карту).
    ocean = (climate or {}).get("ocean") or {}
    if ("current_kind" not in ocean and "u" in ocean and "v" in ocean
            and "t_anomaly" in ocean):
        # Старые кэши могут не содержать current_kind (export-only трейсбекал
        # ValueError). Восстанавливаем по тому же правилу, что в ocean.py.
        import numpy as _np
        ocean = dict(ocean)
        _is_water = climate.get("is_water")
        if _is_water is None:
            _is_water = _np.ones(_np.asarray(ocean["u"]).shape, dtype=bool)
        else:
            _is_water = _np.asarray(_is_water, dtype=bool)
        from .climate.ocean import classify_current_kind as _classify_kind
        _speed = _np.hypot(_np.asarray(ocean["u"], dtype=float),
                           _np.asarray(ocean["v"], dtype=float))
        ocean["current_kind"] = _classify_kind(
            _speed, _np.asarray(ocean["t_anomaly"], dtype=float), _is_water)
        climate = dict(climate)
        climate["ocean"] = ocean
        report["currentsLinesRecovered"] = "current_kind"
    currents_block, currents_layer = write_currents_lines(
        maps, params, climate, seed_step_deg=currents_seed_step)
    report["currentsLines"] = currents_block
    report["overlays"] = write_currents_overlay(
        maps, currents_layer, seed=f"{seed:#x}", rng=rng_algorithm)

    # Полный манифест данных запуска (все данные запуска + перечень экспортированных слоёв).
    run_manifest = {
        "schema": "planet.run/1",
        "seed": f"{seed:#x}",
        "rng": rng_algorithm,
        "params": params.to_dict(),
        "export": {
            "fields": str(export_fields),
            "format": str(field_format),
            "onReady": bool(export_on_ready),
            "sourceCacheDir": str(source_dir),
        },
        "climatePipeline": report.get("climatePipeline"),
        "fields": fields_block,
        "state": report.get("state"),
        "budgets": {"schema": budget_report.get("schema"), "status": budget_report.get("status"), "file": report.get("budgetReportFile")},
    }
    (out_dir / "run-manifest.json").write_text(
        json.dumps(run_manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8", newline="\n")
    (out_dir / "report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8", newline="\n")
    (out_dir / "budget-report.json").write_text(
        json.dumps(budget_report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")

    print(f"export-only: источник {source_dir}")
    print(f"сид {report['seed']} ({report['rng']}), полей {len(fields_block)}")
    for entry in written:
        print(f"  - {entry['fieldId']}: {entry['file']} ({entry['bytes']} байт)")
    print(f"записано: {out_dir / 'report.json'}")
    print(f"манифест запуска: {out_dir / 'run-manifest.json'}")
    return 0


def _map_overrides(params):
    """Разобрать params.map_specs в список MapOverride (пустой список, если не задано)."""
    from .external_maps import parse_map_spec
    return [parse_map_spec(spec) for spec in getattr(params, "map_specs", []) or []]


def _apply_elevation_maps(field, params):
    """Ранний вход: карты высот применяются до климата и гидрологии."""
    overrides = _map_overrides(params)
    if not overrides:
        return field, []
    from .external_maps import apply_elevation
    return apply_elevation(field, overrides)


def _apply_litoforms(state, params, masks_dir=None):
    """Литосферные особенности (litoform) как карты: маски, записи и врезка в state по каталогу."""
    specs = getattr(params, "litoform_specs", []) or []
    if not specs:
        return []
    from .litoform_maps import apply_litoforms, parse_litoform_spec
    summaries = []
    for spec in specs:
        ov = parse_litoform_spec(spec)
        summaries.append(apply_litoforms(state, ov.path, mode=ov.mode,
                                       max_delta=ov.max_delta, masks_dir=masks_dir))
    return summaries


def _apply_state_maps(state, params):
    """Поздний вход: карты слоёв состояния с фиксацией в provenance.externalRefs.

    Карты высот сюда не попадают: они уже применены на раннем этапе
    (`_apply_elevation_maps`), и вторая запись была бы ложным «skipped».
    """
    from .external_maps import MAP_TARGETS, apply_state_overrides
    overrides = [ov for ov in _map_overrides(params)
                 if (MAP_TARGETS.get(ov.kind) or {}).get("role") != "elevation"]
    if not overrides:
        return []
    return apply_state_overrides(state, overrides)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Генератор карт планеты (идемпотентен по сиду)")
    parser.add_argument("--seed", help="сид: 0x5eed, feed или десятичное")
    parser.add_argument("--out", help="каталог планеты")
    parser.add_argument("--set", action="append", default=[], metavar="ИМЯ=ЗНАЧЕНИЕ",
                        help="переопределить любой параметр генерации (можно повторять)")
    parser.add_argument("--dump-params", action="store_true",
                        help="напечатать все параметры с умолчаниями и выйти")
    parser.add_argument("--preview-only", action="store_true",
                        help="перерисовать только превью из кэша прогона")
    parser.add_argument("--rng", default=DEFAULT_ALGORITHM, choices=algorithms(),
                        help="алгоритм ГСЧ вместе с сидом определяет карту")
    parser.add_argument("--plates", type=int, default=None,
                        help="точное число литосферных плит")
    parser.add_argument("--plates-range", type=int, nargs=2, default=[67, 123],
                        metavar=("MIN", "MAX"),
                        help="диапазон числа плит; число берётся по сиду")
    parser.add_argument("--plate-points", type=int, nargs=2, default=[7, 37],
                        metavar=("MIN", "MAX"),
                        help="точек в контуре плиты (пол — число углов ячейки)")
    parser.add_argument("--plate-area-spread", type=float, nargs=2, default=[0.1, 10.0],
                        metavar=("MIN", "MAX"),
                        help="разброс площадей плит: 1 1 — все равны")
    parser.add_argument("--tectonic-steps", type=int, default=0,
                        help="шагов движения плит вперёд в генераторе (по умолчанию 0)")
    parser.add_argument("--tectonic-step-my", type=float, default=5.0,
                        help="длина одного шага тектоники, млн лет")
    parser.add_argument("--tectonic-resume", default="",
                        help="каталог со снимками: продолжить тектонику с сохранённого момента")
    parser.add_argument("--polar-plates", choices=["must", "never", "random"], default="random",
                        help="плиты-шапки на полюсах: must - обе, never - ни одной, "
                             "random - по сиду (один режим на оба полюса)")
    parser.add_argument("--omega", type=float, nargs=2, default=[0.05, 0.60],
                        metavar=("MIN", "MAX"), help="диапазон скоростей плит, °/Myr")
    parser.add_argument("--omega-explicit", type=float, nargs="+", default=[],
                        metavar="W", help="явные скорости по плитам, °/Myr (по модулю)")
    parser.add_argument("--land-fraction", type=float, default=0.30,
                        help="доля суши от площади карты; уровень моря подбирается под неё")
    parser.add_argument("--uplift", type=float, default=60.0,
                        help="метров подъёма на 1 мм/год сближения")
    parser.add_argument("--max-uplift", type=float, default=None, metavar="M",
                        help="потолок подъёма гор, метры; по умолчанию без ограничения")
    parser.add_argument("--belt-width", type=float, default=5.0,
                        help="ширина горного пояса, градусы")
    parser.add_argument("--trench", type=float, default=2500.0, help="глубина жёлоба, метры")
    parser.add_argument("--ridge-axis", type=float, default=-2500.0,
                        help="высота оси срединного хребта, метры ниже нуля")
    parser.add_argument("--abyssal-hills", type=float, default=620.0,
                        help="амплитуда абиссальных холмов, метры")
    parser.add_argument("--lake-depth-min", type=float, default=None, metavar="M",
                        help="минимальная глубина озера, метры; по умолчанию без ограничения")
    parser.add_argument("--lake-depth-max", type=float, default=None, metavar="M",
                        help="максимальная глубина озера, метры; по умолчанию без ограничения")
    parser.add_argument("--warp", type=float, default=14.0,
                        help="искажение пространства, градусы; 0 — берега по ячейкам")
    parser.add_argument("--boundary-wiggle", type=float, default=5.0,
                        help="извилистость границ плит, градусы")
    parser.add_argument("--coast-roughness", type=float, default=700.0,
                        help="мелкая деталь берега у уровня моря, метры")
    parser.add_argument("--noise", type=float, default=900.0, help="амплитуда шума, метры")
    parser.add_argument("--grid", type=int, nargs=2, default=[1440, 720], metavar=("NX", "NY"),
                        help="разрешение сетки расчёта (не свойство планеты)")
    parser.add_argument("--export-fields", choices=["annual", "all", "full", "none"], default="annual",
                        help="экспортируемые поля: annual (годовой набор), all/full (все доступные слои, включая месячные и диагностические), none (без экспорта); default: annual")
    parser.add_argument("--field-format", choices=["json", "yaml"], default="json",
                        help="формат экспортного файла поля: json (default) или yaml")
    parser.add_argument("--moisture-prepass", choices=["full", "fast", "skip"], default=os.environ.get("PLANETGEN_MOISTURE_PREPASS", "full"),
                        help="prepass облачности: full (2 прогона moisture, идентично) | fast/skip (1 прогон, быстрее, НЕ идентично)")
    parser.add_argument("--climate-mesh", choices=["polygon", "grid"], default="polygon",
                        help="сетка климатического конвейера: polygon (полигональный Mesh, default) | grid (растровая сетка для сверки)")
    parser.add_argument("--currents-seed-step", type=_positive_finite_float, default=None,
                        metavar="DEG",
                        help="шаг сетки затравок линий течений, градусы (широта и долгота); default 25°; конечное число > 0")
    parser.add_argument("--mesh-freq", type=int, default=None,
                        help="частота икосаэдрической геосетки polygon-режима (default: авто по шагу растра)")
    parser.add_argument("--mesh-refine-levels", type=int, default=None,
                        help="уровни красно-зелёного сгущения Mesh (default: 2 при freq>=32, 0 для малого freq)")
    parser.add_argument("--mesh-refine-threshold", type=float, default=None,
                        help="порог сгущения Mesh (default 0.85)")
    parser.add_argument("--mesh-steps", type=int, default=None,
                        help="переопределить число шагов всех итеративных стадий polygon-режима (для тестов/e2e)")
    parser.add_argument("--mesh-steps-moisture", type=int, default=None,
                        help="число шагов MOISTURE в polygon-режиме (default 4800)")
    parser.add_argument("--mesh-steps-ebalance", type=int, default=None,
                        help="число шагов ENERGY_BALANCE в polygon-режиме (default 600)")
    parser.add_argument("--mesh-steps-ocean", type=int, default=None,
                        help="число шагов OCEAN в polygon-режиме (default 300)")
    parser.add_argument("--compute", choices=["auto", "cpu", "gpu"], default=os.environ.get("PLANETGEN_COMPUTE_BACKEND", "auto"),
                        help="режим вычислений: cpu (native CPU/python fallback), gpu (Vulkan, требует рабочий GPU backend), auto (по умолчанию)")
    parser.add_argument("--cpu", action="store_true", help="алиас --compute cpu")
    parser.add_argument("--gpu", action="store_true", help="алиас --compute gpu")
    parser.add_argument("--graph-viz-url", default=os.environ.get("GRAPH_PROCESS_VIZ_URL",""), help="URL graph-process-visualizer (например http://localhost:8787) для live-графа стадий")
    parser.add_argument("--graph-viz-id", default=os.environ.get("GRAPH_PROCESS_VIZ_PROCESS_ID",""), help="ID процесса в graph-process-visualizer")
    parser.add_argument("--threads", type=int, default=int(os.environ.get("PLANETGEN_THREADS","0")), help="число потоков для native/OpenMP (0 = auto/по окружению)")
    parser.add_argument("--progress-port", type=int, default=0,
                        help="HTTP-порт для /progress и /progress/events (0 = выключено)")
    parser.add_argument("--checkpoint-every", type=int, default=500,
                        help="Интервал sub-checkpoint в шагах (для итеративных стадий; default: 500)")
    parser.add_argument("--resume", action=argparse.BooleanOptionalAction, default=True,
                        help="Возобновлять по checkpoint.json при совпадении inputsDigest (default: on)")
    parser.add_argument("--from-stage", default=None, metavar="STAGE",
                        help="Принудительно запустить эту стадию и последующие")
    parser.add_argument("--rerun", default=None, metavar="STAGES",
                        help="CSV стадий для принудительного перезапуска")
    parser.add_argument("--progress-file", default=None,
                        help="Путь к progress.json (default: <out>/progress.json)")
    parser.add_argument("--checkpoint", default=None,
                        help="Путь к checkpoint.json (default: <out>/checkpoint.json)")
    parser.add_argument("--export-only", action="store_true",
                        help="не считать конвейер: загрузить climate/field из cache.pkl и выполнить только экспорт полей")
    parser.add_argument("--from-cache", default=None, metavar="DIR",
                        help="каталог-источник cache.pkl/report.json для --export-only (default: --out)")
    parser.add_argument("--band-step", type=float, default=250.0, help="шаг поясов высот, метры")
    parser.add_argument("--litoforms", action="append", default=[], metavar="PATH[:MODE[:MAX_DELTA]]",
                        help="GeoJSON с типами GPlates (Craton, Fault, ...) как карты (см. litoform_maps.py)")
    parser.add_argument("--map", action="append", default=[], metavar="KIND=PATH[:MODE[:MAX_DELTA]]",
                        help="внешняя карта: KIND=PATH[:strict|soft|seed[:MAX_DELTA]] (см. external_maps.py)")
    parser.add_argument("--plugins", default="plugins", metavar="DIR",
                        help="каталог плагинов рельефа (.py и .dll/.so)")
    parser.add_argument("--width", type=float, default=DEFAULT_WIDTH)
    parser.add_argument("--height", type=float, default=DEFAULT_HEIGHT)
    args = parser.parse_args(argv)

    if args.dump_params:
        params = PlanetParams()
        _apply_set_args(parser, params, args.set)
        try:
            params.validate()
        except ValueError as error:
            print(f"ошибка параметров: {error}")
            return 2
        return dump_params(params)
    if args.export_only or args.from_cache:
        if not args.out:
            parser.error("для --export-only/--from-cache нужен --out")
        return export_only(
            Path(args.out),
            source_dir=Path(args.from_cache) if args.from_cache else Path(args.out),
            export_fields=args.export_fields,
            field_format=args.field_format,
            export_on_ready=bool(getattr(args, 'export_on_ready', False)),
            currents_seed_step=args.currents_seed_step,
        )
    if not args.seed or not args.out:
        parser.error("нужны --seed и --out (кроме --dump-params)")
    seed = parse_seed(args.seed)
    params = PlanetParams(
        plates_min=args.plates if args.plates else args.plates_range[0],
        plates_max=args.plates if args.plates else args.plates_range[1],
        plate_points_min=args.plate_points[0],
        plate_points_max=args.plate_points[1],
        plate_area_spread_min=args.plate_area_spread[0],
        plate_area_spread_max=args.plate_area_spread[1],
        polar_plates=args.polar_plates,
        tectonic_steps=args.tectonic_steps,
        tectonic_step_my=args.tectonic_step_my,
        tectonic_resume=args.tectonic_resume,
        map_specs=args.map,
        litoform_specs=args.litoforms,
        omega_min=args.omega[0],
        omega_max=args.omega[1],
        omega_explicit=list(args.omega_explicit),
        land_fraction=args.land_fraction,
        uplift_per_mm_yr=args.uplift,
        max_uplift_m=args.max_uplift,
        belt_width_deg=args.belt_width,
        trench_depth_m=args.trench,
        ridge_axis_m=args.ridge_axis,
        abyssal_hills_m=args.abyssal_hills,
        lake_depth_min_m=args.lake_depth_min,
        lake_depth_max_m=args.lake_depth_max,
        warp_amplitude_deg=args.warp,
        boundary_wiggle_deg=args.boundary_wiggle,
        coast_roughness_m=args.coast_roughness,
        noise_m=args.noise,
        grid=(args.grid[0], args.grid[1]),
        band_step_m=args.band_step,
        plugin_dir=args.plugins,
    )
    _apply_set_args(parser, params, args.set)
    try:
        params.validate()
    except ValueError as error:
        print(f"ошибка параметров: {error}")
        return 2
    if args.preview_only:
        return render_preview_only(Path(args.out), params)

    os.environ["PLANETGEN_MOISTURE_PREPASS"] = str(args.moisture_prepass)
    compute = str(args.compute)
    if args.cpu:
        compute = "cpu"
    if args.gpu:
        compute = "gpu"
    os.environ["PLANETGEN_COMPUTE_BACKEND"] = compute
    if args.threads and int(args.threads) > 0:
        os.environ["PLANETGEN_THREADS"] = str(int(args.threads))
        os.environ["OMP_NUM_THREADS"] = str(int(args.threads))
        try:
            from . import native_kernels as _nk
            _nk.set_num_threads(int(args.threads))
        except Exception:
            pass
    if args.graph_viz_url:
        os.environ["GRAPH_PROCESS_VIZ_URL"] = str(args.graph_viz_url)
    if args.graph_viz_id:
        os.environ["GRAPH_PROCESS_VIZ_PROCESS_ID"] = str(args.graph_viz_id)
    report = generate(seed, Path(args.out), params, args.width, args.height, args.rng,
                     export_fields=args.export_fields, field_format=args.field_format,
                     progress_port=args.progress_port,
                     checkpoint_every=args.checkpoint_every,
                     resume=args.resume,
                     from_stage=args.from_stage,
                     rerun=args.rerun,
                     progress_file=args.progress_file,
                     checkpoint_file=args.checkpoint,
                     mesh_mode=args.climate_mesh,
                     mesh_freq=args.mesh_freq,
                     mesh_refine_levels=args.mesh_refine_levels,
                     mesh_refine_threshold=args.mesh_refine_threshold,
                     mesh_steps_moisture=args.mesh_steps_moisture,
                     mesh_steps_ebalance=args.mesh_steps_ebalance,
                     mesh_steps_ocean=args.mesh_steps_ocean,
                     mesh_steps=args.mesh_steps,
                     currents_seed_step=args.currents_seed_step)
    check = report["coverage"]
    print(f"сид {report['seed']} ({report['rng']}): плит {len(report['plates'])}, "
          f"площадь {report['areaFraction']:.6f} от карты")
    print(f"покрытие: ровно одна плита в {check['fraction'] * 100:.2f}% точек, "
          f"на границе {check['ambiguous']}, вне плит {check['missing']}")
    relief = report["relief"]
    print(f"рельеф: {relief['fieldMinM']}…{relief['fieldMaxM']} м, поясов {relief['bands']}, "
          f"суши {report['landFraction'] * 100:.1f}%, {relief['bytes']} байт")
    print(f"вода: океан в ({report['water']['ocean']['seedX']}, "
          f"{report['water']['ocean']['seedY']}), высота "
          f"{report['water']['ocean']['heightAboveGroundM']} м")
    print(f"записано: {report['file']} ({report['bytes']} байт)")

    total_area = args.width * args.height
    if abs(report["areaFraction"] - 1.0) > 1e-3:
        print("ошибка: суммарная площадь плит не равна площади карты")
        return 1
    if check["fraction"] < 0.999:
        print("ошибка: покрытие карты плитами ниже 99.9%")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
