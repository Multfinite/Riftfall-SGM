#!/usr/bin/env python3
"""VEC-V3b-1: transport bridge tests."""
from __future__ import annotations

import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.field import solve_planet
from planetgen.params import PlanetParams
from planetgen.vector_regions import (
    AREA_REL_TOL,
    DomainGraph,
    relief_builder as rb,
    transport as tr,
)


def _make_graph(seed=1):
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12),
                          band_step_m=1000.0, land_fraction=0.35)
    plates, field = solve_planet(seed, 360.0, 180.0, params, "pcg32")
    g = rb.build_relief_domain_graph(field, 24, 12, sea_level=0.0)
    return tr.enrich_boundary_edges(g)


def test_edge_orientation_and_finiteness():
    g = _make_graph()
    rep = g.validate()
    assert rep["ok"] is True, rep
    for e in g.edges:
        assert 0 <= e.a < e.b < g.n_domains
        assert math.isfinite(e.length_m) and e.length_m > 0.0
        assert math.isfinite(e.shared_length_m) and e.shared_length_m > 0.0
        if e.normal_azimuth_deg_a_to_b is not None:
            assert math.isfinite(e.normal_azimuth_deg_a_to_b)
    assert tr.is_finite_graph(g)
    print("edge orientation/finite ok", g.n_edges)


def test_area_sum():
    g = _make_graph()
    sphere = 4.0 * math.pi * g.radius_m * g.radius_m
    rep = g.validate()
    assert abs(rep["area_sum_m2"] - sphere) / sphere <= AREA_REL_TOL
    print("area sum ok", rep["area_rel_error"])


def test_zero_flux_divergence():
    g = _make_graph()
    f = tr.zero_flux(g)
    div = tr.divergence(g, f)
    assert np.allclose(div, 0.0)
    assert abs(tr.flux_residual_sum(g, f)) < 1e-12
    print("zero flux divergence ok")


def test_antisymmetry():
    g = _make_graph()
    rng = np.random.default_rng(42)
    f = rng.normal(size=g.n_edges)
    assert tr.antisymmetry_check(g, f)
    d1 = tr.divergence(g, f)
    d2 = tr.divergence(g, -f)
    assert np.allclose(d1, -d2)
    print("antisymmetry ok")


def test_constant_potential_zero_divergence():
    g = _make_graph()
    phi = np.ones(g.n_domains)
    flux = tr.gradient(g, phi)
    div = tr.divergence(g, flux)
    assert np.allclose(div, 0.0, atol=1e-12)
    print("constant potential -> zero div ok")


def test_project_flux_divergence():
    g = _make_graph()
    rng = np.random.default_rng(7)
    f = rng.normal(size=g.n_edges)
    res = tr.project_flux(g, f)
    assert res["converged"] is True
    r = tr.flux_residual_sum(g, res["flux"])
    assert abs(r) < 1e-9, r
    div = tr.divergence(g, res["flux"])
    assert np.allclose(div, 0.0, atol=1e-8)
    print("project_flux divergence ok", r)


def test_shared_lengths_normals_finite():
    g = _make_graph()
    sl = tr.shared_lengths(g)
    na = tr.normal_azimuths(g)
    assert np.all(sl > 0.0)
    assert np.all(np.isfinite(sl))
    assert np.all(np.isfinite(na))
    print("shared lengths/normals ok")


def test_velocity_roundtrip_shapes():
    g = _make_graph()
    vel = np.zeros((g.n_domains, 3))
    vf = tr.velocity_to_flux(g, vel)
    assert vf.shape == (g.n_edges,)
    vv = tr.flux_to_velocity(g, vf)
    assert vv.shape == (g.n_domains, 3)
    # tangency: radial component ~0
    xyz = np.asarray([d.representative_xyz if d.representative_xyz is not None else (0,0,1) for d in g.domains], dtype=float)
    radial = np.sum(vv * xyz, axis=1)
    assert np.allclose(radial, 0.0, atol=1e-9)
    print("velocity roundtrip ok")


def test_graph_transport_alias():
    import planetgen.vector_regions.graph_transport as gt
    assert gt.divergence is tr.divergence
    print("alias ok")


def test_determinism_enrich():
    g1 = _make_graph()
    g2 = _make_graph()
    # compare enriched edge normals
    n1 = tr.normal_azimuths(g1)
    n2 = tr.normal_azimuths(g2)
    assert np.array_equal(n1, n2)
    print("determinism ok")


def main():
    test_edge_orientation_and_finiteness()
    test_area_sum()
    test_zero_flux_divergence()
    test_antisymmetry()
    test_constant_potential_zero_divergence()
    test_project_flux_divergence()
    test_shared_lengths_normals_finite()
    test_velocity_roundtrip_shapes()
    test_graph_transport_alias()
    test_determinism_enrich()
    print("ALL VEC-V3b-1 TESTS OK")


if __name__ == "__main__":
    main()
