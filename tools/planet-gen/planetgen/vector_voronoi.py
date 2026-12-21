"""Чистый векторный Вороной: точки-площадки -> полигоны ячеек и общие рёбра.

Без растра и сеток. Ячейка каждой площадки — пересечение биссекторных
полуплоскостей (half-plane clipping, Sutherland–Hodgman); каждое общее ребро
сразу несёт ID двух площадок (соседство плит), что является векторной основой
для тектонического движка: дуги границ типизируются относительным Эйлеровым
движением, трансформ-дуги дают фаулты.

Это векторный эквивалент диаграммы Вороного (Fortune строит те же дуги
sweep-line'ом; рекурсивный divide-and-conquer Вороного даёт идентичную
топологию). Выбран метод точных полуплоскостей: он устойчив для взвешенных
площадок и сферической развёртки шва ±180/полярных крышек, которые нужны
плитам; плоский lon/lat бокс здесь — корректное проверяемое ядро топологии.

Интеграция с plates/tectonics (веса площадок, радиусы, wrap шва, полюса,
замена одноразового импорта покрытия на этот векторный build) — следующий
этап; модуль автономен и не зависит от state/растра.
"""
from __future__ import annotations

import math
from typing import Sequence

Point = tuple[float, float]
Point3 = tuple[float, float, float]
# ребро: (id_площадки_a, id_площадки_b, [точка_начала, точка_конца])
SharedEdge = tuple[int, int, list[Point]]

_EPS = 1e-12


def closer_signed(p: Point, q: Point, x: Point) -> float:
    """Знак разности квадратов расстояний: >0, если x ближе к p, чем к q.

    s = dist(x,q)^2 - dist(x,p)^2; внутри полуплоскости p (ближе к p) s >= 0.
    Квадраты расстояний раскрываются в аффинную функцию, поэтому биссектор —
    прямая и пересечение с отрезком находится линейной интерполяцией.
    """
    px, py = p
    qx, qy = q
    xx, xy = x
    return ((xx - qx) ** 2 + (xy - qy) ** 2) - ((xx - px) ** 2 + (xy - py) ** 2)


def _dedupe_ring(poly: list[Point]) -> list[Point]:
    out: list[Point] = []
    for pt in poly:
        if not out or abs(pt[0] - out[-1][0]) > 1e-9 or abs(pt[1] - out[-1][1]) > 1e-9:
            out.append(pt)
    if len(out) > 1 and abs(out[0][0] - out[-1][0]) <= 1e-9 and abs(out[0][1] - out[-1][1]) <= 1e-9:
        out.pop()
    return out


def clip_cell_against(poly: list[Point], p: Point, q: Point):
    """Отсечь выпуклый полигон ячейки p полуплоскостью «ближе к p, чем к q».

    Возвращает ``(new_poly, edge)``, где ``edge = (enter, exit)`` — отрезок на
    биссекторе p-q (новая общая граница), либо ``(new_poly, None)`` если линии
    пересечения нет. Sutherland–Hodgman; выпуклость сохраняется.
    """
    if not poly:
        return [], None
    out: list[Point] = []
    crossings: list[Point] = []
    s_prev = poly[-1]
    f_prev = closer_signed(p, q, s_prev)
    in_prev = f_prev >= -_EPS
    for cur in poly:
        f_cur = closer_signed(p, q, cur)
        in_cur = f_cur >= -_EPS
        if in_cur != in_prev:
            denom = f_prev - f_cur
            t = 0.0 if abs(denom) < _EPS else f_prev / denom
            t = max(0.0, min(1.0, t))
            hit = (s_prev[0] + t * (cur[0] - s_prev[0]),
                   s_prev[1] + t * (cur[1] - s_prev[1]))
            out.append(hit)
            crossings.append(hit)
        if in_cur:
            out.append(cur)
        s_prev, f_prev, in_prev = cur, f_cur, in_cur
    new_poly = _dedupe_ring(out)
    edge = None
    if len(crossings) >= 2:
        edge = (crossings[0], crossings[-1])
    return new_poly, edge


