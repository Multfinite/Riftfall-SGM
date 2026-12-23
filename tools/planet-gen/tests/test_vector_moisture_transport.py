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


def test_shadow_rainout_leeward_drier():
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph
    domains = []
    specs = [(0, -10.0, 0.0, 0.0), (1, 0.0, 0.0, 2000.0), (2, 10.0, 0.0, 0.0)]
    for did, lon, lat, h in specs:
        domains.append(Domain(id=did, centroid_lon=lon, centroid_lat=lat, area_m2=1.0e10, polygon=[], neighbors=[], elevation_mean_m=h))
    domains[0] = Domain(**{**domains[0].__dict__, "neighbors": [1]})
    domains[1] = Domain(**{**domains[1].__dict__, "neighbors": [0, 2]})
    domains[2] = Domain(**{**domains[2].__dict__, "neighbors": [1]})
    edges = [BoundaryEdge(a=0, b=1, length_m=1.0e6, shared_length_m=1.0e5), BoundaryEdge(a=1, b=2, length_m=1.0e6, shared_length_m=1.0e5)]
    g = tr.enrich_boundary_edges(DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges))
    w0 = np.full(3, 20.0)
    res = dm.moisture_budget_domains(g, w0, wind_flux=np.zeros(g.n_edges), u=np.full(3, 8.0), v=np.zeros(3),
                                     height_m=np.array([0.0, 2000.0, 0.0]), temperature=np.full(3, 20.0),
                                     is_water=np.array([True, False, False]), dt_seconds=3600.0, steps=6)
    # leeward/downwind side (2) should be drier than windward source side (0) under same transportless wind field.
    assert res["moisture"][2] < res["moisture"][0], res["moisture"]
    assert res["diagnostics"]["shadow_rainout"] is True
    print("shadow rainout leeward drier ok", res["moisture"])


def test_convergence_term_increases_precip_and_conserves_mass():
    g = _make_graph()
    rng = np.random.default_rng(3)
    w0 = rng.uniform(5.0, 15.0, size=g.n_domains)
    # convergent flux: inward to center-like by random but with negative divergence proxy from zero-flux baseline not guaranteed;
    # use explicit opposite fluxes on one edge by crafting small synthetic graph.
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph
    domains = []
    for did, lon in [(0,-10.0),(1,0.0),(2,10.0)]:
        domains.append(Domain(id=did, centroid_lon=lon, centroid_lat=0.0, area_m2=1.0e10, polygon=[], neighbors=[], elevation_mean_m=0.0))
    domains[0]=Domain(**{**domains[0].__dict__,"neighbors":[1]})
    domains[1]=Domain(**{**domains[1].__dict__,"neighbors":[0,2]})
    domains[2]=Domain(**{**domains[2].__dict__,"neighbors":[1]})
    g2 = tr.enrich_boundary_edges(DomainGraph(radius_m=6_371_000.0, domains=domains, edges=[BoundaryEdge(a=0,b=1,length_m=1e6,shared_length_m=1e5), BoundaryEdge(a=1,b=2,length_m=1e6,shared_length_m=1e5)]))
    w0 = np.full(3, 20.0)
    # flux into domain 1 from both sides => convergence
    flux = np.array([5.0e3, -5.0e3], dtype=float)
    r0 = dm.moisture_budget_domains(g2, w0.copy(), wind_flux=flux, temperature=np.full(3,20.0), is_water=np.array([True,True,True]), dt_seconds=3600.0, steps=3, convergence_k=0.0)
    r1 = dm.moisture_budget_domains(g2, w0.copy(), wind_flux=flux, temperature=np.full(3,20.0), is_water=np.array([True,True,True]), dt_seconds=3600.0, steps=3, convergence_k=0.2)
    # Convergence is into nodes 0 and 2 (flux into middle => divergence negative at ends?),
    # so convective precip increase must appear on nodes 0/2; node 1 stays zero here.
    assert r1["p_conv_mm_year"][0] > r0["p_conv_mm_year"][0] + 1e-6
    assert r1["p_conv_mm_year"][2] > r0["p_conv_mm_year"][2] + 1e-6
    assert abs(r1["p_conv_mm_year"][1] - r0["p_conv_mm_year"][1]) <= 1e-9
    assert abs(r1["diagnostics"]["mass_residual_rel"]) <= 1e-8
    assert abs(r0["diagnostics"]["mass_residual_rel"]) <= 1e-8
    print("convergence term mass ok", r1["p_conv_mm_year"], r1["diagnostics"]["mass_residual_rel"])


