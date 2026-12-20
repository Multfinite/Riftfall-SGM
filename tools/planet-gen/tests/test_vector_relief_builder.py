#!/usr/bin/env python3
"""VEC-V2: relief-anchored vector domain builder tests."""
from __future__ import annotations

import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.field import solve_planet
from planetgen.params import PlanetParams
from planetgen.vector_regions import (
    AREA_REL_TOL,
    DomainGraph,
    relief_builder as rb,
    to_dict,
    from_dict,
    validate_coverage,
)
from planetgen.vector_regions import spherical_ops


def _make_planet(seed=1):
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12),
                          band_step_m=1000.0, land_fraction=0.35)
    plates, field = solve_planet(seed, 360.0, 180.0, params, "pcg32")
    return field, 24, 12


def test_covers_sphere():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    rep = g.validate()
    assert rep["ok"] is True, rep
    sphere = 4.0 * math.pi * g.radius_m * g.radius_m
    assert abs(rep["area_sum_m2"] - sphere) / sphere <= AREA_REL_TOL
    print("cover ok", g.n_domains, rep["area_rel_error"])


def test_land_ocean_kinds():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    kinds = {d.kind for d in g.domains}
    assert "ocean" in kinds
    assert any(k in kinds for k in ("land", "highland"))
    for d in g.domains:
        if d.kind in ("ocean", "shelf", "lake"):
            assert d.is_water is True
        else:
            assert d.is_water is False
    print("kinds ok", sorted(kinds))


def test_coastline_respected():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    # no domain should straddle sea_level: elevation ranges should be
    # entirely below or above sea_level (with tiny tolerance)
    for d in g.domains:
        if d.elevation_min_m is None or d.elevation_max_m is None:
            continue
        below = d.elevation_max_m <= 1e-6
        above = d.elevation_min_m >= -1e-6
        assert below or above, (d.kind, d.elevation_min_m, d.elevation_max_m)
    print("coastline ok")


def test_height_bands_present():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    land_domains = [d for d in g.domains if d.kind in ("land", "highland")]
    assert len(land_domains) >= 2, len(land_domains)
    print("bands ok", len(land_domains))


def test_neighbors_edges_symmetric():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    for i, d in enumerate(g.domains):
        assert d.neighbors == sorted(set(d.neighbors))
        for j in d.neighbors:
            assert i in g.domains[j].neighbors
    for e in g.edges:
        assert 0 <= e.a < e.b < g.n_domains
        assert e.length_m > 0.0
        assert e.shared_length_m > 0.0
    # edges match neighbor pairs
    pairs = {(e.a, e.b) for e in g.edges}
    neigh_pairs = set()
    for i, d in enumerate(g.domains):
        for j in d.neighbors:
            if i < j:
                neigh_pairs.add((i, j))
    assert pairs == neigh_pairs
    print("topology ok", g.n_edges)


def test_no_12k_seams():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    # domains and edges should be small (orders of magnitude less than cells)
    assert g.n_domains < 50
    assert g.n_edges < 200
    print("seams ok", g.n_domains, g.n_edges)


def test_antimeridian_safe():
    # synthetic grid crossing antimeridian handled by cell rects (no split needed)
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    rep = validate_coverage(g, check_overlaps=True)
    assert rep["ok"] is True, rep
    print("antimeridian/coverage ok")


def test_determinism():
    field, nx, ny = _make_planet()
    g1 = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    g2 = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    assert to_dict(g1) == to_dict(g2)
    print("determinism ok")


def test_schema_roundtrip():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    d1 = to_dict(g)
    assert d1["strategy"] == "relief-anchored"
    g2 = from_dict(d1)
    rep = g2.validate()
    assert rep["ok"] is True, rep
    print("roundtrip ok")


def test_simple_synthetic_grid():
    # minimal 4x2 grid
    field = [
        [100.0, 100.0, -100.0, -100.0, 100.0],
        [100.0, 100.0, -100.0, -100.0, 100.0],
        [100.0, 100.0, -100.0, -100.0, 100.0],
    ]
    g = rb.build_relief_domain_graph(field, 4, 2, sea_level=0.0)
    rep = g.validate()
    assert rep["ok"] is True, rep
    kinds = {d.kind for d in g.domains}
    assert ("ocean" in kinds) or ("shelf" in kinds)
    print("simple grid ok", g.n_domains, sorted(kinds))


def test_aliases():
    field, nx, ny = _make_planet()
    g1 = rb.build_relief_domains(field, nx, ny, sea_level=0.0)
    g2 = rb.build_domains(field, nx, ny, sea_level=0.0)
    g3 = rb.build_relief_anchored_domains(field, nx, ny, sea_level=0.0)
    assert g1.n_domains == g2.n_domains == g3.n_domains
    b = rb.ReliefAnchoredBuilder()
    g4 = b.build(field, nx, ny, sea_level=0.0)
    assert g4.n_domains == g1.n_domains
    print("aliases ok")


