#!/usr/bin/env python3
"""VEC-V3a: area-weighted / centroid aggregation of raster inputs onto domains."""
from __future__ import annotations

import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.vector_regions import (
    DomainGraph,
    relief_builder as rb,
    domain_aggregation as da,
)


def _simple_height_water():
    height = [
        [-100.0, -100.0, 100.0, 100.0],
        [-100.0, -100.0, 100.0, 100.0],
    ]
    water = [
        [1, 1, 0, 0],
        [1, 1, 0, 0],
    ]
    return height, water


def _varied_grid():
    return ([
        [-10.0, -10.0, 10.0, 20.0],
        [-10.0, -10.0, 15.0, 25.0],
    ])


def test_area_weighted_conservation_constant():
    height = _varied_grid()
    water = [[1 if h < 0 else 0 for h in row] for row in height]
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = da.sample_inputs_to_domains(g, height, water)
    assert set(res.keys()) == {d.id for d in g.domains}
    rep = da.domain_conservation_report(res, height)
    assert rep["rel_diff"] < 1e-6, rep
    assert all(info["method"] == "area_weighted" for info in res.values())
    print("conservation constant ok", rep)


def test_water_fraction_ocean_land():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = da.sample_inputs_to_domains(g, height, water)
    for d in g.domains:
        info = res[d.id]
        if d.kind in ("ocean", "shelf"):
            assert info["water_fraction"] == 1.0, (d.kind, info["water_fraction"])
            assert info["is_water"] is True
        else:
            assert info["water_fraction"] == 0.0, (d.kind, info["water_fraction"])
            assert info["is_water"] is False
    print("water fractions ok")


def test_mixed_inland_water_fraction():
    height = _varied_grid()
    water = [[0, 1, 0, 0],[0, 1, 0, 0]]
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0,
                                     water_mask=water)
    res = da.sample_inputs_to_domains(g, height, water)
    # single land domain should contain the inland water cell -> mixed
    assert len(res) >= 1
    mixed = [info for info in res.values() if info["water_fraction"] is not None and 0.0 < info["water_fraction"] < 1.0]
    assert mixed, {k: v["water_fraction"] for k, v in res.items()}
    print("mixed water fraction ok", {k: v["water_fraction"] for k, v in res.items()})


def test_categorical_majority_landform():
    height = _varied_grid()
    water = [[1 if h < 0 else 0 for h in row] for row in height]
    landform = [
        [2, 2, 5, 2],
        [2, 2, 2, 2],
    ]
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = da.sample_inputs_to_domains(g, height, water, landform_class=landform)
    for did, info in res.items():
        assert info["landform_class"] in (2, 5), info
    # the large land domain (multiple cells) should be class 2
    large = [info for info in res.values() if info["cell_count"] > 1]
    assert large and all(info["landform_class"] == 2 for info in large)
    print("landform majority ok")


def test_centroid_sampling_path():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = da.sample_inputs_to_domains(g, height, water, method="centroid")
    for did, info in res.items():
        assert info["method"] == "centroid"
        assert info["cell_count"] == 0
        assert info["height_mean"] is not None
    # centroid path should differ from area path at least in cell_count
    res2 = da.sample_inputs_to_domains(g, height, water, method="area_weighted")
    assert res2[list(res2)[0]]["cell_count"] > 0
    print("centroid path ok")


def test_determinism():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    r1 = da.sample_inputs_to_domains(g, height, water)
    r2 = da.sample_inputs_to_domains(g, height, water)
    assert r1 == r2
    print("determinism ok")


def test_nan_raises():
    height = [[1.0, 2.0], [3.0, float("nan")]]
    water = [[0, 0], [0, 0]]
    nx, ny = 2, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    try:
        da.sample_inputs_to_domains(g, height, water)
        raise AssertionError("expected ValueError for NaN")
    except ValueError as exc:
        assert "finite" in str(exc).lower() or "nan" in str(exc).lower()
    print("nan raises ok")


def test_empty_graph_raises():
    try:
        da.sample_inputs_to_domains(DomainGraph(radius_m=1.0), [[1.0, 2.0], [3.0, 4.0]], [[0, 0], [0, 0]])
        raise AssertionError("expected ValueError for empty graph")
    except ValueError as exc:
        assert "no domains" in str(exc).lower()
    print("empty graph raises ok")