def vector_voronoi(sites: Sequence[Point],
                   domain: tuple[float, float, float, float] = (-180.0, -90.0, 180.0, 90.0)
                   ) -> tuple[dict[int, list[Point]], list[SharedEdge]]:
    """Построить векторную диаграмму Вороного в ограниченном боксе.

    ``domain = (min_lon, min_lat, max_lon, max_lat)``; базовый бокс обходится
    против часовой стрелки. Возвращает ``(cells, edges)``:

    * ``cells[i]`` — замкнутый полигон ячейки площадки ``i`` (список точек);
    * ``edges`` — общие биссекторные рёбра ``(i, j, [a, b])``, каждое ровно один
      раз (каноническая пара ``i < j``), с геометрией в lon/lat.
    """
    n = len(sites)
    x0, y0, x1, y1 = domain
    base = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]  # CCW

    cells: dict[int, list[Point]] = {}
    edges: list[SharedEdge] = []
    for i in range(n):
        p = sites[i]
        poly: list[Point] = list(base)
        for j in range(n):
            if i == j or len(poly) < 3:
                continue
            q = sites[j]
            poly, edge = clip_cell_against(poly, p, q)
            # общее ребро канонически излучается стороной с меньшим id,
            # чтобы каждая пара соседей была один раз (вторая сторона даёт
            # ту же геометрию, но с i>j — пропускаем).
            if edge is not None and i < j and edge[0] and edge[1]:
                edges.append((i, j, [edge[0], edge[1]]))
        cells[i] = poly if len(poly) >= 3 else []
    return cells, edges


def edge_lonlat_parts(edge: SharedEdge):
    """Геометрия общего ребра как список lon/lat частей (без разрывов шва).

    Ядро плоского бокса шов не разрывает; хелпер оставлен для единого контракта
    с боевым движковым split_line_antimeridian при сферической интеграции.
    """
    _i, _j, pts = edge
    return [pts] if len(pts) >= 2 else []


# ───────────────────────── сферический взвешенный Вороной ─────────────────────────
# Растровый _label_grid выбирает плиту по argmax_i (dot(seed_i, r) + w_i).
# Граница между двумя площадками i,j — точное векторное множество равенства:
#   dot(seed_i, r) + w_i = dot(seed_j, r) + w_j
#   dot(seed_i - seed_j, r) = w_j - w_i
# Это плоскость dot(d, r) = c; её пересечение со сферой |r|=1 — большой круг
# (c=0, равные веса) или малый круг (веса/радиусы различаются). Дуга этого круга
# в пределах покрытия и есть векторное общее ребро — без растровой сетки.

def _v3_cross(a, b):
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def _v3_dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _v3_norm(a):
    n = math.sqrt(_v3_dot(a, a))
    return (a[0] / n, a[1] / n, a[2] / n) if n > 1e-15 else (0.0, 0.0, 0.0)


def lonlat_to_unit(lon_deg: float, lat_deg: float) -> Point3:
    lo, la = math.radians(lon_deg), math.radians(lat_deg)
    return (math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la))


def unit_to_lonlat(r) -> Point:
    return (math.degrees(math.atan2(r[1], r[0])),
            math.degrees(math.asin(max(-1.0, min(1.0, r[2])))))


