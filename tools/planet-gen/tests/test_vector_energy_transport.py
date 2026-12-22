#!/usr/bin/env python3
"""VEC-V3b-5a: conservative energy/temperature transport on vector domains."""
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
    domain_energy as de,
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
    # Small graph with known geometry for deterministic checks.
    domains = []
    for i in range(4):
        domains.append(__import__("planetgen.vector_regions.domain_graph", fromlist=["Domain"]).Domain(
            id=i, centroid_lon=float(i * 10), centroid_lat=0.0, area_m2=1.0e6,
            polygon=[], neighbors=[]))
    # set neighbors manually via DomainGraph? Domain frozen; build with neighbors
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph, BoundaryEdge
    domains = []
    nbrs = {0: [1, 2], 1: [0, 3], 2: [0, 3], 3: [1, 2]}
    for i in range(4):
        domains.append(Domain(id=i, centroid_lon=float(i * 10), centroid_lat=0.0,
                              area_m2=1.0e6, polygon=[], neighbors=sorted(nbrs[i])))
    edges = []
    pairs = [(0, 1), (0, 2), (1, 3), (2, 3)]
    for a, b in pairs:
        edges.append(BoundaryEdge(a=a, b=b, length_m=1.0e5, shared_length_m=1.0e4))
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    return tr.enrich_boundary_edges(g)


def test_mass_conservation_pure_diffusion():
    g = _make_graph()
    rng = np.random.default_rng(123)
    T0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    res = de.transport_energy(g, T0, flux, dt_seconds=3600.0, steps=3,
                             d_w_m2_k=1.0)
    assert abs(res["mass_residual"]) / max(abs(res["history"][0]["mass_before"]), 1.0) < 1e-9
    for info in res["history"]:
        rel = abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1e-12)
        assert rel < 1e-9, info["mass_residual"]
    print("mass conservation (diffusion) ok", res["mass_residual"])


def test_antisymmetry_divergence():
    g = _make_graph()
    rng = np.random.default_rng(11)
    flux = rng.normal(size=g.n_edges) * 1e3
    d1 = de.divergence(g, flux)
    d2 = de.divergence(g, -flux)
    assert np.allclose(d1, -d2), (d1, d2)
    assert de.antisymmetry_check(g, flux)
    print("antisymmetry divergence ok")


def test_heat_flux_shape_and_finite():
    g = _make_graph()
    rng = np.random.default_rng(6)
    T = rng.uniform(0.0, 5.0, size=g.n_domains)
    q = de.heat_flux(g, T, d_w_m2_k=1.0)
    assert q.shape == (g.n_edges,)
    assert np.all(np.isfinite(q))
    print("heat flux shape ok")


def test_heat_flux_donor_values():
    g = _synthetic_graph()
    T = np.array([10.0, 0.0, 5.0, 2.0])
    q = de.heat_flux(g, T, d_w_m2_k=2.0)
    # q[a->b] = D*shared/length*(T_a-T_b)
    e0 = g.edges[0]
    cond = 2.0 * e0.shared_length_m / e0.length_m
    assert np.isclose(q[0], cond * (T[e0.a] - T[e0.b]))
    print("heat flux donor values ok")


def test_diffusion_reduces_gradient():
    g = _make_graph()
    T0 = np.zeros(g.n_domains)
    T0[0] = 50.0
    T0[1] = 40.0
    r0 = de.transport_energy(g, T0.copy(), np.zeros(g.n_edges),
                             dt_seconds=3600.0, steps=1, d_w_m2_k=0.0)
    r1 = de.transport_energy(g, T0.copy(), np.zeros(g.n_edges),
                             dt_seconds=3600.0, steps=1, d_w_m2_k=50.0)
    # D>0 should not increase spread vs D=0 (gradient amplitude non-increasing)
    assert np.std(r1["T"]) <= np.std(r0["T"]) + 1e-9
    print("diffusion reduces gradient ok", np.std(r0["T"]), np.std(r1["T"]))


def test_non_negative_and_physical_bounds():
    g = _make_graph()
    rng = np.random.default_rng(99)
    T0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    # extreme diffusion + sources
    info = de.energy_transport_step(g, T0, dt_seconds=3600.0, d_w_m2_k=100.0,
                                    source_rate=np.full(g.n_domains, 1e-3),
                                    clamp_temperature=True,
                                    clip_min=-50.0, clip_max=50.0)
    T = info["T"]
    assert np.all(np.isfinite(T))
    assert np.all(T >= -50.0 - 1e-9)
    assert np.all(T <= 50.0 + 1e-9)
    print("physical bounds ok", T.min(), T.max())


