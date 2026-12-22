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
from typing import Optional, Sequence

from . import vector as _vector  # нижний слой геометрии (vector.chain); без цикла

Point = tuple[float, float]
Point3 = tuple[float, float, float]
# ребро: (id_площадки_a, id_площадки_b, [точка_начала, точка_конца])
SharedEdge = tuple[int, int, list[Point]]

_EPS = 1e-12
# допуск совпадения точек дуг/шва в градусах lon/lat (≈1 см на экваторе);
# грубее вычислительного _EPS, потому что шовные вершины интерполируются.
_TOPO_EPS = 1e-7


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


def clip_cell_against(poly: list[Point], p: Point, q: Point, weight_diff: float = 0.0):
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
    f_prev = closer_signed(p, q, s_prev) - weight_diff
    in_prev = f_prev >= -_EPS
    for cur in poly:
        f_cur = closer_signed(p, q, cur) - weight_diff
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


def power_weights_from_sphere(weights):
    """Веса сферической метрики ``dot(seed,r)+w`` -> степенные веса чарта.

    Локально ``dot(s,r) ~ 1 - d_rad^2/2``, поэтому граница ``d_i^2 - 2w_i``
    совпадает с ``d_j^2 - 2w_j``; в lon/lat-чарте расстояние измеряется в
    ГРАДУСАХ, значит ``W = 2w * (180/pi)^2`` (рад^2 -> град^2). Без этого
    масштаба веса радиусов (w ~ 0.006..0.09 рад^2) тонут в градусной метрике
    и диаграмма фактически равновесная.
    """
    if weights is None:
        return None
    return [2.0 * float(w) * (180.0 / math.pi) ** 2 for w in weights]


def vector_voronoi(sites: Sequence[Point],
                   domain: tuple[float, float, float, float] = (-180.0, -90.0, 180.0, 90.0),
                   weights: Optional[Sequence[float]] = None,
                   ) -> tuple[dict[int, list[Point]], list[SharedEdge]]:
    """Построить векторную диаграмму Вороного/степенную в ограниченном боксе.

    ``domain = (min_lon, min_lat, max_lon, max_lat)``; базовый бокс обходится
    против часовой стрелки. ``weights`` (опционально) включает взвешенную
    (степенную) диаграмму: площадка ``i`` владеет точкой ``x``, если
    ``|x-s_i|² - w_i`` минимально; границы остаются прямыми (радикальные оси).
    Возвращает ``(cells, edges)``:

    * ``cells[i]`` — замкнутый полигон ячейки площадки ``i`` (список точек);
    * ``edges`` — общие биссекторные рёбра ``(i, j, [a, b])``, каждое ровно один
      раз (каноническая пара ``i < j``), с геометрией в lon/lat.
    """
    n = len(sites)
    x0, y0, x1, y1 = domain
    base = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]  # CCW
    w: list[float] = [float(x) for x in weights] if weights is not None else [0.0] * n

    cells: dict[int, list[Point]] = {}
    edges: list[SharedEdge] = []
    for i in range(n):
        p = sites[i]
        poly: list[Point] = list(base)
        for j in range(n):
            if i == j or len(poly) < 3:
                continue
            q = sites[j]
            poly, edge = clip_cell_against(poly, p, q, w[j] - w[i])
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
# Прежняя сеточная карта меток выбирала плиту по argmax_i (dot(seed_i, r) + w_i).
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


# ───────────────── A3: топология общих дуг покрытия (shared arcs) ─────────────────
#
# Плоский vector_voronoi уже отдаёт канонические рёбра (i<j), но как отдельные
# 2-точечные отрезки. Сферический режим даёт полную биссекторную окружность пары,
# разорванную по шву на несколько частей. Этот раздел собирает и то, и другое в
# ПЕРЕИСПОЛЬЗУЕМЫЕ записи общих дуг с точным соседством площадок:
#
#   SharedArc = dict с ключами
#     pair        : (a, b)  — каноническая неупорядоченная пара, a < b;
#     plate_a/b   : int     — те же id по отдельности;
#     parts       : [[Point, ...], ...] — части дуги в lon/lat (без перелётов);
#     geometry    : GeoJSON LineString (одна часть) | MultiLineString (несколько);
#     source      : "planar-voronoi" | "spherical-bisector" | ...;
#     closed      : bool    — дуга является замкнутой окружностью (сферический сэмпл);
#     seam_crossing: bool   — части сходятся на антимеридиане ±180;
#     seam_links  : int     — число шовных стыков «конец части X → начало части Y».
#
# Дедуп — по канонической паре и геометрическому ключу (множество концов для
# отрезка / каноническая ориентация полилинии), а НЕ по независимому сглаживанию
# outline: кольца двух соседей совпадают на одном биссекторе, и пара id — точный
# ключ соседства. Это чистые функции точек/дуг/весов: без сеток, IO и state.

SharedArc = dict

SOURCE_PLANAR = "planar-voronoi"
SOURCE_SPHERICAL = "spherical-bisector"


def canonical_pair(a: int, b: int) -> tuple[int, int]:
    """Каноническая неупорядоченная пара площадок: ``(min, max)`` (P<Q)."""
    a, b = int(a), int(b)
    return (a, b) if a <= b else (b, a)


def _pt_key(p: Point, ndigits: int = 9):
    return (round(float(p[0]), ndigits), round(float(p[1]), ndigits))


def _is_point(x) -> bool:
    """Точка lon/lat — последовательность двух ЧИСЕЛ (а не вложенных точек)."""
    return (isinstance(x, (tuple, list)) and len(x) >= 2
            and isinstance(x[0], (int, float)))


def _coerce_geom_to_parts(geom) -> list[list[Point]]:
    """Нормализовать геометрию в список частей-полилиний.

    Принимает:
    * одну полилинию ``[p0, p1, ...]`` (включая planar-ребро ``[a, b]``) -> одна часть;
    * список частей ``[[p0, ...], [q0, ...]]``;
    * GeoJSON ``{"type": "LineString"|"MultiLineString", "coordinates": ...}``.
    Пустые/вырожденные части (меньше двух точек) отбрасываются.
    """
    if geom is None:
        return []

    if isinstance(geom, dict):
        gtype = geom.get("type")
        coords = geom.get("coordinates") or []
        if gtype == "LineString":
            if len(coords) >= 2:
                return [[(float(x), float(y)) for x, y in coords]]
            return []
        if gtype == "MultiLineString":
            parts: list[list[Point]] = []
            for line in coords:
                if line and len(line) >= 2:
                    parts.append([(float(x), float(y)) for x, y in line])
            return parts
        return []

    if not geom:
        return []

    # Список точек? Тогда это одна полилиния (planar-ребро или одна дуга).
    if _is_point(geom[0]):
        part = [(float(p[0]), float(p[1])) for p in geom if p is not None and len(p) >= 2]
        return [part] if len(part) >= 2 else []

    # Голая точка (lon, lat), а не линия: линии из неё не построить.
    if _is_point(geom):
        return []

    # Иначе — список частей (каждая часть — список точек).
    parts = []
    for raw_part in geom:
        if raw_part and len(raw_part) >= 2 and _is_point(raw_part[0]):
            parts.append([(float(p[0]), float(p[1])) for p in raw_part])
    return parts


def _part_key(part: Sequence[Point], ndigits: int = 9):
    """Ключ части, независимый от направления обхода (разворот кольца соседа)."""
    fwd = tuple(_pt_key(p, ndigits) for p in part)
    rev = tuple(reversed(fwd))
    return min(fwd, rev)


def _add_part_dedup(parts: list[list[Point]], keys: set, part: Sequence[Point]) -> None:
    key = _part_key(part)
    if key in keys:
        return
    keys.add(key)
    parts.append([(float(p[0]), float(p[1])) for p in part])


def _on_seam_lon(lon: float, eps: float = _TOPO_EPS) -> bool:
    """Точка лежит на антимеридиане ±180 (знак долготы не важен: это один меридиан)."""
    return abs(abs(float(lon)) - 180.0) <= eps