def spherical_bisector(seed_i, seed_j, w_i: float = 0.0, w_j: float = 0.0):
    """Параметры окружности — векторной границы двух взвешенных площадок.

    Возвращает ``(d_hat, c_prime, center, rho, u, v)``: ось плоскости, нормированное
    смещение, центр окружности на оси, радиус и ортонормированный базис дуги;
    либо ``None``, если площадки совпадают или одна полностью доминирует
    (|c'| > 1 — пересечения со сферой нет, границы не существует).
    """
    d = (seed_i[0] - seed_j[0], seed_i[1] - seed_j[1], seed_i[2] - seed_j[2])
    dn = math.sqrt(_v3_dot(d, d))
    if dn < 1e-12:
        return None
    d_hat = (d[0] / dn, d[1] / dn, d[2] / dn)
    c_prime = (w_j - w_i) / dn
    if abs(c_prime) > 1.0 + 1e-9:
        return None
    c_prime = max(-1.0, min(1.0, c_prime))
    center = (c_prime * d_hat[0], c_prime * d_hat[1], c_prime * d_hat[2])
    rho = math.sqrt(max(0.0, 1.0 - c_prime * c_prime))
    ref = (0.0, 0.0, 1.0) if abs(d_hat[2]) < 0.9 else (1.0, 0.0, 0.0)
    u = _v3_norm(_v3_cross(d_hat, ref))
    v = _v3_cross(d_hat, u)
    return d_hat, c_prime, center, rho, u, v


def sample_bisector_lonlat(params, n: int = 160) -> list[Point]:
    """Дискретизация окружности границы в lon/lat (для полилинии/дуги)."""
    _dhat, _cp, center, rho, u, v = params
    pts: list[Point] = []
    for k in range(n + 1):
        th = 2.0 * math.pi * k / n
        ct, st = math.cos(th), math.sin(th)
        r = (center[0] + rho * (ct * u[0] + st * v[0]),
             center[1] + rho * (ct * u[1] + st * v[1]),
             center[2] + rho * (ct * u[2] + st * v[2]))
        rn = _v3_norm(r)
        pts.append(unit_to_lonlat(rn))
    return pts


# ───────────────────── разрыв сферических дуг по шву ±180 ─────────────────────
# Сэмплированная биссекторная дуга непрерывна на сфере, но в lon/lat её
# представление рвётся на антимеридиане: соседние точки у +180 и -180 имеют
# raw-прыжок ~360°, хотя физически это короткий шаг через шов. Без разрыва такой
# сегмент рисуется как линия через всю карту. Идея обёртки долготы и порог
# прыжка |Δlon|>180 перенесены из vector_features.py (wrap_dx /
# split_line_antimeridian), но без импорта: vector_features может зависеть от
# этого модуля (возможен цикл). В отличие от простого разрыва по прыжку, сюда
# вставляются точки пересечения шва, чтобы части дуги сходились на антимеридиане
# и были пригодны для сборки покрытия (A3) и рендера без перелётов.

def wrap_dlon(dlon: float) -> float:
    """Короткая знаковая разность долгот в диапазоне [-180, 180] (градусы).

    Нормализует ``b.lon - a.lon`` к кратчайшему смещению: для прыжка через шов
    ±180 возвращает короткое движение (``+179 -> -179``: raw=-358, wrap=+2).
    Копия идеи ``wrap_dx`` из vector_features.py без импорта модуля. Ровно
    ±180 сохраняется: это и шов, и полярная неоднозначность (все меридианы
    сходятся на полюсе), поэтому однозначно «пересечением шва» не считается.
    """
    while dlon > 180.0:
        dlon -= 360.0
    while dlon < -180.0:
        dlon += 360.0
    return dlon


def _same_lonlat(a: Point, b: Point, eps: float = 1e-9) -> bool:
    return abs(a[0] - b[0]) <= eps and abs(a[1] - b[1]) <= eps


