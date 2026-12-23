"""Запись карт в `SVG` с разметкой `data-*` (Спека Г §3).

Числа печатаются с фиксированной точностью: иначе один и тот же сид даст
разный текст на разных машинах из-за хвостов `repr(float)`.
"""

from __future__ import annotations

from .plates import Plate
from .torus import Polygon
import math

PRECISION = 3


def num(value: float) -> str:
    """Число для атрибута или координаты: без экспоненты и без `-0`."""
    if abs(value) < 0.5 * 10 ** (-PRECISION):
        return "0"
    text = f"{value:.{PRECISION}f}"
    if "." in text:
        text = text.rstrip("0").rstrip(".")
    return text


def path_d(polygon: Polygon) -> str:
    if len(polygon) < 3:
        return ""
    parts = [f"M {num(polygon[0][0])},{num(polygon[0][1])}"]
    for x, y in polygon[1:]:
        parts.append(f"L {num(x)},{num(y)}")
    parts.append("Z")
    return " ".join(parts)


def header(width: float, height: float, title: str, seed: int = 0, algorithm: str = "") -> str:
    """Заголовок документа. `viewBox` — равноугольная проекция (Спека Г §3.6).

    Происхождение пишется в сам документ: по сиду и алгоритму карту можно
    воспроизвести, не заглядывая в отчёты и не угадывая, чем она сделана.
    """
    origin = ""
    if algorithm:
        origin = f' data-seed="{seed:#x}" data-rng="{algorithm}"'
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {num(width)} {num(height)}" '
        f'width="{num(width)}" height="{num(height)}"{origin}>\n'
        f"  <title>{title}</title>\n"
    )


CRUST_COLORS = {
    "continental": "#6f9e5a",
    "oceanic": "#2f6f9f",
    "mixed": "#8a8f7a",
}


def plate_group(plate: Plate, indent: str = "  ") -> str:
    """Группа плиты: геометрия и полюс в одном элементе (Спека Г §5.4)."""
    attrs = (
        f'data-class="plate" data-plate="{plate.plate_id}" data-crust="{plate.crust}" '
        f'data-pole-lat="{num(plate.pole_lat)}" data-pole-lon="{num(plate.pole_lon)}" '
        f'data-omega-deg-my="{num(plate.omega_deg_my)}"'
    )
    fill = CRUST_COLORS.get(plate.crust, "#999999")
    lines = [f"{indent}<g {attrs}>"]
    for cell in (plate.outline or plate.cells):
        d = path_d(cell)
        if d:
            lines.append(
                f'{indent}  <path fill="{fill}" stroke="#101820" stroke-width="0.6" d="{d}"/>'
            )
    lines.append(f"{indent}</g>")
    return "\n".join(lines)


PALETTE = [
    # Океан: чем глубже, тем темнее.
    (-11000.0, "#04101f"),
    (-6000.0, "#071d36"),
    (-4500.0, "#0b2743"),
    (-3000.0, "#123a5e"),
    (-1800.0, "#1a527c"),
    (-900.0, "#256b95"),
    (-300.0, "#3a8aad"),
    (-60.0, "#63b0c6"),
    # Суша: зелёный → жёлтый → оранжевый → красный.
    (0.0, "#6fae55"),
    (300.0, "#8cbb4e"),
    (700.0, "#b9c247"),
    (1100.0, "#dfdf3f"),
    (1600.0, "#f5c63a"),
    (2100.0, "#f7a233"),
    (2700.0, "#f2792c"),
    (3300.0, "#ec5226"),
    (4000.0, "#e2331f"),
    (4700.0, "#d92318"),
    (5200.0, "#cf1a14"),
]


def _rgb(hex_color: str) -> tuple[float, float, float]:
    value = hex_color.lstrip("#")
    return (int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16))


def _color_at(height: float) -> str:
    """Цвет по высоте с линейной интерполяцией между опорными точками.

    Без интерполяции цвет прыгает между редкими оттенками, и океан выглядит
    набором плоских пятен: 250-метровых поясов восемнадцать, а цветов четыре.
    """
    if height <= PALETTE[0][0]:
        return PALETTE[0][1]
    if height >= PALETTE[-1][0]:
        return PALETTE[-1][1]
    for index in range(len(PALETTE) - 1):
        low, low_color = PALETTE[index]
        high, high_color = PALETTE[index + 1]
        if low <= height <= high:
            t = (height - low) / (high - low) if high > low else 0.0
            a = _rgb(low_color)
            b = _rgb(high_color)
            mixed = tuple(round(a[k] + (b[k] - a[k]) * t) for k in range(3))
            return "#%02x%02x%02x" % mixed
    return PALETTE[-1][1]


def band_color(low: float) -> str:
    """Цвет пояса: по середине диапазона, чтобы ступени не «звенели»."""
    return _color_at(low)


def band_color_exact(height: float) -> str:
    """Цвет для растра: по фактической высоте, без ступеней."""
    return _color_at(height)