def test_monthly_shapes_and_aggregation():
    g = _make_graph()
    n = g.n_domains
    # Non-trivial monthly driver: temperatures vary by month so precip/evap differ.
    t_month = np.tile(np.linspace(-5.0, 25.0, 12)[:, None], (1, n))
    u_month = np.zeros((12, n))
    v_month = np.zeros((12, n))
    # constant moisture driver to keep transport deterministic/simple
    res = dm.moisture_budget_domains(g, np.full(n, 20.0), u_month=u_month, v_month=v_month, t_month=t_month,
                                     is_water=np.ones(n, dtype=bool), dt_seconds=3600.0, steps=2)
    assert res["precip_month"].shape == (12, n)
    assert res["evap_month"].shape == (12, n)
    assert res["runoff_month"].shape == (12, n)
    assert res["p_ls_month"].shape == (12, n)
    assert res["p_conv_month"].shape == (12, n)
    assert res["p_oro_month"].shape == (12, n)
    assert np.all(np.isfinite(res["precip_month"]))
    # Months must actually differ (non-trivial case).
    assert np.max(np.ptp(res["precip_month"], axis=0)) > 1e-9
    # annual mm/year must equal mean of monthly mm/year-eq slices.
    for name, annual_key in [("precip", "precipitation_mm_year"), ("evap", "evaporation_mm_year"),
                             ("runoff", "runoff_mm_year"), ("p_ls", "p_ls_mm_year"),
                             ("p_conv", "p_conv_mm_year"), ("p_oro", "p_oro_mm_year")]:
        monthly = res[f"{name}_month"]
        annual = res[annual_key]
        mean_monthly = np.mean(monthly, axis=0)
        assert np.max(np.abs(mean_monthly - annual)) <= 1e-9 * max(1.0, np.max(np.abs(annual)), np.max(np.abs(mean_monthly))), (
            name, float(np.max(np.abs(mean_monthly - annual))), float(np.max(np.abs(annual))))
        # also ensure it is NOT the wrong sum (would be 12x for nonzero)
        if np.max(np.abs(annual)) > 1e-9:
            ratio = float(np.max(np.abs(np.sum(monthly, axis=0))) / np.max(np.abs(annual)))
            assert abs(ratio - 12.0) < 1e-6, (name, ratio)
    assert abs(res["diagnostics"]["mass_residual_rel"]) <= 1e-8
    print("monthly shapes/aggregation ok", res["precip_month"].shape, "ptp=", float(np.max(np.ptp(res["precip_month"], axis=0))))


def test_wind_flux_month_uses_edge_count_not_domain_count():
    """B1: wind_flux_month is per-edge (E), not per-domain (N)."""
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph

    domains = []
    for did, lon in [(0, -10.0), (1, 0.0), (2, 10.0)]:
        domains.append(Domain(id=did, centroid_lon=lon, centroid_lat=0.0,
                              area_m2=1.0e10, polygon=[], neighbors=[], elevation_mean_m=0.0,
                              is_water=True, kind="ocean"))
    domains[0] = Domain(**{**domains[0].__dict__, "neighbors": [1]})
    domains[1] = Domain(**{**domains[1].__dict__, "neighbors": [0, 2]})
    domains[2] = Domain(**{**domains[2].__dict__, "neighbors": [1]})
    edges = [BoundaryEdge(a=0, b=1, length_m=1e6, shared_length_m=1e5),
             BoundaryEdge(a=1, b=2, length_m=1e6, shared_length_m=1e5)]
    g = tr.enrich_boundary_edges(DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges))
    assert g.n_domains == 3 and g.n_edges == 2

    w0 = np.full(3, 20.0)
    t_month = np.full((12, 3), 20.0)
    flux_month = np.zeros((12, g.n_edges), dtype=float)  # (12, E) - correct
    res = dm.moisture_budget_domains(g, w0, wind_flux_month=flux_month, t_month=t_month,
                                     is_water=np.ones(3, dtype=bool), dt_seconds=3600.0, steps=1)
    # (12,n_edges) accepted and simulation runs; mass closes.
    assert abs(res["diagnostics"]["mass_residual_rel"]) <= 1e-9
    assert res["moisture"].shape == (3,)

    # (12, n_domains) must NOT be silently accepted when n_domains != n_edges.
    bad = np.zeros((12, g.n_domains), dtype=float)  # (12,3) wrong for flux (E=2)
    try:
        dm.moisture_budget_domains(g, w0, wind_flux_month=bad, t_month=t_month,
                                   is_water=np.ones(3, dtype=bool), dt_seconds=3600.0, steps=1)
    except ValueError as e:
        msg = str(e)
        assert "wind_flux_month" in msg or "wind_flux" in msg
    else:
        raise AssertionError("expected ValueError for wind_flux_month with domain-shaped columns")
    print("wind_flux_month edge-count ok")


def test_evap_balance_report():
    g = _make_graph()
    res = dm.moisture_budget_domains(g, np.full(g.n_domains, 10.0), wind_flux=np.zeros(g.n_edges),
                                     temperature=np.full(g.n_domains, 18.0), is_water=np.ones(g.n_domains, dtype=bool),
                                     dt_seconds=3600.0, steps=2)
    d = res["diagnostics"]
    assert "evap_scale" in d and np.isfinite(d["evap_scale"])
    assert "balance_ratio" in d and np.isfinite(d["balance_ratio"])
    assert d["balance_ratio"] <= 1e-6
    print("evap balance report ok", d["evap_scale"], d["balance_ratio"])