def test_infer_dims_cell_grid():
    field = [[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]
    nx, ny = rb._infer_dims(field, None, None)
    assert (nx, ny) == (3, 2), (nx, ny)
    print("infer dims ok", nx, ny)


def test_no_straddle_sea_level():
    field = [[-50.0, -10.0, 5.0, 100.0]]
    g = rb.build_relief_domain_graph(field, 4, 1, sea_level=0.0)
    rep = g.validate()
    assert rep["ok"] is True, rep
    kinds = [d.kind for d in g.domains]
    # no domain spans sea_level
    for d in g.domains:
        if d.elevation_min_m is None or d.elevation_max_m is None:
            continue
        below = d.elevation_max_m <= 1e-6
        above = d.elevation_min_m >= -1e-6
        assert below or above, (d.kind, d.elevation_min_m, d.elevation_max_m)
    # ocean/shelf for negative, land/highland for positive
    assert any(d.kind in ("ocean", "shelf") for d in g.domains)
    assert any(d.kind in ("land", "highland") for d in g.domains)
    print("no straddle ok", kinds)


def test_no_lake_kind():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    kinds = {d.kind for d in g.domains}
    assert "lake" not in kinds
    print("no lake kind ok", sorted(kinds))


def test_inland_water_joined_to_land():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    iw_domains = g.params.get("internal_water_domains", [])
    assert len(iw_domains) > 0, g.params.get("internal_water_cells")
    for did in iw_domains:
        assert g.domains[did].kind in ("land", "highland")
    assert g.params.get("internal_water_cells")
    # no separate lake/shelf domain for inland water
    for d in g.domains:
        assert d.kind != "lake"
    print("inland water joined ok", iw_domains)


def test_deep_shallow_classification():
    field = [[-5000.0, -100.0]]
    g = rb.build_relief_domain_graph(field, 2, 1, sea_level=0.0)
    kinds = {d.kind for d in g.domains}
    assert "ocean" in kinds
    assert "shelf" in kinds
    # no inland water domains
    assert g.params.get("internal_water_domains", []) == []
    print("deep/shallow ok", sorted(kinds))


def test_high_inland_water_not_shelf():
    field = [[5000.0, 5000.0, 5000.0]]
    g = rb.build_relief_domain_graph(field, 3, 1, sea_level=0.0,
                                     water_mask=[[True, True, True]])
    kinds = {d.kind for d in g.domains}
    assert "shelf" not in kinds
    assert "ocean" not in kinds
    assert "lake" not in kinds
    assert g.params.get("water_fallback_count", 0) > 0
    print("high inland water not shelf/ocean/lake ok", sorted(kinds))


def test_internal_water_marker_roundtrip():
    field, nx, ny = _make_planet()
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    iw_domains = g.params.get("internal_water_domains", [])
    assert iw_domains
    for did in iw_domains:
        d = g.domains[did]
        assert d.internal_water is True
        assert d.internal_water_cells == g.params["internal_water_cells"][str(did)]
    d1 = to_dict(g)
    g2 = from_dict(d1)
    for did in iw_domains:
        d = g2.domains[did]
        assert d.internal_water is True
        assert d.internal_water_cells == g.domains[did].internal_water_cells
    print("internal water marker roundtrip ok", iw_domains)


def test_nearest_land_by_centroid():
    land_cells = [(0, 0), (2, 2)]
    # water cell near (2,2)
    res = rb.nearest_land_by_centroid(2, 1, land_cells, 4, 3)
    assert res == (2, 2), res
    print("nearest land centroid ok", res)


def test_fallback_count():
    field = [[5000.0, 5000.0, 5000.0]]
    g = rb.build_relief_domain_graph(field, 3, 1, sea_level=0.0,
                                     water_mask=[[True, True, True]])
    assert g.params.get("water_fallback_count", 0) > 0
    print("fallback count ok", g.params.get("water_fallback_count"))


def main():
    test_covers_sphere()
    test_land_ocean_kinds()
    test_coastline_respected()
    test_height_bands_present()
    test_neighbors_edges_symmetric()
    test_no_12k_seams()
    test_antimeridian_safe()
    test_determinism()
    test_schema_roundtrip()
    test_simple_synthetic_grid()
    test_aliases()
    test_infer_dims_cell_grid()
    test_no_straddle_sea_level()
    test_no_lake_kind()
    test_inland_water_joined_to_land()
    test_deep_shallow_classification()
    test_high_inland_water_not_shelf()
    test_internal_water_marker_roundtrip()
    test_nearest_land_by_centroid()
    test_fallback_count()
    print("ALL VEC-V2 TESTS OK")


if __name__ == "__main__":
    main()
