"""Векторные данные полярных шапок из тех же field/shade, что у глобуса.

С дефолтом `vector_lat_clamp_deg=90.0` глобальные `relief.geojson` /
`relief-hillshade.geojson` покрывают полную сферу [А] (FULLSPHERE-01,
2026-12-07); диск шапки — отдельный артефакт для вида «сверху на полюсе» в
потребителе. Окно диска фиксировано 84.5..90° и от зажима не зависит.
Строится он из ТОГО ЖЕ поля высот и ТОЙ ЖЕ тени теми же функциями
контурирования (`vector.segments_for_levels` + `vector.level_polygons`) с теми
же уровнями, цветами и допусками — только на полярной подсетке (строки от
полюса до кромки) с набивкой MOAT у кромки и полюса, как `isobands` у полюсов.
Свойства фич — та же схема, что у `relief_collection` / `hillshade_collection`,
поэтому страница красит шапку теми же paint-правилами, что глобус.

Юг: рельеф и тень — строго окно 84.5..90° (данные честны); берег — окно 82..90°
(внутри 84.5..90°S берега в данных почти нет: южнее −84.5° всего две точки
берега; визуальная компенсация с оговоркой, как было принято КУО).
"""

from __future__ import annotations

import json
from pathlib import Path

from . import geojson, vector
from . import isobands
from .hillshade import shade_color, shade_levels
from .svgout import band_color


CAP_LIMIT_DEG = 84.5
CAP_DEPTH_DEG = 90.0 - CAP_LIMIT_DEG
SOUTH_COAST_LIMIT_DEG = 82.0


def cap_rows(ny: int, limit_deg: float = CAP_LIMIT_DEG) -> int:
    """Число строк сетки от полюса до кромки (кромка — ровно на строке)."""
    rows = int(round((90.0 - limit_deg) / 180.0 * ny))
    return max(1, min(ny, rows))


def _subgrid(field, nx: int, ny: int, north: bool, rows: int):
    """Строки полюс..кромка: север — 0..rows, юг — ny-rows..ny."""
    if north:
        sub = [list(field[j]) for j in range(rows + 1)]
    else:
        sub = [list(field[j]) for j in range(ny - rows, ny + 1)]
    return sub


def _polygons_on_subgrid(sub, snx: int, sny: int, level: float, segments,
                         lat_top: float, tolerance_deg: float):
    """Полигоны уровня на подсетке: та же геометрия, что `isobands._polygons`.

    Отличие одно: высота окна — односторонний отрезок полюс..кромка (5.5°),
    а не симметричный ±lat_top. Для юга lat_top отрицателен (−84.5):
    широта убывает от кромки к полюсу тем же шагом.
    """
    step_x = 360.0 / snx
    step_y = CAP_DEPTH_DEG / sny
    return vector.level_polygons(
        sub, snx + 2, sny + 2, level,
        width=step_x * (snx + 2), height=step_y * (sny + 2),
        tolerance_deg=tolerance_deg, segments=segments,
        x_offset=1.0, y_offset=1.0, lat_top=lat_top,
    )


def _supersample_2x(sub, snx: int, sny: int):
    """Билинейный апсемплинг подсетки 2x: контур на мелкой сетке глаже.

    Поле высот гладкое, поэтому билинейная интерполяция не выдумывает
    детали, а лишь убирает клеточные ступени маршевых квадратов на
    увеличенном диске. Правила (уровни/цвета/функции) те же.
    """
    hnx, hny = snx * 2, sny * 2
    rows = len(sub)
    cols = len(sub[0])
    high = []
    for j in range(hny + 1):
        fj = j / 2.0
        j0 = min(int(fj), rows - 2)
        tj = fj - j0
        row = []
        for i in range(hnx + 1):
            fi = i / 2.0
            i0 = min(int(fi), cols - 2)
            ti = fi - i0
            top = sub[j0][i0] * (1.0 - ti) + sub[j0][i0 + 1] * ti
            bottom = sub[j0 + 1][i0] * (1.0 - ti) + sub[j0 + 1][i0 + 1] * ti
            row.append(top * (1.0 - tj) + bottom * tj)
        high.append(row)
    return high, hnx, hny


def _base_ring(north: bool, limit_deg: float = CAP_LIMIT_DEG):
    """Прямоугольник окна шапки: заливка, если нижний пояс пуст."""
    if north:
        ring = [(-180.0, limit_deg), (180.0, limit_deg),
                (180.0, 90.0), (-180.0, 90.0), (-180.0, limit_deg)]
    else:
        ring = [(-180.0, -90.0), (180.0, -90.0),
                (180.0, -limit_deg), (-180.0, -limit_deg), (-180.0, -90.0)]
    return vector.densify_ring(ring)