def test_applied_budget_closure_with_sources_sinks_and_clipping():
    """V4b-2b-F1: mass budget must close on ACTUALLY APPLIED terms."""
    from planetgen.vector_regions.domain_graph import Domain, BoundaryEdge, DomainGraph

    # Small synthetic graph: convergent wind + mixed water/land + ridge for oro/precip/runoff.
    domains = []
    specs = [(0, -10.0, 0.0, 0.0, True), (1, 0.0, 0.0, 1500.0, False), (2, 10.0, 0.0, 0.0, True)]
    for did, lon, lat, h, iw in specs:
        domains.append(Domain(id=did, centroid_lon=lon, centroid_lat=lat,
                              area_m2=1.0e10, polygon=[], neighbors=[],
                              elevation_mean_m=h, is_water=iw, kind="ocean" if iw else "land"))
    domains[0] = Domain(**{**domains[0].__dict__, "neighbors": [1]})
    domains[1] = Domain(**{**domains[1].__dict__, "neighbors": [0, 2]})
    domains[2] = Domain(**{**domains[2].__dict__, "neighbors": [1]})
    edges = [BoundaryEdge(a=0, b=1, length_m=1.0e6, shared_length_m=1.0e5),
             BoundaryEdge(a=1, b=2, length_m=1.0e6, shared_length_m=1.0e5)]
    g = tr.enrich_boundary_edges(DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges))

    # Start near saturation on warm ocean to force precip/runoff/clipping.
    w0 = np.array([290.0, 50.0, 290.0], dtype=float)
    u = np.array([8.0, 8.0, -8.0], dtype=float)  # convergent toward middle
    v = np.zeros(3)
    t = np.array([30.0, 10.0, 30.0], dtype=float)
    res = dm.moisture_budget_domains(
        g, w0, u=u, v=v,
        height_m=np.array([0.0, 1500.0, 0.0], dtype=float),
        temperature=t,
        is_water=np.array([True, False, True]),
        source_rate=np.array([0.0, 1e-5, 0.0], dtype=float),  # non-zero external source
        dt_seconds=3600.0, steps=6, convergence_k=0.2,
    )
    d = res["diagnostics"]

    # Applied-term budget closure (machine precision).
    for k in ["source_applied_mass", "evap_applied_mass", "precip_applied_mass",
              "runoff_applied_mass", "shadow_applied_mass", "adv_renorm_mass",
              "wmax_clip_mass", "mass_applied_delta", "budget_basis", "transport_net", "neg_clip_mass"]:
        assert k in d, k
        if k != "budget_basis":
            assert np.isfinite(float(d[k])), (k, d[k])
    assert d["budget_basis"] == "applied_terms_v4b2b_f1"
    # All applied members must be exposed and participate in identity.
    assert d["source_applied_mass"] != 0.0  # external source was provided
    applied = (d["transport_net"] + d["shadow_applied_mass"] + d["evap_applied_mass"]
               + d["source_applied_mass"] - d["precip_applied_mass"] - d["runoff_applied_mass"]
               + d["neg_clip_mass"] + d["wmax_clip_mass"])
    residual = (d["mass_after"] - d["mass_before"]) - applied
    assert abs(residual - d["mass_residual"]) <= 1e-6 * max(1.0, abs(d["mass_residual"]) + abs(residual))
    assert abs(d["mass_residual"]) <= 1e-6 * max(1.0, d["mass_ref"])
    assert d["mass_residual_rel"] <= 1e-9

    # Non-negative / clipping invariants.
    assert np.all(np.isfinite(res["moisture"]))
    assert np.all(res["moisture"] >= -1e-12)
    assert np.all(res["moisture"] <= dm.W_MAX_MM + 1e-9)
    assert np.all(res["precipitation_mm_year"] >= -1e-12)
    assert np.all(res["runoff_mm_year"] >= -1e-12)
    assert d["neg_clip_mass"] >= -1e-9
    # This case must actually exercise precip and at least one limiter path.
    assert float(np.sum(res["precipitation_mm_year"])) > 0.0
    assert d["precip_applied_mass"] > 0.0
    print("applied budget closure ok", d["mass_residual_rel"], "shadow=", d["shadow_applied_mass"], "precip=", d["precip_applied_mass"], "evap=", d["evap_applied_mass"])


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
        test_shadow_rainout_leeward_drier,
        test_convergence_term_increases_precip_and_conserves_mass,
        test_monthly_shapes_and_aggregation,
        test_wind_flux_month_uses_edge_count_not_domain_count,
        test_evap_balance_report,
        test_applied_budget_closure_with_sources_sinks_and_clipping,
    ]
    ok = 0
    for t in tests:
        t()
        ok += 1
    print(f"OK {ok}/{len(tests)}")
