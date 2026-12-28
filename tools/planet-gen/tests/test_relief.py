#!/usr/bin/env python3
"""Проверки рельефа: пояс — точное множество, покрытие карты ровно один раз.

Главная проверка здесь не «файл создался», а «каждая ячейка попала ровно
в один пояс и этот пояс соответствует её высоте». Она ловит и потерю уровня,
и разрыв на шве.

Запуск: python tests/test_relief.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.bands import band_index, band_levels, bands_from_cells  # noqa: E402
from planetgen.cli import build_relief_svg  # noqa: E402
from planetgen.field import land_fraction_of, solve_planet  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402
from planetgen.plates import build_plates  # noqa: E402
from planetgen import isobands, vector  # noqa: E402

WIDTH, HEIGHT = 360.0, 180.0
NX, NY = 120, 60
FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def main() -> int:
    seed = 0x5EED
    params = PlanetParams(plates_min=12, plates_max=12, grid=(NX, NY), band_step_m=1000.0, land_fraction=0.32)
    plates, field = solve_planet(seed, WIDTH, HEIGHT, params, "pcg32")

    check("поле без NaN", all(v == v for row in field for v in row))

    low = min(min(row) for row in field)
    high = max(max(row) for row in field)
    check("высоты в правдоподобном диапазоне", -12000 < low < high < 12000,
          f"{low:.0f}…{high:.0f} м")
    check("на планете есть заметный рельеф", high - low > 1000.0,
          f"перепад {high - low:.0f} м")

    check("на суше есть рельеф, а не одно плато",
          len({round(value / 200) for row in field for value in row if value > 0}) >= 4,
          "все высоты суши в одном диапазоне")

    wrap_x = max(abs(field[j][0] - field[j][NX]) for j in range(NY + 1))
    check("поле замкнуто по долготе", wrap_x < 1e-6, f"разрыв x={wrap_x:.3g}")

    north = max(field[0]) - min(field[0])
    south = max(field[NY]) - min(field[NY])
    check("полюса — точки, а не линии", north < 1e-6 and south < 1e-6,
          f"разброс: север {north:.3g}, юг {south:.3g}")

    levels = band_levels(-10000.0, 10000.0, 1000.0)
    bands, rect_count = bands_from_cells(field, NX, NY, levels)
    check("пояса построены", rect_count > 0 and bool(bands), "ни одного прямоугольника")

    area = 0.0
    for _low, _high, rects in bands:
        for x0, y0, x1, y1 in rects:
            area += (x1 - x0) * (y1 - y0)
    check("прямоугольники покрывают карту ровно один раз",
          abs(area - NX * NY) < 1e-6, f"площадь {area}, ожидалось {NX * NY}")

    mismatched = 0
    for j in range(NY):
        for i in range(NX):
            center = (field[j][i] + field[j][i + 1] + field[j + 1][i] + field[j + 1][i + 1]) / 4.0
            if band_index(center, levels) is None:
                continue
            hits = 0
            for _low, _high, rects in bands:
                for x0, y0, x1, y1 in rects:
                    if x0 <= i < x1 and y0 <= j < y1:
                        hits += 1
                        break
            if hits != 1:
                mismatched += 1
    check("каждая ячейка ровно в одном поясе", mismatched == 0, f"несовпадений {mismatched}")

    # Шапка на полюсе: изолиния обходит полюс и рвётся на шве карты. Раньше её
    # замыкали хордой от конца к началу — хорда шла через всю карту, пересекала
    # саму изолинию, и заливка врала на целых континентах. Здесь это ловится
    # дважды: по площади пояса и по длинным хордам вдали от полюсов.
    cap_nx, cap_ny = 120, 60
    # Высота падает от полюса к югу: над нулём остаётся шапка широт 80…90.
    cap_field = [[210.0 - 21.0 * (j * 180.0 / cap_ny)
                  for _ in range(cap_nx + 1)] for j in range(cap_ny + 1)]
    cap_bands = isobands.build_bands(cap_field, cap_nx, cap_ny, [0.0, 250.0],
                                     WIDTH, HEIGHT, tolerance_deg=0.0,
                                     step=1, fine_levels=(0.0,),
                                     lat_limit_deg=85.0)

    def _polygon_area(polygons) -> float:
        total = 0.0
        for polygon in polygons:
            for index, ring in enumerate(polygon):
                area = 0.0
                for i in range(len(ring) - 1):
                    x0, y0 = ring[i]
                    x1, y1 = ring[i + 1]
                    area += x0 * y1 - x1 * y0
                area = abs(area) / 2.0
                total += -area if index else area
        return total

    drop = round((90.0 - 85.0) / 180.0 * cap_ny)
    cap_top = 90.0 - drop * 180.0 / cap_ny
    expected = 360.0 * (cap_top - 80.0)
    cap_area = _polygon_area(cap_bands[0][2])
    check("шапка у полюса — полигон нужной площади",
          abs(cap_area - expected) < 0.05 * expected,
          f"площадь {cap_area:.0f}, ожидалось {expected:.0f}")

    longest = 0.0
    longest_at = 0.0
    for _low, _high, polygons in cap_bands:
        for polygon in polygons:
            for ring in polygon:
                for i in range(len(ring) - 1):
                    jump = abs(ring[i + 1][0] - ring[i][0])
                    if jump > longest and max(abs(ring[i][1]), abs(ring[i + 1][1])) < 78.0:
                        longest = jump
                        longest_at = ring[i][1]
    check("изолинии не замыкаются хордой через карту",
          longest < 45.0, f"хорда {longest:.0f}° на широте {longest_at:.0f}")

    planet_longest = 0.0
    for _low, _high, polygons in isobands.build_bands(
            vector.clamp_latitudes(field, NX, NY, clamp_deg=85.0), NX, NY,
            band_levels(-4000.0, 4000.0, 1000.0), WIDTH, HEIGHT,
            tolerance_deg=0.08, step=1, fine_levels=(0.0,), lat_limit_deg=85.0):
        for polygon in polygons:
            for ring in polygon:
                for i in range(len(ring) - 1):
                    if max(abs(ring[i][1]), abs(ring[i + 1][1])) < 70.0:
                        planet_longest = max(planet_longest,
                                             abs(ring[i + 1][0] - ring[i][0]))
    check("на карте планеты нет хорд через всю карту",
          planet_longest < 45.0, f"хорда {planet_longest:.0f}°")

    # Клин на глобусе: плането-охватные кольца с рёбрами в десятки градусов
    # MapLibre (vertical-perspective) триангулирует хордами через видимый
    # диск. Рёбра уплотняются до 10° — рамка и шов тоже: при автоповороте они
    # оказываются в кадре.
    long_ring = [(0.0, 0.0), (50.0, 0.0), (50.0, 5.0), (0.0, 5.0), (0.0, 0.0)]
    dense = vector.densify_ring(long_ring)

    def _ring_max(ring) -> float:
        return max(math.hypot(ring[i + 1][0] - ring[i][0],
                              ring[i + 1][1] - ring[i][1])
                   for i in range(len(ring) - 1))

    check("уплотнение режет длинные рёбра",
          dense[0] == (0.0, 0.0) and dense[-1] == (0.0, 0.0)
          and _ring_max(dense) <= 10.0 + 1e-9, f"{_ring_max(dense):.1f}°")
    check("короткие кольца уплотнение не трогает",
          vector.densify_ring([(1.0, 2.0), (3.0, 4.0), (1.0, 2.0)])
          == [(1.0, 2.0), (3.0, 4.0), (1.0, 2.0)])

    clipped_top = 90.0 - round((90.0 - 85.0) / 180.0 * NY) * 180.0 / NY

    def _seg_len(a, b) -> float:
        dlon = abs(b[0] - a[0])
        return math.hypot(min(dlon, 360.0 - dlon), abs(b[1] - a[1]))

    def _on_frame(pt) -> bool:
        return (abs(abs(pt[0]) - 180.0) < 1e-9
                or abs(abs(pt[1]) - clipped_top) < 1e-9)

    worst_interior = 0.0
    worst_frame = 0.0
    for _low, _high, polygons in isobands.build_bands(
            vector.clamp_latitudes(field, NX, NY, clamp_deg=85.0), NX, NY,
            band_levels(-4000.0, 4000.0, 1000.0), WIDTH, HEIGHT,
            tolerance_deg=0.08, step=1, fine_levels=(0.0,), lat_limit_deg=85.0):
        for polygon in polygons:
            for ring in polygon:
                for i in range(len(ring) - 1):
                    a, b = ring[i], ring[i + 1]
                    if _on_frame(a) and _on_frame(b):
                        worst_frame = max(worst_frame, _seg_len(a, b))
                    else:
                        worst_interior = max(worst_interior, _seg_len(a, b))
    check("внутренние рёбра колец не длиннее 10°",
          worst_interior <= 10.0 + 1e-9, f"{worst_interior:.1f}°")
    check("рёбра рамки и шва тоже уплотнены",
          worst_frame <= 10.0 + 1e-9, f"{worst_frame:.1f}°")

    # База-«стопка» ниже минимальной высоты — прямоугольник на всю карту:
    # без уплотнения это 360° по рамке и диагональ триангуляции через диск.
    deep = [[-7000.0] * 41 for _ in range(21)]
    deep_bands = isobands.build_bands(deep, 40, 20, [-10000.0, -5000.0, 0.0],
                                      WIDTH, HEIGHT, tolerance_deg=0.0,
                                      step=1, fine_levels=(),
                                      lat_limit_deg=85.0)
    check("база-заглушка — один полигон на всю карту",
          len(deep_bands[0][2]) == 1, f"{len(deep_bands[0][2])}")
    check("рёбра заглушки уплотнены",
          _ring_max(deep_bands[0][2][0][0]) <= 10.0 + 1e-9,
          f"{_ring_max(deep_bands[0][2][0][0]):.1f}°")

    small = PlanetParams(plates_min=12, plates_max=12, grid=(90, 45), band_step_m=1000.0, land_fraction=0.32)
    small_plates, small_field = solve_planet(seed, WIDTH, HEIGHT, small, "pcg32")
    svg_one, info_one = build_relief_svg(seed, small_plates, small_field, WIDTH, HEIGHT,
                                         "pcg32", small)
    svg_two, _info = build_relief_svg(seed, small_plates, small_field, WIDTH, HEIGHT,
                                      "pcg32", small)
    check("рельеф идемпотентен", svg_one == svg_two)
    # По умолчанию пояса рисуются изолиниями (полигоны); прямоугольники
    # остаются режимом совместимости.
    check("параметры записи в отчёт",
          info_one["bandGeometry"] == "isobands" and info_one["bandStepM"] == 1000.0
          and info_one["polygons"] > 0, str(info_one.get("bandGeometry")))

    rectangular = PlanetParams(plates_min=12, plates_max=12, grid=(90, 45),
                               band_step_m=1000.0, land_fraction=0.32,
                               band_geometry="rectangles")
    rect_svg, rect_info = build_relief_svg(seed, small_plates, small_field,
                                           WIDTH, HEIGHT, "pcg32", rectangular)
    check("режим прямоугольников сохранён",
          rect_info["bandGeometry"] == "rectangles" and rect_info["rectangles"] > 0
          and 'data-class="elevation-band"' in rect_svg,
          str(rect_info.get("bandGeometry")))
    check("сид и алгоритм записаны в документ",
          'data-rng="pcg32"' in svg_one and 'data-seed="0x5eed"' in svg_one)
    check("пояса размечены как elevation-band", 'data-class="elevation-band"' in svg_one)

    # Метрика берега должна считаться и на грубой сетке: длинные хорды здесь
    # неизбежны (клетка 3°), поэтому проверяется структура, а не качество.
    stats = vector.coast_statistics(vector.coastlines(small_field, 90, 45, WIDTH, HEIGHT))
    # Палитра высот — с Википедии (WikiProject Maps/Topographic maps):
    # зелёные низменности → бурые средние высоты → светлые вершины;
    # океан — светлый голубой у берега → насыщенный синий в глубине.
    def _rgb(h):
        from planetgen.svgout import _color_at

        color = _color_at(h).lstrip("#")
        return tuple(int(color[i:i + 2], 16) for i in (0, 2, 4))

    low = _rgb(200.0)
    mid = _rgb(1300.0)
    high = _rgb(2600.0)
    top = _rgb(6000.0)
    deep = _rgb(-3000.0)
    check("низ суши зелёный", low[1] > low[0], str(low))
    check("середина суши светло-оливковая",
          mid[0] > 180 and mid[1] > 190 and mid[2] < mid[1] - 20, str(mid))
    check("выше — бурый", high[0] > high[1] > high[2], str(high))
    check("вершины светлые", min(top) > 225, str(top))
    check("глубины синие", deep[2] > deep[0] + 50, str(deep))

    check("метрика берега считается",
          stats["segments"] > 20 and stats["maxChordDeg"] > 0.0, str(stats))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
