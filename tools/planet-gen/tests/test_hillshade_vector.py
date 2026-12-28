#!/usr/bin/env python3
"""Проверки векторного hillshade: уровни, покрытие, шов, полюса, знак света.

Главное здесь — не «файл создался», а «уровни покрывают карту ровно один раз,
на шве нет разрыва, а знак освещения совпадает с независимым расчётом
наклона по аналитической формуле рельефа (растрового hillshade в сервисе нет).

Запуск: python tests/test_hillshade_vector.py
"""
from __future__ import annotations

import json
import math
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.hillshade import (  # noqa: E402
    _light_vector, build_hillshade_vector, resample_shade, shade_grid,
    write_hillshade_vector,
)

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def ring_area(ring) -> float:
    total = 0.0
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        total += x0 * y1 - x1 * y0
    return total / 2.0


def feature_area(feature) -> float:
    total = 0.0
    for polygon in feature["geometry"]["coordinates"]:
        for index, ring in enumerate(polygon):
            area = abs(ring_area(ring))
            total += -area if index else area
    return total


def point_in_ring(lon: float, lat: float, ring) -> bool:
    inside = False
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        if (y0 > lat) != (y1 > lat):
            t = (lat - y0) / (y1 - y0) if y1 != y0 else 0.0
            if lon < x0 + t * (x1 - x0):
                inside = not inside
    return inside


def point_in_feature(feature, lon: float, lat: float) -> bool:
    for polygon in feature["geometry"]["coordinates"]:
        inside = False
        for ring in polygon:
            if point_in_ring(lon, lat, ring):
                inside = not inside
        if inside:
            return True
    return False


def level_at(collection, lon: float, lat: float):
    """Самый верхний уровень «стопки», накрывающий точку."""
    for feature in reversed(collection["features"]):
        if point_in_feature(feature, lon, lat):
            return feature["properties"]["level"]
    return None


def sample_shade(shade, nx: int, ny: int, lon: float, lat: float) -> float:
    """Билинейная выборка поля тени с заворотом по долготе."""
    fx = (lon + 180.0) / 360.0 * nx
    fy = (90.0 - lat) / 180.0 * ny
    i0 = int(math.floor(fx))
    j0 = int(math.floor(fy))
    tx = fx - i0
    ty = fy - j0
    j0 = max(0, min(ny - 1, j0))
    j1 = min(ny, j0 + 1)
    i0 %= nx
    i1 = (i0 + 1) % nx
    top = shade[j0][i0] * (1.0 - tx) + shade[j0][i1] * tx
    bottom = shade[j1][i0] * (1.0 - tx) + shade[j1][i1] * tx
    return top * (1.0 - ty) + bottom * ty


def quantized(value: float, levels: int) -> int:
    return min(int(value * levels), levels - 1)


def near_threshold(value: float, levels: int, margin: float = 0.01) -> bool:
    return min(abs(value - index / levels) for index in range(levels + 1)) < margin


