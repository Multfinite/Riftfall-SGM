#!/usr/bin/env python3
"""VEC-V3b-3: conservative water/moisture transport on vector domains."""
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
    domain_transport as dt,
    relief_builder as rb,
    transport as tr,
)


def _make_graph(seed=1):
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12),
                          band_step_m=1000.0, land_fraction=0.35)
    plates, field = solve_planet(seed, 360.0, 180.0, params, "pcg32")
    g = rb.build_relief_domain_graph(field, 24, 12, sea_level=0.0)
    return tr.enrich_boundary_edges(g)


def test_mass_conservation_pure_transport():
    g = _make_graph()
    rng = np.random.default_rng(123)
    w0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=3)
    mb0 = abs(res["history"][0]["mass_before"]) if res["history"] else 1.0
    assert abs(res["mass_residual"]) / max(mb0, 1.0) < 1e-9, res["mass_residual"]
    for info in res["history"]:
        rel = abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1e-12)
        assert rel < 1e-9, info["mass_residual"]
    print("mass conservation ok", res["mass_residual"])


def test_antisymmetry_flux():
    g = _make_graph()
    rng = np.random.default_rng(7)
    w0 = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    r1 = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=1)
    r2 = dt.transport_water(g, w0, -flux, dt_seconds=3600.0, steps=1)
    # mass conserved both ways
    assert abs(r1["mass_residual"]) / max(abs(r1["history"][0]["mass_before"]), 1.0) < 1e-9
    assert abs(r2["mass_residual"]) / max(abs(r2["history"][0]["mass_before"]), 1.0) < 1e-9
    print("antisymmetry flux ok")


def test_non_negative():
    g = _make_graph()
    rng = np.random.default_rng(99)
    w0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e4
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=2,
                             cfl_limit=0.8)
    w = res["w"]
    assert np.all(w >= -1e-9), w.min()
    assert np.all(np.isfinite(w))
    print("non-negative ok", w.min())


def test_direction_of_transport():
    g = _make_graph()
    w0 = np.zeros(g.n_domains)
    # put water in domain 0
    w0[0] = 5.0
    # flux from 0 -> neighbor positive
    # find first edge incident to 0
    e0 = None
    for idx, e in enumerate(g.edges):
        if e.a == 0:
            e0 = idx
            break
    assert e0 is not None
    flux = np.zeros(g.n_edges)
    flux[e0] = 1.0e3  # a->b positive
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=1)
    w = res["w"]
    b = g.edges[e0].b
    assert w[b] > w0[b] + 1e-9, (w[b], w0[b])
    assert w[0] < w0[0], (w[0], w0[0])
    print("direction ok", w[0], w[b])


def test_determinism():
    g1 = _make_graph(1)
    g2 = _make_graph(1)
    rng = np.random.default_rng(5)
    w0 = rng.uniform(0.0, 10.0, size=g1.n_domains)
    flux = rng.normal(size=g1.n_edges) * 1e3
    r1 = dt.transport_water(g1, w0.copy(), flux.copy(), dt_seconds=1800.0, steps=4)
    r2 = dt.transport_water(g2, w0.copy(), flux.copy(), dt_seconds=1800.0, steps=4)
    assert np.array_equal(r1["w"], r2["w"])
    print("determinism ok")


def test_substeps_balance():
    g = _make_graph()
    rng = np.random.default_rng(42)
    w0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e4
    info = dt.water_transport_step(g, w0, flux, dt_seconds=3600.0, cfl_limit=0.8)
    assert info["n_sub"] >= 1
    assert abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1.0) < 1e-9
    assert np.all(np.isfinite(info["w"]))
    print("substeps ok", info["n_sub"], info["cfl_max"])


def test_cfl_substep_count():
    g = _make_graph()
    rng = np.random.default_rng(1)
    flux = rng.normal(size=g.n_edges) * 1e4
    info = dt.cfl_substep_count(g, flux, dt_seconds=3600.0, cfl_limit=0.8)
    assert info["n_sub"] >= 1
    assert info["dt_sub"] > 0
    assert info["cfl_max"] <= 0.8 + 1e-9
    print("cfl count ok", info)