def seam_points_match(a: Point, b: Point, eps: float = _TOPO_EPS) -> bool:
    """Физическое совпадение двух шовных вершин: ``(+180, lat)`` и ``(-180, lat)``.

    На антимеридиане восточная и западная стороны — одна физическая точка при
    одинаковой широте; знак долготы (+180/-180) — это только сторона разрыва.
    Вне шва совпадением НЕ считается (для этого есть обычный ``_same_lonlat``).
    На полюсе все меридианы сходятся, но полярное замыкание — отдельный остаток
    A3 (``assemble_polar_caps``); здесь матчим только однозначный шов.
    """
    if not (_on_seam_lon(a[0], eps) and _on_seam_lon(b[0], eps)):
        return False
    return abs(float(a[1]) - float(b[1])) <= eps


def _count_seam_links(parts: Sequence[Sequence[Point]], eps: float = _TOPO_EPS) -> int:
    """Число шовных стыков между РАЗНЫМИ частями: конец X -> начало Y на ±180."""
    starts = [(idx, part[0]) for idx, part in enumerate(parts) if len(part) >= 1]
    ends = [(idx, part[-1]) for idx, part in enumerate(parts) if len(part) >= 1]
    links = 0
    seen_pairs: set[tuple[int, int]] = set()
    for xi, end_pt in ends:
        for yi, start_pt in starts:
            if xi == yi:
                continue  # замыкание одной части (кольцо) — не межчастевый шов
            if seam_points_match(end_pt, start_pt, eps):
                pair_idx = canonical_pair(xi, yi)
                if pair_idx not in seen_pairs:
                    seen_pairs.add(pair_idx)
                    links += 1
    return links


def _has_seam_vertex(parts: Sequence[Sequence[Point]], eps: float = _TOPO_EPS) -> bool:
    for part in parts:
        for pt in part:
            if _on_seam_lon(pt[0], eps):
                return True
    return False


def _order_parts_by_seam(parts: list[list[Point]], eps: float = _TOPO_EPS) -> list[list[Point]]:
    """Упорядочить части одной дуги по шовной связности (конец X -> начало Y).

    Координатно части НЕ склеиваются через ±180: такая склейка создала бы сегмент
    +180 -> -180 с raw-прыжком ~360° (перелёт через всю карту), который split_arc
    только что убрал. «Сшивка» здесь логическая — распознать совпадающие шовные
    вершины и поставить связанные части рядом в MultiLineString. Несвязанные части
    (например, замыкание окружности не на шве) добавляются в исходном порядке;
    ни одна часть не теряется.
    """
    n = len(parts)
    if n <= 1:
        return [list(p) for p in parts]

    next_part: dict[int, int] = {}
    for xi in range(n):
        end_pt = parts[xi][-1]
        for yi in range(n):
            if xi == yi:
                continue
            if seam_points_match(end_pt, parts[yi][0], eps):
                next_part[xi] = yi
                break

    has_prev = set(next_part.values())
    head = next((i for i in range(n) if i not in has_prev), 0)

    ordered: list[list[Point]] = []
    seen: set[int] = set()
    cur = head
    while cur is not None and cur not in seen:
        seen.add(cur)
        ordered.append(list(parts[cur]))
        cur = next_part.get(cur)

    for i in range(n):  # несвязанные/замкнутые части — в исходном порядке
        if i not in seen:
            ordered.append(list(parts[i]))
    return ordered


def _parts_to_geometry(parts: Sequence[Sequence[Point]]):
    """Одна часть -> LineString, несколько -> MultiLineString, ноль -> None."""
    if not parts:
        return None
    if len(parts) == 1:
        return {"type": "LineString",
                "coordinates": [[float(x), float(y)] for x, y in parts[0]]}
    return {"type": "MultiLineString",
            "coordinates": [[[float(x), float(y)] for x, y in part] for part in parts]}


def make_shared_arc(pair, parts: Sequence[Sequence[Point]], *,
                    source: str = SOURCE_PLANAR, closed: bool = False,
                    seam_eps: float = _TOPO_EPS) -> SharedArc:
    """Собрать каноническую запись общей дуги для одной пары площадок.

    Части дедуплицируются по геометрическому ключу; пара приводится к ``a<b``.
    Шовные связи и флаг пересечения антимеридиана вычисляются по частям.
    """
    a, b = canonical_pair(pair[0], pair[1])
    unique_parts: list[list[Point]] = []
    keys: set = set()
    for part in parts or []:
        if part and len(part) >= 2:
            _add_part_dedup(unique_parts, keys, part)

    seam_links = _count_seam_links(unique_parts, seam_eps)
    seam_crossing = seam_links > 0 or (
        len(unique_parts) > 1 and _has_seam_vertex(unique_parts, seam_eps))

    return {
        "pair": (a, b),
        "plate_a": a,
        "plate_b": b,
        "parts": unique_parts,
        "geometry": _parts_to_geometry(unique_parts),
        "source": str(source),
        "closed": bool(closed),
        "seam_crossing": bool(seam_crossing),
        "seam_links": int(seam_links),
    }


def _normalize_item(item, default_source: str):
    """Сырой элемент -> ``(pair, parts, source, closed)``.

    Поддерживает:
    * SharedArc dict (повторная канонизация);
    * ``(i, j, geom)`` — planar SharedEdge или ``(i, j, parts)``;
    * ``((a, b), parts)`` — вход stitch_seam_parts, сгруппированный по паре.
    """
    if isinstance(item, dict):
        pair = item.get("pair")
        if pair is None:
            pair = (item.get("plate_a"), item.get("plate_b"))
        raw_parts = item.get("parts")
        if raw_parts:
            # parts — список частей-полилиний (или одна полилиния); coerce
            # нормализует оба представления и GeoJSON-геометрию заодно.
            parts = _coerce_geom_to_parts(raw_parts)
        else:
            parts = _coerce_geom_to_parts(item.get("geometry"))
        return (pair[0], pair[1]), parts, item.get("source", default_source), bool(item.get("closed", False))

    if isinstance(item, (tuple, list)):
        # (i, j, geom): первые два — id.
        if len(item) == 3 and isinstance(item[0], int) and isinstance(item[1], int):
            i, j, geom = item
            return (i, j), _coerce_geom_to_parts(geom), default_source, False
        # ((a, b), parts): первый элемент — пара-кортеж.
        if (len(item) == 2 and isinstance(item[0], (tuple, list))
                and len(item[0]) == 2 and isinstance(item[0][0], int)):
            pair, geom = item
            return (pair[0], pair[1]), _coerce_geom_to_parts(geom), default_source, False
        # Фолбэк: трактуем как (i, j, geom).
        if len(item) >= 3:
            return (item[0], item[1]), _coerce_geom_to_parts(item[2]), default_source, False
        if len(item) == 2 and isinstance(item[0], (tuple, list)):
            pair, geom = item
            return (pair[0], pair[1]), _coerce_geom_to_parts(geom), default_source, False

    raise TypeError(f"неподдерживаемый элемент общей дуги: {item!r}")


def _group_arcs(items, default_source: str, seam_eps: float, *, order_seam: bool):
    """Сгруппировать сырые элементы по канонической паре и собрать SharedArc.

    Части РАЗНЫХ пар никогда не смешиваются: ключ группы — каноническая пара.
    Внутри пары части дедуплицируются; для seam-входа дополнительно упорядочиваются
    по шовной связности (но не склеиваются через ±180).
    """
    groups: dict[tuple[int, int], dict] = {}
    order: list[tuple[int, int]] = []

    for item in items or []:
        pair, parts, source, closed = _normalize_item(item, default_source)
        cpair = canonical_pair(pair[0], pair[1])
        if cpair not in groups:
            groups[cpair] = {"parts": [], "keys": set(), "sources": set(), "closed": False}
            order.append(cpair)
        g = groups[cpair]
        for part in parts:
            if part and len(part) >= 2:
                _add_part_dedup(g["parts"], g["keys"], part)
        g["sources"].add(str(source))
        g["closed"] = g["closed"] or closed

    arcs: list[SharedArc] = []
    for cpair in order:
        g = groups[cpair]
        parts = g["parts"]
        if order_seam:
            parts = _order_parts_by_seam(parts, seam_eps)
        sources = g["sources"]
        source = next(iter(sources)) if len(sources) == 1 else "+".join(sorted(sources))
        arcs.append(make_shared_arc(cpair, parts, source=source,
                                    closed=g["closed"], seam_eps=seam_eps))
    return arcs


