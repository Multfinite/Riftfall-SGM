#!/usr/bin/env python3
"""Проверки hillshade: детерминизм, диапазон, шов, полюса, освещение.

Запуск: python tests/test_hillshade.py
"""
from __future__ import annotations

import math
import struct
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.hillshade import (  # noqa: E402
    hillshade, pole_hillshade_rgba, shade_grid, smooth_shade,
    write_hillshade_png, write_pole_hillshades,
)
from planetgen.poles import _sample  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def read_gray(path: Path):
    data = path.read_bytes()
    pos, idat = 8, b""
    width = height = 0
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
        elif filter_type != 0:
            raise SystemExit(f"фильтр {filter_type} не поддержан тестом")
        pixels[row * stride:(row + 1) * stride] = line
        previous = line
    return width, height, pixels


def main() -> int:
    nx, ny = 144, 72
    # Холм с асимметрией: склоны в разные стороны по долготе и широте.
    field = [[900.0 + 500.0 * math.sin(math.radians(i * 360.0 / nx))
              + 320.0 * math.cos(math.radians(j * 180.0 / ny - 40.0))
              for i in range(nx + 1)] for j in range(ny + 1)]
    width, height = 256, 128
    light = (315.0, 45.0)

    first = hillshade(field, nx, ny, width, height, light)
    second = hillshade(field, nx, ny, width, height, light)
    check("детерминизм", first == second)
    check("размер растра", len(first) == width * height, str(len(first)))
    check("без NaN (целые 0..255)",
          all(isinstance(v, int) and 0 <= v <= 255 for v in first),
          "есть значение вне 0..255")

    values = list(first)
    lo, hi = min(values), max(values)
    check("диапазон использован широко", hi - lo > 60,
          f"{lo}…{hi}")
    dark = sum(1 for v in values if v < 200)
    bright = sum(1 for v in values if v > 215)
    mid = len(values) - dark - bright
    check("тень занимает не всё", dark < 0.9 * len(values),
          f"тень {dark}, свет {bright}, середина {mid}")
    check("тень занимает не ничего", dark > 0.02 * len(values),
          f"тень {dark} из {len(values)}")
    check("свет занимает не всё", bright < 0.9 * len(values),
          f"свет {bright} из {len(values)}")

    # Непрерывность через шов: пиксель у левого края и его сосед по ту сторону
    # (на правом краю) рисуются из общих узлов {nx-1, 0}: расхождение только от
    # квантования пикселя. Прямая проверка — сравнить шейдинг в общем узле.
    bad = 0
    for y in range(height):
        a = first[y * width]
        b = first[y * width + width - 1]
        if abs(a - b) > 40:
            bad += 1
    check("шейдинг непрерывен через шов", bad <= height // 4,
          f"скачков {bad} из {height}")

    # Полюсы: у полюса поле — линия, но шейдинг конечен и без деления на ноль.
    top = list(first[:width])
    bottom = list(first[(height - 1) * width:])
    check("строка у полюса конечна и непуста",
          any(top) and any(bottom) and 0 <= min(top) and max(top) <= 255,
          "пустые/нулевые строки")

    # Освещение: поворот азимута на 180° меняет знак склона.
    flipped = hillshade(field, nx, ny, width, height, (135.0, 45.0))
    anti = sum(abs(a - b) for a, b in zip(first, flipped)) / len(first)
    check("азимут 180° инвертирует свет", anti > 5.0,
          f"средняя разница {anti:.1f}")
    zenith_high = hillshade(field, nx, ny, width, height, (315.0, 90.0))
    mean_high = sum(zenith_high) / len(zenith_high)
    mean_low = sum(first) / len(first)
    check("зенит 90° темнее косого", mean_high < mean_low - 40.0,
          f"{mean_high:.1f} против {mean_low:.1f}")

    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "hs.png"
        size = write_hillshade_png(target, field, nx, ny, width, height, light)
        w2, h2, px = read_gray(target)
        check("PNG записан нужного размера", (w2, h2) == (width, height),
              f"{w2}x{h2}")
        check("PNG серый и совпадает с расчётом",
              bytes(px[0::4]) == first and bytes(px[3::4]) == b"\xff" * (width * h2),
              "каналы разошлись")
        check("файл записан", size == target.stat().st_size and size > 1000,
              f"{size} байт")

    # --- Тени полярных шапок ---
    # Шапка рисуется отдельным диском поверх карты, поэтому проверяется её
    # собственная геометрия (центр/край/углы), привязка к полю тени и знак
    # света против обычного растрового hillshade.
    shade = smooth_shade(shade_grid(field, nx, ny, light), nx, ny, 1)
    limit = 84.5
    cap_size = 64
    cap = pole_hillshade_rgba(shade, nx, ny, limit_deg=limit, north=True,
                              size=cap_size)
    check("тень шапки: RGBA нужного размера", len(cap) == cap_size * cap_size * 4,
          str(len(cap)))
    check("тень шапки: детерминизм",
          cap == pole_hillshade_rgba(shade, nx, ny, limit_deg=limit, north=True,
                                     size=cap_size))

    def cap_pixel(buffer, x: int, y: int):
        offset = (y * cap_size + x) * 4
        return tuple(buffer[offset:offset + 4])

    center = cap_pixel(cap, cap_size // 2, cap_size // 2)
    corner = cap_pixel(cap, 0, 0)
    rim = cap_pixel(cap, cap_size // 2, 0)
    outside = cap_pixel(cap, 0, cap_size // 8)
    check("тень шапки: центр непрозрачный", center[3] == 255, str(center))
    check("тень шапки: угол прозрачный", corner[3] == 0, str(corner))
    check("тень шапки: диск непрозрачен до края", rim[3] == 255, str(rim))
    check("тень шапки: вне диска прозрачно", outside[3] == 0, str(outside))
    check("тень шапки: серый канал", center[0] == center[1] == center[2],
          str(center))

    # Ориентация диска: верх — нулевой меридиан, дальше по часовой стрелке.
    # Поле тени задаётся прямо: ярко на lon 0, темно на lon 180.
    oriented = []
    for _ in range(ny + 1):
        row = [0.5 + 0.45 * math.cos(math.radians(-180.0 + 360.0 * i / nx))
               for i in range(nx)]
        oriented.append(row + [row[0]])
    oriented_cap = pole_hillshade_rgba(oriented, nx, ny, limit_deg=limit,
                                       north=True, size=cap_size)
    top = cap_pixel(oriented_cap, cap_size // 2, 0)[0]
    bottom = cap_pixel(oriented_cap, cap_size // 2, cap_size - 1)[0]
    right = cap_pixel(oriented_cap, cap_size - 1, cap_size // 2)[0]
    left = cap_pixel(oriented_cap, 0, cap_size // 2)[0]
    check("тень шапки: верх — lon 0", top > 200, f"серый {top}")
    check("тень шапки: низ — lon 180", bottom < 55, f"серый {bottom}")
    check("тень шапки: справа lon 90, слева lon -90",
          abs(right - 128) <= 16 and abs(left - 128) <= 16,
          f"справа {right}, слева {left}")

    # Пиксель диска выбирается по той же формуле, что у `write_cap`; значение
    # должно совпасть с полем тени в этой точке (север — lat, юг -lat).
    depth = 90.0 - limit
    south_cap = pole_hillshade_rgba(shade, nx, ny, limit_deg=limit,
                                    north=False, size=cap_size)
    bad_north = bad_south = 0
    for lon, lat in ((0.0, 86.0), (120.0, 87.0), (-75.0, 85.0),
                     (180.0, 88.0), (45.0, 89.0)):
        radius = (90.0 - lat) / depth
        u = radius * math.sin(math.radians(lon))
        v = -radius * math.cos(math.radians(lon))
        x = min(cap_size - 1, max(0, int(round((u + 1.0) * 0.5 * cap_size - 0.5))))
        y = min(cap_size - 1, max(0, int(round((v + 1.0) * 0.5 * cap_size - 0.5))))
        # Сверяемся с центром выбранного пикселя: он и есть точка выборки.
        cu = (x + 0.5) / cap_size * 2.0 - 1.0
        cv = (y + 0.5) / cap_size * 2.0 - 1.0
        pixel_radius = math.hypot(cu, cv)
        pixel_lat = 90.0 - pixel_radius * depth
        pixel_lon = math.degrees(math.atan2(cu, -cv))
        north_value = int(round(_sample(shade, nx, ny, pixel_lon, pixel_lat) * 255.0))
        south_value = int(round(_sample(shade, nx, ny, pixel_lon, -pixel_lat) * 255.0))
        if abs(cap_pixel(cap, x, y)[0] - north_value) > 1:
            bad_north += 1
        if abs(cap_pixel(south_cap, x, y)[0] - south_value) > 1:
            bad_south += 1
    check("тень шапки: север следует полю тени", bad_north == 0,
          f"расхождений {bad_north} из 5")
    check("тень шапки: юг следует полю с -lat", bad_south == 0,
          f"расхождений {bad_south} из 5")

    # Знак света на контрольных точках: тот же склон, что у растрового
    # hillshade, должен давать ту же сторону — свет или тень.
    basic_w, basic_h = 360, 180
    basic = hillshade(field, nx, ny, basic_w, basic_h, light)
    mismatched = []
    for lon, lat in ((0.0, 86.0), (120.0, 87.0), (-75.0, 85.0),
                     (180.0, 85.5), (45.0, 88.0)):
        radius = (90.0 - lat) / depth
        u = radius * math.sin(math.radians(lon))
        v = -radius * math.cos(math.radians(lon))
        x = int((u + 1.0) * 0.5 * cap_size)
        y = int((v + 1.0) * 0.5 * cap_size)
        pole_gray = cap_pixel(cap, x, y)[0]
        px = min(basic_w - 1, int((lon + 180.0) / 360.0 * basic_w))
        py = min(basic_h - 1, int((90.0 - lat) / 180.0 * basic_h))
        basic_gray = basic[py * basic_w + px]
        if (pole_gray >= 128) != (basic_gray >= 128):
            mismatched.append((lon, lat, pole_gray, basic_gray))
    check("тень шапки: знак света как у hillshade", not mismatched,
          str(mismatched))

    with tempfile.TemporaryDirectory() as folder:
        info = write_pole_hillshades(Path(folder), shade, nx, ny,
                                     limit_deg=limit, size=cap_size, light=light)
        check("тень шапок: в отчёте обе", set(info) == {"north", "south"},
              str(sorted(info)))
        for name in ("north", "south"):
            entry = info[name]
            target = Path(entry["file"])
            w3, h3, px3 = read_gray(target)
            check(f"тень шапки {name}: файл {cap_size}x{cap_size}",
                  (w3, h3) == (cap_size, cap_size), f"{w3}x{h3}")
            check(f"тень шапки {name}: байты в отчёте",
                  entry["bytes"] == target.stat().st_size and entry["bytes"] > 0,
                  f"{entry['bytes']} против {target.stat().st_size}")
            check(f"тень шапки {name}: размер и предел в отчёте",
                  entry["size"] == [cap_size, cap_size]
                  and entry["limitLatDeg"] == limit
                  and entry["light"] == [315.0, 45.0], str(entry))
        check("тень шапки: файл совпадает с расчётом",
              bytes(read_gray(Path(info["north"]["file"]))[2][0::4]) == bytes(cap[0::4]),
              "каналы разошлись")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
