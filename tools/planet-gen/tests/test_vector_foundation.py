#!/usr/bin/env python3
"""VEC-V1a: vector foundation smoke/regression tests.

Checks:
- mesh_adapter parity: N/E/area/neighbor symmetry/a<b preserved
- DomainGraph.validate() ok on adapted mesh
- vector-regions schema round-trip (dict -> graph -> dict)
- spherely wrapper: area + union adjacent smoke, antimeridian-safe pieces
- determinism: same mesh -> same graph/schema
"""
from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh as mesh_mod
from planetgen.climate.polygons import _antimeridian_safe_pieces
from planetgen.vector_regions import (
    AREA_REL_TOL,
    SCHEMA,
    VERSION,
    Domain,
    DomainGraph,
    from_dict,
    mesh_to_domain_graph,
    to_dict,
)
from planetgen.vector_regions.coverage import (
    clean_edges,
    remove_duplicate_edges,
    validate_topology,
)
from planetgen.vector_regions.dissolve import (
    build_dissolved_domain,
    geography_to_pieces,
)
from planetgen.vector_regions import spherical_ops


def build_small():
    return mesh_mod.build_mesh(freq=4, refine_levels=0)


def test_adapter_parity():
    m = build_small()
    g = mesh_to_domain_graph(m)
    assert g.n_domains == m.n_cells
    assert g.n_edges == m.n_edges
    # area parity
    mesh_sum = sum(c.area_m2 for c in m.cells)
    dom_sum = sum(d.area_m2 for d in g.domains)
    assert abs(mesh_sum - dom_sum) <= 1e-6
    sphere = 4.0 * math.pi * m.radius_m * m.radius_m
    assert abs(dom_sum - sphere) / sphere <= AREA_REL_TOL
    # symmetry and a<b
    for i, d in enumerate(g.domains):
        assert d.id == i
        assert d.neighbors == sorted(set(d.neighbors))
        for j in d.neighbors:
            assert i in g.domains[j].neighbors
    for e in g.edges:
        assert 0 <= e.a < e.b < g.n_domains
        assert e.length_m > 0.0
        assert e.shared_length_m > 0.0
    # edge pairs match neighbor pairs
    pairs = {(e.a, e.b) for e in g.edges}
    neigh_pairs = set()
    for i, d in enumerate(g.domains):
        for j in d.neighbors:
            if i < j:
                neigh_pairs.add((i, j))
    assert pairs == neigh_pairs
    rep = g.validate()
    assert rep["ok"] is True, rep
    assert rep["area_rel_error"] <= AREA_REL_TOL
    print("adapter parity ok", g.n_domains, g.n_edges)


def test_schema_round_trip():
    m = build_small()
    g = mesh_to_domain_graph(m, is_water=[(i % 2 == 0) for i in range(m.n_cells)])
    d1 = to_dict(g, include_polygons=True)
    assert d1["schema"] == SCHEMA
    assert d1["version"] == VERSION
    # Legacy mesh reference-adapter provenance; relief-anchored is the V2 target
    # builder label (design §3/§11 D4) and must not be claimed for icosphere geometry.
    assert d1["strategy"] == "mesh-adapter"
    g2 = from_dict(d1)
    d2 = to_dict(g2, include_polygons=True)
    assert d1["schema"] == d2["schema"]
    assert d1["version"] == d2["version"]
    assert d1["radius_m"] == d2["radius_m"]
    assert len(d1["domains"]) == len(d2["domains"])
    assert len(d1["edges"]) == len(d2["edges"])
    assert d1["domains"][0]["id"] == d2["domains"][0]["id"]
    assert d1["edges"][0] == d2["edges"][0]
    rep = g2.validate()
    assert rep["ok"] is True, rep
    # no polygons option
    d3 = to_dict(g, include_polygons=False)
    assert "polygon" not in d3["domains"][0]
    g3 = from_dict(d3)
    assert g3.domains[0].polygon == []
    print("schema round-trip ok")


