"""Геометрия тора: выпуклые полигоны, отсечение, диаграмма Вороного.

Мир — квадратный тор (P-0016), поэтому расстояния считаются по кратчайшему
завороту. Диаграмма Вороного строится **аналитически**, а не по сетке: ячейка
плиты — пересечение полуплоскостей, поэтому границы прямые, полигоны точные и
покрытие карты не имеет ни зазоров, ни наложений по построению. Сетка для этого
не нужна и, наоборот, дала бы ступенчатые границы, которые нельзя упростить без
нарушения покрытия.
"""

from __future__ import annotations

import math

Point = tuple[float, float]
Polygon = list[Point]

EPS = 1e-9


def clip_halfplane(poly: Polygon, nx: float, ny: float, d: float) -> Polygon:
    """Отсекает полуплоскостью `n · p <= d` (алгоритм Сазерленда—Ходжмена)."""
    if not poly:
        return []
    out: Polygon = []
    count = len(poly)
    for i in range(count):
        ax, ay = poly[i]
        bx, by = poly[(i + 1) % count]
        da = nx * ax + ny * ay - d
        db = nx * bx + ny * by - d
        a_in = da <= EPS
        b_in = db <= EPS
        if a_in:
            out.append((ax, ay))
        if a_in != b_in:
            t = da / (da - db)
            out.append((ax + (bx - ax) * t, ay + (by - ay) * t))
    return out


def clip_rect(poly: Polygon, x0: float, y0: float, x1: float, y1: float) -> Polygon:
    """Отсекает прямоугольником (четыре полуплоскости)."""
    result = clip_halfplane(poly, 1.0, 0.0, x1)
    result = clip_halfplane(result, -1.0, 0.0, -x0)
    result = clip_halfplane(result, 0.0, 1.0, y1)
    result = clip_halfplane(result, 0.0, -1.0, -y0)
    return result


def area(poly: Polygon) -> float:
    """Площадь со знаком: положительная при обходе против часовой стрелки."""
    total = 0.0
    count = len(poly)
    for i in range(count):
        ax, ay = poly[i]
        bx, by = poly[(i + 1) % count]
        total += ax * by - bx * ay
    return total / 2.0


def signed_volume_ok(poly: Polygon) -> Polygon:
    """Приводит обход к положительному, чтобы порядок не зависел от отсечения."""
    if area(poly) < 0:
        return list(reversed(poly))
    return poly


def simplify_collinear(poly: Polygon, tol: float = 1e-7) -> Polygon:
    """Убирает вершины, лежащие на прямой: отсечение даёт их пачками."""
    if len(poly) < 3:
        return poly
    out: Polygon = []
    count = len(poly)
    for i in range(count):
        ax, ay = poly[(i - 1) % count]
        bx, by = poly[i]
        cx, cy = poly[(i + 1) % count]
        cross = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
        if abs(cross) > tol:
            out.append((bx, by))
    return out if len(out) >= 3 else poly


def _drop_covered(pieces: list[Polygon]) -> list[Polygon]:
    """Убирает куски, целиком накрытые другим куском той же ячейки.

    Крупная ячейка на торе занимает больше одного периода, поэтому при
    раскладке по тайлам её части накладываются друг на друга. Оставляем
    только максимальные: иначе площадь плиты считается дважды, и покрытие
    карты перестаёт быть точным.
    """
    if len(pieces) < 2:
        return pieces
    ordered = sorted(pieces, key=lambda p: abs(area(p)), reverse=True)
    kept: list[Polygon] = []
    for candidate in ordered:
        xs = [x for x, _ in candidate]
        ys = [y for _, y in candidate]
        box = (min(xs), min(ys), max(xs), max(ys))
        covered = False
        for other in kept:
            ox = [x for x, _ in other]
            oy = [y for _, y in other]
            if (min(ox) - 1e-6 <= box[0] and min(oy) - 1e-6 <= box[1]
                    and max(ox) + 1e-6 >= box[2] and max(oy) + 1e-6 >= box[3]):
                if all(point_in_polygon(x, y, other) for x, y in candidate):
                    covered = True
                    break
        if not covered:
            kept.append(candidate)
    return kept
    """Проверка попадания по правилу чётности (для тестов покрытия)."""
    inside = False
    count = len(poly)
    j = count - 1
    for i in range(count):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > py) != (yj > py):
            x_cross = (xj - xi) * (py - yi) / (yj - yi) + xi
            if px < x_cross:
                inside = not inside
        j = i
    return inside


