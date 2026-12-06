#!/usr/bin/env python3
"""Проверки генератора: идемпотентность по сиду и покрытие карты плитами.

Запуск: python tests/test_plates.py        (код возврата 0 — всё прошло)
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.cli import build_tectonics_svg, coverage  # noqa: E402
from planetgen.plates import build_plates, trace_outlines  # noqa: E402
from planetgen.rng import algorithms, create  # noqa: E402
from planetgen import vector  # noqa: E402

WIDTH, HEIGHT = 360.0, 180.0
FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def main() -> int:
    seed = 0x5EED
    first = build_plates(seed, WIDTH, HEIGHT, 12)
    second = build_plates(seed, WIDTH, HEIGHT, 12)

    svg_first = build_tectonics_svg(seed, first, WIDTH, HEIGHT)
    svg_second = build_tectonics_svg(seed, second, WIDTH, HEIGHT)
    check("один сид — побайтово одинаковый SVG", svg_first == svg_second)

    other = build_plates(seed ^ 1, WIDTH, HEIGHT, 12)
    check("другой сид — другой SVG", build_tectonics_svg(seed ^ 1, other, WIDTH, HEIGHT) != svg_first)

    total = WIDTH * HEIGHT
    covered = sum(plate.area() for plate in first)
    check("суммарная площадь плит равна площади карты", abs(covered / total - 1.0) < 1e-4,
          f"отношение {covered / total:.9f}")

    result = coverage(first, WIDTH, HEIGHT, samples=60)
    check("каждая точка принадлежит ровно одной плите", result["fraction"] >= 0.999,
          f"доля {result['fraction']:.4f}, вне плит {result['missing']}")

    check("у каждой плиты есть геометрия",
          all(plate.cells for plate in first),
          "плита без ячеек")

    check("полюс каждой плиты в допустимых пределах",
          all(-90.0 <= p.pole_lat <= 90.0 and -180.0 <= p.pole_lon <= 180.0 for p in first))

    check("скорости плит в тектоническом диапазоне",
          all(0.05 <= abs(p.omega_deg_my) <= 0.60 for p in first),
          str([round(p.omega_deg_my, 3) for p in first]))

    crusts = {plate.crust for plate in first}
    check("есть плиты обоих типов коры", {"continental", "oceanic"} <= crusts, str(crusts))

    check("в SVG есть разметка классов и полюсов",
          'data-class="plate"' in svg_first and "data-omega-deg-my" in svg_first)

    check("в реестре есть оба алгоритма",
          {"pcg32", "splitmix64"} <= set(algorithms()), str(algorithms()))

    try:
        create(seed, "plates", "no-such-algorithm")
        check("неизвестный алгоритм отвергается", False, "исключения не было")
    except ValueError:
        check("неизвестный алгоритм отвергается", True)

    mixed_svg = build_tectonics_svg(seed, build_plates(seed, WIDTH, HEIGHT, 12, "pcg32"),
                                    WIDTH, HEIGHT, "pcg32")
    split_svg = build_tectonics_svg(seed, build_plates(seed, WIDTH, HEIGHT, 12, "splitmix64"),
                                    WIDTH, HEIGHT, "splitmix64")
    check("разные алгоритмы дают разные карты", mixed_svg != split_svg)
    check("каждый алгоритм воспроизводим",
          split_svg == build_tectonics_svg(seed, build_plates(seed, WIDTH, HEIGHT, 12, "splitmix64"),
                                           WIDTH, HEIGHT, "splitmix64"))
    check("сид и алгоритм записаны в документ",
          'data-rng="splitmix64"' in split_svg and 'data-seed="0x5eed"' in split_svg)

    # --- контуры плит по настоящим границам --------------------------------

    grid = [[0 if (i < 20 and j < 10) else 1 if i >= 20 and j < 10
             else 2 if i < 20 else 3 for i in range(40)] for j in range(20)]
    outlines = trace_outlines(grid, 4, WIDTH, HEIGHT, 7, 37)
    check("контур трассируется для каждой плиты", all(outlines), str([len(o) for o in outlines]))
    closed = all(piece[0] == piece[-1] for outline in outlines for piece in outline)
    check("контуры замкнуты", closed)
    sizes = [len(piece) for outline in outlines for piece in outline]
    check("точек в трассированном контуре в пределах", 3 <= min(sizes) and max(sizes) <= 37,
          f"точек {min(sizes)}..{max(sizes)}")

    # Метрика угловатости: прямая линия — плохо, зигзаг — хорошо.
    straight = [[(float(i) * 5.0, 0.0) for i in range(20)]]
    zigzag = [[(float(i) * 2.0, 0.0 if i % 2 else 1.0) for i in range(20)]]
    check("метрика угловатости видит прямую линию",
          vector.coast_statistics(straight)["over3Deg"] > 50.0,
          str(vector.coast_statistics(straight)))
    check("метрика угловатости не считает зигзаг прямым",
          vector.coast_statistics(zigzag)["over3Deg"] < 50.0,
          str(vector.coast_statistics(zigzag)))

    # --- параметры плит: число, точки контура, разброс площадей, шапки -------

    small = build_plates(seed, WIDTH, HEIGHT, (7, 9), points_range=(3, 5))
    check("число плит берётся из диапазона",
          7 <= len(small) <= 9, f"плит {len(small)}")
    check("диапазон числа воспроизводим",
          len(build_plates(seed, WIDTH, HEIGHT, (7, 9), points_range=(3, 5))) == len(small))

    exact = build_plates(seed, WIDTH, HEIGHT, 15)
    check("точное число плит: min == max", len(exact) == 15, f"плит {len(exact)}")

    points = [max((len(piece) for piece in (plate.outline or plate.cells)), default=0)
              for plate in exact]
    check("точек в контуре не меньше запрошенного",
          min(points) >= 7 and max(points) <= 37 + 4,
          f"точек {min(points)}..{max(points)}")
    check("углы ячейки сохраняются: точек не меньше трёх",
          all(len(piece) >= 3 for plate in exact for piece in plate.cells))

    # Радиус задаёт целевой размер: узкий диапазон — ровные плиты,
    # широкий — заметный разброс. Форму даёт сферический Вороной.
    equal = build_plates(seed, WIDTH, HEIGHT, 20, radius_range=(10.0, 10.0),
                         grid=(180, 90))
    equal_areas = [plate.area() for plate in equal]
    equal_ratio = max(equal_areas) / min(equal_areas)
    check("узкий диапазон радиусов — ровные площади", equal_ratio <= 5.0,
          f"отношение {equal_ratio:.2f}")

    spread = build_plates(seed, WIDTH, HEIGHT, 20, radius_range=(4.0, 26.0),
                          grid=(180, 90))
    spread_areas = [plate.area() for plate in spread]
    spread_ratio = max(spread_areas) / min(spread_areas)
    check("широкий диапазон радиусов даёт разброс", spread_ratio > equal_ratio,
          f"отношение {spread_ratio:.2f} против {equal_ratio:.2f}")

    # Площади считаются на сфере: сумма равна площади карты.
    spherical = build_plates(seed, WIDTH, HEIGHT, 24, grid=(180, 90))
    spherical_total = sum(plate.area() for plate in spherical) / (WIDTH * HEIGHT)
    check("сферические площади нормированы на карту",
          abs(spherical_total - 1.0) < 5e-3, f"отношение {spherical_total:.6f}")

    caps = build_plates(seed, WIDTH, HEIGHT, 12, north_pole=True, south_pole=True,
                        cap_crust=("land", "water"), grid=(180, 90))
    poles = [plate.seed_point for plate in caps]
    check("плита северного полюса стоит в полюсе",
          any(abs(y) < 1e-9 for _x, y in poles), str(poles[:2]))
    check("плита южного полюса стоит в полюсе",
          any(abs(y - HEIGHT) < 1e-9 for _x, y in poles), str(poles[:2]))
    cap_cover = coverage(caps, WIDTH, HEIGHT, samples=60)
    check("шапки не ломают покрытие", cap_cover["fraction"] >= 0.999,
          f"доля {cap_cover['fraction']:.4f}, вне {cap_cover['missing']}")
    cap_areas = [plate.area() for plate in caps]
    check("площадь плит с шапками равна карте",
          abs(sum(cap_areas) / (WIDTH * HEIGHT) - 1.0) < 5e-3,
          f"отношение {sum(cap_areas) / (WIDTH * HEIGHT):.6f}")
    check("шапка берёт кору по заказу владельца",
          caps[0].crust == "continental" and caps[1].crust == "oceanic",
          f"{caps[0].crust}, {caps[1].crust}")
    check("у шапки своя высота или глубина",
          caps[0].mean_height_m > 0 and caps[1].mean_height_m < 0,
          f"{caps[0].mean_height_m:.0f}, {caps[1].mean_height_m:.0f}")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
