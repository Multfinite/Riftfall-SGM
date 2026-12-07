#!/usr/bin/env python3
"""Проверки шапок полюсов: диск картинки и его край.

Шапка рисуется отдельно от карты, поэтому проверяется главное: файл — это
PNG с прозрачным углом и непрозрачным центром, а цвет в центре совпадает с
поясом высоты полюса.

Запуск: python tests/test_poles.py
"""

from __future__ import annotations

import math
import pickle
import struct
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.poles import write_cap  # noqa: E402
from planetgen.svgout import _rgb, band_color  # noqa: E402
from planetgen import isobands, vector  # noqa: E402
from planetgen.bands import band_levels  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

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


def main() -> int:
    size = 64
    nx, ny = 72, 36
    # Поле-конус: от полюса вниз высота падает на 100 м на градус.
    field = [[2000.0 - 100.0 * (90.0 - (90.0 - 180.0 * j / ny))
              for _ in range(nx + 1)] for j in range(ny + 1)]
    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "pole.png"
        painted = write_cap(target, field, nx, ny, limit_deg=85.0, step_m=250.0,
                            north=True, size=size)
        check("диск шапки нарисован", painted > size * size // 2,
              f"пикселей {painted} из {size * size}")
        check("файл не пустой", target.stat().st_size > 100,
              f"{target.stat().st_size} байт")
        width, height, pixels = read_png(target)
        check("размер картинки как заказан", (width, height) == (size, size),
              f"{width}x{height}")

        def pixel(x: int, y: int):
            offset = (y * width + x) * 4
            return tuple(pixels[offset:offset + 4])

        center = pixel(size // 2, size // 2)
        corner = pixel(0, 0)
        check("угол прозрачный", corner[3] == 0, str(corner))
        check("центр непрозрачный", center[3] == 255, str(center))
        # Пиксель в центре попадает на 89,9°, а не ровно в полюс: пояс может
        # оказаться соседним снизу — обе полосы должны быть «сухопутными».
        allowed = {_rgb(band_color(2000.0)), _rgb(band_color(1750.0))}
        check("центр — пояс полюса", center[:3] in allowed,
              f"есть {center[:3]}, ждём один из {sorted(allowed)}")
        check("центр не вода", center[2] < 120, f"синий канал {center[2]}")
        edge = pixel(size // 2, 1)
        check("край — пояс последней широты", edge[:3] != center[:3],
              f"край {edge[:3]} совпал с полюсом {center[:3]}")

    # Непрерывность цвета на кромке: край текстуры сшит из той же строки поля,
    # что вектор на этой широте. Раньше текстура начиналась на 85°, а диск
    # на странице ложится на 84.5° — 16.8% кромки снимка 0x5eed не сходилось
    # по цвету, местами суша против воды.
    joint = PlanetParams()
    # Нахлёст полградуса от кромки вектора (FULLSPHERE-01: дефолт зажима 90°,
    # кромка шапки = clamp − overlap = 89.5°; смысл шва не изменился —
    # край текстуры сшит из той же строки поля, что вектор на этой широте).
    check("нахлёст шапки полградуса от кромки вектора",
          joint.pole_cap_overlap_deg == 0.5
          and abs(joint.pole_cap_limit_deg()
                  - (joint.vector_lat_clamp_deg - 0.5)) < 1e-9,
          f"limit={joint.pole_cap_limit_deg() if hasattr(joint, 'pole_cap_limit_deg') else '?'}")
    limit = joint.pole_cap_limit_deg()
    # Градиент по широте: на joint пояс 250, на 85° уже пояс 500 — старый край
    # (85°) здесь не сошёлся бы с вектором.
    gx, gy, grad = 72, 36, 600.0
    slope = [[grad * ((90.0 - 180.0 * j / gy) - 84.0) + 50.0
              + 20.0 * math.sin(math.radians(i * 360.0 / gx))
              for i in range(gx + 1)] for j in range(gy + 1)]
    levels = band_levels(-1000.0, 4000.0, 250.0)
    seam_bands = isobands.build_bands(
        vector.clamp_latitudes(slope, gx, gy, clamp_deg=limit), gx, gy, levels,
        360.0, 180.0, tolerance_deg=0.0, step=1, fine_levels=(),
        lat_limit_deg=limit)

    def band_at(lon: float, lat: float):
        best = None
        for low, _high, polygons in seam_bands:
            for polygon in polygons:
                for ring in polygon:
                    xs = [p[0] for p in ring]
                    if not (min(xs) <= lon <= max(xs)):
                        continue
                    inside = False
                    for k in range(len(ring) - 1):
                        x0, y0 = ring[k]
                        x1, y1 = ring[k + 1]
                        if (y0 > lat) != (y1 > lat):
                            if lon < x0 + (lat - y0) * (x1 - x0) / (y1 - y0):
                                inside = not inside
                    if inside:
                        inner = False
                        for hole in polygon[1:]:
                            hin = False
                            for k in range(len(hole) - 1):
                                x0, y0 = hole[k]
                                x1, y1 = hole[k + 1]
                                if (y0 > lat) != (y1 > lat):
                                    if lon < x0 + (lat - y0) * (x1 - x0) / (y1 - y0):
                                        hin = not hin
                            if hin:
                                inner = True
                                break
                        if not inner:
                            best = low
        return best

    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / "seam.png"
        cap_size = 128
        write_cap(target, slope, gx, gy, limit_deg=limit, step_m=250.0,
                  north=True, size=cap_size)
        _, _, px = read_png(target)
        depth = 90.0 - limit
        bad = 0
        total = 0
        for x in range(cap_size):
            u = (x + 0.5) / cap_size * 2.0 - 1.0
            v = (1 + 0.5) / cap_size * 2.0 - 1.0
            if math.hypot(u, v) > 1.0:
                continue
            off = (1 * cap_size + x) * 4
            if px[off + 3] != 255:
                continue
            lon = math.degrees(math.atan2(u, -v))
            lat = 90.0 - math.hypot(u, v) * depth
            tex_color = tuple(px[off:off + 3])
            vb = band_at(lon, lat)
            total += 1
            if vb is None or tex_color != _rgb(band_color(vb)):
                bad += 1
        check("край текстуры совпадает с вектором", total > 20 and bad == 0,
              f"расхождений {bad} из {total}")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