def test_step_function_alias():
    g = _make_graph()
    rng = np.random.default_rng(3)
    w0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    a = dt.water_transport_step(g, w0, flux, dt_seconds=1200.0)
    b = dt.step_water(g, w0, flux, dt_seconds=1200.0)
    assert np.array_equal(a["w"], b["w"])
    print("alias step ok")


def test_mass_balance_helper():
    g = _make_graph()
    rng = np.random.default_rng(2)
    w0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=1)
    mb = dt.mass_balance(g, w0, res["w"], flux, dt_seconds=3600.0)
    assert abs(mb["mass_residual"]) / max(abs(mb["mass_before"]), 1.0) < 1e-9
    print("mass_balance helper ok")


def test_zero_flux_no_change():
    g = _make_graph()
    rng = np.random.default_rng(4)
    w0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=3)
    assert np.allclose(res["w"], w0, atol=1e-12)
    print("zero flux no change ok")


def test_upwind_mass_flux_shape():
    g = _make_graph()
    rng = np.random.default_rng(6)
    w = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges)
    fm = dt.upwind_mass_flux(g, w, flux)
    assert fm.shape == (g.n_edges,)
    assert np.all(np.isfinite(fm))
    print("upwind mass flux ok")


def test_antisymmetry_divergence():
    g = _make_graph()
    rng = np.random.default_rng(11)
    flux = rng.normal(size=g.n_edges) * 1e3
    d1 = dt.divergence(g, flux)
    d2 = dt.divergence(g, -flux)
    assert np.allclose(d1, -d2), (d1, d2)
    assert dt.antisymmetry_check(g, flux)
    print("antisymmetry divergence ok")


def test_upwind_donor_flux_values():
    g = _make_graph()
    rng = np.random.default_rng(21)
    w = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    # positive edge: donor a
    flux[0] = 1.0e3
    fm = dt.upwind_mass_flux(g, w, flux)
    e0 = g.edges[0]
    assert fm[0] == 1.0e3 * w[e0.a], (fm[0], 1.0e3 * w[e0.a])
    # negative edge: donor b
    flux2 = np.zeros(g.n_edges)
    flux2[0] = -1.0e3
    fm2 = dt.upwind_mass_flux(g, w, flux2)
    assert fm2[0] == -1.0e3 * w[e0.b], (fm2[0], -1.0e3 * w[e0.b])
    print("upwind donor flux values ok")


def test_transport_net_pure_transport():
    g = _make_graph()
    rng = np.random.default_rng(31)
    w0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    info = dt.water_transport_step(g, w0, flux, dt_seconds=3600.0)
    assert abs(info["transport_net"]) / max(abs(info["mass_before"]), 1.0) < 1e-9, info["transport_net"]
    # mass conserved
    assert abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1.0) < 1e-9
    print("transport_net pure ok", info["transport_net"])


def test_source_sink_budget():
    g = _make_graph()
    rng = np.random.default_rng(41)
    w0 = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    ep = np.full(g.n_domains, 0.1)  # net precip - evap (positive adds)
    info = dt.water_transport_step(g, w0, flux, dt_seconds=3600.0, ep=ep)
    total_change = info["mass_after"] - info["mass_before"]
    assert info["sources_net"] > 0
    assert abs((info["transport_net"] + info["sources_net"]) - total_change) / max(abs(info["mass_before"]), 1.0) < 1e-9, \
        (info["transport_net"], info["sources_net"], total_change)
    # non-negative
    assert np.all(info["w"] >= -1e-9)
    print("source/sink budget ok", info["sources_net"])


def test_source_sink_precip_evap():
    g = _make_graph()
    rng = np.random.default_rng(51)
    w0 = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    precip = np.full(g.n_domains, 2.0)
    evap = np.full(g.n_domains, 1.0)
    info = dt.water_transport_step(g, w0, flux, dt_seconds=10.0,
                                   precipitation=precip, evaporation=evap)
    # net +1 * area * dt mass added
    assert info["mass_after"] > info["mass_before"]
    print("precip/evap ok", info["mass_after"] - info["mass_before"])