def canonical_shared_edges(edges, *, source: str = SOURCE_PLANAR,
                           seam_eps: float = _TOPO_EPS) -> list[SharedArc]:
    """Канонический список общих дуг из coverage-рёбер / парных сэмплов.

    Вход — итерируемый набор:
    * planar SharedEdge ``(i, j, [a, b])`` из :func:`vector_voronoi`;
    * ``(i, j, parts)`` со списком частей (сферический/шовный случай);
    * SharedArc dict (повторная канонизация).

    Возвращает по одной :data:`SharedArc` записи на каждую каноническую пару
    ``a<b``. Каждое геометрическое ребро — один раз: обратная ориентация
    ``(j, i, [b, a])`` и повторная эмиссия соседа схлопываются дедупом.
    Геометрия — LineString/MultiLineString в lon/lat; источник по умолчанию
    ``planar-voronoi`` (для сферических сэмплов передайте
    ``source=SOURCE_SPHERICAL`` или используйте :func:`spherical_shared_arc`).
    """
    return _group_arcs(edges, source, seam_eps, order_seam=False)


def stitch_seam_parts(arcs, *, source: str = SOURCE_SPHERICAL,
                      seam_eps: float = _TOPO_EPS) -> list[SharedArc]:
    """Сгруппировать части :func:`split_arc_antimeridian` обратно в общие дуги.

    Вход ``arcs`` — итерируемый набор ``((a, b), parts)``, ``(i, j, parts)`` или
    SharedArc, где ``parts`` — части одной биссекторной окружности/дуги пары,
    уже разорванные по шву ±180. Части группируются по ключу пары; шовные вершины
    ``(+180, lat)`` и ``(-180, lat)`` признаются одной физической точкой и
    используются для упорядочивания частей одной дуги.

    Жёсткие правила:
    * части РАЗНЫХ пар/окружностей не сшиваются и не смешиваются (отдельные
      SharedArc на каждую пару);
    * координатно части не склеиваются через антимеридиан — это вернуло бы
      перелёт +180 -> -180 через всю карту; результат — MultiLineString, где
      шовные концы логически связаны (``seam_links``), но остаются разными
      координатными массивами;
    * ни одна часть и ни одна исходная точка не теряются.

    Для дуги без шва возвращается одна LineString-часть.
    """
    return _group_arcs(arcs, source, seam_eps, order_seam=True)


def chain_arc_segments(segments, *, tolerance: float = 1e-6) -> list[list[Point]]:
    """Сшить отрезки одной дуги в упорядоченные полилинии через ``vector.chain``.

    Вход — список пар точек ``[(a, b), ...]`` (геометрия дуги, НЕ растр и не
    сетка; ``vector_features.mask_grid_to_lines`` делает то же для растра — сюда
    растр не передаётся). Используется нижний слой :data:`vector` без импорта
    ``vector_features`` (нет цикла). Несвязанные отрезки остаются отдельными
    цепями; для плотных упорядоченных сэмплов биссектора соседние отрезки
    собираются в одну линию.
    """
    if not segments:
        return []
    clean: list[tuple[Point, Point]] = []
    for seg in segments:
        try:
            a, b = seg[0], seg[1]
        except (TypeError, IndexError, KeyError):
            continue
        if not a or not b or len(a) < 2 or len(b) < 2:
            continue
        clean.append(((float(a[0]), float(a[1])), (float(b[0]), float(b[1]))))
    if not clean:
        return []
    chains = _vector.chain(clean, tolerance=tolerance)
    return [list(c) for c in chains if len(c) >= 2]


def spherical_shared_arc(plate_a: int, plate_b: int,
                         seed_i: Point3, seed_j: Point3,
                         w_i: float = 0.0, w_j: float = 0.0, *,
                         n: int = 160, seam_eps: float = _TOPO_EPS):
    """Парная взвешенная биссекторная дуга в сферическом режиме.

    Для unit-seed и весов как ``dot(seed, r) + w`` общая граница пары —
    окружность равенства :func:`spherical_bisector`; сэмплируем её
    :func:`sample_bisector_lonlat`, разрываем по шву
    :func:`split_arc_antimeridian` и сшиваем в SharedArc через
    :func:`stitch_seam_parts`.

    Возвращает SharedArc с ``source="spherical-bisector"``, либо ``None``, если
    :func:`spherical_bisector` вернул ``None``: площадки совпадают или одна
    глобально доминирует (``|c'| > 1``, пересечения со сферой нет) — тогда общей
    дуги не существует, и это честный пропуск без исключения.

    Остаток A3 (НЕ фейк). Возвращается ПОЛНАЯ окружность равенства пары. В
    покрытии из трёх и более площадок видимая общая дуга — лишь часть этой
    окружности между стыками с другими парами; обрезка по N-кратным стыкам и
    замыкание ячеек — ``assemble_junction_cells`` (остаток A3, волны A5/A6).
    Для двух площадок полная окружность и есть их общая граница.
    """
    params = spherical_bisector(seed_i, seed_j, w_i, w_j)
    if params is None:
        return None
    pts = sample_bisector_lonlat(params, n)
    parts = split_arc_antimeridian(pts)
    if not parts:
        return None
    pair = canonical_pair(plate_a, plate_b)
    arcs = stitch_seam_parts([(pair, parts)], source=SOURCE_SPHERICAL, seam_eps=seam_eps)
    return arcs[0] if arcs else None


# ─────────────────── честный остаток A3: НЕ фейк-топология ───────────────────
#
# Парные биссекторные дуги, канонический дедуп P<Q>, шов ±180 и chain-сборка
# закрыты выше и покрыты тестами. Три вещи НЕ делаются грубой выдумкой, потому
# что молча неверная замкнутая сфера хуже небольшого числа корректных дуг. Это
# явные remainder-notes для гейтированных волн A4–A7 (как A2 оставил полярный
# край split, а B4b — тонкие фринжи источников).

A3_TOPOLOGY_REMAINDER: list[dict] = [
    {
        "id": "polar-cap-closure",
        "title": "Точное замыкание полярных крышек и шва на полюсе",
        "reason": (
            "На географическом полюсе все меридианы сходятся и lon не определена; "
            "шов ±180 и полюс пересекаются, поэтому шаг raw=±180 через полюс "
            "(пример (10,89.9)->(-170,89.9)) одновременно является шовным и "
            "полярным, однозначной точки разрыва нет. split_arc_antimeridian "
            "сознательно не рвёт такой переход (см. его полярный остаток): в "
            "equirectangular он выглядит длинной горизонталью у кромки, хотя "
            "физически это короткий шаг через полюс. Нужны полярные крышки/"
            "особая топология схождения меридианов, а не линейная интерполяция "
            "широты пересечения шва."
        ),
        "needed_by": ["A6", "A7"],
        "status": "remainder-note",
    },
    {
        "id": "n-junction-cell-assembly",
        "title": "Сборка тройных/N-кратных стыков в замкнутые ячейки покрытия",
        "reason": (
            "Сферическая парная дуга — полная окружность равенства двух seed. "
            "В покрытии 3+ площадок реальная общая граница пары ограничена "
            "стыками с дугами других пар (тройные узлы Вороного); части окружности "
            "вне этих стыков принадлежат другим соседствам. Нужно найти пересечения "
            "биссекторных окружностей, нарезать дуги на стыках и собрать кольца "
            "ячеек с точной топологией узлов. Плоский vector_voronoi уже даёт "
            "замкнутые ячейки в боксе, но перенос этой сборки на сферу с швом и "
            "полюсами не завершён; грубое замыкание дало бы молча неверные кольца."
        ),
        "needed_by": ["A5", "A6"],
        "status": "remainder-note",
    },
    {
        "id": "divergent-euler-arcs",
        "title": "Топология расходящихся Эйлеровых дуг при разном вращении плит (риск R1)",
        "reason": (
            "При тектонической эволюции соседние плиты вращаются вокруг разных "
            "полюсов Эйлера; общая граница как множество точек равенства весов "
            "перестаёт быть одной статической окружностью и расходится "
            "(normal/strike-компоненты движения, transform-дуги). Сохранение shared "
            "topology на каждом шаге advance_plates, перестроение только на швах и "
            "стыках без перерастеризации — отдельная динамическая задача волны A7 "
            "после паритета статического покрытия A4–A6. В A3 динамика не "
            "моделируется и дуги не двигаются."
        ),
        "needed_by": ["A7"],
        "status": "remainder-note",
    },
]


