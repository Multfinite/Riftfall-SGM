"""Вода: озёра во впадинах и реки по стоку.

Порядок важен и повторяет физику:

1. **Приоритетный затопление** (priority flood). Из клеток океана растёт «вода»:
   уровень в клетке — максимум из её высоты и уровня, с которого вода пришла.
   Так для каждой впадины находится точка перелива — самая низкая седловина,
   через которую вода уходит к морю. Это и есть уровень озера.
2. **Озёра** — клетки, где уровень затопления выше собственной высоты. Уровень
   озера равен переливу: выше вода не поднимется, ниже — не удержится.
3. **Реки** — по затопленной поверхности крутизна вниз даёт направление стока;
   площадь водосбора накапливается вниз по течению, отсюда ширина и глубина.

Никаких порогов «на глаз»: и озёра, и реки получаются из рельефа. Глубину озёр
можно ограничить параметрами `lake_depth_min_m` и `lake_depth_max_m`, но по
умолчанию ограничений нет: уровень озера — это перелив, и обрезать его значило
бы придумывать за рельеф.
"""

from __future__ import annotations

import heapq
import math

# Ширина реки от площади водосбора: w ≈ 2 · √A (м, км²) — степенной закон
# русла, близкий к эмпирическому w ~ A^0.5 для равнинных рек.
# Значения ниже — умолчания; в генераторе они приходят из `PlanetParams`
# (`river_width_coeff`, `min_river_area_km2`, ...), поэтому их можно менять
# через `--set`, не правя код.
WIDTH_COEFF = 2.0
# Глубина от ширины: крупные реки глубже, но медленнее растут.
DEPTH_COEFF = 0.05
# Порог водосбора: ниже него река не рисуется. Клетка сетки 720×360 — это
# около 4 400 км², поэтому порог задан в этих единицах, а не «на глаз»:
# 60 000 км² примерно соответствует началу постоянного водотока.
MIN_RIVER_AREA_KM2 = 60_000.0


def _neighbours(i: int, j: int, nx: int, ny: int):
    yield (i - 1) % nx, j
    yield (i + 1) % nx, j
    if j > 0:
        yield i, j - 1
    if j < ny - 1:
        yield i, j + 1


def ocean_mask(field: list[list[float]], nx: int, ny: int, sea_level: float = 0.0):
    """Маска настоящего океана: крупнейшая связная область ниже уровня моря.

    Важно различать океан и замкнутую впадину. Обе ниже уровня моря, но впадина
    не соединена с морем, значит вода в ней стоит на уровне перелива, а не на
    нуле. Если стартовать затопление из всех клеток ниже нуля сразу, впадины
    получают уровень моря и исчезают: озёр не остаётся.
    """
    below = [[field[j][i] <= sea_level for i in range(nx)] for j in range(ny)]
    seen = [[False] * nx for _ in range(ny)]
    best_cells = []

    for j in range(ny):
        for i in range(nx):
            if not below[j][i] or seen[j][i]:
                continue
            stack = [(i, j)]
            seen[j][i] = True
            cells = []
            while stack:
                ci, cj = stack.pop()
                cells.append((ci, cj))
                for ni, nj in _neighbours(ci, cj, nx, ny):
                    if below[nj][ni] and not seen[nj][ni]:
                        seen[nj][ni] = True
                        stack.append((ni, nj))
            if len(cells) > len(best_cells):
                best_cells = cells

    mask = [[False] * nx for _ in range(ny)]
    for ci, cj in best_cells:
        mask[cj][ci] = True
    return mask