def test_spherely_smoke():
    # small square-ish polygon
    piece = [[(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0), (0.0, 0.0)]]
    geog = spherical_ops.geography_from_pieces([piece])
    area = spherical_ops.area_m2(geog)
    assert area > 0.0
    # roughly 111km * 111km near equator
    assert 1.0e9 < area < 2.0e10
    lon, lat = spherical_ops.centroid_lonlat(geog)
    assert 0.0 < lon < 1.0
    assert 0.0 < lat < 1.0
    # adjacent union
    piece2 = [[(1.0, 0.0), (2.0, 0.0), (2.0, 1.0), (1.0, 1.0), (1.0, 0.0)]]
    g2 = spherical_ops.geography_from_pieces([piece2])
    area2 = spherical_ops.area_m2(g2)
    u = spherical_ops.union(geog, g2)
    area_u = spherical_ops.area_m2(u)
    assert abs((area + area2) - area_u) / area_u < 1e-6
    inter = spherical_ops.intersection(geog, g2)
    # touching boundary intersection has zero area (may be line/empty)
    inter_area = spherical_ops.area_m2(inter)
    assert inter_area < area * 1e-6
    # boundary length / shared boundary
    shared = spherical_ops.shared_boundary_length_m(geog, g2)
    assert shared > 100000.0  # about 111km
    # antimeridian-safe pieces reuse
    split = _antimeridian_safe_pieces(piece)
    assert len(split) == 1
    # dateline-crossing ring gets split
    crossing = [[(179.0, 0.0), (-179.0, 0.0), (-179.0, 1.0), (179.0, 1.0), (179.0, 0.0)]]
    split2 = spherical_ops.antimeridian_safe_pieces(crossing)
    assert len(split2) >= 2
    total = 0.0
    for p in split2:
        total += spherical_ops.area_m2(spherical_ops.geography_from_pieces([p]))
    assert total > 0.0
    print("spherely smoke ok", area, area_u, shared)


def test_determinism():
    m = build_small()
    g1 = mesh_to_domain_graph(m)
    g2 = mesh_to_domain_graph(m)
    d1 = to_dict(g1)
    d2 = to_dict(g2)
    assert d1 == d2
    print("determinism ok")


def test_validate_negative():
    # bad centroid (NaN) and out-of-range xyz -> errors non-empty, ok False
    g = DomainGraph(radius_m=1.0, domains=[], edges=[])
    # build a minimal valid-ish graph then corrupt
    from planetgen.vector_regions.domain_graph import BoundaryEdge
    d0 = Domain(id=0, centroid_lon=float("nan"), centroid_lat=0.0, area_m2=1.0,
                polygon=[], neighbors=[], representative_xyz=(float("inf"), 0.0, 0.0))
    g2 = DomainGraph(radius_m=1.0, domains=[d0], edges=[])
    rep = g2.validate()
    assert rep["ok"] is False, rep
    assert len(rep["errors"]) > 0, rep
    assert rep["coords_ok"] is False, rep
    # valid single-domain graph should be ok? area mismatch likely; use adapted mesh instead
    m = build_small()
    gv = mesh_to_domain_graph(m)
    repv = gv.validate()
    assert repv["ok"] is True, repv
    print("validate negative ok")


def test_schema_anchors_round_trip():
    g = DomainGraph(radius_m=1.0, domains=[], edges=[],
                    anchors={"a": 1}, provenance={"p": 2}, params={"x": 3})
    d1 = to_dict(g)
    assert d1["anchors"] == {"a": 1}
    assert d1["provenance"] == {"p": 2}
    assert d1["params"] == {"x": 3}
    g2 = from_dict(d1)
    d2 = to_dict(g2)
    assert d1 == d2, (d1, d2)
    print("anchors round-trip ok")


def test_dissolve_adjacent_cells():
    m = build_small()
    # take first cell and a couple of neighbors
    cells = [m.cells[0]] + [m.cells[j] for j in m.cells[0].neighbors[:2]]
    polys = [c.polygon for c in cells]
    from planetgen.vector_regions import spherical_ops, dissolve
    merged = dissolve.dissolve_pieces(polys)
    merged_area = spherical_ops.area_m2(merged)
    input_area = sum(c.area_m2 for c in cells)
    assert abs(merged_area - input_area) / input_area < 1e-5, (merged_area, input_area)
    # fewer pieces than input cells
    assert dissolve.polygon_count(merged) <= len(polys)
    # centroid finite
    lon, lat, xyz = dissolve.dissolve_centroid(polys)
    assert math.isfinite(lon) and math.isfinite(lat)
    assert xyz is not None and all(math.isfinite(v) for v in xyz)
    # determinism
    merged2 = dissolve.dissolve_pieces(polys)
    assert spherical_ops.area_m2(merged2) == spherical_ops.area_m2(merged)
    print("dissolve adjacent ok", len(cells), dissolve.polygon_count(merged))


def test_area_conservation():
    m = build_small()
    cells = [m.cells[0]] + [m.cells[j] for j in m.cells[0].neighbors[:3]]
    polys = [c.polygon for c in cells]
    from planetgen.vector_regions import dissolve
    rep = dissolve.area_conservation(polys)
    assert rep["ok"] is True, rep
    assert rep["rel_error"] < 1e-6
    print("area conservation ok", rep["rel_error"])


