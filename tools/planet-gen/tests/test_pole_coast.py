#!/usr/bin/env python3
"""Проверки обводок шапок полюсов: геометрия, цвет, прозрачность, отчёт.

Обводка — азимутальная текстура береговой линии 1:1 с `poles.write_cap`:
центр — полюс, верх — нулевой меридиан, дальше по часовой (+долгота),
край диска — `limit_deg`. Источник — `maps/coast.geojson`.

Запуск: python tests/test_pole_coast.py
"""
from __future__ import annotations

import math
import struct
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.poles import (  # noqa: E402
    COAST_RGB,
    coast_cap_rgba,
    write_coast_cap,
    write_pole_coasts,
)

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def read_png(path: Path):
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit("это не PNG")
    pos = 8
    idat = b""
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width = int.from_bytes(chunk[0:4], "big")
            height = int.from_bytes(chunk[4:8], "big")
        elif kind == b"IDAT":
            idat += chunk
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 4
    pixels = bytearray(height * stride)
    previous = bytearray(stride)
    pointer = 0
    for row in range(height):
        filter_type = raw[pointer]
        pointer += 1
        line = bytearray(raw[pointer:pointer + stride])
        pointer += stride
        if filter_type == 1:
            for i in range(4, stride):
                line[i] = (line[i] + line[i - 4]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filter_type != 0:
            raise SystemExit(f"фильтр {filter_type} не поддержан тестом")
        pixels[row * stride:(row + 1) * stride] = line
        previous = line
    return width, height, pixels


def pixel(buffer, size: int, x: int, y: int):
    offset = (y * size + x) * 4
    return tuple(buffer[offset:offset + 4])


def main() -> int:
    size = 128
    limit = 84.5
    coast = (0xE8, 0xEF, 0xE6)
    check("цвет берега как у векторного слоя",
          COAST_RGB == coast, str(COAST_RGB))

    # Меридиан lon 0 от кромки до полюса: вертикальная линия по центру вверх.
    meridian = [[(0.0, 84.5 + i * 0.5) for i in range(12)]]
    cap = coast_cap_rgba(meridian, limit_deg=limit, north=True, size=size)
    check("диск RGBA нужного размера", len(cap) == size * size * 4,
          str(len(cap)))
    check("детерминизм",
          cap == coast_cap_rgba(meridian, limit_deg=limit, north=True,
                                size=size))
    top = pixel(cap, size, size // 2, 2)
    middle = pixel(cap, size, size // 2, size // 4)
    check("меридиан lon 0 — линия вверх от центра",
          top[:3] == coast and top[3] == 255
          and middle[:3] == coast and middle[3] == 255,
          f"верх {top}, середина {middle}")
    side = pixel(cap, size, size // 4, size // 4)
    check("вне линии фон прозрачный", side[3] == 0, str(side))
    corner = pixel(cap, size, 0, 0)
    check("угол прозрачный", corner[3] == 0, str(corner))

    # Ориентация: lon 90 — вправо, lon 180 — вниз, lon -90 — влево.
    east = coast_cap_rgba([[(90.0, 84.5 + i * 0.5) for i in range(12)]],
                          limit_deg=limit, north=True, size=size)
    south_line = coast_cap_rgba([[(180.0, 84.5 + i * 0.5) for i in range(12)]],
                                limit_deg=limit, north=True, size=size)
    west = coast_cap_rgba([[(-90.0, 84.5 + i * 0.5) for i in range(12)]],
                          limit_deg=limit, north=True, size=size)
    check("lon 90 — линия вправо от центра",
          pixel(east, size, size - 3, size // 2)[3] == 255,
          str(pixel(east, size, size - 3, size // 2)))
    check("lon 180 — линия вниз от центра",
          pixel(south_line, size, size // 2, size - 3)[3] == 255,
          str(pixel(south_line, size, size // 2, size - 3)))
    check("lon -90 — линия влево от центра",
          pixel(west, size, 2, size // 2)[3] == 255,
          str(pixel(west, size, 2, size // 2)))

    # Юг: широты с минусом ложатся на тот же диск.
    south_cap = coast_cap_rgba(
        [[(0.0, -(84.5 + i * 0.5)) for i in range(12)]],
        limit_deg=limit, north=False, size=size)
    check("южная шапка выбирает -lat тем же диском", south_cap == cap)
    wrong = coast_cap_rgba(
        [[(0.0, -(84.5 + i * 0.5)) for i in range(12)]],
        limit_deg=limit, north=True, size=size)
    check("северная шапка южный берег не рисует",
          all(b == 0 for b in wrong[3::4]))

    # Ширина ~2px: поперечник радиальной линии — 2–3 пикселя.
    row = size // 4
    painted = [x for x in range(size)
               if pixel(cap, size, x, row)[3] == 255]
    check("ширина линии около двух пикселей", 2 <= len(painted) <= 4,
          f"закрашено {len(painted)}: {painted}")
    check("цвет линии #e8efe6",
          all(pixel(cap, size, x, row)[:3] == coast for x in painted),
          "чужой цвет в линии")

    # Пустой берег — полностью прозрачная, но валидная текстура.
    empty = coast_cap_rgba([], limit_deg=limit, north=True, size=size)
    check("пустой берег — вся альфа ноль",
          len(empty) == size * size * 4 and all(b == 0 for b in empty[3::4]))

    # Файл: размер, совпадение с расчётом, байты в отчёте.
    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "coast.png"
        written = write_coast_cap(target, meridian, limit_deg=limit,
                                  north=True, size=size)
        width, height, px = read_png(target)
        check("PNG записан нужного размера", (width, height) == (size, size),
              f"{width}x{height}")
        check("PNG совпадает с расчётом", bytes(px) == bytes(cap),
              "каналы разошлись")
        check("возвращены байты файла",
              written == target.stat().st_size and written > 100,
              f"{written} против {target.stat().st_size}")

    with tempfile.TemporaryDirectory() as folder:
        info = write_pole_coasts(Path(folder), meridian, limit_deg=limit,
                                 size=size)
        check("в отчёте обе шапки", set(info) == {"north", "south"},
              str(sorted(info)))
        for name in ("north", "south"):
            entry = info[name]
            target = Path(entry["file"])
            width, height, _ = read_png(target)
            check(f"шапка {name}: файл {size}x{size}",
                  (width, height) == (size, size), f"{width}x{height}")
            check(f"шапка {name}: байты, размер, кромка, цвет, ширина",
                  entry["bytes"] == target.stat().st_size
                  and entry["size"] == [size, size]
                  and entry["limitLatDeg"] == limit
                  and entry["color"] == "#e8efe6"
                  and entry["lineWidthPx"] == 2, str(entry))
        north_px = read_png(Path(info["north"]["file"]))[2]
        south_px = read_png(Path(info["south"]["file"]))[2]
        check("север пишет северный берег, юг — пустой диск",
              any(b == 255 for b in north_px[3::4])
              and all(b == 0 for b in south_px[3::4]))

    # Реальные данные снимка: берег есть только у кромки (вектор обрезан
    # по 85°), центр диска пустой, обе шапки непустые.
    snapshot = (Path(__file__).resolve().parents[1] / "snapshots"
                / "seed-5eed-geojson" / "maps" / "coast.geojson")
    if not snapshot.exists():
        print("[skip] нет coast.geojson снимка")
    else:
        import json

        features = json.loads(snapshot.read_text(encoding="utf-8"))["features"]
        lines = [feature["geometry"]["coordinates"] for feature in features
                 if feature["geometry"]["type"] == "LineString"]
        check("в снимке есть береговые линии", len(lines) > 100,
              f"линий {len(lines)}")
        for name, is_north in (("north", True), ("south", False)):
            disc = coast_cap_rgba(lines, limit_deg=limit, north=is_north,
                                  size=256)
            painted = sum(1 for b in disc[3::4] if b == 255)
            check(f"шапка {name}: берег виден на диске", painted > 10,
                  f"пикселей {painted}")
        # Регрессия лучей из центра: линия на полюсе рвётся (см. poles.py),
        # поэтому в центральной области диска (радиус <= 8% size) берега нет,
        # а кольцо ниже кромки остаётся непустым (проверка выше).
        for name, is_north in (("north", True), ("south", False)):
            disc = coast_cap_rgba(lines, limit_deg=limit, north=is_north,
                                  size=256)
            center = radius = 0
            for y in range(256):
                for x in range(256):
                    if math.hypot(x + 0.5 - 128, y + 0.5 - 128) <= 0.08 * 256:
                        radius += 1
                        if disc[(y * 256 + x) * 4 + 3] == 255:
                            center += 1
            check(f"шапка {name}: лучей из центра нет "
                  f"(доля {center}/{radius})",
                  center / radius < 0.005,
                  f"закрашено {center} из {radius}")
        south_disc = coast_cap_rgba(lines, limit_deg=limit, north=False,
                                    size=256)
        check("шапка south: центр пустой — южный полюс свободен",
              pixel(south_disc, 256, 128, 128)[3] == 0,
              str(pixel(south_disc, 256, 128, 128)))
        # Кромка диска совпадает с кромкой текстуры рельефа: точка (lon, 84.5)
        # ложится на окружность radius=1 — проверяем пиксель у края.
        edge = coast_cap_rgba(lines, limit_deg=limit, north=True, size=256)
        ring = 0
        for lon in [i * 5.0 for i in range(72)]:
            theta = math.radians(lon)
            x = int(round((math.sin(theta) + 1.0) * 0.5 * 256 - 0.5))
            y = int(round((-math.cos(theta) + 1.0) * 0.5 * 256 - 0.5))
            if 0 <= x < 256 and 0 <= y < 256 \
                    and pixel(edge, 256, x, y)[3] == 255:
                ring += 1
        check("берег доходит до кромки диска", ring > 0,
              f"точек на кромке {ring}")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
