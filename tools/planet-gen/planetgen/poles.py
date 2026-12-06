"""Полярные шапки картинкой: рельеф в тех широтах, которых не рисует проекция.

Web-Mercator обрывается на ±85,05°, поэтому всё, что выше, в вектор не попадает.
Синтезировать шапку кольцами и градиентами — значит рисовать «мишень» поверх
планеты. Здесь шапка считается по тому же полю высот, что и карта, и
раскладывается в азимутальную проекцию с полюсом в центре: страница натягивает
готовый диск на спроецированный край шапки, и рельеф выглядит рельефом.
"""

from __future__ import annotations

import math
import struct
import zlib
from pathlib import Path

from .svgout import _rgb, band_color

# Цвет береговой линии на шапках — тот же, что у векторного слоя `coast`
# на странице (`#e8efe6`): контур поверх шапки совпадает с контуром на карте.
COAST_RGB = (0xE8, 0xEF, 0xE6)


def _project_cap(lon: float, lat: float, depth: float, size: int):
    """Точка lon/lat → пиксельные координаты диска (`write_cap` наоборот).

    Прямое отображение `write_cap`: `u = (col+0.5)/size*2−1`,
    `lat = 90−hypot(u,v)*depth`, `lon = atan2(u,−v)`. Здесь инверсия:
    `radius = (90−lat)/depth`, `u = radius*sin(lon)`, `v = −radius*cos(lon)`.
    """
    radius = (90.0 - lat) / depth
    theta = math.radians(lon)
    u = radius * math.sin(theta)
    v = -radius * math.cos(theta)
    return (u + 1.0) * 0.5 * size - 0.5, (v + 1.0) * 0.5 * size - 0.5