def band_group(low: float, high: float, rects, scale_x: float, scale_y: float,
               indent: str = "  ") -> str:
    """Пояс: прямоугольники ячеек одним `<path>`.

    Прямоугольники одного пояса не пересекаются, поэтому `evenodd` не нужен —
    достаточно обычной заливки. Покрытие карты точное: каждая ячейка попала
    ровно в один пояс на этапе построения.
    """
    parts = []
    for x0, y0, x1, y1 in rects:
        parts.append(
            f"M {num(x0 * scale_x)},{num(y0 * scale_y)} "
            f"L {num(x1 * scale_x)},{num(y0 * scale_y)} "
            f"L {num(x1 * scale_x)},{num(y1 * scale_y)} "
            f"L {num(x0 * scale_x)},{num(y1 * scale_y)} Z"
        )
    if not parts:
        return ""
    attrs = (
        f'data-class="elevation-band" data-min-m="{num(low)}" data-max-m="{num(high)}"'
    )
    return (
        f"{indent}<g {attrs}>\n"
        f'{indent}  <path fill="{band_color(low)}" stroke="none" d="{" ".join(parts)}"/>\n'
        f"{indent}</g>"
    )


def band_polygons_group(low: float, high: float, polygons, indent: str = "  ") -> str:
    """Пояс изолиниями: один `<path>` на пояс, дырки через `evenodd`.

    Полигоны приходят уже в градусах (долгота, широта), поэтому перевод в
    координаты карты один: `x = lon + 180`, `y = 90 − lat`.
    """
    parts = []
    for polygon in polygons:
        for ring in polygon:
            if len(ring) < 3:
                continue
            first = True
            for lon, lat in ring:
                command = "M" if first else "L"
                parts.append(f"{command} {num(lon + 180.0)},{num(90.0 - lat)}")
                first = False
            parts.append("Z")
    if not parts:
        return ""
    attrs = (
        f'data-class="elevation-band" data-min-m="{num(low)}" data-max-m="{num(high)}"'
    )
    return (
        f"{indent}<g {attrs}>\n"
        f'{indent}  <path fill="{band_color(low)}" fill-rule="evenodd" stroke="none" '
        f'd="{" ".join(parts)}"/>\n'
        f"{indent}</g>"
    )


def river_path(nodes, width_m: float, depth_m: float, scale_x: float, scale_y: float,
               indent: str = "  ") -> str:
    """Река одним `<path>`: значения ширины и глубины по узлам списком.

    Списки выровнены по узлам пути — это ровно то, что разрешает `SVG` и хранит
    `Inkscape`, поэтому отдельные элементы на каждый узел не нужны.
    """
    if len(nodes) < 2:
        return ""
    coords = [(x * scale_x, y * scale_y) for x, y in nodes]
    # Сглаживание Чайкина (2 итерации).
    for _ in range(2):
        if len(coords) < 3:
            break
        smoothed = [coords[0]]
        for a, b in zip(coords, coords[1:]):
            smoothed.append((a[0] + (b[0] - a[0]) * 0.25, a[1] + (b[1] - a[1]) * 0.25))
            smoothed.append((a[0] + (b[0] - a[0]) * 0.75, a[1] + (b[1] - a[1]) * 0.75))
        smoothed.append(coords[-1])
        coords = smoothed
    d = "M " + " L ".join(f"{num(x)},{num(y)}" for x, y in coords)
    widths = ",".join(num(width_m) for _ in coords)
    depths = ",".join(num(depth_m) for _ in coords)
    return (
        f'{indent}<path data-class="river" data-flow="to-end" '
        f'data-width-m="{widths}" data-depth-m="{depths}" '
        f'stroke="#3f8fc4" stroke-width="1.1" fill="none" '
        f'stroke-linecap="round" d="{d}"/>'
    )


