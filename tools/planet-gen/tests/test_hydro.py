"""Проверки воды: приоритетное затопление, озёра, сток.

Сетка маленькая и синтетическая: у неё известен ответ, поэтому проверка
содержательная, а не «функция не падает».
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import hydro  # noqa: E402

FAILED = []


def check(name: str, ok: bool, detail: str = "") -> None:
    if ok:
        print(f"[ok  ] {name}")
    else:
        FAILED.append(name)
        print(f"[fail] {name}" + (f" — {detail}" if detail else ""))


def bowl():
    """Чаша: центр на нуле, стены 100, в одной стене проём на 40.

    Вода должна заполнить центр до 40 и остановиться: выше — перелив.
    """
    nx = ny = 5
    field = [[100.0] * nx for _ in range(ny)]
    field[2][2] = -100.0   # дно впадины ниже уровня моря, но от моря отрезано
    field[1][2] = 40.0     # проём в северной стене: перелив на высоте 40
    for i in range(nx):
        field[0][i] = -10.0  # океан вдоль северного края
    return field, nx, ny


def main() -> int:
    field, nx, ny = bowl()
    fill = hydro.priority_flood(field, nx, ny)

    check("затопление не ниже собственной высоты",
          all(fill[j][i] >= field[j][i] - 1e-9 for j in range(ny) for i in range(nx)))

    check("впадина заполнена до перелива", abs(fill[2][2] - 40.0) < 1e-6,
          f"уровень {fill[2][2]} вместо 40")

    check("океан остаётся на уровне моря", abs(fill[0][0]) < 1e-6, f"уровень {fill[0][0]}")

    mask = hydro.ocean_mask(field, nx, ny)
    check("океаном считается только связная область",
          mask[0][0] and not mask[2][2], "впадина попала в океан")

    lakes = hydro.find_lakes(field, fill, nx, ny)
    check("найдено ровно одно озеро", len(lakes) == 1, f"найдено {len(lakes)}")
    if lakes:
        check("уровень озера равен переливу", abs(lakes[0]["level"] - 40.0) < 1e-6,
              f"уровень {lakes[0]['level']}")
        natural = lakes[0]["level"]

        capped = hydro.find_lakes(field, fill, nx, ny, depth_max_m=20.0)
        check("предел глубины опускает уровень",
              capped and abs(capped[0]["level"] - (capped[0]["bottom"] + 20.0)) < 1e-6,
              f"уровень {capped[0]['level'] if capped else '—'}")

        depth = lakes[0]["level"] - lakes[0]["bottom"]

        deep_only = hydro.find_lakes(field, fill, nx, ny, depth_min_m=depth + 1.0)
        check("порог минимальной глубины отсеивает мелкое",
              len(deep_only) == 0, f"найдено {len(deep_only)} при глубине {depth:.1f}")

        keep = hydro.find_lakes(field, fill, nx, ny, depth_min_m=depth - 1.0)
        check("порог минимальной глубины пропускает глубокое",
              len(keep) == 1, f"найдено {len(keep)}")

        unlimited = hydro.find_lakes(field, fill, nx, ny, depth_min_m=None, depth_max_m=None)
        check("по умолчанию ограничений нет",
              len(unlimited) == 1 and abs(unlimited[0]["level"] - natural) < 1e-9)

    cos_lat = [max(math.cos(math.radians(90.0 - 180.0 * j / (ny - 1))), 1e-6)
               for j in range(ny)]
    receiver, area = hydro.flow_directions(field, fill, nx, ny, cos_lat)
    check("сток ведёт вниз",
          all(receiver[j][i] < 0 or fill[receiver[j][i] // nx][receiver[j][i] % nx] <= fill[j][i] + 1e-9
              for j in range(ny) for i in range(nx)))
    steep = [[float(j) * 100.0 for _ in range(nx)] for j in range(ny)]
    steep_fill = hydro.priority_flood(steep, nx, ny)
    check("склон не создаёт озёр",
          len(hydro.find_lakes(steep, steep_fill, nx, ny)) == 0)

    flat = [[0.0] * nx for _ in range(ny)]
    flat_fill = hydro.priority_flood(flat, nx, ny)
    check("плоское поле не создаёт озёр",
          len(hydro.find_lakes(flat, flat_fill, nx, ny)) == 0)

    # На склоне вся вода собирается в нижнем ряду (j = 0, там ноль): так
    # проверяется накопление вниз по течению.
    _receiver, steep_area = hydro.flow_directions(steep, steep_fill, nx, ny, cos_lat)
    bottom = steep_area[0][nx // 2]
    check("водосбор накапливается вниз по течению", bottom > 2.0, f"площадь {bottom:.3f}")

    print()
    if FAILED:
        print(f"провалено: {len(FAILED)} — {', '.join(FAILED)}")
        return 1
    print("итого: всё прошло")
    return 0


if __name__ == "__main__":
    sys.exit(main())
