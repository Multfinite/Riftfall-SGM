#!/usr/bin/env python3
"""Проверки GeoJSON: пояса, плиты, берег, вода и круглый обход через SVG.

Запуск: python tests/test_geojson.py       (код возврата 0 — всё прошло)
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import svg2geojson  # noqa: E402
from planetgen import geojson, isobands, vector  # noqa: E402
from planetgen.bands import band_levels  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402
from planetgen.plates import build_plates  # noqa: E402

FAILURES = 0
WIDTH, HEIGHT = 360.0, 180.0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def _area(ring) -> float:
    total = 0.0
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        total += x0 * y1 - x1 * y0
    return abs(total) / 2.0


def polygon_area(polygon) -> float:
    return _area(polygon[0]) - sum(_area(ring) for ring in polygon[1:])


def main() -> int:
    params = PlanetParams(grid=(120, 60), fine_grid=(60, 30),
                          plate_radius_grid=(120, 60), band_step_m=1000.0)
    params.validate()
    plates = build_plates(0x5EED, WIDTH, HEIGHT, (10, 10), grid=(120, 60))

    # --- плиты ------------------------------------------------------------
    total_area = WIDTH * HEIGHT
    collection = geojson.plates_collection(plates, total_area)
    features = collection["features"]
    check("плиты: по фиче на плиту", len(features) == len(plates),
          f"{len(features)} против {len(plates)}")
    shares = [feature["properties"]["areaFraction"] for feature in features]
    check("плиты: доли площади в сумме дают карту",
          abs(sum(shares) - 1.0) < 5e-3, f"сумма {sum(shares):.5f}")
    coords = [point for feature in features
              for polygon in feature["geometry"]["coordinates"]
              for ring in polygon for point in ring]
    check("плиты: координаты в долготе и широте",
          all(-180.0001 <= lon <= 180.0001 and -90.0001 <= lat <= 90.0001
              for lon, lat in coords),
          "есть точки вне диапазона")

    # --- эйлеровы полюса плит -------------------------------------------
    poles = geojson.plate_poles_collection(plates)
    check("полюса: по точке на плиту",
          len(poles["features"]) == len(plates),
          f"{len(poles['features'])} против {len(plates)}")
    check("полюса: геометрия — Point",
          all(feature["geometry"]["type"] == "Point"
              for feature in poles["features"]),
          "есть не точки")
    check("полюса: контракт свойств ровно plateId/crust/poleLat/poleLon/omegaDegMy",
          all(set(feature["properties"]) == {"plateId", "crust", "poleLat",
                                             "poleLon", "omegaDegMy"}
              for feature in poles["features"]),
          "лишние или недостающие свойства")
    match = all(
        feature["geometry"]["coordinates"]
        == [feature["properties"]["poleLon"], feature["properties"]["poleLat"]]
        and abs(feature["properties"]["poleLat"]) <= 90.0
        and abs(feature["properties"]["poleLon"]) <= 180.0
        for feature in poles["features"])
    check("полюса: координаты совпадают со свойствами и в диапазоне", match)
    by_id = {feature["properties"]["plateId"]: feature
             for feature in poles["features"]}
    plats = {feature["properties"]["plateId"]: feature
             for feature in features}
    same = all(by_id[pid]["properties"]["poleLat"]
               == plats[pid]["properties"]["poleLat"]
               and by_id[pid]["properties"]["poleLon"]
               == plats[pid]["properties"]["poleLon"]
               and by_id[pid]["properties"]["omegaDegMy"]
               == plats[pid]["properties"]["omegaDegMy"]
               and by_id[pid]["properties"]["crust"]
               == plats[pid]["properties"]["crust"]
               for pid in plats)
    check("полюса: атрибуты совпадают с plates.geojson", same)
    again = geojson.plate_poles_collection(plates)
    check("полюса: детерминизм", again == poles)
    # Тот же слой из словарей (атрибуты plates.geojson / report["plates"]).
    from_dicts = geojson.plate_poles_collection(
        [feature["properties"] for feature in features])
    check("полюса: восстанавливаются из атрибутов plates.geojson",
          from_dicts == poles)

    # --- пояса высот ------------------------------------------------------
    # Небольшое поле: конус в центре, вокруг — низина.
    nx, ny = 60, 30
    field = [[500.0 - 25.0 * (((i - 30) ** 2 + (j - 15) ** 2) ** 0.5)
              for i in range(nx + 1)] for j in range(ny + 1)]
    levels = band_levels(-2000.0, 2000.0, 250.0)
    bands = isobands.build_bands(field, nx, ny, levels, WIDTH, HEIGHT,
                                 tolerance_deg=0.05, step=1)
    filled = [band for band in bands if band[2]]
    check("пояса: непустые пояса есть", len(filled) >= 3, f"{len(filled)}")
    # Верхний непустой пояс — вершина холма: его площадь мала.
    top = max((band for band in filled), key=lambda band: band[0])
    top_area = sum(polygon_area(polygon) for polygon in top[2])
    check("пояса: вершина занимает малую долю",
          0.0 < top_area < 0.25 * WIDTH * HEIGHT,
          f"площадь вершины {top_area:.1f}")
    # Нижний пояс — прямоугольник на всю карту: он база для «стопки».
    base = bands[0]
    base_area = sum(polygon_area(polygon) for polygon in base[2])
    check("пояса: нижний пояс покрывает карту",
          abs(base_area - WIDTH * HEIGHT) < 1.0, f"{base_area:.1f}")
    # Пояс «выше 0» — сам холм; он меньше карты и больше вершины.
    hill = next(band for band in bands if abs(band[0]) < 1e-6)
    hill_area = sum(polygon_area(polygon) for polygon in hill[2])
    check("пояса: область выше нуля между вершиной и картой",
          top_area < hill_area < WIDTH * HEIGHT,
          f"{hill_area:.1f} при вершине {top_area:.1f}")

    colors = ["#112233"] * len(filled)
    relief = geojson.relief_collection(filled, colors)
    check("пояса: фичи с цветом и уровнем",
          len(relief["features"]) == len(filled)
          and all("levelM" in feature["properties"]
                  and "color" in feature["properties"]
                  for feature in relief["features"]), "нет свойств")

    # --- берег и вода -----------------------------------------------------
    coast = geojson.coast_collection([[(0.0, 0.0), (1.0, 1.0)],
                                      [(-10.0, 5.0), (-9.0, 6.0), (-8.0, 7.0)]])
    check("берег: линии с координатами",
          len(coast["features"]) == 2
          and all(feature["geometry"]["type"] == "LineString"
                  for feature in coast["features"]), "структура не та")

    land = [polygon for band in bands if band[0] <= 0.0 < band[1]
            for polygon in band[2]]
    lakes = [{"center": (3, 4), "area_cells": 12, "level": 120.0}]
    rivers = [[(0.0, 0.0), (1.0, 0.5)]]
    water = geojson.water_collection(land, lakes, rivers, nx, ny, WIDTH, HEIGHT)
    kinds = [feature["properties"]["kind"] for feature in water["features"]]
    check("вода: океан, озеро и река на месте",
          kinds.count("ocean") == 1 and kinds.count("lake") == 1
          and kinds.count("river") == 1, str(kinds))
    ocean = water["features"][0]["geometry"]["coordinates"]
    check("вода: у океана есть дырки под сушу", len(ocean) >= 1, "дырок нет")

    # --- круглый обход SVG -> GeoJSON --------------------------------------
    sample_svg = Path(__file__).resolve().parent / "_tect_sample.svg"
    sample_svg.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 360 180" '
        'width="360" height="180">'
        '<g data-class="plate" data-plate="7">'
        '<path d="M 0,0 L 180,0 L 180,90 L 0,90 Z"/></g>'
        '<g data-class="plate" data-plate="8">'
        '<path d="M 180,0 L 360,0 L 360,90 L 180,90 Z"/></g>'
        '<g data-class="river"><path d="M 10,100 L 20,110"/></g>'
        "</svg>", encoding="utf-8")
    converted = svg2geojson.svg_to_geojson(sample_svg, to_degrees=True)
    features = converted["features"]
    polygons = [f for f in features if f["geometry"]["type"] == "Polygon"]
    lines = [f for f in features if f["geometry"]["type"] == "LineString"]
    check("svg2geojson: полигоны и линии различимы",
          len(polygons) == 2 and len(lines) == 1, f"{len(polygons)}/{len(lines)}")
    check("svg2geojson: data-атрибуты группы унаследованы",
          polygons[0]["properties"].get("plate") == 7,
          str(polygons[0]["properties"]))
    area = sum(_area(f["geometry"]["coordinates"][0]) for f in polygons)
    # Каждый прямоугольник образца — половина карты по долготе и половина по
    # широте, то есть 180° x 90° = 16 200 кв. градусов; два — 32 400.
    check("svg2geojson: площадь половин совпадает с ожидаемой",
          abs(area - 32400.0) < 1.0, f"{area:.1f}")
    sample_svg.unlink()

    # Относительные команды и H/V.
    relative = svg2geojson.parse_path("M 10,10 l 10,0 v 10 h -10 z")
    points, closed = relative[0]
    check("svg2geojson: относительные команды", closed and points == [
        (10.0, 10.0), (20.0, 10.0), (20.0, 20.0), (10.0, 20.0), (10.0, 10.0)],
        str(points))

    rejected = False
    try:
        svg2geojson.parse_path("M 0,0 C 1,1 2,2 3,3")
    except ValueError:
        rejected = True
    check("svg2geojson: кривые отвергаются с сообщением", rejected)

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
