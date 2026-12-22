#!/usr/bin/env python3
"""VEC-V3b-5b: wind transport on arbitrary vector domains."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.field import solve_planet
from planetgen.params import PlanetParams
from planetgen.vector_regions import (
    domain_wind as dw,
    relief_builder as rb,
    transport as tr,
)


def _make_graph(seed=1):
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12),
                          band_step_m=1000.0, land_fraction=0.35)
    plates, field = solve_planet(seed, 360.0, 180.0, params, "pcg32")
    g = rb.build_relief_domain_graph(field, 24, 12, sea_level=0.0)
    return tr.enrich_boundary_edges(g)


def _synthetic_graph():
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph, BoundaryEdge
    nbrs = {0: [1, 2], 1: [0, 3], 2: [0, 3], 3: [1, 2]}
    domains = []
    for i in range(4):
        domains.append(Domain(id=i, centroid_lon=float(i * 10 - 15), centroid_lat=float((i % 2) * 20 - 10),
                              area_m2=1.0e6, polygon=[], neighbors=sorted(nbrs[i]),
                              elevation_min_m=1000.0, elevation_max_m=2000.0,
                              elevation_mean_m=1500.0, landform_class=2,
                              is_water=False))
    edges = []
    pairs = [(0, 1), (0, 2), (1, 3), (2, 3)]
    for a, b in pairs:
        edges.append(BoundaryEdge(a=a, b=b, length_m=1.0e5, shared_length_m=1.0e4))
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    return tr.enrich_boundary_edges(g)


def test_divergence_after_projection():
    g = _make_graph()
    res = dw.thermal_wind_domains(g, terrain_influence=False)
    flux = res["flux"]
    div = dw.divergence(g, flux)
    assert np.all(np.isfinite(div))
    assert float(np.max(np.abs(div))) < 1e-7, float(np.max(np.abs(div)))
    if "solver" in res:
        assert float(res["solver"].get("div_after_max", 1.0)) < 1e-6
    print("divergence after projection ok", float(np.max(np.abs(div))))


def test_terrain_drag_reduces_speed():
    g = _make_graph()
    heights = np.array([float(getattr(d, "elevation_mean_m", 0) or 0) + 2000.0 for d in g.domains])
    t = np.linspace(0.0, 10.0, g.n_domains)
    res0 = dw.thermal_wind_domains(g, t_sfc=t, height_m=None, terrain_influence=False)
    res1 = dw.thermal_wind_domains(g, t_sfc=t, height_m=heights, terrain_influence=True)
    s0 = float(np.mean(np.hypot(res0["u"], res0["v"])))
    s1 = float(np.mean(np.hypot(res1["u"], res1["v"])))
    assert s1 < s0, (s0, s1)
    assert res1["dragMean"] > 0.0
    assert res1["dragMean"] < 1.0
    assert 0.0 <= res1["blockedFraction"] <= 1.0
    assert 0.0 <= res1["maxDragFraction"] <= 1.0
    print("drag ok", res1["dragMean"], s0, s1)


def test_blocked_fractions_range():
    g = _synthetic_graph()
    t = np.array([5.0, 4.0, 3.0, 2.0])
    heights = np.full(g.n_domains, 3000.0)
    res = dw.thermal_wind_domains(g, t_sfc=t, height_m=heights, terrain_influence=True)
    assert 0.0 <= res["blockedFraction"] <= 1.0
    assert 0.0 <= res["maxDragFraction"] <= 1.0
    assert 0.0 <= res["dragMean"]
    print("fractions ok", res["blockedFraction"], res["maxDragFraction"])


def test_finite_uv():
    g = _make_graph()
    res = dw.wind_transport(g)
    assert np.all(np.isfinite(res["u"]))
    assert np.all(np.isfinite(res["v"]))
    assert np.all(np.isfinite(res["flux"]))
    assert np.all(np.isfinite(res["phi"]))
    print("finite ok")


def test_determinism():
    g1 = _make_graph(1)
    g2 = _make_graph(1)
    r1 = dw.thermal_wind_domains(g1, terrain_influence=True)
    r2 = dw.thermal_wind_domains(g2, terrain_influence=True)
    assert np.array_equal(r1["u"], r2["u"])
    assert np.array_equal(r1["v"], r2["v"])
    assert np.array_equal(r1["flux"], r2["flux"])
    print("determinism ok")


def test_monthly_shape():
    g = _make_graph()
    n = g.n_domains
    t_month = np.tile(np.linspace(0.0, 10.0, n), (12, 1))
    res = dw.thermal_wind_domains(g, t_month=t_month, terrain_influence=True)
    assert res["u_month"].shape == (12, n)
    assert res["v_month"].shape == (12, n)
    assert res["phi_month"].shape == (12, n)
    assert res["flux_month"].shape == (12, g.n_edges)
    assert res["wind_kind_month"].shape == (12, n)
    assert res["terrainDragMean_month"].shape == (12,)
    assert np.all(np.isfinite(res["u_month"]))
    res2 = dw.thermal_wind_domains(g, t_month=t_month, terrain_influence=True)
    assert np.array_equal(res["u_month"], res2["u_month"])
    assert np.array_equal(res["v_month"], res2["v_month"])
    assert np.array_equal(res["flux_month"], res2["flux_month"])
    print("monthly ok", res["u_month"].shape)


def test_aliases():
    g = _make_graph()
    a = dw.wind_transport(g)
    b = dw.run_wind(g)
    assert np.array_equal(a["u"], b["u"])
    print("aliases ok")


if __name__ == "__main__":
    test_divergence_after_projection()
    test_terrain_drag_reduces_speed()
    test_blocked_fractions_range()
    test_finite_uv()
    test_determinism()
    test_monthly_shape()
    test_aliases()
    print("ALL OK")