def a3_topology_remainder() -> list[dict]:
    """Точный список незакрытых остатков A3 (копия, без мутации глобального)."""
    return [dict(item) for item in A3_TOPOLOGY_REMAINDER]


def assemble_polar_caps(*_args, **_kwargs):
    """ЗАГЛУШКА A3: точное полярное замыкание крышек/шва не реализовано.

    См. remainder ``polar-cap-closure`` и :data:`A3_TOPOLOGY_REMAINDER`.
    Вызывает :class:`NotImplementedError`, чтобы фейковая топология крышек не
    попала в генератор молча; реализация — отдельной гейтированной волной A6/A7.
    """
    raise NotImplementedError(
        "assemble_polar_caps: полярное замыкание шва/крышек — остаток A3 "
        "(polar-cap-closure), нужны полярные крышки и схождение меридианов; "
        "см. a3_topology_remainder(). Не фейк."
    )


def assemble_junction_cells(*_args, **_kwargs):
    """ЗАГЛУШКА A3: сборка N-кратных/тройных стыков в замкнутые ячейки не реализована.

    См. remainder ``n-junction-cell-assembly``. Парные дуги и шов собраны;
    нарезка сферических окружностей по стыкам и замыкание колец ячеек — волны
    A5/A6 после паритета весов/площадей.
    """
    raise NotImplementedError(
        "assemble_junction_cells: N-junction assembly сферических ячеек — остаток "
        "A3 (n-junction-cell-assembly); парные биссекторные дуги и шов готовы, "
        "замыкание колец и узлы — A5/A6; см. a3_topology_remainder(). Не фейк."
    )


def divergent_euler_arcs(*_args, **_kwargs):
    """ЗАГЛУШКА A3: динамика расходящихся Эйлеровых дуг (R1) не реализована.

    См. remainder ``divergent-euler-arcs`` и волну A7 (advance_plates);
    статическая shared-топология A3 не двигается и не перестраивается.
    """
    raise NotImplementedError(
        "divergent_euler_arcs: расходящиеся Эйлеровы дуги при разном вращении "
        "плит (R1) — остаток A3 для A7; см. a3_topology_remainder(). Не фейк."
    )


# ───────────── A4-geo: векторные площади колец и доминирование весов ─────────────
#
# Только ЧИСТАЯ геометрия (площади/ячейки) без сеточных меток
# (волны A5/A6). Никакой живой интеграции с plates.py/tectonics.py, радиусов и
# rescue, мутаций labels, IO, state и сети — это A5/A6/A7.
#
# ПОЧЕМУ ECEF-ВЕКТОРНЫЙ ИНТЕГРАЛ, А НЕ НАИВНАЯ ФОРМУЛА |A_vec|/(4π). Каждая точка
# кольца переводится в unit r=(x,y,z); разрыв долгот ±180 непрерывен в 3D
# (cos/sin совпадают, +180 и -180 — одна физическая точка), поэтому шов не даёт
# скачка, а полюс не является координатной сингулярностью (все меридианы — обычные
# 3D-точки). Векторная площадь A_vec = 0.5 Σ (r_k × r_{k+1}) = ∫_S n dA — это
# ВЕКТОРНАЯ площадь поверхности; её модуль равен телесному углу лишь в малом
# пределе. Для капа радиуса θ: |A_vec| = π sin²θ, а Ω = 2π(1-cosθ); для
# полусферы (кольцо-экватор) |A_vec| = π при Ω = 2π, т.е. наивное |A_vec|/(4π)
# дало бы 0.25 вместо верных 0.5. Поэтому сумму A_vec мы используем как ось и
# проверку вырождения, а сам телесный угол суммируем векторным ФАН-интегралом от
# внутреннего полюса: для каждого ребра (a,b) — формула телесного угла
# треугольника 2·atan2(o·(a×b), 1 + o·a + a·b + b·o) (ван Остером–Штракке).
#
# ВЕЕРНЫЙ ПОЛЮС И ОРИЕНТАЦИЯ. Знак/ориентация кольца не используются для отсечения
# (берётся |omega|). Полюс веера — центроид вершин (нормированная сумма Σr_k): он
# инвариантен к развороту порядка обхода и лежит внутри выпуклой ячейки/капа; ось
# A_vec при развороте меняет знак и уходит в антипод (тогда веер меряет дополнение
# 4π-Ω), поэтому как основная не используется. Для большого круга/симметричного
# кольца (экватор, полусферы двухсайтового покрытия) центроид границы сокращается
# до нуля — тогда фолбэк на ось A_vec: стороны большого круга равны (полусферы),
# и значение площади не зависит от ориентации.
#
# МАЛЫЕ КРУГИ И ШОВ. Длинные звенья предварительно плотнизируются по КОРОТКОМУ
# пути долготы (wrap_dlon): шов +180/-180 — нулевое/короткое 3D-звено, переход
# +179→-179 идёт через антимеридиан коротким путём, меридианное ребро полюс-полюс
# разбивается по широте (антиподальные концы не теряют векторную площадь).
# Взвешенные биссекторы — малые круги, а не геодезические: плотнизация повторяет
# фактическую кривую (малый круг / lon-lat сегмент), и ошибка хорд/больших кругов
# O(шаг²) исчезает с плотностью; это не spherical excess по длинным геодезическим
# и не planar Green по lon/lat, который врёт на полюсах и шве.

_A4_AREA_STEP_DEG = 1.0   # макс. шаг плотнизации звена lon/lat (градусы)
_A4_ZERO_AREA = 1e-12     # |A_vec| ниже — вырожденное/нулевое кольцо
_A4_CENTROID_EPS = 1e-9   # центроид границы ниже — большой круг/симметрия (фолбэк на ось)
_A4_DOM_EPS = 1e-9        # относительный допуск порога доминирования (как spherical_bisector)


def _v3_dist2(a: Point3, b: Point3) -> float:
    """Квадрат 3D-расстояния между двумя unit-точками (для дедупа шовных копий)."""
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2


def _densify_ring_ecef(ring: Sequence[Point],
                       max_step_deg: float = _A4_AREA_STEP_DEG) -> list[Point3]:
    """Замкнутое lon/lat кольцо -> плотная циклическая последовательность unit-векторов.

    Звенья дробятся по короткому пути долготы (:func:`wrap_dlon`), поэтому шов
    ±180 и антимеридианные переходы физически непрерывны в 3D, а меридианные
    рёбра не имеют антиподальных соседей. Повторные физические вершины (шовные
    дубликаты +180/-180, повтор замыкания) схлопываются; последняя-точка=первая
    не дублируется (сумма в площади берётся по циклу). Для <3 точек возвращает [].
    """
    pts = [(float(lo), float(la)) for lo, la in ring]
    if len(pts) < 3:
        return []

    # замкнуть вершинный цикл, если первая != последней в lon/lat; шовные копии
    # (+180/-180) различаются в lon, но wrap-дробление делает их нулевым звеном.
    if not (abs(pts[0][0] - pts[-1][0]) <= 1e-9 and abs(pts[0][1] - pts[-1][1]) <= 1e-9):
        pts.append((pts[0][0], pts[0][1]))

    out: list[Point3] = []
    for k in range(len(pts) - 1):
        lon1, lat1 = pts[k]
        lon2, lat2 = pts[k + 1]
        wlon = wrap_dlon(lon2 - lon1)   # короткий знаковый сдвиг, шов устойчив
        dlat = lat2 - lat1
        nsteps = max(1, int(math.ceil(max(abs(wlon), abs(dlat)) / max_step_deg)))
        for s in range(nsteps):
            t = s / nsteps
            out.append(lonlat_to_unit(lon1 + t * wlon, lat1 + t * dlat))
    out.append(lonlat_to_unit(pts[-1][0], pts[-1][1]))

    dedup: list[Point3] = []
    for r in out:
        if not dedup or _v3_dist2(r, dedup[-1]) > 1e-18:
            dedup.append(r)
    if len(dedup) > 1 and _v3_dist2(dedup[0], dedup[-1]) <= 1e-18:
        dedup.pop()
    return dedup


