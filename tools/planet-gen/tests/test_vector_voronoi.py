"""Чистый векторный Вороной: ячейки-полигоны и общие рёбра с ID пар."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.vector_voronoi import (
    vector_voronoi, clip_cell_against, closer_signed,
    spherical_bisector, sample_bisector_lonlat, lonlat_to_unit,
    split_arc_antimeridian, wrap_dlon,
    canonical_shared_edges, stitch_seam_parts, chain_arc_segments,
    spherical_shared_arc, canonical_pair, seam_points_match,
    a3_topology_remainder,
    assemble_polar_caps, assemble_junction_cells, divergent_euler_arcs,
    SOURCE_PLANAR, SOURCE_SPHERICAL,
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


# ───────────────────────── A3: топология общих дуг ─────────────────────────

def test_canonical_shared_edges_two_sites_single_dedup_arc():
    sites = [(-10.0, 0.0), (10.0, 0.0)]
    _, edges = vector_voronoi(sites)
    assert len(edges) == 1

    arcs = canonical_shared_edges(edges)
    assert len(arcs) == 1
    arc = arcs[0]

    # каноническая неупорядоченная пара P<Q, id по отдельности
    assert arc["pair"] == (0, 1)
    assert arc["plate_a"] == 0 and arc["plate_b"] == 1
    assert arc["source"] == SOURCE_PLANAR
    assert arc["geometry"]["type"] == "LineString"
    assert len(arc["parts"]) == 1

    # геометрия дуги лежит на биссекторе пары (для равных площадок это x=0)
    for lon, lat in arc["geometry"]["coordinates"]:
        assert abs(closer_signed(sites[0], sites[1], (lon, lat))) < 1e-6

    # обратная ориентация того же ребра и повторная эмиссия соседа — один раз
    i, j, pts = edges[0]
    reversed_edge = (j, i, [pts[1], pts[0]])
    arcs2 = canonical_shared_edges(list(edges) + [reversed_edge, reversed_edge])
    assert len(arcs2) == 1
    assert arcs2[0]["pair"] == (0, 1)
    assert len(arcs2[0]["parts"]) == 1


def test_canonical_shared_edges_three_sites_connected_no_dup_pairs():
    sites = [(-20.0, -5.0), (20.0, -5.0), (0.0, 25.0)]
    _, edges = vector_voronoi(sites)
    assert len(edges) >= 2

    expected_pairs = sorted({canonical_pair(i, j) for i, j, _ in edges})
    arcs = canonical_shared_edges(edges)
    got_pairs = [a["pair"] for a in arcs]

    # ровно одна запись на каждую пару, без дублей, все пары канонические P<Q
    assert len(arcs) == len(expected_pairs)
    assert sorted(got_pairs) == expected_pairs
    assert len(got_pairs) == len(set(got_pairs))
    assert all(a < b for a, b in got_pairs)

    # связная топология: каждая дуга — валидная lon/lat геометрия на биссекторе
    for arc in arcs:
        i, j = arc["pair"]
        assert arc["source"] == SOURCE_PLANAR
        assert arc["geometry"]["type"] in ("LineString", "MultiLineString")
        assert len(arc["parts"]) >= 1
        for part in arc["parts"]:
            assert len(part) >= 2
            for lon, lat in part:
                assert -180.0 - 1e-6 <= lon <= 180.0 + 1e-6
                assert -90.0 - 1e-6 <= lat <= 90.0 + 1e-6
                assert abs(closer_signed(sites[i], sites[j], (lon, lat))) < 1e-6

    # подача рёбер в обеих ориентациях не плодит дубли пар и частей
    both_orientations = list(edges) + [
        (j, i, [pts[1], pts[0]]) for i, j, pts in edges
    ]
    arcs_both = canonical_shared_edges(both_orientations)
    assert len(arcs_both) == len(expected_pairs)
    assert sorted(a["pair"] for a in arcs_both) == expected_pairs


def test_seam_points_match_physical_equivalence():
    # +180 и -180 одной широты — одна физическая точка антимеридиана
    assert seam_points_match((180.0, 5.5), (-180.0, 5.5))
    assert seam_points_match((-180.0, 0.0), (180.0, -0.0))  # -0.0 == 0.0
    # вне шва совпадением не считается
    assert not seam_points_match((10.0, 5.0), (-10.0, 5.0))
    # разные широты на шве — разные точки
    assert not seam_points_match((180.0, 5.0), (-180.0, 6.0))


def test_stitch_seam_parts_roundtrip_no_loss_no_giant_jump():
    # сиды на одном меридиане 90°E: биссектор — большой круг, пересекающий шов
    si = lonlat_to_unit(90.0, 0.0)
    sj = lonlat_to_unit(90.0, 30.0)
    params = spherical_bisector(si, sj, 0.0, 0.0)
    assert params is not None
    pts = sample_bisector_lonlat(params, 240)
    split_parts = split_arc_antimeridian(pts)
    assert len(split_parts) >= 2  # кейс реально рвётся на антимеридиане

    # stitch для ОДНОЙ пары/одной окружности
    arcs = stitch_seam_parts([((0, 1), split_parts)])
    assert len(arcs) == 1
    arc = arcs[0]
    assert arc["pair"] == (0, 1)
    assert arc["source"] == SOURCE_SPHERICAL

    # части не потеряны: число частей как после split, все исходные точки на месте
    assert len(arc["parts"]) == len(split_parts)
    flat = [p for part in arc["parts"] for p in part]
    for lon, lat in pts:
        assert any(abs(lon - q[0]) < 1e-7 and abs(lat - q[1]) < 1e-7 for q in flat)

    # сборка не возвращает перелётов: внутри частей нет прыжков >180
    for part in arc["parts"]:
        assert len(part) >= 2
        for a, b in zip(part, part[1:]):
            assert abs(b[0] - a[0]) <= 180.0 + 1e-9

    # шов распознан: части сходятся +180/-180, это MultiLineString из всех частей
    assert arc["seam_crossing"] is True
    assert arc["seam_links"] >= 1
    assert arc["geometry"]["type"] == "MultiLineString"
    assert len(arc["geometry"]["coordinates"]) == len(split_parts)

    # части РАЗНЫХ пар/окружностей не сшиваются: две пары — отдельные записи
    other_parts = split_arc_antimeridian(sample_bisector_lonlat(params, 240))
    two = stitch_seam_parts([((0, 1), split_parts), ((2, 3), other_parts)])
    assert sorted(a["pair"] for a in two) == [(0, 1), (2, 3)]
    for a in two:
        assert len(a["parts"]) == len(split_parts)


def test_spherical_shared_arc_weighted_and_dominance_skip():
    si = lonlat_to_unit(-10.0, 0.0)
    sj = lonlat_to_unit(10.0, 0.0)

    # умеренная разница весов: граница существует (малый круг), это SharedArc
    arc = spherical_shared_arc(0, 1, si, sj, 0.0, 0.1, n=120)
    assert arc is not None
    assert arc["pair"] == (0, 1)
    assert arc["source"] == SOURCE_SPHERICAL
    assert arc["geometry"]["type"] in ("LineString", "MultiLineString")
    assert len(arc["parts"]) >= 1

    # точки дуги лежат на взвешенной биссекторной плоскости dot(d_hat, r) = c'
    params = spherical_bisector(si, sj, 0.0, 0.1)
    assert params is not None
    dhat, cp, _center, _rho, _u, _v = params
    for part in arc["parts"]:
        for lon, lat in part:
            r = lonlat_to_unit(lon, lat)
            assert abs(dhat[0] * r[0] + dhat[1] * r[1] + dhat[2] * r[2] - cp) < 1e-5

    # глобальное доминирование: |w_j - w_i| > |seed_i - seed_j| -> пересечения
    # нет (|c'|>1): честный пропуск None без исключения, а не выдуманная дуга
    assert spherical_bisector(si, sj, 0.0, 1.0) is None
    assert spherical_shared_arc(0, 1, si, sj, 0.0, 1.0) is None

    # совпадающие seed тоже не дают границы
    assert spherical_shared_arc(2, 3, si, si, 0.0, 0.0) is None


def test_chain_arc_segments_reconstructs_polyline():
    line = [(0.0, 0.0), (1.0, 1.0), (2.0, 1.0), (3.0, 0.0)]
    segments = list(zip(line, line[1:]))
    chains = chain_arc_segments(segments)
    assert len(chains) == 1
    assert chains[0] == [list(p) for p in line] or chains[0] == line

    # пустой/невалидный вход — пустой результат, без исключения
    assert chain_arc_segments([]) == []
    assert chain_arc_segments([(None, (1.0, 1.0))]) == []


def test_a3_topology_remainder_and_honest_stubs():
    rem = a3_topology_remainder()
    ids = {r["id"] for r in rem}
    assert {
        "polar-cap-closure",
        "n-junction-cell-assembly",
        "divergent-euler-arcs",
    } <= ids
    for r in rem:
        assert r["reason"]
        assert r["needed_by"]
        assert r["status"] == "remainder-note"

    # заглушки честно сообщают о незакрытом остатке, а не возвращают фейковую топологию
    for fn in (assemble_polar_caps, assemble_junction_cells, divergent_euler_arcs):
        try:
            fn()
        except NotImplementedError:
            pass
        else:
            raise AssertionError(f"{fn.__name__} должен поднимать NotImplementedError")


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
    test_canonical_shared_edges_two_sites_single_dedup_arc()
    test_canonical_shared_edges_three_sites_connected_no_dup_pairs()
    test_seam_points_match_physical_equivalence()
    test_stitch_seam_parts_roundtrip_no_loss_no_giant_jump()
    test_spherical_shared_arc_weighted_and_dominance_skip()
    test_chain_arc_segments_reconstructs_polyline()
    test_a3_topology_remainder_and_honest_stubs()
    print("vector_voronoi ok")
