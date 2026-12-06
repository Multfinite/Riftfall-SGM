"""Растеризация поясов в PNG без внешних зависимостей.

Нужна, чтобы посмотреть карту там, где нет браузера или SVG-просмотрщика
(в CI, в консоли, в переписке). Пишем простой PNG: RGB8, без сжатия каналов,
`zlib` из стандартной библиотеки.

Геометрия берётся не из SVG, а из тех же прямоугольников поясов: превью
не может разойтись с картой, потому что строится из одних данных.
"""

from __future__ import annotations

import struct
import zlib

from .svgout import _color_at, _rgb

WATER_COLOR = "#2f7fb8"


def _png_bytes(width: int, height: int, pixels: bytearray) -> bytes:
    """Собирает RGB-PNG из готового буфера."""
    raw = bytearray()
    stride = width * 3
    for py in range(height):
        raw.append(0)
        raw.extend(pixels[py * stride:(py + 1) * stride])

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + tag
            + payload
            + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
        )

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    return png


def _png_indexed(width: int, height: int, indices: bytearray,
                 palette: list[tuple[int, int, int]]) -> bytes:
    """Собирает индексированный PNG: 1 байт на пиксель вместо трёх.

    Цвета берутся из той же гипсометрической палитры, поэтому визуально ничего
    не меняется, а файл на 4096×2048 выходит втрое легче. Без индексации такая
    текстура весила бы мегабайты и страница стала бы неоткрываемой.
    """
    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + tag
            + payload
            + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
        )

    plte = bytearray()
    for r, g, b in palette[:256]:
        plte.extend((r, g, b))
    while len(plte) < 256 * 3:
        plte.extend((0, 0, 0))

    raw = bytearray()
    stride = width
    for py in range(height):
        raw.append(0)
        raw.extend(indices[py * stride:(py + 1) * stride])

    png = b"\x89PNG\r\n\x1a\n"
    # Битовая глубина 8, тип цвета 3 (индексированный).
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0))
    png += chunk(b"PLTE", bytes(plte))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    return png


def _height_lut(field) -> tuple[float, float, list[tuple[int, int, int]]]:
    """Таблица цветов по высоте: 512 шагов между минимумом и максимумом."""
    low = min(min(row) for row in field)
    high = max(max(row) for row in field)
    steps = 512
    span = (high - low) or 1.0
    table = []
    for index in range(steps):
        height = low + span * index / (steps - 1)
        table.append(_rgb(_color_at(height)))
    return low, span, table


def write_png(path, width: int, height: int, field, nx: int, ny: int,
              water_mask=None) -> bytes:
    """Растр рельефа: индексированный PNG, цвет по фактической высоте.

    Высота берётся из поля с билинейной интерполяцией и переводится в цвет через
    палитру из 256 ступеней: 1 байт на пиксель вместо трёх. Озёра и реки кладутся
    поверх отдельным цветом воды (последний индекс палитры).
    """
    low, span, _table = _height_lut(field)
    steps = 255
    palette = []
    for index in range(steps):
        height_value = low + span * index / (steps - 1)
        palette.append(_rgb(_color_at(height_value)))
    palette.append(_rgb(WATER_COLOR))
    water_index = len(palette) - 1

    indices = bytearray(width * height)
    scale_x = (nx) / width
    scale_y = (ny) / height
    span_safe = span or 1.0

    for py in range(height):
        fy = py * scale_y
        j0 = int(fy)
        if j0 >= ny:
            j0 = ny - 1
        ty = fy - j0
        row0 = field[j0]
        row1 = field[j0 + 1]
        mask_row = water_mask[j0] if water_mask else None
        offset = py * width
        for px in range(width):
            fx = px * scale_x
            i0 = int(fx)
            if i0 >= nx:
                i0 = nx - 1
            if mask_row is not None and mask_row[i0]:
                indices[offset + px] = water_index
                continue
            tx = fx - i0
            top = row0[i0] * (1.0 - tx) + row0[i0 + 1] * tx
            bottom = row1[i0] * (1.0 - tx) + row1[i0 + 1] * tx
            value = top * (1.0 - ty) + bottom * ty
            index = int((value - low) / span_safe * (steps - 1))
            if index < 0:
                index = 0
            elif index > steps - 1:
                index = steps - 1
            indices[offset + px] = index

    png = _png_indexed(width, height, indices, palette)
    if path is not None:
        with open(path, "wb") as handle:
            handle.write(png)
    return png


def plate_png(width: int, height: int, seeds, crusts, width_deg: float,
              height_deg: float, labels=None) -> bytes:
    """Карта плит в PNG: цвет по типу коры, тёмная линия по границе.

    Заливка по ближайшему зерну с заворотом: то же правило, что в `raster_cells`,
    поэтому картинка совпадает с геометрией плит, а не рисуется отдельно.
    """
    from .svgout import CRUST_COLORS

    colors = [_rgb(CRUST_COLORS.get(crust, "#999999")) for crust in crusts]
    border = (16, 24, 32)

    if labels is not None:
        # Карта меток уже посчитана с искажением и извилистостью — берём её,
        # а не пересчитываем прямые биссектрисы, иначе карта плит разойдётся
        # с рельефом.
        rows = len(labels)
        cols = len(labels[0])
        owners = [
            [labels[min(rows - 1, int(py * rows / height))][int(px * cols / width)]
             for px in range(width)]
            for py in range(height)
        ]
    else:
        owners = [[0] * width for _ in range(height)]
        for py in range(height):
            y = (py + 0.5) * height_deg / height
            row = owners[py]
            for px in range(width):
                x = (px + 0.5) * width_deg / width
                best, best_d = 0, 1e18
                for index, (sx, sy) in enumerate(seeds):
                    dx = abs(x - sx)
                    dy = abs(y - sy)
                    dx = min(dx, width_deg - dx)
                    dy = min(dy, height_deg - dy)
                    distance = dx * dx + dy * dy
                    if distance < best_d:
                        best, best_d = index, distance
                row[px] = best

    pixels = bytearray(width * height * 3)
    # Граница рисуется толщиной в пару пикселей: однопиксельная линия на глобусе
    # исчезает при отдалении — текстура уходит в мипмапы, и швы плит пропадают.
    for py in range(height):
        for px in range(width):
            owner = owners[py][px]
            same = True
            for dy in (-2, -1, 0, 1, 2):
                row = owners[(py + dy) % height]
                for dx in (-2, -1, 0, 1, 2):
                    if row[(px + dx) % width] != owner:
                        same = False
                        break
                if not same:
                    break
            color = colors[owner] if same else border
            offset = (py * width + px) * 3
            pixels[offset:offset + 3] = bytes(color)
    return _png_bytes(width, height, pixels)