def spherical_ring_area_fraction(lonlat_ring: Sequence[Point]) -> float:
    """Нормированная площадь простого замкнутого lon/lat кольца на единичной сфере.

    Доля от 4π через векторный ECEF-интеграл телесного угла (без растра, без
    planar Green по lon/lat, без spherical excess по длинным геодезическим —
    взвешенные биссекторы суть малые круги). Устойчива к шву ±180, полюсам и
    дублирующим шовным вершинам (они дают нулевые 3D-звенья).

    Возвращает число в [0, 1] (клампится); ориентация/знак не отсекаются
    (берётся модуль суммы). Кольцо из <3 точек, нечисловой ввод или нулевая
    векторная площадь -> ``0.0``.

    Метод: точки -> unit r; A_vec = 0.5 Σ (r_k × r_{k+1}) (ось и вырождение);
    веер от центроида (или оси A_vec для большого круга); сумма
    2·atan2(o·(a×b), 1+o·a+a·b+b·o) по циклическим рёбрам; |omega|/(4π).
    """
    try:
        ring = [(float(lo), float(la)) for lo, la in lonlat_ring]
    except (TypeError, ValueError):
        return 0.0
    if len(ring) < 3:
        return 0.0

    r = _densify_ring_ecef(ring)
    if len(r) < 3:
        return 0.0

    m_pts = len(r)

    # Векторная площадь A_vec = 0.5 Σ cross: ось-фолбэк и проверка вырождения.
    ax = ay = az = 0.0
    for k in range(m_pts):
        cx, cy, cz = _v3_cross(r[k], r[(k + 1) % m_pts])
        ax += cx
        ay += cy
        az += cz
    ax *= 0.5
    ay *= 0.5
    az *= 0.5
    mag = math.sqrt(ax * ax + ay * ay + az * az)
    if mag < _A4_ZERO_AREA:
        return 0.0

    # Веерный полюс: центроид вершин (инвариантен к развороту, внутри выпуклой
    # ячейки/капа); для большого круга/симметрии (центроид границы ~0) — ось A_vec.
    sx = sum(p[0] for p in r)
    sy = sum(p[1] for p in r)
    sz = sum(p[2] for p in r)
    sm = math.sqrt(sx * sx + sy * sy + sz * sz)
    if sm > _A4_CENTROID_EPS:
        ox, oy, oz = sx / sm, sy / sm, sz / sm
    else:
        ox, oy, oz = ax / mag, ay / mag, az / mag

    omega = 0.0
    for k in range(m_pts):
        a = r[k]
        b = r[(k + 1) % m_pts]
        cx, cy, cz = _v3_cross(a, b)
        det = ox * cx + oy * cy + oz * cz
        oa = ox * a[0] + oy * a[1] + oz * a[2]
        ob = ox * b[0] + oy * b[1] + oz * b[2]
        ab = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
        denom = 1.0 + oa + ab + ob
        omega += 2.0 * math.atan2(det, denom)

    frac = abs(omega) / (4.0 * math.pi)
    if frac < 0.0:
        return 0.0
    if frac > 1.0:
        return 1.0
    return frac


def coverage_cell_areas(cells) -> dict[int, float]:
    """Площади замкнутых ячеек покрытия: ``dict[plate_id -> доля сферы]``.

    Вход — ``cells`` из :func:`vector_voronoi` (``dict[id -> замкнутый lon/lat
    полигон]``) либо список колец (тогда id — индекс). Бокс-ячейки уже замкнуты
    в lon/lat и не требуют шов-сборки; их сферическая площадь считается
    :func:`spherical_ring_area_fraction`. Пустые/вырожденные ячейки (``[]`` —
    площадка потеряла полигон) дают ``0.0`` без исключения. Честный геометрический
    замер: сумма по бокс-ячейкам ~1.0 (бокс [-180,180]×[-90,90] покрывает всю
    сферу); полярные/шовные остатки сферических дуг — в :func:`coverage_area_report`,
    а не фейковым замыканием.
    """
    if isinstance(cells, dict):
        items = cells.items()
    else:
        items = enumerate(cells)

    areas: dict[int, float] = {}
    for pid, ring in items:
        pid = int(pid)
        areas[pid] = spherical_ring_area_fraction(ring) if ring else 0.0
    return areas


def _phys_same_ring_point(a: Point, b: Point, eps: float = _TOPO_EPS) -> bool:
    """Физическое совпадение концов кольца: обычное lon/lat или шовное (+180/-180)."""
    return _same_lonlat(a, b, eps) or seam_points_match(a, b, eps)


def _assemble_closed_arc_ring(parts: Sequence[Sequence[Point]],
                              eps: float = _TOPO_EPS):
    """Собрать замкнутое кольцо из частей SharedArc, если они надёжно замыкаются.

    Части логически упорядочиваются по шовной связности
    (:func:`_order_parts_by_seam`); затем конец каждой части должен физически
    совпадать с началом следующей (включая шов +180/-180), а конец последней — с
    началом первой. Тогда части конкатенируются (дубликаты стыков опускаются) в
    кольцо из ≥3 точек. Если есть свободный конец (дуга не замыкается из-за
    шва/полюса/N-стыка — остатки A3), возвращается ``None``: недостающие крышки
    НЕ выдумываются и через ±180 в одну координату не мостится.
    """
    if not parts:
        return None
    ordered = _order_parts_by_seam([list(p) for p in parts], eps)
    if not ordered:
        return None
    n = len(ordered)

    for i in range(n):
        cur = ordered[i]
        nxt = ordered[(i + 1) % n]
        if not cur or not nxt:
            return None
        # конец cur -> начало nxt (для последней части nxt = первая: проверка
        # замыкания цикла); не совпало — свободный конец, кольца нет.
        if not _phys_same_ring_point(cur[-1], nxt[0], eps):
            return None

    ring: list[Point] = []
    for part in ordered:
        seg = list(part)
        if ring and _phys_same_ring_point(ring[-1], seg[0], eps):
            seg = seg[1:]
        ring.extend(seg)
    if len(ring) > 1 and _phys_same_ring_point(ring[0], ring[-1], eps):
        ring = ring[:-1]
    return ring if len(ring) >= 3 else None


