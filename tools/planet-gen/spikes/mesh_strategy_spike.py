"""Спайк T01: выбор стратегии полигональной сетки климата.

Сравниваются две стратегии построения сферической сетки-меша для
`planetgen/climate/mesh.py` (контракт `docs/contracts/climate-mesh-contract.md`):

A. Вороной на сфере по адаптивным точкам: Fibonacci-сфера (базовая
   плотность ~1°) + сгущение у берега/рельефа (кандидаты Fibonacci ~0.33°,
   отбор по синтетическому полю берега/гор).
B. Икосаэдрическая геосетка: равномерная триангуляция икосаэдра частоты f
   (вершины -> ячейки-двойники) + адаптивное красное-зелёное уточнение
   треугольников у берега/рельефа. Двойник — барицентрический (вершины
   ячейки: середины рёбер и центроиды треугольников), площадь ячейки =
   1/3 суммы площадей инцидентных треугольников.

Ограничения спайка:
- синтетическое поле берега/гор — детерминированная аналитическая функция
  от единичного вектора точки (не реальный рельеф); нужно только для
  одинакового распределения сгущения в обеих стратегиях;
- для стратегии A используется `scipy.spatial.ConvexHull` (и `cKDTree` для
  контроля минимального расстояния) — это инструмент прототипа спайка, а
  НЕ зависимость проекта: в `planet-gen` сейчас только numpy/stdlib.
  Поэтому для A отдельно фиксируется стоимость «эталонного» построения
  выпуклой оболочки; стратегия B реализована целиком на numpy.

Запуск (из `tools/planet-gen`):

    python spikes/mesh_strategy_spike.py
    python spikes/mesh_strategy_spike.py --json Q:\\Temp\\mesh_spike.json

Печатает JSON-сводку с числами: N ячеек, сумма площадей / (4π),
отклонение покрытия, число соседей (min/mean/max, доля <3), время
построения по этапам, время поиска по (lat, lon).
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import time
from pathlib import Path

import numpy as np

FOUR_PI = 4.0 * math.pi
DEG = math.pi / 180.0
GOLDEN_THETA = math.pi * (3.0 - math.sqrt(5.0))
EARTH_RADIUS_M = 6371000.0  # радиус для перевода стерадиан в м² (справочно)


# ── общее: аналитическое поле «берег/горы» ──────────────────────────────────

# (lon°, lat°, sigma_rad, amp) — фиксированные «континенты».
_CONTINENTS = (
    (-100.0, 45.0, 0.55, 1.00),
    (10.0, 20.0, 0.50, 0.95),
    (80.0, 50.0, 0.60, 1.05),
    (140.0, -25.0, 0.48, 0.90),
    (-60.0, -20.0, 0.45, 0.95),
    (170.0, 10.0, 0.35, 0.55),
    (40.0, -45.0, 0.30, 0.65),
)
# (lon°, lat°, sigma_rad, amp) — горные массивы (узкие/высокие).
_MOUNTAINS = (
    (80.0, 40.0, 0.10, 1.00),
    (-105.0, 42.0, 0.11, 0.95),
    (-65.0, -22.0, 0.09, 0.90),
    (140.0, -28.0, 0.08, 0.85),
    (15.0, 22.0, 0.07, 0.80),
)


def _unit_from_lonlat(lon_deg: float, lat_deg: float) -> np.ndarray:
    lon, lat = lon_deg * DEG, lat_deg * DEG
    return np.array([math.cos(lat) * math.cos(lon),
                     math.cos(lat) * math.sin(lon),
                     math.sin(lat)], dtype=float)


def _blobs(xyz: np.ndarray, blobs) -> np.ndarray:
    """Сумма гауссовых пятен на сфере по хордовой метрике (1 - dot)."""
    total = np.zeros(xyz.shape[:-1], dtype=float)
    for lon, lat, sigma, amp in blobs:
        c = _unit_from_lonlat(lon, lat)
        d2 = 2.0 * (1.0 - xyz @ c)
        total += amp * np.exp(-d2 / (2.0 * sigma * sigma))
    return total


def refine_score(xyz: np.ndarray) -> np.ndarray:
    """Скор сгущения: прибрежная полоса + горные массивы, [0, 1]."""
    land = _blobs(xyz, _CONTINENTS)
    coast = np.exp(-((land - 0.55) / 0.10) ** 2)
    mount = _blobs(xyz, _MOUNTAINS)
    mount = np.clip((mount - 0.45) / 0.35, 0.0, 1.0)
    return np.clip(np.maximum(coast, mount), 0.0, 1.0)


# ── геометрия сферы ─────────────────────────────────────────────────────────

def tri_solid_angle(a: np.ndarray, b: np.ndarray, c: np.ndarray) -> np.ndarray:
    """Телесный угол сферического треугольника (a,b,c) на единичной сфере."""
    num = np.abs(np.einsum("...i,...i->...", a, np.cross(b, c)))
    den = (1.0 + np.einsum("...i,...i->...", a, b)
           + np.einsum("...i,...i->...", b, c)
           + np.einsum("...i,...i->...", c, a))
    return 2.0 * np.arctan2(num, den)


def fibonacci_sphere(n: int) -> np.ndarray:
    """Детерминированная Fibonacci-сфера: n равномерных точек (n,3)."""
    i = np.arange(n, dtype=float)
    z = 1.0 - 2.0 * (i + 0.5) / n
    r = np.sqrt(np.clip(1.0 - z * z, 0.0, 1.0))
    phi = i * GOLDEN_THETA
    return np.stack([r * np.cos(phi), r * np.sin(phi), z], axis=1)


def _adjacency_from_edges(edges: np.ndarray, n: int):
    """CSR-смежность по неориентированным рёбрам (E,2)."""
    row = np.concatenate([edges[:, 0], edges[:, 1]])
    col = np.concatenate([edges[:, 1], edges[:, 0]])
    order = np.lexsort((col, row))
    row_s = row[order]
    col_s = col[order]
    counts = np.bincount(row_s, minlength=n)
    starts = np.concatenate([[0], np.cumsum(counts)]).astype(np.int64)
    return starts, col_s, counts


def _unique_edges(triangles: np.ndarray) -> np.ndarray:
    e = np.concatenate([triangles[:, [0, 1]], triangles[:, [1, 2]],
                        triangles[:, [2, 0]]])
    e.sort(axis=1)
    return np.unique(e, axis=0)


def _lookup_nearest_time(points: np.ndarray, queries: np.ndarray,
                         chunk: int = 128) -> float:
    """Время поиска ближайшего центра (перебор по чанкам, единый для обеих)."""
    t0 = time.perf_counter()
    best = 0
    for start in range(0, len(queries), chunk):
        q = queries[start:start + chunk]
        dots = q @ points.T
        best += int(np.sum(np.argmax(dots, axis=1)))
    _ = best
    return time.perf_counter() - t0


def _sample_queries(n: int = 2000, seed: int = 20261216) -> np.ndarray:
    rng = np.random.default_rng(seed)
    p = rng.normal(size=(n, 3))
    p /= np.linalg.norm(p, axis=1, keepdims=True)
    return p


# ── стратегия A: Вороной на сфере по адаптивным точкам ──────────────────────

def adaptive_points(n_base: int, fine_factor: int, score_thresh: float,
                    min_sep_deg: float) -> tuple[np.ndarray, dict]:
    """Базовая Fibonacci-сфера + сгущение в зоне score > thresh."""
    if fine_factor < 2:
        raise ValueError("fine_factor >= 2")
    t0 = time.perf_counter()
    base = fibonacci_sphere(n_base)
    cand = fibonacci_sphere(n_base * fine_factor)
    sc = refine_score(cand)
    zone = sc >= score_thresh
    idx = np.nonzero(zone)[0]
    cand_zone = cand[idx]
    # Контроль минимального расстояния до базовых точек (без сливеров).
    from scipy.spatial import cKDTree
    tree = cKDTree(base)
    min_chord = 2.0 * math.sin(0.5 * min_sep_deg * DEG)
    dist, _ = tree.query(cand_zone, k=1)
    keep = dist >= min_chord
    refined = cand_zone[keep]
    pts = np.concatenate([base, refined], axis=0)
    elapsed = time.perf_counter() - t0
    # доля площади зоны сгущения (оценка по кандидатам)
    zone_frac = float(len(idx) / len(cand))
    info = {
        "points_base": int(n_base),
        "points_refined": int(len(refined)),
        "points_total": int(len(pts)),
        "zone_fraction_est": round(zone_frac, 4),
        "points_time_s": round(elapsed, 3),
    }
    return pts, info


def build_voronoi_mesh(points: np.ndarray) -> dict:
    """Ячейки Вороного на сфере = двойник выпуклой оболочки точек.

    Для прототипа спайка используется scipy.spatial.ConvexHull (только
    здесь, в инструменте сравнения). Возвращает центры, площади (стерад.),
    смежность, число вершин полигонов и время этапов.
    """
    from scipy.spatial import ConvexHull
    n = len(points)
    t0 = time.perf_counter()
    hull = ConvexHull(points)
    simplices = np.asarray(hull.simplices, dtype=np.int64)
    t_hull = time.perf_counter() - t0

    # Ориентация треугольников наружу и центры Вороного (нормали).
    a = points[simplices[:, 0]]
    b = points[simplices[:, 1]]
    c = points[simplices[:, 2]]
    normals = np.cross(b - a, c - a)
    flip = np.einsum("ij,ij->i", normals, a) < 0.0
    simplices[flip] = simplices[flip][:, [0, 2, 1]]
    a = points[simplices[:, 0]]
    b = points[simplices[:, 1]]
    c = points[simplices[:, 2]]
    normals = np.cross(b - a, c - a)
    normals /= np.linalg.norm(normals, axis=1, keepdims=True)
    vc = normals  # вершины Вороного = нормированные нормали граней
    face_area = tri_solid_angle(a, b, c)

    t1 = time.perf_counter()
    # вершина -> инцидентные грани (CSR без питона)
    vids = simplices.ravel()
    fids = np.repeat(np.arange(len(simplices), dtype=np.int64), 3)
    order = np.argsort(vids, kind="stable")
    vids_s = vids[order]
    fids_s = fids[order]
    starts = np.searchsorted(vids_s, np.arange(n + 1))

    cell_area = np.zeros(n, dtype=float)
    poly_vert_count = np.zeros(n, dtype=np.int64)
    for i in range(n):
        sl = slice(starts[i], starts[i + 1])
        fs = fids_s[sl]
        p = points[i]
        centers = vc[fs]
        # касательный базис в p
        ref = np.array([0.0, 0.0, 1.0]) if abs(p[2]) < 0.9 else np.array([1.0, 0.0, 0.0])
        e1 = np.cross(p, ref)
        e1 /= np.linalg.norm(e1)
        e2 = np.cross(p, e1)
        u = centers @ e1
        v = centers @ e2
        ang = np.arctan2(v, u)
        idx = np.argsort(ang)
        ring = centers[idx]
        nxt = np.roll(ring, -1, axis=0)
        pi = np.broadcast_to(p, ring.shape)
        cell_area[i] = float(np.sum(tri_solid_angle(pi, ring, nxt)))
        poly_vert_count[i] = len(ring)
    t_dual = time.perf_counter() - t1

    t2 = time.perf_counter()
    edges = _unique_edges(simplices)
    starts_e, _, counts = _adjacency_from_edges(edges, n)
    t_adj = time.perf_counter() - t2

    return {
        "n_cells": int(n),
        "n_edges": int(len(edges)),
        "n_faces": int(len(simplices)),
        "centers": points,
        "areas_sr": cell_area,
        "neighbor_counts": counts,
        "poly_vert_count": poly_vert_count,
        "times": {
            "hull_s": round(t_hull, 3),
            "dual_areas_s": round(t_dual, 3),
            "adjacency_s": round(t_adj, 3),
            "build_total_s": round(t_hull + t_dual + t_adj, 3),
        },
    }


# ── стратегия B: икосаэдрическая геосетка (numpy-only) ──────────────────────

def _icosahedron():
    phi = (1.0 + math.sqrt(5.0)) / 2.0
    v = np.array([
        (-1, phi, 0), (1, phi, 0), (-1, -phi, 0), (1, -phi, 0),
        (0, -1, phi), (0, 1, phi), (0, -1, -phi), (0, 1, -phi),
        (phi, 0, -1), (phi, 0, 1), (-phi, 0, -1), (-phi, 0, 1),
    ], dtype=float)
    v /= np.linalg.norm(v, axis=1, keepdims=True)
    f = np.array([
        (0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11),
        (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8),
        (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9),
        (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1),
    ], dtype=np.int64)
    # ориентация наружу
    a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
    flip = np.einsum("ij,ij->i", np.cross(b - a, c - a), a) < 0.0
    f[flip] = f[flip][:, [0, 2, 1]]
    return v, f


def icosa_grid(freq: int) -> tuple[np.ndarray, np.ndarray]:
    """Равномерная триангуляция икосаэдра частоты freq (чистый numpy)."""
    base_v, base_f = _icosahedron()
    # Базисные точки каждой грани (барицентрические решётки).
    ij = [(i, j) for i in range(freq + 1) for j in range(freq + 1 - i)]
    ii = np.array([p[0] for p in ij], dtype=np.int64)
    jj = np.array([p[1] for p in ij], dtype=np.int64)
    kk = freq - ii - jj
    m = len(ii)
    w = np.stack([ii, jj, kk], axis=1).astype(float) / freq  # (m,3)
    all_pts = []
    for fi in range(20):
        A, B, C = base_v[base_f[fi]]
        pts = w[:, [0]] * A + w[:, [1]] * B + w[:, [2]] * C
        pts /= np.linalg.norm(pts, axis=1, keepdims=True)
        all_pts.append(pts)
    pts = np.concatenate(all_pts, axis=0)  # (20*m, 3)
    # идентификация общих вершин по квантованному ключу
    q = np.rint(pts * 1e6).astype(np.int64) + 1_000_000
    keys = (q[:, 0] * 2_000_001 + q[:, 1]) * 2_000_001 + q[:, 2]
    uniq, first, inverse = np.unique(keys, return_index=True,
                                     return_inverse=True)
    verts = pts[first]
    verts /= np.linalg.norm(verts, axis=1, keepdims=True)
    gid_all = inverse.reshape(20, m)
    # треугольники
    tri_list = []
    # up: i+j <= freq-1: (i,j),(i+1,j),(i,j+1)
    up_m = (ii + jj) <= freq - 1
    up_i, up_j = ii[up_m], jj[up_m]
    # down: i+j <= freq-2: (i+1,j),(i,j+1),(i+1,j+1)
    dn_m = (ii + jj) <= freq - 2
    dn_i, dn_j = ii[dn_m], jj[dn_m]
    # индексы в решётке (i,j)
    lut = -np.ones((freq + 1, freq + 1), dtype=np.int64)
    lut[ii, jj] = np.arange(m)
    idx_up0 = lut[up_i, up_j]
    idx_up1 = lut[up_i + 1, up_j]
    idx_up2 = lut[up_i, up_j + 1]
    idx_dn0 = lut[dn_i + 1, dn_j]
    idx_dn1 = lut[dn_i, dn_j + 1]
    idx_dn2 = lut[dn_i + 1, dn_j + 1]
    for fi in range(20):
        g = gid_all[fi]
        t_up = np.stack([g[idx_up0], g[idx_up1], g[idx_up2]], axis=1)
        t_dn = np.stack([g[idx_dn0], g[idx_dn1], g[idx_dn2]], axis=1)
        tri_list.append(t_up)
        tri_list.append(t_dn)
    tris = np.concatenate(tri_list, axis=0)
    # проверка ориентации: нормаль наружу
    a, b, c = verts[tris[:, 0]], verts[tris[:, 1]], verts[tris[:, 2]]
    flip = np.einsum("ij,ij->i", np.cross(b - a, c - a), a) < 0.0
    tris[flip] = tris[flip][:, [0, 2, 1]]
    return verts, tris


def refine_triangles(verts: np.ndarray, tris: np.ndarray,
                     marked: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Красно-зелёное уточнение: 4/3/2 треугольника вместо отмеченных.

    Согласованность без T-стыков: помечаются рёбра отмеченных треугольников;
    треугольник с 3/2/1 помеченными рёбрами делится на 4/3/2 соответственно.
    """
    m_tri = len(tris)
    e = np.stack([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]],
                 axis=1)  # (M,3,2)
    e_sorted = np.sort(e, axis=2)
    flat = e_sorted.reshape(-1, 2)
    keys, inv = np.unique(flat, axis=0, return_inverse=True)
    inv = inv.reshape(m_tri, 3)
    n_edges = len(keys)

    marked = np.asarray(marked, dtype=bool)
    mark_e = np.zeros(n_edges, dtype=bool)
    if marked.any():
        mark_e[inv[marked].ravel()] = True
    n_new = int(mark_e.sum())
    if n_new == 0:
        return verts, tris

    mid_pts = verts[keys[mark_e, 0]] + verts[keys[mark_e, 1]]
    mid_pts /= np.linalg.norm(mid_pts, axis=1, keepdims=True)
    n_v = len(verts)
    mid_of_edge = -np.ones(n_edges, dtype=np.int64)
    mid_of_edge[mark_e] = n_v + np.arange(n_new, dtype=np.int64)
    new_verts = np.concatenate([verts, mid_pts], axis=0)

    edge_marked = mark_e[inv]            # (M,3)
    mids = mid_of_edge[inv]              # (M,3), -1 если не помечено
    cnt = edge_marked.sum(axis=1)
    out = []

    keep = cnt == 0
    if keep.any():
        out.append(tris[keep])

    # cnt == 3: красное деление на 4
    sel = cnt == 3
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m01, m12, m20 = mids[sel, 0], mids[sel, 1], mids[sel, 2]
        out.append(np.stack([a, m01, m20], axis=1))
        out.append(np.stack([m01, b, m12], axis=1))
        out.append(np.stack([m20, m12, c], axis=1))
        out.append(np.stack([m01, m12, m20], axis=1))

    # cnt == 1: зелёное деление на 2 (по одному помеченному ребру)
    for k in range(3):
        sel = (cnt == 1) & edge_marked[:, k]
        if not sel.any():
            continue
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m = mids[sel, k]
        if k == 0:    # ребро (a,b), противоположная c
            out.append(np.stack([a, m, c], axis=1))
            out.append(np.stack([m, b, c], axis=1))
        elif k == 1:  # ребро (b,c), противоположная a
            out.append(np.stack([a, b, m], axis=1))
            out.append(np.stack([a, m, c], axis=1))
        else:         # ребро (c,a), противоположная b
            out.append(np.stack([a, b, m], axis=1))
            out.append(np.stack([b, c, m], axis=1))

    # cnt == 2: деление на 3 (два помеченных ребра)
    # не помечено e2 (c,a): помечены e0 (m01), e1 (m12)
    sel = (cnt == 2) & (~edge_marked[:, 2])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m01, m12 = mids[sel, 0], mids[sel, 1]
        out.append(np.stack([a, m01, c], axis=1))
        out.append(np.stack([m01, m12, c], axis=1))
        out.append(np.stack([m01, b, m12], axis=1))
    # не помечено e0 (a,b): помечены e1 (m12), e2 (m20)
    sel = (cnt == 2) & (~edge_marked[:, 0])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m12, m20 = mids[sel, 1], mids[sel, 2]
        out.append(np.stack([b, m12, a], axis=1))
        out.append(np.stack([m12, m20, a], axis=1))
        out.append(np.stack([m12, c, m20], axis=1))
    # не помечено e1 (b,c): помечены e2 (m20), e0 (m01)
    sel = (cnt == 2) & (~edge_marked[:, 1])
    if sel.any():
        t = tris[sel]
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m20, m01 = mids[sel, 2], mids[sel, 0]
        out.append(np.stack([c, m20, b], axis=1))
        out.append(np.stack([m20, m01, b], axis=1))
        out.append(np.stack([m20, a, m01], axis=1))

    return new_verts, np.concatenate(out, axis=0)


