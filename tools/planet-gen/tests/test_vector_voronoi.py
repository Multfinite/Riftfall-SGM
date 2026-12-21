"""Чистый векторный Вороной: ячейки-полигоны и общие рёбра с ID пар."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.vector_voronoi import (
    vector_voronoi, clip_cell_against, closer_signed,
    spherical_bisector, sample_bisector_lonlat, lonlat_to_unit,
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


if __name__ == "__main__":
    test_closer_signed_sign()
    test_two_sites_shared_bisector_edge()
    test_three_sites_cells_and_topology()
    test_clip_halfplane_keeps_closer_region()
    test_shared_edges_motion_typed_boundary_and_fault()
    test_shared_edges_none_or_raising_classifier_is_empty()
    test_spherical_unweighted_bisector_is_great_circle()
    test_spherical_weighted_bisector_is_small_circle()
    print("vector_voronoi ok")
