"""Вектор береговой линии из поля высот.

Маршевые квадраты дают отрезки изолинии, затем они сшиваются в цепочки и
упрощаются (Дуглас—Пекер). На глобусе такая линия остаётся резкой при любом
приближении: это геометрия, а не пиксели текстуры.
"""

from __future__ import annotations

import math


def contour_segments(field: list[list[float]], nx: int, ny: int, level: float = 0.0):
    """Отрезки изолинии `level` по сетке значений в узлах.

    Классические маршевые квадраты: для каждой ячейки считается код из четырёх
    узлов, и по нему выдаётся один или два отрезка. Точки пересечения берутся
    линейной интерполяцией по стороне.
    """
    segments = []
    for j in range(ny):
        top = field[j]
        bottom = field[j + 1]
        for i in range(nx):
            a = top[i]
            b = top[i + 1]
            c = bottom[i + 1]
            d = bottom[i]
            code = (1 if a > level else 0) | (2 if b > level else 0)
            code |= (4 if c > level else 0) | (8 if d > level else 0)
            if code == 0 or code == 15:
                continue

            def on_edge(p: float, q: float, x0: float, y0: float, x1: float, y1: float):
                span = q - p
                t = 0.5 if abs(span) < 1e-12 else (level - p) / span
                t = max(0.0, min(1.0, t))
                return (x0 + (x1 - x0) * t, y0 + (y1 - y0) * t)

            top_pt = on_edge(a, b, i, j, i + 1, j)
            right_pt = on_edge(b, c, i + 1, j, i + 1, j + 1)
            bottom_pt = on_edge(d, c, i, j + 1, i + 1, j + 1)
            left_pt = on_edge(a, d, i, j, i, j + 1)

            if code in (1, 14):
                segments.append((left_pt, top_pt))
            elif code in (2, 13):
                segments.append((top_pt, right_pt))
            elif code in (3, 12):
                segments.append((left_pt, right_pt))
            elif code in (4, 11):
                segments.append((right_pt, bottom_pt))
            elif code in (6, 9):
                segments.append((top_pt, bottom_pt))
            elif code in (7, 8):
                segments.append((left_pt, bottom_pt))
            elif code in (5, 10):
                # Седло: две отдельные ветви, направление зависит от центра.
                centre = (a + b + c + d) * 0.25
                if (centre > level) == (code == 5):
                    segments.append((left_pt, top_pt))
                    segments.append((right_pt, bottom_pt))
                else:
                    segments.append((top_pt, right_pt))
                    segments.append((bottom_pt, left_pt))
    return segments


def chain(segments, tolerance: float = 1e-6):
    """Сшивает отрезки в цепочки по совпадающим концам."""
    def key(point):
        return (round(point[0] / tolerance), round(point[1] / tolerance))

    buckets = {}
    for index, (start, end) in enumerate(segments):
        buckets.setdefault(key(start), []).append(index)
        buckets.setdefault(key(end), []).append(index)

    used = [False] * len(segments)
    chains = []

    for index in range(len(segments)):
        if used[index]:
            continue
        used[index] = True
        start, end = segments[index]
        chain_points = [start, end]

        for direction in (1, 0):
            while True:
                tip = chain_points[-1] if direction else chain_points[0]
                candidates = buckets.get(key(tip), [])
                nxt = None
                for candidate in candidates:
                    if not used[candidate]:
                        nxt = candidate
                        break
                if nxt is None:
                    break
                used[nxt] = True
                a, b = segments[nxt]
                other = b if key(a) == key(tip) else a
                if direction:
                    chain_points.append(other)
                else:
                    chain_points.insert(0, other)
        chains.append(chain_points)
    return chains


def _point_line_distance(point, start, end) -> float:
    dx = end[0] - start[0]
    dy = end[1] - start[1]
    length = math.hypot(dx, dy)
    if length < 1e-12:
        return math.hypot(point[0] - start[0], point[1] - start[1])
    return abs(dy * (point[0] - start[0]) - dx * (point[1] - start[1])) / length