def coverage_area_report(cells=None, *, arcs=None) -> dict:
    """Честный отчёт о геометрическом покрытии: частичные суммы + незамкнутые дуги.

    ``cells`` — dict ``id -> замкнутый lon/lat полигон`` из :func:`vector_voronoi`
    (или список колец): надёжный первый источник замкнутых колец. ``arcs`` —
    список SharedArc dict / planar SharedEdge ``(i, j, [a, b])`` /
    ``(i, j, parts)`` / ``((a, b), parts)``.

    Замкнувшиеся дуги измеряются в ``closed_arc_rings`` (пара, площадь, источник),
    но пока НЕ атрибутируются плите: биссекторное кольцо разделяет две площадки,
    а сборка ячеек по N-стыкам — A5/A6 (остаток ``n-junction-cell-assembly``).
    Незамкнувшиеся из-за шва/полюса/N-стыка дуги НЕ замыкаются молча: их plate id
    попадают в ``unclosed``/``remainder``, ``complete=False``, исключения нет, уже
    посчитанные площади ячеек сохраняются (частичная сумма). Это честный замер, а
    не фейк полных сфер (см. :data:`A3_TOPOLOGY_REMAINDER`,
    :func:`assemble_polar_caps`, :func:`assemble_junction_cells`).

    Возврат: ``areas`` (plate_id -> доля), ``total`` (сумма areas), ``complete``,
    ``unclosed`` (id плит с незакрытой геометрией; ``None`` для неподдерживаемых
    элементов), ``remainder`` (записи с причинами), ``closed_rings`` (число
    замкнутых колец ячеек), ``closed_arc_rings`` (замкнувшиеся дуги).
    """
    areas: dict[int, float] = {}
    unclosed: list = []
    remainder: list[dict] = []
    closed_rings = 0
    closed_arc_rings: list[dict] = []
    complete = True

    if cells is not None:
        cell_items = cells.items() if isinstance(cells, dict) else enumerate(cells)
        for pid, ring in cell_items:
            pid = int(pid)
            if not ring or len(ring) < 3:
                areas[pid] = 0.0
                if pid not in unclosed:
                    unclosed.append(pid)
                remainder.append({
                    "plate_id": pid, "kind": "cell",
                    "reason": "empty/degenerate planar cell ring (<3 vertices); "
                              "vector_voronoi returned no polygon",
                })
                complete = False
                continue
            areas[pid] = spherical_ring_area_fraction(ring)
            closed_rings += 1

    if arcs:
        for item in arcs:
            try:
                pair, parts, source, closed = _normalize_item(item, SOURCE_SPHERICAL)
            except Exception as exc:  # неподдерживаемый элемент — не валим весь отчёт
                if None not in unclosed:
                    unclosed.append(None)
                remainder.append({
                    "plate_id": None, "kind": "arc",
                    "reason": f"unsupported shared-arc item: {type(exc).__name__}: {exc}",
                })
                complete = False
                continue

            a, b = canonical_pair(pair[0], pair[1])
            ring = _assemble_closed_arc_ring(parts)
            if ring is not None:
                closed_arc_rings.append({
                    "pair": (a, b),
                    "area": spherical_ring_area_fraction(ring),
                    "source": str(source),
                    "closed_flag": bool(closed),
                })
            else:
                for pid in (a, b):
                    if pid not in unclosed:
                        unclosed.append(pid)
                remainder.append({
                    "plate_id": a, "pair": (a, b), "kind": "arc",
                    "source": str(source), "closed_flag": bool(closed),
                    "reason": (
                        "SharedArc parts do not form a closed ring (seam/pole/"
                        "N-junction A3 remainder: polar-cap-closure / "
                        "n-junction-cell-assembly; assemble_polar_caps / "
                        "assemble_junction_cells are A5/A6). No fake closure and "
                        "no +/-180 single-coordinate bridge; partial coverage only."
                    ),
                })
                complete = False

    return {
        "areas": areas,
        "total": sum(areas.values()),
        "complete": complete,
        "unclosed": unclosed,
        "remainder": remainder,
        "closed_rings": closed_rings,
        "closed_arc_rings": closed_arc_rings,
    }


def weight_dominance_threshold(dn: float) -> float:
    """Точный порог разности весов для unit-seed: ``|w_j - w_i| <= |seed_i - seed_j|``.

    ``dn = |seed_i - seed_j|`` — хордальное расстояние между unit-площадками
    (в [0, 2]); возвращается максимальная разность весов, при которой общая
    биссекторная граница ещё существует. Эквивалент ``|c_prime| <= 1`` в
    :func:`spherical_bisector` (``c_prime = (w_j - w_i)/dn``): за порогом одна
    площадка глобально доминирует и пересечения плоскости границы со сферой нет.
    Веса — в тех же единицах dot-произведения ``dot(seed, r) + w``.
    """
    return abs(float(dn))


def bisector_exists(dn: float, w_i: float = 0.0, w_j: float = 0.0) -> bool:
    """Существует ли взвешенная биссекторная граница (нет глобального доминирования).

    Чистый предикат: НЕ мутирует radii/rescue/labels (это A5/A6, не здесь). Для
    unit-seed граница есть пока ``|w_j - w_i| <= dn = |seed_i - seed_j|``;
    эквивалент ``spherical_bisector(seed_i, seed_j, w_i, w_j) is not None``.
    Совпадающие seed (``dn ~ 0``) границы не дают. ``None`` из
    :func:`spherical_bisector` уже кодирует глобальное доминирование; помощник
    лишь явно именует порог и тестируется на нём. Допуск совпадает с
    :func:`spherical_bisector` (относительный 1e-9).
    """
    dn = abs(float(dn))
    if dn < 1e-12:
        return False
    return abs(w_j - w_i) <= dn * (1.0 + _A4_DOM_EPS)



# ───────────────── сферическая сборка покрытия (отсечение полушариями) ─────────────────
# Точный взвешенный сферический Вороной без сетки: ячейка i = пересечение
# шапок dot(s_i - s_j, r) >= w_j - w_i на сфере. Кольцо хранится как вершины +
# плоскость каждого ребра (n, c): ребро k лежит на круге dot(n_k, r) = c_k,
# внутренность всегда dot(n_k, r) >= c_k (инвариант поддерживается отсечением).
# Никакой растеризации: только аналитические круги, сэмплированные по углу.

_SPH_TOL = 1e-9
_ARC_STEP_DEG = 2.0
_BASE_ARC_STEPS = 192


def _ll_unit(lon_deg: float, lat_deg: float):
    lo, la = math.radians(lon_deg), math.radians(lat_deg)
    return (math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la))


def _unit_ll(r):
    lon = math.degrees(math.atan2(r[1], r[0]))
    lat = math.degrees(math.asin(max(-1.0, min(1.0, r[2]))))
    return lon, lat


def _norm3(v):
    n = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / n, v[1] / n, v[2] / n) if n > 1e-15 else (0.0, 0.0, 0.0)


def _circle_basis(n, c):
    """Базис круга dot(n,r)=c: (u, v, alpha), r(θ)=cos(α)n+sin(α)(u cosθ+v sinθ)."""
    c = max(-1.0, min(1.0, c))
    alpha = math.acos(c)
    helper = (0.0, 0.0, 1.0) if abs(n[2]) < 0.9 else (1.0, 0.0, 0.0)
    u = _norm3((helper[1] * n[2] - helper[2] * n[1],
                helper[2] * n[0] - helper[0] * n[2],
                helper[0] * n[1] - helper[1] * n[0]))
    v = (n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0])
    return u, v, alpha


def _circle_point(n, c, u, v, alpha, theta):
    ca, sa = math.cos(alpha), math.sin(alpha)
    return (ca * n[0] + sa * (u[0] * math.cos(theta) + v[0] * math.sin(theta)),
            ca * n[1] + sa * (u[1] * math.cos(theta) + v[1] * math.sin(theta)),
            ca * n[2] + sa * (u[2] * math.cos(theta) + v[2] * math.sin(theta)))


def _plane_intersection(pl1, pl2):
    """Две точки пересечения кругов dot(n1,r)=c1 и dot(n2,r)=c2 на сфере."""
    n1, c1 = pl1
    n2, c2 = pl2
    cr = (n1[1] * n2[2] - n1[2] * n2[1],
          n1[2] * n2[0] - n1[0] * n2[2],
          n1[0] * n2[1] - n1[1] * n2[0])
    crn = math.sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2])
    if crn < 1e-12:
        return []
    cr = (cr[0] / crn, cr[1] / crn, cr[2] / crn)
    dd = n1[0] * n2[0] + n1[1] * n2[1] + n1[2] * n2[2]
    denom = 1.0 - dd * dd
    if abs(denom) < 1e-12:
        return []
    a = (c1 - c2 * dd) / denom
    b = (c2 - c1 * dd) / denom
    base = (a * n1[0] + b * n2[0], a * n1[1] + b * n2[1], a * n1[2] + b * n2[2])
    h2 = 1.0 - (base[0] ** 2 + base[1] ** 2 + base[2] ** 2)
    if h2 < -1e-9:
        return []
    h = math.sqrt(max(0.0, h2))
    return [_norm3((base[0] + h * cr[0], base[1] + h * cr[1], base[2] + h * cr[2])),
            _norm3((base[0] - h * cr[0], base[1] - h * cr[1], base[2] - h * cr[2]))]