def test_determinism():
    g1 = _make_graph(1)
    g2 = _make_graph(1)
    rng = np.random.default_rng(5)
    T0 = rng.uniform(0.0, 10.0, size=g1.n_domains)
    r1 = de.transport_energy(g1, T0.copy(), np.zeros(g1.n_edges),
                             dt_seconds=1800.0, steps=4, d_w_m2_k=5.0)
    r2 = de.transport_energy(g2, T0.copy(), np.zeros(g2.n_edges),
                             dt_seconds=1800.0, steps=4, d_w_m2_k=5.0)
    assert np.array_equal(r1["T"], r2["T"])
    print("determinism ok")


def test_substeps_balance():
    g = _make_graph()
    rng = np.random.default_rng(42)
    T0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e4
    info = de.energy_transport_step(g, T0, flux, dt_seconds=3600.0,
                                    cfl_limit=0.8, d_w_m2_k=1.0)
    assert info["n_sub"] >= 1
    rel = abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1.0)
    assert rel < 1e-9, info["mass_residual"]
    assert np.all(np.isfinite(info["T"]))
    print("substeps ok", info["n_sub"], info["cfl_max"])


def test_cfl_substep_count():
    g = _make_graph()
    rng = np.random.default_rng(1)
    flux = rng.normal(size=g.n_edges) * 1e4
    info = de.cfl_substep_count(g, flux, dt_seconds=3600.0, cfl_limit=0.8)
    assert info["n_sub"] >= 1
    assert info["dt_sub"] > 0
    assert info["cfl_max"] <= 0.8 + 1e-9
    print("cfl count ok", info["n_sub"])


def test_step_function_alias():
    g = _make_graph()
    rng = np.random.default_rng(3)
    T0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    a = de.energy_transport_step(g, T0, flux, dt_seconds=1200.0, d_w_m2_k=1.0)
    b = de.step_energy(g, T0, flux, dt_seconds=1200.0, d_w_m2_k=1.0)
    assert np.array_equal(a["T"], b["T"])
    print("alias step ok")


def test_mass_balance_helper():
    g = _make_graph()
    rng = np.random.default_rng(2)
    T0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    res = de.transport_energy(g, T0, flux, dt_seconds=3600.0, steps=1,
                             d_w_m2_k=1.0)
    mb = de.mass_balance(g, T0, res["T"], flux, dt_seconds=3600.0)
    rel = abs(mb["mass_residual"]) / max(abs(mb["mass_before"]), 1.0)
    assert rel < 1e-9
    print("mass_balance helper ok")


def test_zero_diffusion_no_change():
    g = _make_graph()
    rng = np.random.default_rng(4)
    T0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    res = de.transport_energy(g, T0, flux, dt_seconds=3600.0, steps=3,
                             d_w_m2_k=0.0)
    assert np.allclose(res["T"], T0, atol=1e-12)
    for info in res["history"]:
        assert abs(info["transport_net"]) < 1e-9
    print("zero diffusion no change ok")


def test_heat_flux_shape():
    g = _make_graph()
    rng = np.random.default_rng(6)
    T = rng.uniform(0.0, 5.0, size=g.n_domains)
    q = de.heat_flux(g, T, d_w_m2_k=1.0)
    assert q.shape == (g.n_edges,)
    assert np.all(np.isfinite(q))
    print("heat flux shape ok")


def test_source_sink_budget():
    g = _make_graph()
    rng = np.random.default_rng(41)
    T0 = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    info = de.energy_transport_step(g, T0, flux, dt_seconds=60.0,
                                    d_w_m2_k=1.0,
                                    source_rate=np.full(g.n_domains, 1e-4))
    total_change = info["energy_after"] - info["energy_before"]
    assert info["sources_net"] > 0
    assert abs((info["transport_net"] + info["sources_net"]) - total_change) / max(abs(info["energy_before"]), 1.0) < 1e-9
    assert np.all(np.isfinite(info["T"]))
    print("source/sink budget ok", info["sources_net"])


def test_forcing_conversion():
    g = _make_graph()
    rng = np.random.default_rng(51)
    T0 = rng.uniform(1.0, 5.0, size=g.n_domains)
    flux = np.zeros(g.n_edges)
    info = de.energy_transport_step(g, T0, flux, dt_seconds=10.0,
                                    d_w_m2_k=0.0,
                                    forcing_wm2=np.full(g.n_domains, 10.0))
    assert info["energy_after"] > info["energy_before"]
    print("forcing conversion ok", info["energy_after"] - info["energy_before"])


def test_cfl_override_recomputes():
    g = _make_graph()
    rng = np.random.default_rng(71)
    flux = rng.normal(size=g.n_edges) * 1e12
    info_auto = de.cfl_substep_count(g, flux, dt_seconds=3600.0, cfl_limit=0.8)
    info = de.energy_transport_step(g, np.ones(g.n_domains), flux,
                                    dt_seconds=3600.0, n_sub=1,
                                    force_n_sub=True, d_w_m2_k=1.0)
    assert info["cfl_max"] > 0
    assert info["cfl_warning"] is not None
    print("cfl override warn ok")
    info2 = de.energy_transport_step(g, np.ones(g.n_domains), flux,
                                     dt_seconds=3600.0, n_sub=1,
                                     d_w_m2_k=1.0)
    assert info2["n_sub"] >= info_auto["n_sub"]
    print("cfl clamp ok", info2["n_sub"])