def simplify(points, tolerance: float):
    """Упрощение Дугласа—Пекера: убирает точки, лежащие почти на прямой."""
    if len(points) < 3:
        return points
    worst_index = 0
    worst = 0.0
    for index in range(1, len(points) - 1):
        distance = _point_line_distance(points[index], points[0], points[-1])
        if distance > worst:
            worst, worst_index = distance, index
    if worst <= tolerance:
        return [points[0], points[-1]]
    left = simplify(points[:worst_index + 1], tolerance)
    right = simplify(points[worst_index:], tolerance)
    return left[:-1] + right


def river_lines(chains, nx: int, ny: int, width: float, height: float,
                tolerance_deg: float = 0.03):
    """Русла в градусах: те же цепочки, что уходят в SVG, упрощённые для глобуса."""
    step_x = width / nx
    step_y = height / ny
    result = []
    for chain_points in chains:
        if len(chain_points) < 2:
            continue
        points = [(x * step_x, y * step_y) for x, y in chain_points]
        kept = simplify(points, tolerance_deg / step_x)
        result.append([
            (round(x - 180.0, 4), round(90.0 - y, 4)) for x, y in kept
        ])
    return result


def _cell_segments(a: float, b: float, c: float, d: float, i: int, j: int, level: float):
    """Отрезки изолинии внутри одной ячейки (порядок узлов: a b / d c)."""
    code = (1 if a > level else 0) | (2 if b > level else 0)
    code |= (4 if c > level else 0) | (8 if d > level else 0)
    if code == 0 or code == 15:
        return ()

    def on_edge(p: float, q: float, x0: float, y0: float, x1: float, y1: float):
        span = q - p
        t = 0.5 if abs(span) < 1e-12 else (level - p) / span
        t = max(0.0, min(1.0, t))
        return (x0 + (x1 - x0) * t, y0 + (y1 - y0) * t)

    top_pt = on_edge(a, b, i, j, i + 1, j)
    right_pt = on_edge(b, c, i + 1, j, i + 1, j + 1)
    bottom_pt = on_edge(d, c, i, j + 1, i + 1, j + 1)
    left_pt = on_edge(a, d, i, j, i, j + 1)

    if code in (1, 14):
        return ((left_pt, top_pt),)
    if code in (2, 13):
        return ((top_pt, right_pt),)
    if code in (3, 12):
        return ((left_pt, right_pt),)
    if code in (4, 11):
        return ((right_pt, bottom_pt),)
    if code in (6, 9):
        return ((top_pt, bottom_pt),)
    if code in (7, 8):
        return ((left_pt, bottom_pt),)
    if code in (5, 10):
        centre = (a + b + c + d) * 0.25
        if (centre > level) == (code == 5):
            return ((left_pt, top_pt), (right_pt, bottom_pt))
        return ((top_pt, right_pt), (bottom_pt, left_pt))
    return ()


def segments_for_levels(field: list[list[float]], nx: int, ny: int, levels):
    """Отрезки изолиний сразу для всех уровней за один проход по сетке.

    Раньше каждый уровень проходил по миллиону клеток заново: тридцать девять
    уровней — это сорок миллионов проверок. Здесь клетка проверяется один раз,
    и для неё берутся только те уровни, что лежат между её минимумом и
    максимумом: у обычной клетки их один-два.
    """
    import bisect

    ordered = sorted(levels)
    out = {level: [] for level in ordered}
    if not ordered:
        return out
    for j in range(ny):
        top = field[j]
        bottom = field[j + 1]
        for i in range(nx):
            a = top[i]
            b = top[i + 1]
            c = bottom[i + 1]
            d = bottom[i]
            low = a if a < b else b
            if c < low:
                low = c
            if d < low:
                low = d
            high = a if a > b else b
            if c > high:
                high = c
            if d > high:
                high = d
            start = bisect.bisect_right(ordered, low)
            end = bisect.bisect_left(ordered, high)
            for index in range(start, end):
                level = ordered[index]
                pieces = _cell_segments(a, b, c, d, i, j, level)
                if pieces:
                    out[level].extend(pieces)
    return out


