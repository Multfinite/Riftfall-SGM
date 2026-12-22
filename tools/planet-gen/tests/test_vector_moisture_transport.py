#!/usr/bin/env python3
"""VEC-V4b-1: vector-domain moisture/precipitation transport tests."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.field import solve_planet
from planetgen.params import PlanetParams
from planetgen.vector_regions import domain_moisture as dm
from planetgen.vector_regions import relief_builder as rb
from planetgen.vector_regions import transport as tr


def _make_graph(seed=1):
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12),
                          band_step_m=1000.0, land_fraction=0.35)
    plates, field = solve_planet(seed, 360.0, 180.0, params, "pcg32")
    g = rb.build_relief_domain_graph(field, 24, 12, sea_level=0.0)
    return tr.enrich_boundary_edges(g)


def _mass_balance_ok(res, tol=1e-9):
    d = res["diagnostics"]
    denom = max(abs(d["mass_rhs"]), 1.0e-12)
    return abs(d["mass_residual"]) / denom <= tol


def test_mass_balance_zero_wind_no_sources():
    g = _make_graph()
    w0 = np.full(g.n_domains, 10.0)
    res = dm.moisture_budget_domains(g, w0, u=np.zeros(g.n_domains), v=np.zeros(g.n_domains),
                                     temperature=np.full(g.n_domains, 10.0),
                                     is_water=np.ones(g.n_domains, dtype=bool),
                                     dt_seconds=3600.0, steps=4)
    assert _mass_balance_ok(res, tol=1e-9), res["diagnostics"]
    assert np.all(res["moisture"] >= -1e-9)
    assert np.all(res["precipitation_mm_year"] >= -1e-9)
    print("mass balance zero wind ok", res["diagnostics"]["mass_residual_rel"])


def test_non_negative_and_finite():
    g = _make_graph()
    rng = np.random.default_rng(7)
    w0 = rng.uniform(0.0, 30.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 2e3
    res = dm.moisture_budget_domains(g, w0, wind_flux=flux,
                                     temperature=np.full(g.n_domains, 18.0),
                                     is_water=rng.integers(0, 2, size=g.n_domains).astype(bool),
                                     dt_seconds=3600.0, steps=3)
    assert np.all(np.isfinite(res["moisture"]))
    assert np.all(np.isfinite(res["precipitation_mm_year"]))
    assert np.all(res["moisture"] >= -1e-9)
    assert np.all(res["precipitation_mm_year"] >= -1e-9)
    assert _mass_balance_ok(res, tol=1e-8), res["diagnostics"]["mass_residual_rel"]
    print("non-negative/finite ok", res["moisture"].min(), res["precipitation_mm_year"].max())


def test_orographic_windward_more_than_leeward():
    # Synthetic 3-domain chain: 0 (low) -- 1 (mountain) -- 2 (low), wind blows 0->1->2.
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph

    domains = []
    # place along lon so gradient is mostly eastward; heights make 1 a ridge.
    specs = [(0, -10.0, 0.0, 0.0), (1, 0.0, 0.0, 2000.0), (2, 10.0, 0.0, 0.0)]
    for did, lon, lat, h in specs:
        domains.append(Domain(id=did, centroid_lon=lon, centroid_lat=lat,
                              area_m2=1.0e10, polygon=[], neighbors=[],
                              elevation_mean_m=h))
    # neighbors
    domains[0] = Domain(**{**domains[0].__dict__, "neighbors": [1]})
    domains[1] = Domain(**{**domains[1].__dict__, "neighbors": [0, 2]})
    domains[2] = Domain(**{**domains[2].__dict__, "neighbors": [1]})
    # edges; lengths approximate
    edges = [
        BoundaryEdge(a=0, b=1, length_m=1.0e6, shared_length_m=1.0e5),
        BoundaryEdge(a=1, b=2, length_m=1.0e6, shared_length_m=1.0e5),
    ]
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    g = tr.enrich_boundary_edges(g)
    # Wind eastward gives upslope on domain 0 (toward mountain) and downslope on domain 2.
    # Use zero wind_flux to isolate orographic effect (no advection removing moisture).
    w0 = np.full(3, 20.0)
    u = np.full(3, 8.0)  # eastward
    v = np.zeros(3)
    res = dm.moisture_budget_domains(g, w0, wind_flux=np.zeros(g.n_edges), u=u, v=v,
                                     height_m=np.array([0.0, 2000.0, 0.0]),
                                     temperature=np.full(3, 20.0),
                                     is_water=np.array([True, False, False]),
                                     dt_seconds=3600.0, steps=6)
    p = res["precipitation_mm_year"]
    poro = res["p_oro_mm_year"]
    # windward domain (0, upslope toward 1) should get more orographic precip than leeward (2, downslope)
    assert poro[0] > poro[2] + 1e-6, (poro[0], poro[1], poro[2])
    assert p[0] > p[2] + 1e-6, (p[0], p[1], p[2])
    assert res["diagnostics"]["orographic_fraction"] > 0.0
    print("orographic windward>leeward ok", p, poro)


def test_zero_wind_no_transport_only_local_budget():
    g = _make_graph()
    rng = np.random.default_rng(11)
    w0 = rng.uniform(5.0, 15.0, size=g.n_domains)
    # all same so no gradients matter; zero wind => no advection
    t = np.full(g.n_domains, 20.0)
    water = np.ones(g.n_domains, dtype=bool)
    res = dm.moisture_budget_domains(g, w0.copy(), wind_flux=np.zeros(g.n_edges), temperature=t,
                                     is_water=water, dt_seconds=3600.0, steps=2)
    # no transport: mass change comes only from E-P-runoff bookkeeping, not advection
    assert res["diagnostics"]["transport_net"] == 0.0 or abs(res["diagnostics"]["transport_net"]) < 1e-6
    assert _mass_balance_ok(res, tol=1e-8)
    # with zero wind and uniform state/temperature there should be no cross-domain spread from transport
    print("zero wind no transport ok", res["diagnostics"]["transport_net"])


def test_determinism():
    g1 = _make_graph(1)
    g2 = _make_graph(1)
    rng = np.random.default_rng(5)
    w0 = rng.uniform(0.0, 20.0, size=g1.n_domains)
    flux = rng.normal(size=g1.n_edges) * 1e3
    t = np.full(g1.n_domains, 15.0)
    r1 = dm.moisture_budget_domains(g1, w0.copy(), wind_flux=flux.copy(), temperature=t.copy(),
                                    dt_seconds=1800.0, steps=3)
    r2 = dm.moisture_budget_domains(g2, w0.copy(), wind_flux=flux.copy(), temperature=t.copy(),
                                    dt_seconds=1800.0, steps=3)
    assert np.array_equal(r1["moisture"], r2["moisture"])
    assert np.array_equal(r1["precipitation_mm_year"], r2["precipitation_mm_year"])
    print("determinism ok")


def test_cfl_substeps_present():
    g = _make_graph()
    rng = np.random.default_rng(9)
    w0 = rng.uniform(0.0, 10.0, size=g.n_domains)
    flux = rng.normal(size=g.n_edges) * 1e4
    res = dm.moisture_budget_domains(g, w0, wind_flux=flux, temperature=np.full(g.n_domains, 12.0),
                                     dt_seconds=3600.0, steps=1, cfl_limit=0.8)
    d = res["diagnostics"]
    assert d["n_sub"] >= 1
    assert d["cfl"]["cfl_max"] <= 0.8 + 1e-9
    assert np.isfinite(d["mass_residual"])
    print("cfl/substeps ok", d["n_sub"], d["cfl"]["cfl_max"])


def test_zero_source_dry_stays_finite():
    g = _make_graph()
    w0 = np.zeros(g.n_domains)
    res = dm.moisture_budget_domains(g, w0, wind_flux=np.zeros(g.n_edges),
                                     temperature=np.full(g.n_domains, 25.0),
                                     is_water=np.zeros(g.n_domains, dtype=bool),
                                     dt_seconds=3600.0, steps=2)
    assert np.all(np.isfinite(res["moisture"]))
    assert np.all(res["moisture"] >= -1e-9)
    assert _mass_balance_ok(res, tol=1e-8)
    print("zero source dry ok")


def test_shapes_and_keys():
    g = _make_graph()
    res = dm.moisture_budget_domains(g, np.ones(g.n_domains) * 5.0,
                                     wind_flux=np.zeros(g.n_edges),
                                     temperature=np.full(g.n_domains, 15.0),
                                     dt_seconds=3600.0, steps=1)
    for k in ["moisture", "precipitation", "evaporation", "runoff", "diagnostics"]:
        assert k in res, k
    assert res["moisture"].shape == (g.n_domains,)
    assert res["precipitation"].shape == (g.n_domains,)
    assert isinstance(res["diagnostics"], dict)
    print("shapes/keys ok")


if __name__ == "__main__":
    tests = [
        test_mass_balance_zero_wind_no_sources,
        test_non_negative_and_finite,
        test_orographic_windward_more_than_leeward,
        test_zero_wind_no_transport_only_local_budget,
        test_determinism,
        test_cfl_substeps_present,
        test_zero_source_dry_stays_finite,
        test_shapes_and_keys,
    ]
    ok = 0
    for t in tests:
        t()
        ok += 1
    print(f"OK {ok}/{len(tests)}")