def priority_flood(field: list[list[float]], nx: int, ny: int, sea_level: float = 0.0,
                   seeds=None):
    """Уровень затопления в каждой клетке: до какой высоты поднимется вода.

    Клетки океана — истоки: вода уже есть. Дальше обход по возрастанию уровня:
    клетка получает максимум из своей высоты и уровня соседа, через который вода
    пришла. Так впадина заполняется ровно до перелива.
    """
    inf = float("inf")
    fill = [[inf] * nx for _ in range(ny)]
    heap: list[tuple[float, int, int]] = []

    if seeds is None:
        seeds = ocean_mask(field, nx, ny, sea_level)

    for j in range(ny):
        for i in range(nx):
            if seeds[j][i]:
                fill[j][i] = sea_level
                heapq.heappush(heap, (sea_level, i, j))

    while heap:
        level, i, j = heapq.heappop(heap)
        if level > fill[j][i]:
            continue
        for ni, nj in _neighbours(i, j, nx, ny):
            candidate = max(level, field[nj][ni])
            if candidate < fill[nj][ni]:
                fill[nj][ni] = candidate
                heapq.heappush(heap, (candidate, ni, nj))
    return fill


def find_lakes(field: list[list[float]], fill: list[list[float]], nx: int, ny: int,
               sea_level: float = 0.0, depth_min_m=None, depth_max_m=None):
    """Озёра: связные области, где вода стоит выше дна.

    Уровень озера — **перелив**, то есть самая низкая седловина, через которую
    вода уходит. По умолчанию ничего не ограничивается: обрезать перелив значило
    бы придумывать за рельеф.

    Параметры `depth_min_m` и `depth_max_m` (в метрах) позволяют ограничить
    глубину. Смысл разный, потому что физика разная:

    * `depth_max_m` — потолок глубины: уровень опускается до `дно + предел`;
    * `depth_min_m` — порог отсева: лужи мельче порога не считаются озёрами,
      потому что уровень поднять выше перелива нельзя.

    Оба по умолчанию `None` — без ограничений.
    """
    visited = [[False] * nx for _ in range(ny)]
    lakes = []
    for j in range(ny):
        for i in range(nx):
            if visited[j][i]:
                continue
            if not (fill[j][i] > field[j][i] + 1e-6 and fill[j][i] > sea_level):
                continue

            stack = [(i, j)]
            visited[j][i] = True
            cells = []
            level = fill[j][i]
            while stack:
                ci, cj = stack.pop()
                cells.append((ci, cj))
                if fill[cj][ci] > level:
                    level = fill[cj][ci]
                for ni, nj in _neighbours(ci, cj, nx, ny):
                    if visited[nj][ni]:
                        continue
                    if fill[nj][ni] > field[nj][ni] + 1e-6 and fill[nj][ni] > sea_level:
                        if abs(fill[nj][ni] - level) < 1e-9 or fill[nj][ni] <= level:
                            visited[nj][ni] = True
                            stack.append((ni, nj))

            if not cells:
                continue
            bottom = min(field[cj][ci] for ci, cj in cells)
            spill = level

            if depth_max_m is not None:
                level = min(spill, bottom + depth_max_m)
            if depth_min_m is not None and level - bottom < depth_min_m:
                continue

            lakes_cells = [
                (ci, cj) for ci, cj in cells
                if field[cj][ci] < level and fill[cj][ci] >= level - 1e-9
            ]
            if not lakes_cells:
                lakes_cells = [c for c in cells if field[c[1]][c[0]] < level]
            if not lakes_cells:
                continue
            sx = sum(c[0] for c in lakes_cells) / len(lakes_cells)
            sy = sum(c[1] for c in lakes_cells) / len(lakes_cells)
            lakes.append({
                "level": level,
                "spill": spill,
                "bottom": bottom,
                "depth": level - bottom,
                "cells": lakes_cells,
                "area_cells": len(lakes_cells),
                "center": (sx, sy),
            })
    lakes.sort(key=lambda lake: lake["area_cells"], reverse=True)
    return lakes


def _neighbours8(i: int, j: int, nx: int, ny: int):
    """8 соседей с длиной шага: 1 по осям, sqrt(2) по диагонали."""
    for di, dj in ((-1, 0), (1, 0), (0, -1), (0, 1),
                  (-1, -1), (-1, 1), (1, -1), (1, 1)):
        ni, nj = i + di, j + dj
        if nj < 0 or nj >= ny:
            continue
        yield ni % nx, nj, (math.sqrt(2.0) if di and dj else 1.0)