def _ring_sign(rings) -> float:
    """Знак площади колец «области выше уровня»: у всех колец он одинаков."""
    total = sum(_ring_area(ring) for ring in rings)
    return 1.0 if total > 0.0 else -1.0


def _perimeter_pos(pt, nx: int, ny: int) -> float:
    """Позиция точки рамки на периметре бокса (по часовой от (0,0))."""
    x, y = pt
    eps = 1e-6
    if abs(y) < eps:
        return x
    if abs(x - nx) < eps:
        return nx + y
    if abs(y - ny) < eps:
        return nx + ny + (nx - x)
    return 2 * nx + ny + (ny - y)


def _perimeter_point(t: float, nx: int, ny: int):
    total = 2 * nx + 2 * ny
    t %= total
    if t <= nx:
        return (t, 0.0)
    t -= nx
    if t <= ny:
        return (float(nx), t)
    t -= ny
    if t <= nx:
        return (nx - t, float(ny))
    t -= nx
    return (0.0, ny - t)


def _close_on_frame(points, nx: int, ny: int, sign: float):
    """Замыкает открытую изолинию по рамке карты.

    Концы цепочки лежат на рамке (шов ИЛИ полюсная кромка). Замыкание идёт по
    периметру рамки: от конца к началу в одну из двух сторон. Выбирается путь,
    у которого знак площади совпадает с остальными кольцами. Раньше
    предполагался только шов, и кольцо, открытое на полюсной кромке,
    замыкалось вертикальной линией через всю карту - отсюда «вертикальные
    полосы» в масках.
    """
    start, end = points[0], points[-1]
    t0 = _perimeter_pos(start, nx, ny)
    t1 = _perimeter_pos(end, nx, ny)
    total = 2 * nx + 2 * ny
    for delta in ((t1 - t0) % total, -((t0 - t1) % total)):
        steps = max(2, int(abs(delta) / max(1.0, min(nx, ny) / 8.0)))
        path = [_perimeter_point(t0 + delta * k / steps, nx, ny)
                for k in range(1, steps)]
        ring = _closed(points + path + [start])
        if len(ring) >= 4 and _ring_area(ring) * sign > 0.0:
            return ring
    return _closed(points + [start])

def _closed(points):
    """Кольцо без повторяющихся подряд точек, замкнутое на первую."""
    ring = [points[0]]
    for point in points[1:]:
        if point != ring[-1]:
            ring.append(point)
    if ring[-1] != ring[0]:
        ring.append(ring[0])
    return ring


