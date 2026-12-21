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