def build_geodesic_mesh(freq: int, refine_levels: int,
                        score_thresh: float) -> dict:
    """Икосаэдрическая геосетка + красное-зелёное уточнение (numpy-only)."""
    t0 = time.perf_counter()
    verts, tris = icosa_grid(freq)
    t_base = time.perf_counter() - t0
    t_ref = 0.0
    for _level in range(refine_levels):
        t = time.perf_counter()
        cen = verts[tris].mean(axis=1)
        cen /= np.linalg.norm(cen, axis=1, keepdims=True)
        sc = refine_score(cen)
        marked = sc >= score_thresh
        if not marked.any():
            break
        verts, tris = refine_triangles(verts, tris, marked)
        t_ref += time.perf_counter() - t
    verts /= np.linalg.norm(verts, axis=1, keepdims=True)

    t1 = time.perf_counter()
    a = verts[tris[:, 0]]
    b = verts[tris[:, 1]]
    c = verts[tris[:, 2]]
    face_area = tri_solid_angle(a, b, c)
    n = len(verts)
    # барицентрический двойник: площадь ячейки = 1/3 суммы площадей
    # инцидентных треугольников
    cell_area = np.zeros(n, dtype=float)
    contrib = face_area / 3.0
    for k in range(3):
        np.add.at(cell_area, tris[:, k], contrib)
    edges = _unique_edges(tris)
    starts, _, counts = _adjacency_from_edges(edges, n)
    t_dual = time.perf_counter() - t1

    return {
        "n_cells": int(n),
        "n_edges": int(len(edges)),
        "n_faces": int(len(tris)),
        "centers": verts,
        "areas_sr": cell_area,
        "neighbor_counts": counts,
        # полигон двойника: 2*v вершин на ячейку (v середин + v центроидов)
        "poly_vert_count": 2 * counts,
        "times": {
            "base_grid_s": round(t_base, 3),
            "refine_s": round(t_ref, 3),
            "dual_areas_adj_s": round(t_dual, 3),
            "build_total_s": round(t_base + t_ref + t_dual, 3),
        },
    }