def level_polygons(field: list[list[float]], nx: int, ny: int, level: float,
                   width: float = 360.0, height: float = 180.0,
                   tolerance_deg: float = 0.06, segments=None,
                   y_offset: float = 1.0, lat_top: float = 90.0,
                   x_offset: float = 0.0, max_segment_deg: float = 10.0):
    """Полигоны области `поле ≥ level` в градусах, с дырками.

    Маршевые квадраты по уровню дают отрезки; они сшиваются в кольца, а кольца
    раскладываются в «внешнее — дырки» по чётности вложенности: кольцо внутри
    одного другого — дырка, внутри двух — снова область. Так получаются
    корректные полигоны с отверстиями без булевых операций над геометрией.

    Сверху и снизу карта продлевается очень низким значением: тогда изолиния
    у полюса замыкается, а не уходит за край. По долготе сетка замкнута сама
    (нулевой и последний столбцы — один меридиан), но сшивание отрезков рвётся
    на шве: изолиния, обходящая полюс, выходит одной стороной карты и входит
    другой. Такие цепочки замыкаются по рамке — хорда от конца к началу идёт
    через всю карту, пересекает саму изолинию и ломает заливку.
    """
    if segments is None:
        low = -1.0e9
        padded = [[low] * (nx + 1)] + [list(row) for row in field] + [[low] * (nx + 1)]
        segments = contour_segments(padded, nx, ny + 2, level)
    if not segments:
        return []
    closed_rings = []
    open_rings = []
    for chain_points in chain(segments):
        if len(chain_points) < 4:
            continue
        points = [(point[0] - x_offset, point[1] - y_offset)
                  for point in chain_points]
        # Концы цепочки могут разойтись на единицы ULP (интерполяция одного и
        # того же узла с разных сторон ячейки). Такое кольцо замкнуто; без
        # допуска оно уходило в «открытые» и замыкалось по рамке карты, давая
        # полигоны с шипами до полюса.
        if (abs(points[0][0] - points[-1][0]) <= 1e-6
                and abs(points[0][1] - points[-1][1]) <= 1e-6):
            points[-1] = points[0]
            closed_rings.append(points)
        else:
            open_rings.append(points)
    sign = _ring_sign(closed_rings)
    rings = closed_rings + [_close_on_frame(points, nx, ny, sign)
                            for points in open_rings]

    if not rings:
        return []

    step_x = width / nx
    step_y = height / ny
    tolerance = tolerance_deg / step_x if tolerance_deg > 0 else 0.0
    simplified = []
    for ring in rings:
        kept = simplify(ring, tolerance) if tolerance > 0 else ring
        if len(kept) < 4:
            # Малое кольцо упрощение схлопывает целиком. Оставляем как есть:
            # иначе с карты пропадают мелкие острова и отдельные вершины.
            kept = ring
        if len(kept) < 4:
            continue
        simplified.append(kept)

    # Чётность вложенности: кольцо внутри нечётного числа других — дырка.
    # Кандидаты отсеиваются по габаритам: кольцо не может лежать внутри того,
    # чей прямоугольник его не накрывает. Без этого перебор был квадратичным
    # (2573 кольца на уровне) и съедал двадцать секунд.
    boxes = [_ring_box(ring) for ring in simplified]
    areas = [abs(_ring_area(ring)) for ring in simplified]
    inner = [_interior_point(ring) for ring in simplified]
    order_by_size = sorted(range(len(simplified)), key=lambda k: -areas[k])
    depths = [0] * len(simplified)
    for index in order_by_size:
        box = boxes[index]
        point = inner[index]
        depth = 0
        for other_index in order_by_size:
            if areas[other_index] <= areas[index]:
                break
            other_box = boxes[other_index]
            if (other_box[0] > box[0] or other_box[1] > box[1]
                    or other_box[2] < box[2] or other_box[3] < box[3]):
                continue
            if _point_in_ring(point, simplified[other_index]):
                depth += 1
        depths[index] = depth

    order = sorted(range(len(simplified)), key=lambda k: abs(_ring_area(simplified[k])),
                   reverse=True)
    polygons: list[list[list[tuple[float, float]]]] = []
    owner: dict[int, int] = {}
    for index in order:
        ring = simplified[index]
        if depths[index] % 2 == 0:
            polygons.append([ring])
            owner[index] = len(polygons) - 1
            continue
        parent = None
        box = boxes[index]
        for candidate in order_by_size:
            if depths[candidate] % 2 != 0 or candidate == index:
                continue
            other_box = boxes[candidate]
            if (other_box[0] > box[0] or other_box[1] > box[1]
                    or other_box[2] < box[2] or other_box[3] < box[3]):
                continue
            if _point_in_ring(inner[index], simplified[candidate]):
                if parent is None or abs(_ring_area(simplified[candidate])) < abs(
                        _ring_area(simplified[parent])):
                    parent = candidate
        # Родитель-дырка мог ещё не получить owner: после упрощения площадь
        # «внешнего» кольца оказывается меньше площади дыры, и оно обрабатывается
        # позже. Тогда кольцо становится самостоятельным внешним, а не падает
        # с KeyError на больших сетках.
        if parent is not None and parent in owner:
            polygons[owner[parent]].append(ring)
        else:
            polygons.append([ring])

    result = []
    for polygon in polygons:
        # Широта зажимается в [−90, 90]: интерполяционные вершины замыкания
        # на кромке рамки контура на полной сфере (lat_top=90) выходят за 90
        # на долю шага округления (≤0,0002°). За полюсом координаты совпадают
        # с точкой полюса, поэтому зажим снимает только rounding-мусор, а не
        # меняет форму (FULLSPHERE-01).
        converted = [
            [(round(x * step_x - 180.0, 4),
              round(max(-90.0, min(90.0, lat_top - y * step_y)), 4))
             for x, y in ring]
            for ring in polygon
        ]
        if converted:
            # Уплотнение рёбер для глобуса: длинные хорды (рамка, шов,
            # замыкание по краю) на vertical-perspective режут видимый диск.
            result.append([densify_ring(ring, max_segment_deg)
                           for ring in converted])
    result.sort(key=lambda poly: -abs(_ring_area_deg(poly[0])))
    return result


