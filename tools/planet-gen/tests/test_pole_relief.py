#!/usr/bin/env python3
"""Проверки капа из field+shade: пояса band_color и тень до полюса.

Запуск: python tests/test_pole_relief.py
"""

from __future__ import annotations

import json
import math
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.poles import _cap_rgba, write_cap_relief  # noqa: E402
from planetgen.svgout import _rgb, band_color  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def pixel(buf, size: int, x: int, y: int):
    offset = (y * size + x) * 4
    return tuple(buf[offset:offset + 4])


def main() -> int:
    size = 64
    nx, ny = 72, 36
    # Конус: у полюса 2000 м, у кромки 84.5 градуса - 500 м.
    field = [[2000.0 - 100.0 * j * 180.0 / ny for _ in range(nx + 1)]
             for j in range(ny + 1)]
    shade = [[0.5 for _ in range(nx + 1)] for _ in range(ny + 1)]

    plain, painted = _cap_rgba(field, nx, ny, 84.5, 250.0, True, size)
    shaded, shaded_painted = _cap_rgba(
        field, nx, ny, 84.5, 250.0, True, size,
        shade=shade, shade_alpha=0.45)
    check("кап закрашен", painted > size * size // 2, f"{painted} пикселей")
    check("тень не меняет покрытие", painted == shaded_painted,
          f"{painted} / {shaded_painted}")

    center = pixel(plain, size, size // 2, size // 2)
    shaded_center = pixel(shaded, size, size // 2, size // 2)
    allowed = {_rgb(band_color(2000.0)), _rgb(band_color(1750.0))}
    check("без тени цвет - пояс band_color", center[:3] in allowed,
          f"{center[:3]} / {sorted(allowed)}")
    check("тень доходит до полюса",
          all(0 < shaded_center[k] < center[k] for k in range(3)),
          f"{shaded_center[:3]} против {center[:3]}")
    check("центр непрозрачен до и после тени",
          center[3] == 255 and shaded_center[3] == 255,
          f"{center} / {shaded_center}")

    # По радиусу должны сменяться пояса - изогипсы внутри растра.
    colors = set()
    for radius in range(0, size // 2, 2):
        colors.add(pixel(shaded, size, size // 2, size // 2 - radius)[:3])
    check("в капе несколько поясов высот", len(colors) >= 3,
          f"цветов {len(colors)}")

    # Разная яркость shade должна давать разный цвет в одной точке капа.
    dark = [[0.2 for _ in range(nx + 1)] for _ in range(ny + 1)]
    bright = [[0.9 for _ in range(nx + 1)] for _ in range(ny + 1)]
    dark_cap, _ = _cap_rgba(field, nx, ny, 84.5, 250.0, True, size,
                            shade=dark, shade_alpha=0.45)
    bright_cap, _ = _cap_rgba(field, nx, ny, 84.5, 250.0, True, size,
                              shade=bright, shade_alpha=0.45)
    center_x, center_y = size // 2, size // 2 - 8
    d = pixel(dark_cap, size, center_x, center_y)
    b = pixel(bright_cap, size, center_x, center_y)
    check("яркость shade управляет тенью", all(d[k] < b[k] for k in range(3)),
          f"{d[:3]} против {b[:3]}")

    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "pole-north.png"
        written = write_cap_relief(target, field, shade, nx, ny, 84.5, 250.0,
                                   north=True, size=size)
        check("write_cap_relief пишет PNG", written > 100,
              f"{written} байт")

    snapshot = (Path(__file__).resolve().parents[1] / "snapshots"
                / "seed-5eed-geojson" / "report.json")
    if snapshot.exists():
        report = json.loads(snapshot.read_text(encoding="utf-8"))
        info = report.get("poleRelief") or {}
        check("отчёт: кап из field+shade", info.get("source") == "field+shade",
              str(info))
        check("отчёт: шаг поясов 250 м", info.get("bandStepM") == 250.0,
              str(info.get("bandStepM")))
        check("отчёт: обе шапки", set(info) >= {"north", "south"},
              str(sorted(info)))
    else:
        print("[skip] нет report.json снимка")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