def test_cfl_area_validation():
    g = _make_graph()
    rng = np.random.default_rng(81)
    flux = rng.normal(size=g.n_edges) * 1e3
    bad_area = np.ones(g.n_domains)
    bad_area[0] = 0.0
    try:
        de.cfl_substep_count(g, flux, dt_seconds=3600.0, area=bad_area)
        raise AssertionError("expected ValueError")
    except ValueError:
        pass
    print("cfl area validation ok")


def test_mass_balance_optional():
    g = _make_graph()
    rng = np.random.default_rng(91)
    T0 = rng.uniform(0.0, 5.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e3
    res = de.transport_energy(g, T0, flux, dt_seconds=3600.0, steps=1,
                             d_w_m2_k=1.0)
    mb = de.mass_balance(g, T0, res["T"])
    rel = abs(mb["mass_residual"]) / max(abs(mb["mass_before"]), 1.0)
    assert rel < 1e-9
    print("mass_balance optional ok")


def test_energy_balance_domains():
    g = _make_graph()
    af = np.full(g.n_domains, 200.0)
    alpha = np.full(g.n_domains, 0.3)
    Tann = de.energy_balance_domains(g, af, alpha, is_water=None,
                                    steps=5, dt_s=1000.0)
    assert Tann.shape == (g.n_domains,)
    assert np.all(np.isfinite(Tann))
    print("energy_balance_domains ok", Tann.min(), Tann.max())


def test_seasonal_monthly_forms():
    g = _make_graph()
    af = np.full(g.n_domains, 200.0)
    alpha = np.full(g.n_domains, 0.3)
    Tann = de.energy_balance_domains(g, af, alpha, is_water=None,
                                    steps=5, dt_s=1000.0)
    fm = np.full((12, g.n_domains), 200.0)
    am = np.full(g.n_domains, 0.3)
    out = de.seasonal_energy_balance_domains(g, Tann, fm, am,
                                            transport_d_w_m2_k=0.3)
    assert out["t_month"].shape == (12, g.n_domains)
    assert out["t_anomaly_month"].shape == (12, g.n_domains)
    assert out["a_season"].shape == (g.n_domains,)
    assert np.all(np.isfinite(out["t_month"]))
    print("seasonal monthly forms ok", out["t_month"].shape)


def test_synthetic_graph_basic():
    g = _synthetic_graph()
    assert g.n_domains == 4
    assert g.n_edges == 4
    T0 = np.array([10.0, 0.0, 5.0, 2.0])
    info = de.energy_transport_step(g, T0, dt_seconds=100.0, d_w_m2_k=1.0)
    assert np.all(np.isfinite(info["T"]))
    assert abs(info["mass_residual"]) / max(abs(info["mass_before"]), 1.0) < 1e-9
    print("synthetic graph ok")


def test_clamp_temperature():
    T = np.array([-200.0, 0.0, 200.0])
    out = de.clamp_temperature(T, -100.0, 100.0)
    assert np.array_equal(out, np.array([-100.0, 0.0, 100.0]))
    print("clamp_temperature ok")


def main():
    test_mass_conservation_pure_diffusion()
    test_antisymmetry_divergence()
    test_heat_flux_shape_and_finite()
    test_heat_flux_donor_values()
    test_diffusion_reduces_gradient()
    test_non_negative_and_physical_bounds()
    test_determinism()
    test_substeps_balance()
    test_cfl_substep_count()
    test_step_function_alias()
    test_mass_balance_helper()
    test_zero_diffusion_no_change()
    test_heat_flux_shape()
    test_source_sink_budget()
    test_forcing_conversion()
    test_cfl_override_recomputes()
    test_cfl_area_validation()
    test_mass_balance_optional()
    test_energy_balance_domains()
    test_seasonal_monthly_forms()
    test_synthetic_graph_basic()
    test_clamp_temperature()
    test_cfl_conservative_single_edge()
    print("ALL VEC-V3b-5a TESTS OK")


def test_cfl_conservative_single_edge():
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph
    domains = [Domain(id=0, centroid_lon=0.0, centroid_lat=0.0, area_m2=1000.0,
                      polygon=[], neighbors=[1]),
               Domain(id=1, centroid_lon=1.0, centroid_lat=0.0, area_m2=1.0,
                      polygon=[], neighbors=[0])]
    edges = [BoundaryEdge(a=0, b=1, length_m=1.0, shared_length_m=1.0)]
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    info = de.cfl_substep_count(g, [1.0], dt_seconds=3600.0, cfl_limit=0.8)
    assert info["max_rate"] == 1.0, info
    assert info["n_sub"] == 4500, info
    print("cfl conservative single edge ok", info["max_rate"], info["n_sub"])


if __name__ == "__main__":
    main()