def _interior_point(ring):
    """Точка заведомо внутри кольца.

    Первая вершина кольца лежит на его границе, а на шве границы разных колец
    сходятся — по такой точке вложенность определяется наугад. Берём середину
    самой верхней хорды: она внутри по построению.
    """
    ys = [point[1] for point in ring]
    top = min(ys)
    y = top + max((max(ys) - top) * 1e-6, 1e-9)
    crossings = []
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        if (y0 > y) != (y1 > y):
            crossings.append(x0 + (y - y0) * (x1 - x0) / (y1 - y0))
    if len(crossings) >= 2:
        crossings.sort()
        return ((crossings[0] + crossings[1]) * 0.5, y)
    return ring[0]


def _ring_box(ring):
    xs = [point[0] for point in ring]
    ys = [point[1] for point in ring]
    return (min(xs), min(ys), max(xs), max(ys))


def _ring_area(ring) -> float:
    total = 0.0
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        total += x0 * y1 - x1 * y0
    return total / 2.0


def _ring_area_deg(ring) -> float:
    total = 0.0
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        total += x0 * y1 - x1 * y0
    return total / 2.0


def _point_in_ring(point, ring) -> bool:
    """Классическое трассирование луча; границы карты не важны."""
    x, y = point
    inside = False
    count = len(ring)
    for index in range(count - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        if (y0 > y) != (y1 > y):
            t = (y - y0) / (y1 - y0) if y1 != y0 else 0.0
            if x < x0 + t * (x1 - x0):
                inside = not inside
    return inside


def densify_ring(ring, max_step_deg: float = 10.0):
    """Подразбивает длинные рёбра кольца линейной интерполяцией.

    MapLibre на глобусе (`vertical-perspective`) триангулирует полигоны в
    координатах карты: ребро в десятки градусов ложится хордой через видимый
    диск, и в океане появляется чужой клин верхней заливки. Плоской карте
    (SVG, mercator) короткие рёбра безвредны: новые точки лежат на том же
    отрезке. Рамка и шов (`x = ±180`, `y = ±lat_top`) уплотняются наравне с
    внутренними рёбрами: при автоповороте они оказываются в кадре.

    Длина ребра считается по сырым координатам (без заворота через шов):
    рёбра рамки идут вдоль неё, и интерполяция остаётся на рамке. Внутренних
    рёбер через шов (`|dlon| > 180`) в кольцах поясов нет: такое ребро
    делилось бы длинным путём через всю карту — регресс-тест
    `tests/test_relief.py` следит, чтобы внутренние рёбра (во wrapped-метрике)
    не превышали `max_step_deg`.

    Кольцо — в градусах (после перевода в долготу/широту): новые точки
    округляются до 4 знаков, как остальные координаты GeoJSON.
    """
    if max_step_deg <= 0.0 or len(ring) < 2:
        return list(ring)
    dense = [ring[0]]
    for index in range(len(ring) - 1):
        x0, y0 = ring[index]
        x1, y1 = ring[index + 1]
        length = math.hypot(x1 - x0, y1 - y0)
        parts = int(math.ceil(length / max_step_deg)) if length > 0 else 1
        for part in range(1, parts):
            t = part / parts
            dense.append((round(x0 + (x1 - x0) * t, 4),
                          round(y0 + (y1 - y0) * t, 4)))
        dense.append(ring[index + 1])
    return dense


def clamp_latitudes(field: list[list[float]], nx: int, ny: int,
                    clamp_deg: float = 90.0):
    """Поле с «обрезанными» полюсами; дефолт — полная сфера (без обрезки).

    Дефолт `clamp_deg=90.0` — полная сфера [А] (FULLSPHERE-01, 2026-12-07):
    генератор данные не режет, решение по отображению — за потребителем.
    Обрезка — режим для старых Web-Mercator-потребителей (проекция не рисует
    широты за ±85,05°, и полигоны до полюса давали бы «клинья» и кольца),
    включается через `--set vectorLatClampDeg=85`. При обрезке строки поля
    выше `clamp_deg` повторяют строку на этой широте: изолинии замыкаются
    внутри карты, а край выходит ровным.
    """
    if clamp_deg >= 90.0 or ny <= 0:
        return field
    limit = int(round((90.0 - clamp_deg) / 180.0 * ny))
    limit = max(0, min(ny, limit))
    clamped = [list(row) for row in field]
    north = list(clamped[limit])
    for j in range(limit):
        clamped[j] = list(north)
    south = list(clamped[ny - limit])
    for j in range(ny - limit + 1, ny + 1):
        clamped[j] = list(south)
    return clamped


def coast_statistics(chains) -> dict:
    """Метрика угловатости берега: длинные прямые хорды — признак «линейки».

    Считаются длины сегментов (по сфере, с весом `cos(lat)`) и углы поворота.
    Доля длины берега в хордах длиннее 3° — главный показатель: пока берег
    повторяет прямой стык плит, она велика.
    """
    lengths = []
    turns = []
    for line in chains:
        for i in range(len(line) - 1):
            lon0, lat0 = line[i]
            lon1, lat1 = line[i + 1]
            dlon = abs(lon1 - lon0)
            dlon = min(dlon, 360.0 - dlon)
            lengths.append(math.hypot(
                dlon * math.cos(math.radians((lat0 + lat1) / 2.0)), lat1 - lat0
            ))
        for i in range(1, len(line) - 1):
            a, b, c = line[i - 1], line[i], line[i + 1]

            def heading(p, q):
                dlon = q[0] - p[0]
                if dlon > 180.0:
                    dlon -= 360.0
                if dlon < -180.0:
                    dlon += 360.0
                return math.atan2(q[1] - p[1], dlon * math.cos(math.radians(p[1])))

            turn = heading(b, c) - heading(a, b)
            turns.append(abs(math.degrees((turn + math.pi) % (2.0 * math.pi) - math.pi)))

    if not lengths:
        return {"chains": len(chains), "segments": 0, "over3Deg": 0.0,
                "maxChordDeg": 0.0, "medianChordDeg": 0.0, "medianTurnDeg": 0.0}
    total = sum(lengths)
    return {
        "chains": len(chains),
        "segments": len(lengths),
        "over3Deg": round(100.0 * sum(value for value in lengths if value > 3.0) / total, 2),
        "maxChordDeg": round(max(lengths), 2),
        "medianChordDeg": round(sorted(lengths)[len(lengths) // 2], 2),
        "medianTurnDeg": round(sorted(turns)[len(turns) // 2], 1) if turns else 0.0,
    }


def coastlines(field: list[list[float]], nx: int, ny: int, width: float, height: float,
               level: float = 0.0, tolerance_deg: float = 0.06,
               min_points: int = 3):
    """Цепочки береговой линии в градусах: список `[(lon, lat), …]`.

    Долгота в `[-180, 180)`, широта от 90 на севере до −90 на юге — как
    в остальной части генератора.
    """
    segments = contour_segments(field, nx, ny, level)
    chains = chain(segments)
    result = []
    step_x = width / nx
    step_y = height / ny
    for points in chains:
        if len(points) < min_points:
            continue
        kept = simplify(points, tolerance_deg / step_x)
        if len(kept) < 2:
            continue
        result.append([
            (round(x * step_x - 180.0, 4), round(90.0 - y * step_y, 4)) for x, y in kept
        ])
    result.sort(key=len, reverse=True)
    return result