def _ang3(a, b):
    d = max(-1.0, min(1.0, a[0] * b[0] + a[1] * b[1] + a[2] * b[2]))
    return math.acos(d)


def _arc_samples(pl, a, b, step_deg=_ARC_STEP_DEG):
    """Точки дуги круга ``pl`` от ``a`` до ``b`` (без концов), кратчайшая дуга."""
    n, c = pl
    u, v, alpha = _circle_basis(n, c)
    ta = math.atan2(sum(x * y for x, y in zip(a, v)), sum(x * y for x, y in zip(a, u)))
    tb = math.atan2(sum(x * y for x, y in zip(b, v)), sum(x * y for x, y in zip(b, u)))
    delta = (tb - ta) % (2.0 * math.pi)
    if delta > math.pi:
        delta -= 2.0 * math.pi
    steps = max(1, int(abs(math.degrees(delta)) / step_deg))
    return [_circle_point(n, c, u, v, alpha, ta + delta * (q / steps))
            for q in range(1, steps)]


def _point_in_ring(pt, poly) -> bool:
    """Even-odd попадание точки lon/lat в кольцо (последняя вершина = первой)."""
    x, y = pt
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > y) != (yj > y):
            xc = (xj - xi) * (y - yi) / (yj - yi) + xi
            if x < xc:
                inside = not inside
        j = i
    return inside


def _loop_ok(planes, point) -> bool:
    return all(point[0] * n[0] + point[1] * n[1] + point[2] * n[2] >= c - 1e-7
               for n, c in planes)