def _clamp_ring(ring, north: bool, limit_deg: float = CAP_LIMIT_DEG):
    """Вершины замыкания по набивке MOAT лежат за окном (ряд-призрак за
    полюсом/кромкой): тянем их на границу окна. Замыкание вдоль ряда-призрака
    становится замыканием через точку полюса / параллель кромки — проекция та
    же (всё за полюсом ложится в центр), но координаты остаются в окне."""
    if north:
        lo, hi = limit_deg, 90.0
    else:
        lo, hi = -90.0, -limit_deg
    return [(lon, min(hi, max(lo, lat))) for lon, lat in ring]


def _clamp_bands(bands, north: bool, limit_deg: float = CAP_LIMIT_DEG):
    out = []
    for low, high, polygons in bands:
        out.append((low, high, [[_clamp_ring(ring, north, limit_deg)
                                for ring in polygon]
                               for polygon in polygons]))
    return out


def cap_relief_bands(field, nx: int, ny: int, levels, *, north: bool,
                     tolerance_deg: float = 0.08):
    """Пояса шапки: тот же алгоритм, что глобальные (уровни/цвета те же)."""
    rows = cap_rows(ny)
    sub = _subgrid(field, nx, ny, north, rows)
    sub, snx, sny = _supersample_2x(sub, nx, rows)
    padded = isobands._with_moat(sub, snx, sny)
    segments = vector.segments_for_levels(padded, snx + 2, sny + 2, levels)
    lat_top = 90.0 if north else -CAP_LIMIT_DEG
    bands = []
    for index in range(len(levels) - 1):
        low, high = levels[index], levels[index + 1]
        polygons = _polygons_on_subgrid(
            padded, snx, sny, low, segments[low], lat_top, tolerance_deg)
        if not polygons and index == 0:
            polygons = [[_base_ring(north)]]
        bands.append((low, high, polygons))
    return _clamp_bands(bands, north)


def cap_shade_bands(shade, nx: int, ny: int, levels_count: int, *, north: bool,
                    tolerance_deg: float = 0.08):
    """Полосы тени шапки: те же уровни/цвета, что глобальные (шаг сетки — строки
    поля без прореживания: окно узкое, точность выше глобальной)."""
    rows = cap_rows(ny)
    sub = _subgrid(shade, nx, ny, north, rows)
    sub, snx, sny = _supersample_2x(sub, nx, rows)
    padded = isobands._with_moat(sub, snx, sny)
    thresholds = shade_levels(levels_count)
    segments = vector.segments_for_levels(padded, snx + 2, sny + 2, thresholds)
    lat_top = 90.0 if north else -CAP_LIMIT_DEG
    bands = []
    for index in range(len(thresholds) - 1):
        low, high = thresholds[index], thresholds[index + 1]
        polygons = _polygons_on_subgrid(
            padded, snx, sny, low, segments[low], lat_top, tolerance_deg)
        if not polygons and index == 0:
            polygons = [[_base_ring(north)]]
        bands.append((low, high, polygons))
    bands = _clamp_bands(bands, north)
    colors = [shade_color((low + high) * 0.5) for low, high, _ in bands]
    return bands, colors


def cap_coast_chains(field, nx: int, ny: int, *, north: bool,
                     tolerance_deg: float = 0.06):
    """Берег в окне шапки: север 84.5..90°, юг 82..90° (оговорка по данным).

    Вершины на полюсе (±90°) рвут линию: сегмент «полюс→берег» лёг бы
    радиальным лучом из центра (регрессия 29e5806) — как в `coast_cap_rgba`.
    """
    limit = CAP_LIMIT_DEG if north else SOUTH_COAST_LIMIT_DEG
    rows = cap_rows(ny, limit)
    if north:
        sub = [list(field[j]) for j in range(rows + 1)]
        lat_top = 90.0
    else:
        sub = [list(field[j]) for j in range(ny - rows, ny + 1)]
        lat_top = -limit
    sub, snx, sny = _supersample_2x(sub, nx, rows)
    segments = vector.contour_segments(sub, snx, sny, 0.0)
    chains = vector.chain(segments)
    step_x = 360.0 / snx
    step_y = (90.0 - limit) / sny if sny else 0.0
    runs = []
    for points in chains:
        if len(points) < 3:
            continue
        kept = vector.simplify(points, tolerance_deg / step_x)
        run = []
        for x, y in kept:
            lon = round(x * step_x - 180.0, 4)
            eff = round(abs(lat_top - y * step_y), 4)
            lat = round(lat_top - y * step_y, 4)
            # Вне окна или ровно полюс — разрыв линии, без сегмента в центр.
            if not (limit <= eff < 89.0):
                if len(run) >= 2:
                    runs.append(run)
                run = []
                continue
            run.append((lon, lat))
        if len(run) >= 2:
            runs.append(run)
    runs.sort(key=len, reverse=True)
    return runs