def split_arc_antimeridian(points: Sequence[Point], *,
                           seam_eps: float = 1e-9) -> list[list[Point]]:
    """Разорвать ломаную lon/lat на шве ±180 (antimeridian split).

    Вход — упорядоченные точки дуги (как ``sample_bisector_lonlat``), уже в
    диапазоне lon [-180, 180], lat [-90, 90]. Возвращает список частей: каждая
    часть — непрерывный кусок ломаной без прыжков через всю карту; на шве в
    разрыв вставляются точки пересечения антимеридиана, поэтому соседние части
    сходятся в одной физической точке (представленной как +180 с восточной
    стороны и -180 с западной). Части короче двух точек отбрасываются (линию
    не из чего строить). Для дуги без шва возвращается одна часть со всеми
    точками.

    Правило разрыва. Для соседних A, B считается raw-прыжок
    ``raw = B.lon - A.lon``:

    * ``|raw| <= 180`` — сегмент не пересекает шов в представлении бокса; B
      добавляется к текущей части.
    * ``|raw| > 180`` — короткий путь ``w = wrap_dlon(raw)`` идёт через
      антимеридиан. Если ``w > 0``, движение восточное через +180: доля
      пересечения ``t = (180 - A.lon) / w``, текущая часть заканчивается
      ``(+180, lat)``, новая начинается с ``(-180, lat)``. Если ``w < 0``,
      движение западное через -180: ``t = (-180 - A.lon) / w``, конец части
      ``(-180, lat)``, старт новой ``(+180, lat)``.

    Широта пересечения линейно интерполируется по ``t`` между A и B. На плотной
    дискретизации ``sample_bisector_lonlat`` (шаг параметра ~2π/n) ошибка
    пренебрежима; вставленная точка лежит на хорде между сэмплами в плоскости
    lon/lat и не пересчитывается точно по окружности биссектора — для сборки
    покрытия и рендера этой точности достаточно.

    Полярный остаток (НЕ закрыт полностью; риск A3/интеграции). На географических
    полюсах lon не определена и все меридианы сходятся. Шаг ровно с ``raw=±180``
    (дуга идёт через полюс, пример ``(10, 89.9) -> (-170, 89.9)``) не
    разрывается: это одновременно и шов, и полярный переход, однозначной точки
    шва тут нет. Такой сегмент остаётся в одной части; все его точки валидны
    по диапазонам и ``|raw|`` не превосходит 180, но в equirectangular-проекции
    он выглядит длинной горизонталью у кромки карты. Близкие к полюсу шаги с
    ``|raw| > 180`` трактуются как пересечение шва: антимеридиан тоже сходится
    на полюсе, поэтому разрыв валиден и убирает перелёт через всю карту. Точная
    сборка полярных крышек, замкнутых ячеек и тройных стыков — задача A3.
    """
    pts = [(float(lo), float(la)) for lo, la in points]
    if len(pts) < 2:
        return []  # линии нет: одноточечные части не возвращаем (контракт edge_lonlat_parts)

    parts: list[list[Point]] = []
    cur: list[Point] = [pts[0]]

    for k in range(len(pts) - 1):
        ax, ay = pts[k]
        bx, by = pts[k + 1]
        raw = bx - ax

        if abs(raw) <= 180.0:
            cur.append((bx, by))
            continue

        w = wrap_dlon(raw)

        # Вырождение raw ≈ ±360: A и B — одна физическая точка шва (-180 и +180),
        # короткого направления нет (w≈0). Рвём ломаную на шве без интерполяции.
        if abs(w) < _EPS:
            if len(cur) >= 2:
                parts.append(cur)
            cur = [(bx, by)]
            continue

        seam = 180.0 if w > 0.0 else -180.0   # шов в непрерывных координатах стороны A
        other = -seam                          # то же меридиан с другой стороны
        t = (seam - ax) / w
        if t < 0.0:
            t = 0.0
        elif t > 1.0:
            t = 1.0
        lat_x = ay + t * (by - ay)
        if lat_x < -90.0:
            lat_x = -90.0
        elif lat_x > 90.0:
            lat_x = 90.0

        s_prev: Point = (seam, lat_x)
        s_next: Point = (other, lat_x)

        # A уже на шве (t≈0): не дублируем точку, а снапим конец текущей части.
        if _same_lonlat(cur[-1], s_prev, seam_eps):
            cur[-1] = s_prev
        else:
            cur.append(s_prev)

        if len(cur) >= 2:
            parts.append(cur)

        # B уже на шве (t≈1): s_next — его представление с другой стороны, не дубль.
        new_part: list[Point] = [s_next]
        if not _same_lonlat(s_next, (bx, by), seam_eps):
            new_part.append((bx, by))
        cur = new_part

    if len(cur) >= 2:
        parts.append(cur)

    return parts