def river_curve(nodes, width_m: float, depth_m: float, scale_x: float,
                scale_y: float, tangents=None, stroke_px: float = 1.1,
                indent: str = "  ") -> str:
    """Река гладкой кривой по узлам стока.

    Если заданы ``tangents`` (единичные векторы направления русла в каждом
    узле, обычно антиградиент рельефа), сегменты - кубические Эрмитовы
    кривые: направления касательных произвольные (не привязаны к сетке),
    а форма следует рельефу. Без касательных - Catmull-Rom.
    """
    if len(nodes) < 2:
        return ""
    pts = [(x * scale_x, y * scale_y) for x, y in nodes]
    if tangents is not None and len(tangents) == len(pts) and len(pts) > 2:
        parts = [f"M {num(pts[0][0])},{num(pts[0][1])}"]
        for (p1, p2, m1, m2) in zip(pts, pts[1:], tangents, tangents[1:]):
            seg = math.hypot(p2[0] - p1[0], p2[1] - p1[1])
            c1 = (p1[0] + m1[0] * seg / 3.0, p1[1] + m1[1] * seg / 3.0)
            c2 = (p2[0] - m2[0] * seg / 3.0, p2[1] - m2[1] * seg / 3.0)
            parts.append(f"C {num(c1[0])},{num(c1[1])} {num(c2[0])},{num(c2[1])} "
                         f"{num(p2[0])},{num(p2[1])}")
        d = " ".join(parts)
    elif len(pts) == 2:
        d = f"M {num(pts[0][0])},{num(pts[0][1])} L {num(pts[1][0])},{num(pts[1][1])}"
    else:
        ext = [pts[0]] + list(pts) + [pts[-1]]
        parts = [f"M {num(pts[0][0])},{num(pts[0][1])}"]
        for k in range(1, len(ext) - 2):
            p0, p1, p2, p3 = ext[k - 1], ext[k], ext[k + 1], ext[k + 2]
            c1 = (p1[0] + (p2[0] - p0[0]) / 6.0, p1[1] + (p2[1] - p0[1]) / 6.0)
            c2 = (p2[0] - (p3[0] - p1[0]) / 6.0, p2[1] - (p3[1] - p1[1]) / 6.0)
            parts.append(f"C {num(c1[0])},{num(c1[1])} {num(c2[0])},{num(c2[1])} "
                         f"{num(p2[0])},{num(p2[1])}")
        d = " ".join(parts)
    count = d.count("C") + 1
    widths = ",".join(num(width_m) for _ in range(count))
    depths = ",".join(num(depth_m) for _ in range(count))
    return (
        f'{indent}<path data-class="river" data-flow="to-end" '
        f'data-width-m="{widths}" data-depth-m="{depths}" '
        f'stroke="#3f8fc4" stroke-width="{num(stroke_px)}" fill="none" '
        f'stroke-linecap="round" d="{d}"/>'
    )


def water_polygon(kind: str, polygons, color: str,
                  height_above_ground_m: float = 0.0, indent: str = "  ") -> str:
    """Водоём полигоном (океан/озеро): настоящая площадь, не точка."""
    parts = [
        indent + '<g data-class="water-body" data-kind="' + kind + '" '
        'data-height-above-ground-m="' + num(height_above_ground_m) + '">'
    ]
    for poly in polygons:
        for k, ring in enumerate(poly):
            pts = " ".join(num(x) + "," + num(y) for x, y in ring)
            fill = color if k == 0 else "#0b0e12"
            parts.append(indent + '  <polygon points="' + pts + '" fill="' + fill + '" '
                         'fill-rule="evenodd" opacity="0.85"/>')
    parts.append(indent + "</g>")
    return "\n".join(parts)


def river_ribbon(points, half_width: float, width_m: float,
                 indent: str = "  ") -> str:
    """Река замкнутым полигоном-лентой (видно толщину), а не линией.

    Строится смещением трассы на ±half_width (в единицах карты) по нормали к
    локальной касательной; шов разворачивается, чтобы лента не рвалась.
    Реальная ширина сохраняется в ``data-width-m`` (half_width может быть
    визуальным полом, если реальная ширина меньше пикселя).
    """
    if len(points) < 2 or half_width <= 0:
        return ""
    # развернуть по шву, чтобы лента не рвалась на границе карты
    unwrapped = [points[0]]
    for x, y in points[1:]:
        px = unwrapped[-1][0]
        while x - px > 180.0:
            x -= 360.0
        while x - px < -180.0:
            x += 360.0
        unwrapped.append((x, y))
    left = []
    right = []
    n = len(unwrapped)
    for k in range(n):
        p0 = unwrapped[max(0, k - 1)]
        p1 = unwrapped[min(n - 1, k + 1)]
        dx, dy = p1[0] - p0[0], p1[1] - p0[1]
        norm = math.hypot(dx, dy) or 1.0
        nx_, ny_ = -dy / norm, dx / norm
        x, y = unwrapped[k]
        left.append((x + nx_ * half_width, y + ny_ * half_width))
        right.append((x - nx_ * half_width, y - ny_ * half_width))
    ring = left + list(reversed(right))
    if ring[0] != ring[-1]:
        ring.append(ring[0])
    pts = " ".join(f"{num(x)},{num(y)}" for x, y in ring)
    return (f'{indent}<polygon data-class="river" data-flow="to-end" '
            f'data-width-m="{num(width_m)}" fill="#3f8fc4" opacity="0.85" '
            f'stroke="#2a6f9e" stroke-width="0.15" points="{pts}"/>')


def water_body(kind: str, cx: float, cy: float, height_above_ground_m: float,
               indent: str = "  ") -> str:
    """Водоём: точка и высота над землёй в ней (Спека Г §5.2)."""
    attrs = (
        f'data-class="water-body" data-kind="{kind}" '
        f'data-height-above-ground-m="{num(height_above_ground_m)}"'
    )
    return (
        f"{indent}<g {attrs}>\n"
        f'{indent}  <circle cx="{num(cx)}" cy="{num(cy)}" r="1.5" '
        f'fill="#12457a" stroke="#e8f4ff" stroke-width="0.4"/>\n'
        f"{indent}</g>"
    )


def footer() -> str:
    return "</svg>\n"