def test_antimeridian_split_v1b():
    from planetgen.vector_regions import spherical_ops
    crossing = [[(179.0, 0.0), (-179.0, 0.0), (-179.0, 1.0), (179.0, 1.0), (179.0, 0.0)]]
    split = spherical_ops.antimeridian_safe_pieces(crossing)
    assert len(split) >= 2
    merged = spherical_ops.geography_from_pieces(split)
    assert spherical_ops.area_m2(merged) > 0.0
    from planetgen.vector_regions import dissolve
    g2 = dissolve.dissolve_pieces([crossing])
    assert spherical_ops.area_m2(g2) > 0.0
    print("antimeridian split v1b ok", len(split))


def test_coverage_small_region():
    m = mesh_mod.build_mesh(freq=2, refine_levels=0)
    g = mesh_to_domain_graph(m)
    rep = g.validate_coverage(small_mesh=True)
    assert rep["ok"] is True, rep
    assert rep["coverage_ok"] is True
    print("coverage small ok", g.n_domains)


def test_validate_negative_v1b():
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph
    g = DomainGraph(radius_m=1.0, domains=[], edges=[])
    d0 = Domain(id=0, centroid_lon=float("nan"), centroid_lat=0.0, area_m2=1.0,
                polygon=[], neighbors=[], representative_xyz=(float("inf"), 0.0, 0.0))
    g2 = DomainGraph(radius_m=1.0, domains=[d0], edges=[])
    rep = g2.validate()
    assert rep["ok"] is False
    assert g2.validate_coverage()["ok"] is False
    print("validate negative v1b ok")


def test_remove_duplicate_edges():
    from planetgen.vector_regions.domain_graph import BoundaryEdge
    g = DomainGraph(radius_m=1.0, domains=[], edges=[])
    e1 = BoundaryEdge(a=0, b=1, length_m=2.0, shared_length_m=1.0, kind="internal")
    e2 = BoundaryEdge(a=1, b=0, length_m=2.0, shared_length_m=1.0, kind="internal")
    e3 = BoundaryEdge(a=2, b=2, length_m=1.0, shared_length_m=1.0, kind="internal")
    g.edges = [e1, e2, e3]
    remove_duplicate_edges(g)
    assert len(g.edges) == 1, g.edges
    assert g.edges[0].a == 0 and g.edges[0].b == 1
    g2 = DomainGraph(radius_m=1.0, domains=[], edges=[e1, e2])
    clean_edges(g2)
    assert len(g2.edges) == 1
    print("remove_duplicate_edges ok")


def test_validate_topology():
    m = build_small()
    g = mesh_to_domain_graph(m)
    rep = validate_topology(g, small_mesh=True)
    assert rep["ok"] is True, rep
    assert rep.get("overlaps_checked") is True
    print("validate_topology ok")


def test_build_dissolved_domain():
    piece = [[(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0), (0.0, 0.0)]]
    dom = build_dissolved_domain([piece], domain_id=5, kind="land")
    assert dom.id == 5
    assert dom.kind == "land"
    assert dom.area_m2 > 0.0
    assert math.isfinite(dom.centroid_lon) and math.isfinite(dom.centroid_lat)
    assert dom.representative_xyz is not None
    x, y, z = dom.representative_xyz
    assert abs((x * x + y * y + z * z) ** 0.5 - 1.0) < 1e-9
    print("build_dissolved_domain ok")


def test_geography_to_pieces():
    piece = [[(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0), (0.0, 0.0)]]
    piece2 = [[(1.0, 0.0), (2.0, 0.0), (2.0, 1.0), (1.0, 1.0), (1.0, 0.0)]]
    from planetgen.vector_regions.dissolve import dissolve_pieces
    geog = dissolve_pieces([piece, piece2])
    pieces = geography_to_pieces(geog)
    assert len(pieces) >= 1
    print("geography_to_pieces ok")


def test_dissolve_min_area_all_below():
    piece = [[(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0), (0.0, 0.0)]]
    from planetgen.vector_regions.dissolve import dissolve_pieces
    from planetgen.vector_regions.spherical_ops import area_m2
    geog = dissolve_pieces([piece], min_area=1e15)
    assert geog is not None
    assert area_m2(geog) > 0.0
    print("dissolve min_area all-below ok")


def main():
    test_adapter_parity()
    test_schema_round_trip()
    test_schema_anchors_round_trip()
    test_spherely_smoke()
    test_determinism()
    test_validate_negative()
    test_dissolve_adjacent_cells()
    test_area_conservation()
    test_antimeridian_split_v1b()
    test_coverage_small_region()
    test_validate_negative_v1b()
    test_remove_duplicate_edges()
    test_validate_topology()
    test_build_dissolved_domain()
    test_geography_to_pieces()
    test_dissolve_min_area_all_below()
    print("ALL VEC-V1a/V1b TESTS OK")


if __name__ == "__main__":
    main()