def _clip_loop(pts, planes, clip):
    """Отсечь выпуклое сферическое кольцо полушарием ``clip``: (pts, planes, arcs)."""
    m, d = clip
    cnt = len(pts)
    f = [pt[0] * m[0] + pt[1] * m[1] + pt[2] * m[2] - d for pt in pts]
    inside = [x >= -_SPH_TOL for x in f]
    out_pts, out_planes, arcs = [], [], []
    crossings = []  # (index в out_pts, точка, входит ли)
    for k in range(cnt):
        nxt = (k + 1) % cnt
        cur_pt, nxt_pt = pts[k], pts[nxt]
        cur_in, nxt_in = inside[k], inside[nxt]
        if cur_in and nxt_in:
            out_pts.append(cur_pt)
            out_planes.append(planes[k])
        elif cur_in and not nxt_in:
            cand = _plane_intersection(planes[k], clip)
            on = min(cand, key=lambda q: abs(_ang3(cur_pt, q) + _ang3(q, nxt_pt) - _ang3(cur_pt, nxt_pt))) if cand else None
            out_pts.append(cur_pt)
            out_planes.append(planes[k])
            if on is not None:
                out_pts.append(on)
                # ребро от выхода идёт по кругу отсечения до следующего входа
                out_planes.append(clip)
                crossings.append((len(out_pts) - 1, on, False))
        elif not cur_in and nxt_in:
            cand = _plane_intersection(planes[k], clip)
            on = min(cand, key=lambda q: abs(_ang3(cur_pt, q) + _ang3(q, nxt_pt) - _ang3(cur_pt, nxt_pt))) if cand else None
            if on is not None:
                out_pts.append(on)
                # ребро от входа к cur лежит на исходном ребре k
                out_planes.append(planes[k])
                crossings.append((len(out_pts) - 1, on, True))
    # Заполнить арки на плоскости отсечения между выходом и следующим входом.
    if len(crossings) >= 2:
        for idx, (pos, pt, entering) in enumerate(crossings):
            if entering:
                continue
            nxt = crossings[(idx + 1) % len(crossings)]
            if not nxt[2]:
                continue
            arc = _arc_samples(clip, pt, nxt[1])
            if arc and not _loop_ok(planes, arc[len(arc) // 2]):
                arc = list(reversed(_arc_samples(clip, nxt[1], pt)))
            insert_at = nxt[0]
            out_pts[insert_at:insert_at] = arc
            out_planes[insert_at:insert_at] = [clip] * len(arc)
            arcs.append((pts and [pt] + arc + [nxt[1]]))
            # пересчитать позиции crossings после вставки
            shift = len(arc)
            for q in range(idx + 1, len(crossings)):
                crossings[q] = (crossings[q][0] + shift, crossings[q][1], crossings[q][2])
    return out_pts, out_planes, arcs


def _cell_of(i, sites_units, weights):
    """Ячейка площадки i: (ring, arcs, whole). ring пуст при доминировании."""
    si = sites_units[i]
    cons = []
    for j in range(len(sites_units)):
        if i == j:
            continue
        sj = sites_units[j]
        d = (si[0] - sj[0], si[1] - sj[1], si[2] - sj[2])
        dn = math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
        if dn < 1e-12:
            continue
        n = (d[0] / dn, d[1] / dn, d[2] / dn)
        cc = (weights[j] - weights[i]) / dn
        if cc >= 1.0 - 1e-12:
            return [], [], False  # полностью задавлена
        if cc <= -1.0 + 1e-12:
            continue
        cons.append(((n, cc), j))
    if not cons:
        return [], [], True  # вся сфера
    (n0, c0), j0 = cons[0]
    u, v, alpha = _circle_basis(n0, c0)
    pts = [_circle_point(n0, c0, u, v, alpha, 2.0 * math.pi * k / _BASE_ARC_STEPS)
           for k in range(_BASE_ARC_STEPS)]
    planes = [(n0, c0)] * len(pts)
    arcs = [(min(i, j0), max(i, j0),
             [_circle_point(n0, c0, u, v, alpha, 2.0 * math.pi * k / 48)
              for k in range(49)])]
    for clip, j in cons[1:]:
        pts, planes, new_arcs = _clip_loop(pts, planes, clip)
        if not pts:
            return [], [], False
        if i < j:
            for arc in new_arcs:
                if arc and len(arc) >= 2:
                    arcs.append((i, j, arc))
    dense = []
    cnt = len(pts)
    for k in range(cnt):
        a = pts[k]
        b = pts[(k + 1) % cnt]
        dense.append(a)
        dense.extend(_arc_samples(planes[k], a, b))
    ring = []
    prev_lon = None
    for r in dense:
        lon, lat = _unit_ll(r)
        if prev_lon is not None:
            while lon - prev_lon > 180.0:
                lon -= 360.0
            while lon - prev_lon < -180.0:
                lon += 360.0
        ring.append((lon, lat))
        prev_lon = lon
    if ring and (abs(ring[0][0] - ring[-1][0]) > 1e-9 or abs(ring[0][1] - ring[-1][1]) > 1e-9):
        ring.append(ring[0])
    if len(ring) < 4:
        return [], arcs, False
    # Определить, какая сторона кольца — ячейка: точка seed_i почти всегда внутри.
    si_lon, si_lat = _unit_ll(si)
    ring_lons = [pt[0] for pt in ring]
    shift = 360.0 * round((sum(ring_lons) / len(ring_lons) - si_lon) / 360.0)
    probe = (si_lon + shift, si_lat)
    if _point_in_ring(probe, ring):
        return ring, arcs, False
    # Ячейка — дополнение (крышка больше полушария): рендер-кольцо = бокс минус дырка.
    box = [(-180.0 + shift, -90.0), (180.0 + shift, -90.0),
           (180.0 + shift, 90.0), (-180.0 + shift, 90.0)]
    corner = min(box, key=lambda c: (c[0] - ring[0][0]) ** 2 + (c[1] - ring[0][1]) ** 2)
    idx = box.index(corner)
    hole = ring[:-1] if ring[0] == ring[-1] else list(ring)
    bridged = hole + [hole[0], corner] + box[idx:] + box[:idx] + [corner, hole[0]]
    return bridged, arcs, False


def ring_covers_seed(ring, seed_unit) -> bool:
    """True, если кольцо ``ring`` содержит направление ``seed_unit`` (even-odd).

    Для ячеек больше полушария кольцо хранится как бокс минус дырка: точка
    внутри дырки (т.е. само «малое» кольцо) даёт False. Помогает понять,
    представляет кольцо ячейку напрямую или через дополнение.
    """
    if not ring:
        return False
    lon, lat = _unit_ll(seed_unit)
    ring_lons = [pt[0] for pt in ring]
    shift = 360.0 * round((sum(ring_lons) / len(ring_lons) - lon) / 360.0)
    return _point_in_ring((lon + shift, lat), ring)


def coverage_areas_with_complement(cells, sites_units, whole=None) -> dict[int, float]:
    """Доли сферы по кольцам с учётом дополнений: ``dict[id -> fraction]``, сумма 1.

    Кольца из :func:`weighted_spherical_cells` для ячеек больше полушария
    хранятся как «бокс минус дырка», и наивный телесный угол даёт площадь
    дырки. Если кольцо не покрывает собственный seed, берётся дополнение
    ``1 - measured``; остаток (если дополнений несколько) раздаётся поровну
    между ними. ``whole`` (ячейки на всю сферу) получают остаток целиком,
    когда они единственные.
    """
    measured = coverage_cell_areas(cells)
    total = sum(measured.values())
    fractions = {int(k): float(v) for k, v in measured.items()}
    complement = []
    whole = set(whole or ())
    for i, ring in (cells.items() if isinstance(cells, dict) else enumerate(cells)):
        i = int(i)
        if not ring:
            if i in whole:
                fractions[i] = 1.0
            continue
        seed = sites_units[i] if i < len(sites_units) else None
        if seed is not None and not ring_covers_seed(ring, seed):
            complement.append(i)
    if complement:
        deficit = max(0.0, 1.0 - total)
        share = deficit / len(complement)
        for i in complement:
            fractions[i] = share
    elif whole and len(whole) == 1 and total < 1.0 - 1e-9:
        fractions[next(iter(whole))] = 1.0 - total
    return fractions


def weighted_spherical_cells(sites_units, weights, *, only=None):
    """Точные взвешенные сферические ячейки Вороного отсечением шапками.

    ``sites_units`` — единичные векторы, ``weights`` — веса ``w`` в метрике
    ``dot(seed, r) + w``. ``only`` ограничивает расчёт одной площадкой (для
    локального rescue без пересчёта всех ячеек). Возвращает
    ``(cells, arcs, whole_sphere)``: ``cells[i]`` — замкнутое lon/lat кольцо
    (развёрнутое по шву; пусто, если площадка задавлена). Для ячеек больше
    полушария кольцо дополняется границей бокса (even-odd: бокс минус дырка),
    поэтому площадь такого кольца нельзя мерить наивно — см. ``cell_is_whole``
    и ``_point_in_ring``; ``arcs`` — общие дуги ``(i, j, [pts])``
    (каноническая пара ``i < j``), ``whole_sphere`` — id с ячейкой на всю сферу.
    """
    indices = [only] if only is not None else range(len(sites_units))
    cells: dict[int, list] = {}
    arcs: list = []
    whole: set[int] = set()
    for i in indices:
        ring, cell_arcs, is_whole = _cell_of(i, sites_units, weights)
        cells[i] = ring
        arcs.extend(cell_arcs)
        if is_whole:
            whole.add(i)
    return cells, arcs, whole

def build_vector_coverage(seeds_units, weights, width=360.0, height=180.0,
                         plate_count=None, points_range=(24, 160),
                         cap_radius_deg=6.0, polar_plates="random",
                         cap_min_plates=2, cap_crust=None):
    """Построить контуры плит из векторного покрытия (planar power diagram + Chaikin).

    Контуры плит строятся из общих
    рёбер planar ``vector_voronoi`` (чистые полигоны, диагональные рёбра,
    без растровых меток). Веса площадок учитываются как степенная диаграмма
    (W = 2w; локальная эквивалентность сферической метрике ``dot(seed,r)+w``),
    поэтому плиты с большим радиусом получают большие ячейки. Рёбра
    диагональные (не 90°) и сшиваются через ``vector.chain``; каждая ячейка
    замыкается, затем Чайкин (2 итерации) скругляет углы.

    Параметры:
      seeds_units — список единичных векторов (x,y,z), по одному на плиту.
      weights — веса площадок в метрике ``dot(seed, r) + w``.
      width/height — размер карты в градусах (по умолчанию 360×180).
      plate_count — число плит (если None, берётся len(seeds_units)).

    Возвращает: list of list of pieces, каждая piece — список (x_map, y_map)
    в map-координатах [0,width]×[0,height], совместимо с ``Plate.outline``.

    Ограничения (честно):
      - Плоская метрика lon/lat со степенными весами (W=2w): топология
        соседства приближает сферический взвешенный Вороной, но границы -
        прямые в чарте, а не малые круги; у полюсов возможны искажения.
        Сферическая сборка (``weighted_spherical_cells``) существует как
        отдельное ядро, но в живой путь не включена: точный паритет остаётся
        открытым риском (UML §7).
      - Rescue малых плит здесь не выполняется (делается в ``build_plates``).
    """
    import math

    from . import vector as _vector

    n = plate_count if plate_count is not None else len(seeds_units)
    if n == 0:
        return []

    sites = []
    for su in seeds_units[:n]:
        x, y, z = su
        lon = math.degrees(math.atan2(y, x))
        lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
        sites.append((lon, lat))

    power_weights = power_weights_from_sphere(weights[:n]) if weights is not None else None
    cells, _edges = vector_voronoi(sites, weights=power_weights)

    outlines = []
    for i in range(n):
        poly = cells.get(i, [])
        if not poly or len(poly) < 3:
            outlines.append([])
            continue
        ring = list(poly)
        if ring[0] != ring[-1]:
            ring.append(ring[0])
        # Чайкин (2 итерации) для скругления углов.
        if len(ring) >= 4:
            closed = ring[0] == ring[-1]
            pts = ring[:-1] if closed else list(ring)
            for _pass in range(2):
                new_pts = []
                nn = len(pts)
                for k in range(nn):
                    p0 = pts[k]
                    p1 = pts[(k + 1) % nn]
                    q = (p0[0] + (p1[0] - p0[0]) * 0.25, p0[1] + (p1[1] - p0[1]) * 0.25)
                    r = (p0[0] + (p1[0] - p0[0]) * 0.75, p0[1] + (p1[1] - p0[1]) * 0.75)
                    new_pts.append(q)
                    new_pts.append(r)
                pts = new_pts
            if closed:
                pts.append(pts[0])
            ring = pts
        map_ring = [((lon + 180.0) % 360.0, 90.0 - lat) for lon, lat in ring]
        # Разрезать по шву, чтобы куски не перелетали через карту.
        pieces = []
        cur = [map_ring[0]]
        for a, b in zip(map_ring, map_ring[1:]):
            dx = b[0] - a[0]
            on_seam = (min(abs(a[0]), abs(a[0] - 360.0)) < 1e-6
                       or min(abs(b[0]), abs(b[0] - 360.0)) < 1e-6)
            if on_seam:
                dx = 0.0
            if dx > 180.0:
                t = (0.0 - a[0]) / (b[0] - 360.0 - a[0])
                y0 = a[1] + t * (b[1] - a[1])
                cur.append((0.0, y0))
                pieces.append(cur)
                cur = [(360.0, y0)]
            elif dx < -180.0:
                t = (360.0 - a[0]) / (b[0] + 360.0 - a[0])
                y0 = a[1] + t * (b[1] - a[1])
                cur.append((360.0, y0))
                pieces.append(cur)
                cur = [(0.0, y0)]
            cur.append(b)
        pieces.append(cur)
        good = []
        for piece in pieces:
            if len(piece) >= 3:
                if piece[0] != piece[-1]:
                    piece = piece + [piece[0]]
                good.append(piece)
        outlines.append(good)
    return outlines