# ── сводка и оценка размера ─────────────────────────────────────────────────

def mesh_summary(mesh: dict, queries: np.ndarray) -> dict:
    n = mesh["n_cells"]
    total_sr = float(np.sum(mesh["areas_sr"]))
    counts = mesh["neighbor_counts"]
    t_lookup = _lookup_nearest_time(mesh["centers"], queries)
    return {
        "n_cells": int(n),
        "n_edges": int(mesh["n_edges"]),
        "area_sum_sr": round(total_sr, 9),
        "area_sum_over_4pi": round(total_sr / FOUR_PI, 9),
        "coverage_error": f"{abs(total_sr / FOUR_PI - 1.0):.3e}",
        "area_min_m2": round(float(mesh["areas_sr"].min()) * EARTH_RADIUS_M ** 2, 3),
        "area_mean_m2": round(float(mesh["areas_sr"].mean()) * EARTH_RADIUS_M ** 2, 3),
        "area_max_m2": round(float(mesh["areas_sr"].max()) * EARTH_RADIUS_M ** 2, 3),
        "neighbors_min": int(counts.min()),
        "neighbors_mean": round(float(counts.mean()), 3),
        "neighbors_max": int(counts.max()),
        "cells_lt3_neighbors": int((counts < 3).sum()),
        "polygon_vertices_total": int(np.sum(mesh["poly_vert_count"])),
        "lookup_2000_queries_s": round(t_lookup, 4),
        "lookup_us_per_query": round(t_lookup / len(queries) * 1e6, 2),
        "times": mesh["times"],
    }