def coast_cap_rgba(lines, *, limit_deg: float = 84.5, north: bool = True,
                   size: int = 1024, line_width_px: int = 2,
                   color: tuple[int, int, int] = COAST_RGB) -> bytearray:
    """Азимутальный диск береговой линии `size × size`, RGBA.

    Геометрия совпадает с `write_cap` пиксель в пиксель: центр — полюс, верх —
    нулевой меридиан, дальше по часовой стрелке (+долгота), край диска —
    широта `limit_deg`. Для южной шапки, как и у текстуры рельефа, широта
    берётся с минусом. Линии — из `maps/coast.geojson` (долгота/широта,
    после `split_antimeridian`, поэтому скачков через ±180° внутри линий нет).
    Фон прозрачный (альфа 0), линия — `color` с альфой 255: текстура кладётся
    поверх шапки обычным `drawImage` и рельеф не трогает.
    """
    depth = 90.0 - limit_deg
    stride = size * 4
    pixels = bytearray(stride * size)
    red, green, blue = color
    stamp = max(0, line_width_px // 2)

    def paint(column: int, row: int) -> None:
        for dy in range(-stamp, stamp + 1):
            y = row + dy
            if y < 0 or y >= size:
                continue
            v = (y + 0.5) / size * 2.0 - 1.0
            for dx in range(-stamp, stamp + 1):
                x = column + dx
                if x < 0 or x >= size:
                    continue
                u = (x + 0.5) / size * 2.0 - 1.0
                if math.hypot(u, v) > 1.0:
                    continue
                offset = (y * size + x) * 4
                pixels[offset] = red
                pixels[offset + 1] = green
                pixels[offset + 2] = blue
                pixels[offset + 3] = 255

    for line in lines:
        points = list(line)
        for index in range(len(points) - 1):
            lon0, lat0 = points[index][0], points[index][1]
            lon1, lat1 = points[index + 1][0], points[index + 1][1]
            if north:
                eff0, eff1 = lat0, lat1
            else:
                eff0, eff1 = -lat0, -lat1
            # Сегмент целиком ниже кромки диска — не виден.
            if max(eff0, eff1) < limit_deg:
                continue
            # Обрыв на полюсе: точка lat=±90 проецируется в центр диска при
            # любой долготе, и сегмент «полюс→берег» ложится радиальным лучом
            # из центра, а антиподальные точки — паутиной через центр. Берег
            # ниже кромки сохраняется, линия на полюсе рвётся.
            if max(eff0, eff1) >= 90.0:
                continue
            x0, y0 = _project_cap(lon0, eff0, depth, size)
            x1, y1 = _project_cap(lon1, eff1, depth, size)
            # Делим сегмент так, чтобы шаг был не больше 2 пикселей: хорда
            # длинного отрезка иначе срезала бы изгиб берега.
            steps = max(1, int(math.ceil(math.hypot(x1 - x0, y1 - y0) / 2.0)))
            for step in range(steps + 1):
                t = step / steps
                paint(int(round(x0 + (x1 - x0) * t)),
                      int(round(y0 + (y1 - y0) * t)))
    return pixels


def write_coast_cap(path, lines, *, limit_deg: float = 84.5,
                    north: bool = True, size: int = 1024,
                    line_width_px: int = 2,
                    color: tuple[int, int, int] = COAST_RGB) -> int:
    """Пишет `pole-<name>-coast.png` и возвращает размер файла в байтах."""
    rgba = coast_cap_rgba(
        lines, limit_deg=limit_deg, north=north, size=size,
        line_width_px=line_width_px, color=color,
    )
    target = Path(path)
    _write_rgba(target, size, size, rgba)
    return target.stat().st_size


def write_pole_coasts(maps, lines, *, limit_deg: float = 84.5,
                      size: int = 1024, line_width_px: int = 2,
                      color: tuple[int, int, int] = COAST_RGB) -> dict:
    """Пишет обводки обеих шапок и возвращает блок отчёта `poleCoast`.

    Контракт отчёта: `{"north": {...}, "south": {...}}`, у каждой шапки —
    `file`, `bytes`, `size`, `limitLatDeg`, `color`, `lineWidthPx`.
    Пустой список линий — валидная полностью прозрачная текстура: страница
    её грузит и рисует ничего (graceful skip — отсутствие файла).
    """
    info = {}
    for name, is_north in (("north", True), ("south", False)):
        target = Path(maps) / f"pole-{name}-coast.png"
        info[name] = {
            "file": str(target),
            "bytes": write_coast_cap(
                target, lines, limit_deg=limit_deg, north=is_north,
                size=size, line_width_px=line_width_px, color=color,
            ),
            "size": [size, size],
            "limitLatDeg": limit_deg,
            "color": "#%02x%02x%02x" % color,
            "lineWidthPx": line_width_px,
        }
    return info


def _cap_rgba(field, nx: int, ny: int, limit_deg: float, step_m: float,
              north: bool, size: int, shade=None, shade_alpha: float = 0.0):
    """Пиксели азимутального диска: пояса `band_color` + опциональная тень.

    Геометрия та же, что у `_project_cap` и `pole_hillshade_rgba`: центр —
    полюс, верх — 0°, +lon по часовой, край — `limit_deg`, depth = 90−limit.
    Высота и shade берутся из тех же сеток, что у relief.geojson и
    relief-hillshade.geojson — без обрезки по ±85°, поэтому изогипсы и тень
    доходят до самого полюса.
    """
    depth = 90.0 - limit_deg
    stride = size * 4
    pixels = bytearray(stride * size)
    palette: dict[int, tuple[int, int, int]] = {}

    def color_of(height: float) -> tuple[int, int, int]:
        level = int(math.floor(height / step_m)) if step_m > 0 else 0
        if level not in palette:
            palette[level] = _rgb(band_color(level * step_m))
        return palette[level]

    painted = 0
    for row in range(size):
        v = (row + 0.5) / size * 2.0 - 1.0
        for column in range(size):
            u = (column + 0.5) / size * 2.0 - 1.0
            radius = math.hypot(u, v)
            if radius > 1.0:
                continue
            lat = 90.0 - radius * depth
            lon = math.degrees(math.atan2(u, -v))
            sample_lat = lat if north else -lat
            height = _sample(field, nx, ny, lon, sample_lat)
            red, green, blue = color_of(height)
            if shade is not None and shade_alpha > 0:
                value = _sample(shade, nx, ny, lon, sample_lat)
                value = min(1.0, max(0.0, value))
                factor = 1.0 - shade_alpha + shade_alpha * value
                red = int(round(red * factor))
                green = int(round(green * factor))
                blue = int(round(blue * factor))
            offset = row * stride + column * 4
            pixels[offset] = red
            pixels[offset + 1] = green
            pixels[offset + 2] = blue
            pixels[offset + 3] = 255
            painted += 1
    return pixels, painted


def write_cap(path, field, nx: int, ny: int, limit_deg: float, step_m: float,
              north: bool = True, size: int = 512) -> int:
    """Пишет диск шапки (RGBA) и возвращает число закрашенных пикселей.

    В центре картинки — полюс, на краю — широта `limit_deg`. Верх картинки —
    нулевой меридиан, дальше по часовой стрелке: страница натягивает диск на
    спроецированный край, и стороны совпадают с `map.project` для 0/90/180/270.
    Цвет — пояса, как в векторе: `band_color` от нижней границы пояса.
    """
    pixels, painted = _cap_rgba(field, nx, ny, limit_deg, step_m, north, size)
    _write_rgba(Path(path), size, size, pixels)
    return painted


def write_cap_relief(path, field, shade, nx: int, ny: int, limit_deg: float,
                     step_m: float, north: bool = True, size: int = 512,
                     shade_alpha: float = 0.45) -> int:
    """Кап как продолжение карты: те же изогипсы и та же тень внутри растра.

    В отличие от `write_cap`, тень из `shade` уже запечена в пиксели: в
    не-forced ракурсе (pitch 0) страница не рисует отдельный оверлей тени,
    поэтому только так склоны шапки видны в кадре владельца. Цвет поясов —
    `band_color(level*step_m)`, тот же, что у слоя `relief`.
    """
    pixels, painted = _cap_rgba(field, nx, ny, limit_deg, step_m, north, size,
                                shade=shade, shade_alpha=shade_alpha)
    _write_rgba(Path(path), size, size, pixels)
    return painted


def _sample(field, nx: int, ny: int, lon: float, lat: float) -> float:
    """Высота в точке: билинейно по сетке, по долготе замкнуто."""
    x = ((lon + 180.0) / 360.0 * nx) % nx
    y = max(0.0, min(float(ny), (90.0 - lat) / 180.0 * ny))
    i0 = int(x)
    j0 = int(y)
    i1 = (i0 + 1) % nx
    j1 = min(ny, j0 + 1)
    tx = x - i0
    ty = y - j0
    top = field[j0][i0] * (1.0 - tx) + field[j0][i1] * tx
    bottom = field[j1][i0] * (1.0 - tx) + field[j1][i1] * tx
    return top * (1.0 - ty) + bottom * ty


def _write_rgba(path: Path, width: int, height: int, pixels) -> None:
    """PNG без фильтров: цвет RGBA, по байту фильтра на строку."""

    def chunk(kind: bytes, data: bytes) -> bytes:
        checksum = zlib.crc32(kind + data) & 0xFFFFFFFF
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", checksum))

    stride = width * 4
    raw = bytearray()
    for row in range(height):
        raw.append(0)
        raw.extend(pixels[row * stride:(row + 1) * stride])
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
                     + chunk(b"IEND", b""))