def main() -> int:
    nx, ny = 144, 72
    # Тот же синтетический рельеф, что в test_hillshade: склоны в разные
    # стороны, чтобы свет и тень были на всей карте.
    field = [[900.0 + 500.0 * math.sin(math.radians(i * 360.0 / nx))
              + 320.0 * math.cos(math.radians(j * 180.0 / ny - 40.0))
              for i in range(nx + 1)] for j in range(ny + 1)]
    light = (315.0, 45.0)
    levels = 12
    lat_limit = 85.0

    raw = shade_grid(field, nx, ny, light)
    check("поле тени без NaN и в 0..1",
          all(math.isfinite(v) and 0.0 <= v <= 1.0 for row in raw for v in row),
          "есть значение вне 0..1/NaN")
    check("поле тени замкнуто по долготе",
          all(row[0] == row[nx] for row in raw),
          "столбцы 0 и nx расходятся")
    check("полюса конечны",
          all(math.isfinite(v) for v in raw[0] + raw[ny]),
          "NaN в полярной строке")

    collection, bands, shade, shade_range = build_hillshade_vector(
        field, nx, ny, levels=levels, light=light,
        lat_limit_deg=lat_limit, grid_step=1, smoothing_cells=1,
    )
    check("уровни построены", len(collection["features"]) >= 2,
          str(len(collection["features"])))
    check("диапазон тени записан", 0.0 <= shade_range[0] <= shade_range[1] <= 1.0,
          str(shade_range))

    # Знак и величина освещения против независимого аналитического расчёта:
    # field = 900 + 500·sin(2πi/nx) + 320·cos(πj/ny − 40°), склон берём
    # производными по долготе/широте в физических метрах (как shade_grid).
    lx, ly, lz = _light_vector(light)
    # shade_grid считает уклон в метрах на километр (радиус в км), как и было
    # в исходном шейдинге; аналитический склон берём в тех же единицах.
    rad_km = 9556.5
    bad = 0
    compared = 0
    max_err = 0.0
    for j in range(2, ny - 2):
        lat = math.radians(90.0 - 180.0 * j / ny)
        cos_lat = max(math.cos(lat), 1e-4)
        a = math.pi * j / ny - math.radians(40.0)
        for i in range(nx):
            b = 2.0 * math.pi * i / nx
            dhdx = 500.0 * math.cos(b) / (rad_km * cos_lat)
            dhdy = 320.0 * math.sin(a) / rad_km
            dot = (dhdx * lx + dhdy * ly + lz) / math.hypot(dhdx, dhdy, 1.0)
            expected = min(1.0, max(0.0, 0.5 + 0.5 * dot))
            grid = raw[j][i]
            if 0.46 <= grid <= 0.54 or 0.46 <= expected <= 0.54:
                continue
            compared += 1
            max_err = max(max_err, abs(grid - expected))
            if (grid >= 0.5) != (expected >= 0.5):
                bad += 1
    check("знак света совпадает с аналитическим склоном", bad == 0,
          f"расхождений {bad} из {compared}")
    check("величина тени совпадает с аналитическим склоном", max_err < 0.02,
          f"max |Δ| = {max_err:.4f}")
    check("контрольные точки сравнены", compared > 0.8 * nx * (ny - 8),
          f"сравнено {compared}")

    # Свойства фич и монотонность уровней/цветов. Контракт: ровно четыре
    # поля — shade (нижняя граница), level, color, opacity.
    properties_ok = True
    shades = []
    levels_seen = []
    luminances = []
    for feature in collection["features"]:
        props = feature["properties"]
        properties_ok &= set(props) == {"level", "shade", "color", "opacity"}
        properties_ok &= isinstance(props["level"], int)
        properties_ok &= 0.0 <= props["shade"] <= 1.0
        properties_ok &= props["opacity"] == 1.0
        properties_ok &= (isinstance(props["color"], str)
                          and props["color"].startswith("#")
                          and len(props["color"]) == 7)
        levels_seen.append(props["level"])
        shades.append(props["shade"])
        luminances.append(int(props["color"][1:3], 16))
    check("ровно четыре свойства контракта", properties_ok)
    check("уровни 0..N-1 по порядку", levels_seen == list(range(len(levels_seen))),
          str(levels_seen))
    check("shade по возрастанию", all(a < b for a, b in zip(shades, shades[1:])),
          str(shades))
    check("яркость уровней по возрастанию",
          all(a < b for a, b in zip(luminances, luminances[1:])), str(luminances))

    # Площади: фичи вложены (область выше порога), видимые полосы не
    # пересекаются и в сумме дают карту.
    areas = [feature_area(feature) for feature in collection["features"]]
    check("площадь уровня не растёт",
          all(b <= a + 1e-6 for a, b in zip(areas, areas[1:])), str(areas))
    visible = [a - b for a, b in zip(areas, areas[1:])] + [areas[-1]]
    check("нет отрицательных полос", min(visible) > -1e-6, str(min(visible)))
    check("суммарное покрытие равно площади карты",
          abs(sum(visible) - areas[0]) < 1e-6,
          f"сумма {sum(visible):.3f}, карта {areas[0]:.3f}")
    check("карта обрезана по широте",
          abs(areas[0] - 360.0 * 2.0 * lat_limit) < 1e-3,
          f"площадь {areas[0]:.3f}")

    # Геометрия: замкнутые кольца, координаты в пределах карты, без длинных
    # хорд (уплотнение до 10°).
    geometry_ok = True
    longest = 0.0
    for feature in collection["features"]:
        for polygon in feature["geometry"]["coordinates"]:
            for ring in polygon:
                if len(ring) < 4 or ring[0] != ring[-1]:
                    geometry_ok = False
                for index in range(len(ring) - 1):
                    lon0, lat0 = ring[index]
                    lon1, lat1 = ring[index + 1]
                    if not (math.isfinite(lon0) and math.isfinite(lat0)
                            and math.isfinite(lon1) and math.isfinite(lat1)):
                        geometry_ok = False
                    if abs(lat0) > lat_limit + 1e-6 or abs(lat1) > lat_limit + 1e-6:
                        geometry_ok = False
                    if not (-180.0 - 1e-6 <= lon0 <= 180.0 + 1e-6
                            and -180.0 - 1e-6 <= lon1 <= 180.0 + 1e-6):
                        geometry_ok = False
                    longest = max(longest, math.hypot(lon1 - lon0, lat1 - lat0))
    check("кольца замкнуты и в границах карты", geometry_ok)
    check("рёбра уплотнены до 10°", longest <= 10.0 + 1e-6, f"{longest:.2f}°")

    # Покрытие и «стопка»: в контрольной точке самый верхний накрывающий
    # уровень должен совпасть с квантованием поля тени.
    coverage_bad = 0
    coverage_total = 0
    for lat in (-80.0, -60.0, -30.0, 0.0, 30.0, 60.0, 80.0):
        for lon in (-170.0, -120.0, -60.0, 0.0, 60.0, 120.0, 170.0):
            value = sample_shade(shade, nx, ny, lon, lat)
            if near_threshold(value, levels):
                continue
            coverage_total += 1
            actual = level_at(collection, lon, lat)
            if actual != quantized(value, levels):
                coverage_bad += 1
    check("контрольные точки покрыты нужным уровнем", coverage_bad == 0,
          f"несовпадений {coverage_bad} из {coverage_total}")
    check("покрытие проверено на выборке", coverage_total > 20, str(coverage_total))

    # Шов ±180: поле и геометрия с обеих сторон должны давать один уровень.
    seam_bad = 0
    seam_total = 0
    for j in range(4, ny - 3, max(1, ny // 12)):
        lat = 90.0 - 180.0 * j / ny
        value = shade[j][0]
        if near_threshold(value, levels):
            continue
        expected = quantized(value, levels)
        for lon in (-180.0 + 1e-4, 180.0 - 1e-4):
            seam_total += 1
            if level_at(collection, lon, lat) != expected:
                seam_bad += 1
    check("шов непрерывен по уровням", seam_bad == 0,
          f"расхождений {seam_bad} из {seam_total}")
    check("шов проверен на выборке", seam_total > 5, str(seam_total))

    # Равномерная контурная сетка: шаг не должен сдвигать последнюю строку.
    # Раньше прореживание «каждый N-й узел + последний» делало последний
    # интервал короче, и геометрия уезжала до половины шага.
    coarse, snx, sny, lat_top = resample_shade(shade, nx, ny, lat_limit, 3)
    drop = int(round((90.0 - lat_limit) / 180.0 * ny))
    check("сетка шага 3 накрывает предел широты",
          abs(lat_top - lat_limit) <= 90.0 / ny + 1e-9, f"верх {lat_top}")
    check("сетка шага 3 по числу строк", abs(sny - (ny - 2 * drop) / 3.0) <= 0.5,
          f"строк {sny}")
    edge_ok = all(abs(coarse[0][i] - shade[drop][3 * i]) < 1e-12
                  and abs(coarse[sny][i] - shade[ny - drop][3 * i]) < 1e-12
                  for i in range(snx + 1))
    check("крайние строки сетки не сдвинуты", edge_ok)
    check("сетка шага 3 замкнута по долготе",
          all(row[0] == row[snx] for row in coarse))

    step_collection, step_bands, _, _ = build_hillshade_vector(
        field, nx, ny, levels=levels, light=light,
        lat_limit_deg=lat_limit, grid_step=3, smoothing_cells=1,
    )
    step_areas = [feature_area(feature) for feature in step_collection["features"]]
    step_visible = ([a - b for a, b in zip(step_areas, step_areas[1:])]
                    + [step_areas[-1]])
    check("шаг 3: покрытие без дыр и наложений",
          abs(step_areas[0] - 360.0 * 2.0 * lat_limit) < 1e-3
          and abs(sum(step_visible) - step_areas[0]) < 1e-6,
          f"площадь {step_areas[0]:.3f}, сумма {sum(step_visible):.3f}")
    check("шаг 3: площадь уровней не растёт",
          all(b <= a + 1e-6 for a, b in zip(step_areas, step_areas[1:])))
    step_lats = [abs(point[1]) for feature in step_collection["features"]
                 for polygon in feature["geometry"]["coordinates"]
                 for ring in polygon for point in ring]
    check("шаг 3: широта не выходит за предел",
          max(step_lats) <= lat_limit + 1e-6, f"максимум {max(step_lats):.3f}")

    # Шов на шаге 3: уровень по обе стороны ±180° должен совпадать.
    seam_step_bad = 0
    seam_step_total = 0
    for j in range(1, sny):
        lat = lat_top - 2.0 * lat_top * j / sny
        left = level_at(step_collection, -180.0 + 1e-4, lat)
        right = level_at(step_collection, 180.0 - 1e-4, lat)
        seam_step_total += 1
        if left != right:
            seam_step_bad += 1
    check("шаг 3: шов симметричен", seam_step_bad == 0,
          f"расхождений {seam_step_bad} из {seam_step_total}")
    check("шаг 3: шов проверен на всех строках", seam_step_total == sny - 1,
          str(seam_step_total))

    # Детерминизм и запись файла.
    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "relief-hillshade.geojson"
        info = write_hillshade_vector(
            target, field, nx, ny, levels=levels, light=light,
            lat_limit_deg=lat_limit, grid_step=1, smoothing_cells=1,
        )
        first = target.read_bytes()
        info_again = write_hillshade_vector(
            target, field, nx, ny, levels=levels, light=light,
            lat_limit_deg=lat_limit, grid_step=1, smoothing_cells=1,
        )
        second = target.read_bytes()
        check("файл детерминирован", first == second and info == info_again)
        check("размер файла в отчёте",
              info["bytes"] == len(first) == target.stat().st_size,
              f"{info['bytes']} против {len(first)}")
        parsed = json.loads(first.decode("utf-8"))
        check("уровней в отчёте столько же, сколько фич",
              info["levels"] == len(parsed["features"]),
              f"{info['levels']} против {len(parsed['features'])}")
        check("отчёт — ровно file/bytes/levels",
              set(info) == {"file", "bytes", "levels"}, str(sorted(info)))
        check("в отчёте запрошенное число уровней", info["levels"] == levels,
              str(info.get("levels")))
        check("файл — FeatureCollection",
              parsed["type"] == "FeatureCollection" and parsed["features"],
              parsed.get("type", ""))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