def flow_directions(field: list[list[float]], fill: list[list[float]], nx: int, ny: int,
                    cos_lat: list[float]):
    """Направление стока и площадь водосбора в клетках.

    Стоку идёт к соседу с наименьшим уровнем затопления; на ровных участках
    порядок фиксирован индексами, поэтому результат детерминирован.
    """
    receiver = [[-1] * nx for _ in range(ny)]
    order = []
    for j in range(ny):
        for i in range(nx):
            here = fill[j][i]
            best = None
            best_slope = 0.0
            for ni, nj, dist in _neighbours8(i, j, nx, ny):
                candidate = fill[nj][ni]
                drop = (here - candidate) / dist
                if drop > best_slope + 1e-12:
                    best_slope = drop
                    best = nj * nx + ni
            receiver[j][i] = -1 if best is None else best
            order.append((here, i, j))

    # Разбор равнин: внутри залитых впадин и озёр уровень ровный, строгого
    # уклона нет, и без этого сток обрывался в первой же клетке озера -
    # реки выходили обрубками по 3-4 узла. Клетки без стока получают
    # направление к ближайшему «выходу» (клетке со стоком) по BFS на том же
    # уровне затопления; порядок детерминирован индексом.
    from collections import deque

    resolved = [[receiver[j][i] >= 0 for i in range(nx)] for j in range(ny)]
    queue: deque = deque()
    for j in range(ny):
        for i in range(nx):
            if resolved[j][i]:
                queue.append((i, j))
    while queue:
        i, j = queue.popleft()
        for ni, nj, _dist in _neighbours8(i, j, nx, ny):
            if resolved[nj][ni]:
                continue
            if abs(fill[nj][ni] - fill[j][i]) > 1e-9:
                continue
            receiver[nj][ni] = j * nx + i
            resolved[nj][ni] = True
            queue.append((ni, nj))

    order.sort(key=lambda item: (-item[0], item[2], item[1]))

    area = [[max(cos_lat[j], 1e-6) for _ in range(nx)] for j in range(ny)]
    for _level, i, j in order:
        target = receiver[j][i]
        if target >= 0:
            tj, ti = divmod(target, nx)
            area[tj][ti] += area[j][i]
    return receiver, area


def trace_rivers(receiver, area, field, fill, nx: int, ny: int, cos_lat: list[float],
                 cell_area_km2: float, min_area_km2: float = MIN_RIVER_AREA_KM2,
                 width_coeff: float = WIDTH_COEFF, depth_coeff: float = DEPTH_COEFF,
                 sea_level: float = 0.0):
    """Цепочки рек: от истока до моря или озера.

    Река начинается там, где водосбор превысил порог, а выше по течению
    порога нет — иначе получились бы обрывки посреди русла.
    """
    has_river = [[area[j][i] * cell_area_km2 >= min_area_km2 for i in range(nx)]
                 for j in range(ny)]

    upstream_count = [[0] * nx for _ in range(ny)]
    for j in range(ny):
        for i in range(nx):
            target = receiver[j][i]
            if target >= 0 and has_river[j][i]:
                tj, ti = divmod(target, nx)
                if has_river[tj][ti]:
                    upstream_count[tj][ti] += 1

    rivers = []
    for j in range(ny):
        for i in range(nx):
            if not has_river[j][i] or upstream_count[j][i] > 0:
                continue
            nodes = []
            ci, cj = i, j
            # НЕ обрываем на уже пройденной клетке: река идёт до моря/озера,
            # наложение с магистралью для линий безвредно, зато каждая река
            # целиком, а не обрубок до первого слияния.
            while True:
                nodes.append((ci, cj))
                target = receiver[cj][ci]
                if target < 0:
                    break
                tj, ti = divmod(target, nx)
                # Устье: в океан река не заходит (иначе «подводные реки»).
                if field[tj][ti] <= sea_level:
                    break
                if not has_river[tj][ti]:
                    nodes.append((ti, tj))
                    break
                ci, cj = ti, tj
            if len(nodes) >= 3:
                rivers.append(nodes)

    rivers.sort(key=lambda chain: len(chain), reverse=True)
    return rivers
