"""Чистый векторный Вороной: ячейки-полигоны и общие рёбра с ID пар."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.vector_voronoi import (
    vector_voronoi, clip_cell_against, closer_signed,
    spherical_bisector, sample_bisector_lonlat, lonlat_to_unit,
    split_arc_antimeridian, wrap_dlon,
)
from planetgen.vector_features import typed_lines_from_shared_edges


def test_closer_signed_sign():
    p, q = (-10.0, 0.0), (10.0, 0.0)
    assert closer_signed(p, q, p) > 0      # в точке p мы ближе к p
    assert closer_signed(p, q, q) < 0      # в q — ближе к q
    assert abs(closer_signed(p, q, (0.0, 5.0))) < 1e-9  # биссектор x=0


def test_two_sites_shared_bisector_edge():
    sites = [(-10.0, 0.0), (10.0, 0.0)]
    cells, edges = vector_voronoi(sites)
    assert set(cells) == {0, 1}
    assert len(cells[0]) >= 3 and len(cells[1]) >= 3
    # ровно одно общее ребро, каноническая пара 0<1
    assert len(edges) == 1
    i, j, pts = edges[0]
    assert (i, j) == (0, 1)
    (ax, ay), (bx, by) = pts
    # биссектор двух точек на одной широте — прямая x=0 от полюса до полюса
    assert abs(ax) < 1e-6 and abs(bx) < 1e-6
    assert {round(ay), round(by)} == {-90, 90}
    # ячейки покрывают бокс и не пересекают биссектор
    for x, y in cells[0]:
        assert x <= 1e-6 and -90 - 1e-6 <= y <= 90 + 1e-6
    for x, y in cells[1]:
        assert x >= -1e-6


def test_three_sites_cells_and_topology():
    sites = [(-20.0, -5.0), (20.0, -5.0), (0.0, 25.0)]
    cells, edges = vector_voronoi(sites)
    assert len(cells) == 3
    assert all(len(poly) >= 3 for poly in cells.values())
    pairs = {(i, j) for i, j, _ in edges}
    # все рёбра — канонические пары i<j, валидные ID
    assert all(0 <= i < j < 3 for i, j in pairs)
    # у трёх площадок есть хотя бы два общих ребра (связная топология)
    assert len(edges) >= 2
    # каждая точка ребра лежит в домене и на биссекторе соответствующей пары
    for i, j, pts in edges:
        for x, y in pts:
            assert -180 - 1e-6 <= x <= 180 + 1e-6
            assert -90 - 1e-6 <= y <= 90 + 1e-6
            assert abs(closer_signed(sites[i], sites[j], (x, y))) < 1e-6


def test_clip_halfplane_keeps_closer_region():
    base = [(-180, -90), (180, -90), (180, 90), (-180, 90)]
    p, q = (-10.0, 0.0), (10.0, 0.0)
    poly, edge = clip_cell_against(base, p, q)
    assert len(poly) >= 3
    assert edge is not None
    # обрезанная ячейка целиком на стороне p (x<=0)
    assert all(x <= 1e-6 for x, _ in poly)


def test_shared_edges_motion_typed_boundary_and_fault():
    sites = [(-10.0, 0.0), (10.0, 0.0)]
    _, edges = vector_voronoi(sites)
    assert len(edges) == 1

    def ridge(p, q, lon, lat):
        return "MidOceanRidge" if {int(p), int(q)} == {0, 1} else None

    out = typed_lines_from_shared_edges(edges, ridge)
    assert "MidOceanRidge" in out
    assert out["MidOceanRidge"]["type"] in ("LineString", "MultiLineString")
    coords = out["MidOceanRidge"]["coordinates"]
    assert coords  # непустая геометрия

    # та же дуга как трансформ-фаулт (относительное движение вдоль границы)
    def fault(p, q, lon, lat):
        return "Transform" if {int(p), int(q)} == {0, 1} else None

    fout = typed_lines_from_shared_edges(edges, fault)
    assert "Transform" in fout


def test_shared_edges_none_or_raising_classifier_is_empty():
    sites = [(-10.0, 0.0), (10.0, 0.0)]
    _, edges = vector_voronoi(sites)
    assert typed_lines_from_shared_edges(edges, lambda *a: None) == {}

    def boom(*a):
        raise RuntimeError("motion unavailable")

    assert typed_lines_from_shared_edges(edges, boom) == {}


def test_spherical_unweighted_bisector_is_great_circle():
    si = lonlat_to_unit(-10.0, 0.0)
    sj = lonlat_to_unit(10.0, 0.0)
    params = spherical_bisector(si, sj, 0.0, 0.0)
    assert params is not None
    dhat, cp, center, rho, u, v = params
    assert abs(cp) < 1e-9 and abs(rho - 1.0) < 1e-9  # большой круг, веса равны
    pts = sample_bisector_lonlat(params, 200)
    assert len(pts) > 100
    d = (si[0] - sj[0], si[1] - sj[1], si[2] - sj[2])
    for lon, lat in pts:
        r = lonlat_to_unit(lon, lat)
        # точка на единичной сфере и на плоскости границы dot(d_hat,r)=c_prime
        assert abs(sum(x * x for x in r) - 1.0) < 1e-9
        assert abs(dhat[0] * r[0] + dhat[1] * r[1] + dhat[2] * r[2] - cp) < 1e-6
        # и исходное уравнение dot(d,r) = w_j - w_i = 0
        assert abs(d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) < 1e-6


def test_spherical_weighted_bisector_is_small_circle():
    si = lonlat_to_unit(-10.0, 0.0)
    sj = lonlat_to_unit(10.0, 0.0)
    # умеренная разница весов (в единицах dot), чтобы граница существовала:
    # |w_j - w_i| < |seed_i - seed_j|
    params = spherical_bisector(si, sj, 0.0, 0.1)
    assert params is not None
    dhat, cp, center, rho, u, v = params
    assert abs(cp) > 1e-6 and 0.0 < rho < 1.0  # малый круг, смещение весом
    pts = sample_bisector_lonlat(params, 120)
    assert pts
    for lon, lat in pts:
        r = lonlat_to_unit(lon, lat)
        assert abs(dhat[0] * r[0] + dhat[1] * r[1] + dhat[2] * r[2] - cp) < 1e-6


def test_wrap_dlon_normalizes_seam_jump():
    # восточный переход +179 -> -179: raw=-358, короткое смещение +2
    assert abs(wrap_dlon(-358.0) - 2.0) < 1e-9
    # западный переход -179 -> +179: raw=+358, короткое смещение -2
    assert abs(wrap_dlon(358.0) - (-2.0)) < 1e-9
    # обычные смещения и сам шов ±180 не сворачиваются
    assert wrap_dlon(2.0) == 2.0
    assert wrap_dlon(-180.0) == -180.0
    assert wrap_dlon(180.0) == 180.0


def _assert_parts_valid_no_giant_jump(parts):
    assert len(parts) >= 1
    for part in parts:
        assert len(part) >= 2
        for lon, lat in part:
            assert -180.0 <= lon <= 180.0
            assert -90.0 <= lat <= 90.0
        # ни один сегмент внутри части не пересекает всю карту (прыжок >180)
        for a, b in zip(part, part[1:]):
            assert abs(b[0] - a[0]) <= 180.0 + 1e-9


def test_split_arc_without_seam_is_single_part():
    line = [(10.0, 10.0), (20.0, 10.0), (30.0, 10.0)]
    parts = split_arc_antimeridian(line)
    assert len(parts) == 1
    assert parts[0] == line


def test_split_arc_across_seam_makes_parts_without_giant_jump():
    # плотная ломаная через антимеридиан на широте ~5°: +179 -> -179.
    arc = [(170.0, 5.0), (175.0, 5.2), (179.0, 5.5),
           (-179.0, 5.5), (-175.0, 5.2), (-170.0, 5.0)]
    # до разрыва сырой прыжок через всю карту присутствует (тест про шов)
    assert max(abs(b[0] - a[0]) for a, b in zip(arc, arc[1:])) > 180.0

    parts = split_arc_antimeridian(arc)

    # дуга возвращается несколькими частями, без перелёта через всю карту
    assert len(parts) == 2
    _assert_parts_valid_no_giant_jump(parts)

    # части сходятся на шве: восточная заканчивается +180, западная начинается -180
    assert parts[0][-1] == (180.0, 5.5)
    assert parts[1][0] == (-180.0, 5.5)

    # все исходные точки сохранены (добавлены только шовные вершины ±180)
    flat = [p for part in parts for p in part]
    for lon, lat in arc:
        assert any(abs(lon - q[0]) < 1e-9 and abs(lat - q[1]) < 1e-9 for q in flat)


def test_split_sampled_spherical_bisector_across_seam():
    # сиды на одном меридиане 90°E: биссектор — большой круг, пересекающий
    # антимеридиан вблизи экватора; полная сферическая выборка имеет прыжок шва.
    si = lonlat_to_unit(90.0, 0.0)
    sj = lonlat_to_unit(90.0, 30.0)
    params = spherical_bisector(si, sj, 0.0, 0.0)
    assert params is not None
    pts = sample_bisector_lonlat(params, 240)

    # выборка действительно пересекает шов (иначе тест не про antimeridian split)
    assert any(abs(b[0] - a[0]) > 180.0 for a, b in zip(pts, pts[1:]))

    parts = split_arc_antimeridian(pts)
    assert len(parts) >= 2
    _assert_parts_valid_no_giant_jump(parts)

    # разрыв оставляет вершины шва с обеих сторон (+180 и -180, одна физ. точка)
    seam_vertices = sum(
        1 for part in parts for lon, _ in part if abs(abs(lon) - 180.0) < 1e-9
    )
    assert seam_vertices >= 2


if __name__ == "__main__":
    test_closer_signed_sign()
    test_two_sites_shared_bisector_edge()
    test_three_sites_cells_and_topology()
    test_clip_halfplane_keeps_closer_region()
    test_shared_edges_motion_typed_boundary_and_fault()
    test_shared_edges_none_or_raising_classifier_is_empty()
    test_spherical_unweighted_bisector_is_great_circle()
    test_spherical_weighted_bisector_is_small_circle()
    test_wrap_dlon_normalizes_seam_jump()
    test_split_arc_without_seam_is_single_part()
    test_split_arc_across_seam_makes_parts_without_giant_jump()
    test_split_sampled_spherical_bisector_across_seam()
    print("vector_voronoi ok")