def test_zero_flux_no_change_sources_none():
    g = _make_graph()
    rng = np.random.default_rng(61)
    w0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=3)
    assert np.allclose(res["w"], w0, atol=1e-12)
    for info in res["history"]:
        assert abs(info["transport_net"]) < 1e-9
    print("zero flux no change (extended) ok")


def test_cfl_override_recomputes():
    g = _make_graph()
    rng = np.random.default_rng(71)
    flux = rng.normal(size=g.n_edges) * 1e12
    info_auto = dt.cfl_substep_count(g, flux, dt_seconds=3600.0, cfl_limit=0.8)
    # force override smaller than required
    info = dt.water_transport_step(g, np.ones(g.n_domains), flux, dt_seconds=3600.0,
                                   n_sub=1, force_n_sub=True)
    assert info["cfl_max"] > 0
    assert info["cfl_warning"] is not None
    print("cfl override warn ok", info["cfl_warning"])
    # default clamp (no force) should clamp up
    info2 = dt.water_transport_step(g, np.ones(g.n_domains), flux, dt_seconds=3600.0,
                                    n_sub=1)
    assert info2["n_sub"] >= info_auto["n_sub"]
    print("cfl clamp ok", info2["n_sub"])


def test_cfl_substep_area_validation():
    g = _make_graph()
    rng = np.random.default_rng(81)
    flux = rng.normal(size=g.n_edges) * 1e3
    bad_area = np.ones(g.n_domains)
    bad_area[0] = 0.0
    try:
        dt.cfl_substep_count(g, flux, dt_seconds=3600.0, area=bad_area)
        raise AssertionError("expected ValueError")
    except ValueError:
        pass
    print("cfl area validation ok")


def test_mass_balance_optional():
    g = _make_graph()
    rng = np.random.default_rng(91)
    w0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    res = dt.transport_water(g, w0, flux, dt_seconds=3600.0, steps=1)
    mb = dt.mass_balance(g, w0, res["w"])  # no flux/dt
    assert abs(mb["mass_residual"]) / max(abs(mb["mass_before"]), 1.0) < 1e-9
    print("mass_balance optional ok")


def main():
    test_mass_conservation_pure_transport()
    test_antisymmetry_divergence()
    test_upwind_donor_flux_values()
    test_transport_net_pure_transport()
    test_source_sink_budget()
    test_source_sink_precip_evap()
    test_zero_flux_no_change_sources_none()
    test_cfl_override_recomputes()
    test_cfl_substep_area_validation()
    test_mass_balance_optional()
    test_antisymmetry_flux()
    test_non_negative()
    test_direction_of_transport()
    test_determinism()
    test_substeps_balance()
    test_cfl_substep_count()
    test_step_function_alias()
    test_mass_balance_helper()
    test_zero_flux_no_change()
    test_upwind_mass_flux_shape()
    test_cfl_conservative_single_edge()
    print("ALL VEC-V3b-3 TESTS OK")


def test_cfl_conservative_single_edge():
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph
    domains = [Domain(id=0, centroid_lon=0.0, centroid_lat=0.0, area_m2=1000.0,
                      polygon=[], neighbors=[1]),
               Domain(id=1, centroid_lon=1.0, centroid_lat=0.0, area_m2=1.0,
                      polygon=[], neighbors=[0])]
    edges = [BoundaryEdge(a=0, b=1, length_m=1.0, shared_length_m=1.0)]
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    info = dt.cfl_substep_count(g, [1.0], dt_seconds=3600.0, cfl_limit=0.8)
    assert info["max_rate"] == 1.0, info
    assert info["n_sub"] == 4500, info
    print("cfl conservative single edge ok", info["max_rate"], info["n_sub"])


if __name__ == "__main__":
    main()
