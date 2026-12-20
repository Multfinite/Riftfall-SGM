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

from typing import Sequence

Point = tuple[float, float]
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