def test_integration_relief_builder_small():
    field = [
        [100.0, 100.0, -100.0, -100.0],
        [100.0, 100.0, -100.0, -100.0],
        [100.0, 100.0, -100.0, -100.0],
    ]
    nx, ny = 4, 3
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    rep = g.validate()
    assert rep["ok"], rep
    water = [[0 if h > 0 else 1 for h in row] for row in field]
    res = da.sample_inputs_to_domains(g, field, water)
    assert len(res) == g.n_domains
    for d in g.domains:
        info = res[d.id]
        assert info["height_mean"] is not None
        if d.kind in ("ocean", "shelf"):
            assert info["water_fraction"] == 1.0
            assert info["is_water"] is True
        else:
            assert info["water_fraction"] == 0.0
            assert info["is_water"] is False
        assert info["height_min"] - 1e-9 <= info["height_mean"] <= info["height_max"] + 1e-9
    # internal water domains marked
    iw = g.params.get("internal_water_domains", [])
    for did in iw:
        assert g.domains[did].internal_water is True
        assert res[did]["diagnostics"] is not None
    print("integration ok", g.n_domains, "domains")


def test_aliases_and_conservation_function():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = da.aggregate_rasters_to_domains(g, height, water)
    assert res
    res2 = da.centroid_sample_to_domains(g, height, water)
    assert res2
    rep = da.conservation_report(res, height)
    assert "rel_diff" in rep
    print("aliases ok")


def test_no_mutation_graph():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    before = g.radius_m
    before_params = dict(g.params)
    _ = da.sample_inputs_to_domains(g, height, water, radius_m=999.0)
    assert g.radius_m == before
    assert g.params == before_params
    print("no mutation ok")


def test_unassigned_cells():
    # domain polygon only covers part; use a tiny domain graph with one domain
    # covering a small lon/lat box; raster cells outside remain unassigned.
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph
    from planetgen.vector_regions import spherical_ops as so
    poly = [[[-10.0, -10.0], [10.0, -10.0], [10.0, 10.0], [-10.0, 10.0], [-10.0, -10.0]]]
    d = Domain(id=0, centroid_lon=0.0, centroid_lat=0.0, area_m2=1.0, polygon=poly,
               neighbors=[], representative_xyz=(1.0, 0.0, 0.0))
    g = DomainGraph(radius_m=1.0, domains=[d], edges=[])
    height = [[1.0, 2.0], [3.0, 4.0]]
    water = [[0, 0], [0, 0]]
    res = da.sample_inputs_to_domains(g, height, water)
    info = res[0]
    assert info["unassigned_raster_cells"] > 0
    # default: unassigned not assigned (cell_count may be < total)
    print("unassigned ok", info["unassigned_raster_cells"], info["cell_count"])
    # opt-in nearest
    res2 = da.sample_inputs_to_domains(g, height, water, fallback="nearest")
    assert res2[0]["unassigned_raster_cells"] > 0
    assert "fallback=nearest" in " ".join(res2[0]["diagnostics"])
    print("fallback nearest ok")


def test_unknown_input_raises():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    try:
        da.sample_inputs_to_domains(g, height, water, bogus=height)
        raise AssertionError("expected ValueError for unknown kwarg")
    except ValueError:
        pass
    try:
        da.sample_inputs_to_domains(g, {"height_m": height, "bogus": water})
        raise AssertionError("expected ValueError for unknown key")
    except ValueError:
        pass
    print("unknown input raises ok")


def test_strict_empty_domain_raises():
    height, water = _simple_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    # force a domain with no cells by using a tiny out-of-the-way polygon graph
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph
    poly = [[[-179.0, -89.0], [-178.0, -89.0], [-178.0, -88.0], [-179.0, -88.0], [-179.0, -89.0]]]
    d0 = Domain(id=0, centroid_lon=-178.5, centroid_lat=-88.5, area_m2=1.0, polygon=poly,
                neighbors=[], representative_xyz=(1.0, 0.0, 0.0))
    g2 = DomainGraph(radius_m=1.0, domains=[d0], edges=[])
    try:
        da.sample_inputs_to_domains(g2, height, water, strict=True)
        raise AssertionError("expected ValueError for empty domain")
    except ValueError:
        pass
    print("strict empty domain ok")


def main():
    test_area_weighted_conservation_constant()
    test_water_fraction_ocean_land()
    test_mixed_inland_water_fraction()
    test_categorical_majority_landform()
    test_centroid_sampling_path()
    test_determinism()
    test_nan_raises()
    test_empty_graph_raises()
    test_no_mutation_graph()
    test_unassigned_cells()
    test_unknown_input_raises()
    test_strict_empty_domain_raises()
    test_integration_relief_builder_small()
    test_aliases_and_conservation_function()
    print("ALL VEC-V3a TESTS OK")


if __name__ == "__main__":
    main()