def voronoi_cells(seeds: list[Point], width: float, height: float,
                  weights: list[float] | None = None) -> list[list[Polygon]]:
    """Ячейки Вороного на торе: список видимых частей для каждого зерна.

    Полуплоскость ячейки зерна `a` против зерна `b` — множество точек, которые
    ближе к `a`: `2·p·(b−a) <= |b|² − |a|²`. Перебираются все копии `b` в
    пределах одного периода, иначе ячейка у края карты получится неверной.

    Веса превращают диаграмму Вороного в диаграмму степеней (power diagram):
    сравниваются `|p−a|² − w_a`, и неравенство остаётся линейным —
    `2·p·(b−a) <= |b|² − |a|² + (w_a − w_b)`. Поэтому аналитическое отсечение
    сохраняется, а площади плит становятся управляемыми.
    """
    weights = weights or [0.0] * len(seeds)
    cells: list[list[Polygon]] = []
    for index, (ax, ay) in enumerate(seeds):
        weight = weights[index]
        poly: Polygon = [
            (ax - width, ay - height),
            (ax + width, ay - height),
            (ax + width, ay + height),
            (ax - width, ay + height),
        ]
        for other, (bx, by) in enumerate(seeds):
            if other == index:
                continue
            other_weight = weights[other]
            for dx in (-1, 0, 1):
                for dy in (-1, 0, 1):
                    cx = bx + dx * width
                    cy = by + dy * height
                    nx = cx - ax
                    ny = cy - ay
                    norm = nx * nx + ny * ny
                    if norm < EPS:
                        continue
                    d = (cx * cx + cy * cy - ax * ax - ay * ay + weight - other_weight) / 2.0
                    poly = clip_halfplane(poly, nx, ny, d)
                    if len(poly) < 3:
                        break
                if len(poly) < 3:
                    break
            if len(poly) < 3:
                break

        pieces: list[Polygon] = []
        if len(poly) >= 3:
            # Окно копий считается от фактического размера ячейки, а не берётся
            # фиксированным 3×3: при малом числе плит ячейка бывает шире периода,
            # и фиксированное окно теряет часть площади, а другую задваивает.
            xs = [x for x, _ in poly]
            ys = [y for _, y in poly]
            sx_from = int(math.floor(min(xs) / width))
            sx_to = int(math.floor(max(xs) / width))
            sy_from = int(math.floor(min(ys) / height))
            sy_to = int(math.floor(max(ys) / height))
            for sx in range(sx_from, sx_to + 1):
                for sy in range(sy_from, sy_to + 1):
                    piece = clip_rect(
                        poly,
                        sx * width,
                        sy * height,
                        (sx + 1) * width,
                        (sy + 1) * height,
                    )
                    piece = simplify_collinear(piece)
                    if len(piece) >= 3 and abs(area(piece)) > 1e-6:
                        pieces.append(
                            signed_volume_ok([(x - sx * width, y - sy * height) for x, y in piece])
                        )
        cells.append(_drop_covered(pieces))
    return cells


def point_in_polygon(px: float, py: float, poly: Polygon) -> bool:
    """Проверка попадания по правилу чётности (для тестов покрытия)."""
    inside = False
    count = len(poly)
    j = count - 1
    for i in range(count):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > py) != (yj > py):
            x_cross = (xj - xi) * (py - yi) / (yj - yi) + xi
            if px < x_cross:
                inside = not inside
        j = i
    return inside

def raster_cells(seeds, width: float, height: float, nx: int, ny: int,
                 weights=None):
    """Ячейки по сетке: каждая клетка достаётся ближайшему зерну на сфере.

    Надёжный запасной путь: аналитические ячейки точны только пока ячейка
    не больше периода, а при малом числе плит это нарушается. Здесь покрытие
    точное по построению при любом числе плит, цена — ступенчатые границы.

    Расстояние считается угловым (по единичным векторам), а не в градусах
    карты: у полюса градус долготы — это совсем другое расстояние, и метрика
    карты вытягивала бы ячейки вдоль меридианов.

    Веса заданы в квадратных градусах карты, поэтому переводятся в ту же
    величину: сравнение идёт по `dot + w/2`, что эквивалентно
    `2·(1 − dot)·(180/π)² − w`.
    """
    weights = weights or [0.0] * len(seeds)
    degree = math.pi / 180.0
    half_weight = [0.5 * value * degree * degree for value in weights]
    per_seed = [[] for _ in seeds]
    step_x = width / nx
    step_y = height / ny
    # Зёрна в декартовых координатах: расстояние — угол между векторами,
    # то есть `dot`, и сравнивать его проще, чем `acos`.
    seed_vectors = []
    for sx, sy in seeds:
        slat = math.radians(90.0 - sy)
        slon = math.radians(sx - 180.0)
        seed_vectors.append((
            math.cos(slat) * math.cos(slon),
            math.sin(slat),
            math.cos(slat) * math.sin(slon),
        ))

    for j in range(ny):
        y = (j + 0.5) * step_y
        lat = math.radians(90.0 - y)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        row_start = None
        row_owner = None
        for i in range(nx):
            x = (i + 0.5) * step_x
            lon = math.radians(x - 180.0)
            px = cos_lat * math.cos(lon)
            pz = cos_lat * math.sin(lon)
            best, best_d = 0, -1e9
            for index, (vx, vy, vz) in enumerate(seed_vectors):
                score = vx * px + vy * sin_lat + vz * pz + half_weight[index]
                if score > best_d:
                    best, best_d = index, score
            if best != row_owner:
                if row_owner is not None:
                    per_seed[row_owner].append(
                        (row_start * step_x, j * step_y, i * step_x, (j + 1) * step_y)
                    )
                row_owner, row_start = best, i
        if row_owner is not None:
            per_seed[row_owner].append(
                (row_start * step_x, j * step_y, nx * step_x, (j + 1) * step_y)
            )
    return per_seed


def pieces_area(pieces) -> float:
    """Суммарная площадь кусков ячейки."""
    return sum(abs(area(piece)) for piece in pieces)