def write_cap_vectors(maps, field, shade, nx: int, ny: int, coast_levels,
                      *, band_tolerance_deg: float = 0.08,
                      coast_tolerance_deg: float = 0.06,
                      hillshade_levels_count: int = 12) -> dict:
    """Пишет 6 файлов шапок и возвращает блок отчёта `poleRelief.vectors`.

    `coast_levels` — те же границы поясов, что у `relief.geojson`.
    Цвета поясов — `band_color(low)`, как у глобального рельефа.
    """
    maps = Path(maps)
    vectors: dict = {"rules": "isobands+shade_levels, band_color(levelM), "
                              "tolerance=%.2f, subgrid 2x supersample" % band_tolerance_deg,
                     "source": "field+shade"}
    for name, north in (("north", True), ("south", False)):
        bands = cap_relief_bands(field, nx, ny, coast_levels, north=north,
                                 tolerance_deg=band_tolerance_deg)
        colors = [band_color(low) for low, _high, _polygons in bands]
        target = maps / f"pole-{name}-relief.geojson"
        size = geojson.write_collection(
            target, geojson.relief_collection(bands, colors))
        vectors.setdefault("relief", {})[name] = {
            "file": str(target),
            "bytes": size,
            "features": sum(1 for low, _h, p in bands for _ in p),
            "bands": len(bands),
            "stepM": coast_levels[1] - coast_levels[0] if len(coast_levels) > 1 else None,
        }
        shade_bands, shade_colors = cap_shade_bands(
            shade, nx, ny, hillshade_levels_count, north=north,
            tolerance_deg=band_tolerance_deg)
        target = maps / f"pole-{name}-hillshade.geojson"
        size = geojson.write_collection(
            target, geojson.hillshade_collection(shade_bands, shade_colors))
        vectors.setdefault("hillshade", {})[name] = {
            "file": str(target),
            "bytes": size,
            "features": sum(1 for low, _h, p in shade_bands for _ in p),
            "levels": hillshade_levels_count,
        }
        chains = cap_coast_chains(field, nx, ny, north=north,
                                  tolerance_deg=coast_tolerance_deg)
        target = maps / f"pole-{name}-coast.geojson"
        size = geojson.write_collection(target, geojson.coast_collection(chains))
        vectors.setdefault("coast", {})[name] = {
            "file": str(target),
            "bytes": size,
            "features": len(chains),
            "window": [CAP_LIMIT_DEG if north else SOUTH_COAST_LIMIT_DEG, 90.0],
        }
    vectors["mergedSources"] = merge_polar_into_global(maps)
    return vectors


def merge_polar_into_global(maps) -> dict:
    """Единый источник: полярные фичи в ТЕХ ЖЕ GeoJSON, что и глобус.

    Кап и глобус читают один и тот же файл (`relief.geojson`,
    `relief-hillshade.geojson`, `coast.geojson`). Фичи шапки помечаются
    `"polar": true`: слои MapLibre их отфильтровывают (иначе ±85° даёт
    «клинья» у полюса), а кастомный слой капа — наоборот, берёт только их.
    Так переключатель режима рельефа/тени/контура на полюсе включает
    ТОТ ЖЕ источник, что и на глобусе, без отдельного pole-*.png.
    Отсюда вектор-векторное дублирование окна 84,5…90° в merged-файлах —
    это существующий механизм merge, порядок отрисовки решает z-order
    слоёв (polar поверх глобальных).

    Вызов идемпотентен: перед слиянием старые polar-фичи удаляются,
    поэтому `--preview-only` можно повторять.
    """
    maps = Path(maps)
    pairs = (("relief", "relief.geojson"),
             ("hillshade", "relief-hillshade.geojson"),
             ("coast", "coast.geojson"))
    info = {}
    for kind, name in pairs:
        target = maps / name
        try:
            collection = json.loads(target.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        features = [f for f in collection.get("features", [])
                    if not (f.get("properties") or {}).get("polar")]
        added = 0
        for pole in ("north", "south"):
            polar_path = maps / f"pole-{pole}-{kind}.geojson"
            if not polar_path.exists():
                continue
            polar = json.loads(polar_path.read_text(encoding="utf-8"))
            for feature in polar.get("features", []):
                feature.setdefault("properties", {})["polar"] = True
                features.append(feature)
                added += 1
        collection["features"] = features
        geojson.write_collection(target, collection)
        info[kind] = {"file": str(target), "polarFeatures": added,
                      "totalFeatures": len(features)}
    return info