def size_estimate(mesh: dict, sample_cells: int = 200) -> dict:
    """Оценка размера хранения (JSON-логический vs npz-бинарный).

    Точные байты считаются по числу записей и dtype; JSON-оценка — по
    средней длине строки ячейки/ребра на синтетическом образце из
    `sample_cells` ячеек с реальным средним числом вершин полигона.
    """
    n = mesh["n_cells"]
    e = mesh["n_edges"]
    v = float(np.mean(mesh["poly_vert_count"]))
    mean_deg = int(round(float(np.mean(mesh["neighbor_counts"]))))
    sample_cell = {
        "id": 12345,
        "center": {"lon": -123.45678, "lat": -45.67891},
        "areaM2": 1234567890.123456,
        "polygon": [[[-123.45678, -45.67891]] * int(round(v))],
        "neighbors": [1234] * mean_deg,
    }
    sample_edge = {"a": 12345, "b": 12346, "lengthM": 123456.789,
                   "sharedLengthM": 123456.789}
    cell_bytes = len(json.dumps(sample_cell, separators=(",", ":")))
    edge_bytes = len(json.dumps(sample_edge, separators=(",", ":")))
    json_bytes = n * (cell_bytes + 2) + e * (edge_bytes + 2) + 4096
    # npz: общие вершины двойника (Vd ~ E+F) + CSR полигонов/соседей/рёбер
    n_faces = mesh["n_faces"] if "n_faces" in mesh else 2 * n - 4
    vd = e + n_faces
    poly_entries = int(round(v * n))
    npz_bytes = (
        n * 2 * 8            # centers lon/lat float64
        + n * 8              # area float64
        + (n + 1) * 4        # polygon offsets int32
        + poly_entries * 4   # polygon vertex ids int32
        + vd * 2 * 8         # dual vertices lon/lat float64
        + (n + 1) * 4        # neighbor offsets int32
        + 2 * e * 4          # neighbor ids int32
        + e * 2 * 4          # edge a,b int32
        + e * 2 * 8          # edge length/shared float64
    )
    return {
        "json_est_mb": round(json_bytes / 1e6, 2),
        "npz_uncompressed_est_mb": round(npz_bytes / 1e6, 2),
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--voronoi-base", type=int, default=41253,
                    help="базовых точек Fibonacci (1° -> 41253)")
    ap.add_argument("--voronoi-fine", type=int, default=9,
                    help="множитель плотности кандидатов сгущения")
    ap.add_argument("--voronoi-thresh", type=float, default=0.5)
    ap.add_argument("--voronoi-min-sep-deg", type=float, default=0.20)
    ap.add_argument("--geodesic-freq", type=int, default=64)
    ap.add_argument("--geodesic-levels", type=int, default=2)
    ap.add_argument("--geodesic-thresh", type=float, default=0.85,
                    help="порог сгущения геосетки (N ~ 87 тыс. при freq=64, lv=2)")
    ap.add_argument("--json", type=Path, default=None)
    args = ap.parse_args(argv)

    queries = _sample_queries()
    report = {
        "spike": "climate-mesh-strategy/1",
        "env": {
            "python": sys.version.split()[0],
            "numpy": np.__version__,
        },
        "synthetic_field": {
            "continents": len(_CONTINENTS),
            "mountains": len(_MOUNTAINS),
            "note": "аналитическое поле берега/гор, не реальный рельеф",
        },
        "strategies": {},
    }
    try:
        import scipy
        report["env"]["scipy_spike_only"] = scipy.__version__
    except Exception:  # pragma: no cover
        report["env"]["scipy_spike_only"] = None

    # — A: Вороной по адаптивным точкам —
    points, pinfo = adaptive_points(
        args.voronoi_base, args.voronoi_fine,
        args.voronoi_thresh, args.voronoi_min_sep_deg)
    vmesh = build_voronoi_mesh(points)
    vsum = mesh_summary(vmesh, queries)
    report["strategies"]["voronoi_adaptive"] = {
        "points": pinfo,
        "summary": vsum,
        "size": size_estimate(vmesh),
    }

    # — B: икосаэдрическая геосетка с адаптивным уточнением —
    gmesh = build_geodesic_mesh(
        args.geodesic_freq, args.geodesic_levels, args.geodesic_thresh)
    gsum = mesh_summary(gmesh, queries)
    report["strategies"]["icosahedral_geodesic_adaptive"] = {
        "params": {
            "freq": args.geodesic_freq,
            "refine_levels": args.geodesic_levels,
            "score_thresh": args.geodesic_thresh,
        },
        "summary": gsum,
        "size": size_estimate(gmesh),
    }

    text = json.dumps(report, ensure_ascii=False, indent=2)
    print(text)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(text + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
