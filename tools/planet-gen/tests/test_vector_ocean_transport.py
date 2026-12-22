#!/usr/bin/env python3
"""VEC-V3b-5c: ocean/surface transport on arbitrary vector domains."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.field import solve_planet
from planetgen.params import PlanetParams
from planetgen.vector_regions import (
    domain_ocean as do,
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
    # 2x2 grid of domains: 2 ocean, 2 land
    domains = []
    nbrs = {0: [1, 2], 1: [0, 3], 2: [0, 3], 3: [1, 2]}
    kinds = ["ocean", "ocean", "lake", "land"]
    for i in range(4):
        domains.append(Domain(
            id=i, centroid_lon=float(i * 10 - 15),
            centroid_lat=float((i % 2) * 20 - 10),
            area_m2=1.0e6, polygon=[], neighbors=sorted(nbrs[i]),
            elevation_min_m=0.0, elevation_max_m=100.0,
            elevation_mean_m=50.0, is_water=(kinds[i] in ("ocean", "lake")),
            kind=kinds[i],
        ))
    edges = []
    for a, b in [(0, 1), (0, 2), (1, 3), (2, 3)]:
        edges.append(BoundaryEdge(a=a, b=b, length_m=1.0e5, shared_length_m=1.0e4))
    g = DomainGraph(radius_m=6_371_000.0, domains=domains, edges=edges)
    return tr.enrich_boundary_edges(g)


def test_flux_divergence_conservation():
    g = _make_graph()
    n = g.n_domains
    u = np.zeros(n)
    v = np.zeros(n)
    t = np.full(n, 10.0)
    res = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t)
    flux = res["flux"]
    div = do.divergence(g, flux)
    assert np.all(np.isfinite(div))
    assert float(np.max(np.abs(div))) < 1e-6, float(np.max(np.abs(div)))
    fr = do.flux_residual(g, flux)
    assert abs(fr) < 1e-6, fr
    print("conservation ok", float(np.max(np.abs(div))), fr)


def test_helmholtz_divergence():
    g = _make_graph()
    n = g.n_domains
    u = np.linspace(-3.0, 3.0, n)
    v = np.linspace(-2.0, 2.0, n)
    t = 20.0 * np.cos(np.radians(np.array([d.centroid_lat for d in g.domains])))
    res = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t)
    flux = res["flux"]
    div = do.divergence(g, flux)
    assert np.all(np.isfinite(div))
    assert float(np.max(np.abs(div))) < 1e-6, float(np.max(np.abs(div)))
    solver = res.get("solver", {})
    if "div_after_max" in solver:
        assert float(solver["div_after_max"]) < 1e-5
    print("helmholtz ok", float(np.max(np.abs(div))))


def test_uv_finite_speed_limit():
    g = _make_graph()
    n = g.n_domains
    u = np.full(n, 5.0)
    v = np.full(n, 2.0)
    t = np.full(n, 15.0)
    res = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t)
    assert np.all(np.isfinite(res["u"]))
    assert np.all(np.isfinite(res["v"]))
    speed = np.hypot(res["u"], res["v"])
    assert float(np.max(speed)) <= 100.0
    print("uv ok", float(np.mean(speed)))


def test_sst_salinity_ranges():
    g = _make_graph()
    n = g.n_domains
    u = np.full(n, 4.0)
    v = np.zeros(n)
    t = 25.0 * np.cos(np.radians(np.array([d.centroid_lat for d in g.domains])))
    res = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t,
                                       e_minus_p_kgm2=1.0)
    sst = np.asarray(res.get("sst", res["t_ocean"]), dtype=float)
    sal = np.asarray(res["salinity_ppt"], dtype=float)
    assert np.all(np.isfinite(sst))
    assert np.all(sst > -5.0) and np.all(sst < 40.0), (sst.min(), sst.max())
    assert np.all(np.isfinite(sal))
    assert np.all(sal > 0.0) and np.all(sal < 60.0), (sal.min(), sal.max())
    kind = np.asarray(res["current_kind"])
    assert kind.dtype == np.uint8 or kind.dtype == np.dtype("uint8") or str(kind.dtype).startswith("uint")
    print("ranges ok", float(sst.min()), float(sst.max()), float(sal.min()), float(sal.max()))


def test_ocean_mask_excludes_land_inland():
    g = _synthetic_graph()
    n = g.n_domains
    # inland water domain: mark domain 2 as lake kind with is_water False already
    # try to force water on land via is_water override -> should still exclude
    u = np.zeros(n)
    v = np.zeros(n)
    t = np.full(n, 10.0)
    res = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t,
                                       is_water=np.ones(n, dtype=bool))
    wm = np.asarray(res["water_mask"], dtype=bool)
    # domain 2 and 3 are land -> must be False
    assert not wm[2], "land domain 2 must be excluded"
    assert not wm[3], "land domain 3 must be excluded"
    assert wm[0] and wm[1], "ocean domains must be water"
    # currents zero on land
    assert np.all(res["u"][2:] == 0.0)
    assert np.all(res["v"][2:] == 0.0)
    print("mask ok", wm)


def test_determinism():
    g1 = _make_graph(1)
    g2 = _make_graph(1)
    n = g1.n_domains
    u = np.full(n, 3.0)
    v = np.full(n, 1.0)
    t = np.full(n, 12.0)
    r1 = do.ocean_circulation_domains(g1, u_wind=u, v_wind=v, t_sfc=t)
    r2 = do.ocean_circulation_domains(g2, u_wind=u, v_wind=v, t_sfc=t)
    assert np.array_equal(r1["u"], r2["u"])
    assert np.array_equal(r1["v"], r2["v"])
    assert np.array_equal(r1["flux"], r2["flux"])
    assert np.array_equal(r1["t_ocean"], r2["t_ocean"])
    print("determinism ok")


def test_monthly_shape():
    g = _make_graph()
    n = g.n_domains
    t_month = np.tile(np.linspace(5.0, 20.0, n), (12, 1))
    res = do.ocean_circulation_domains(g, t_month=t_month)
    assert res["u_month"].shape == (12, n)
    assert res["v_month"].shape == (12, n)
    assert res["u_wind_month"].shape == (12, n)
    assert res["v_wind_month"].shape == (12, n)
    assert res["u_th_month"].shape == (12, n)
    assert res["v_th_month"].shape == (12, n)
    assert res["t_ocean_month"].shape == (12, n)
    assert res["sst_month"].shape == (12, n)
    assert res["t_anomaly_month"].shape == (12, n)
    assert res["salinity_ppt_month"].shape == (12, n)
    assert res["current_kind_month"].shape == (12, n)
    assert res["flux_month"].shape == (12, g.n_edges)
    assert res["flux_th_month"].shape == (12, g.n_edges)
    assert res["flux_total_month"].shape == (12, g.n_edges)
    assert res["phi_month"].shape == (12, n)
    for key in ("u_month", "v_month", "u_wind_month", "v_wind_month",
                "u_th_month", "v_th_month", "t_ocean_month", "sst_month",
                "t_anomaly_month", "salinity_ppt_month", "flux_month",
                "flux_th_month", "flux_total_month", "phi_month"):
        assert np.all(np.isfinite(res[key])), key
    res2 = do.ocean_circulation_domains(g, t_month=t_month)
    for key in ("u_month", "v_month", "flux_month", "flux_total_month",
                "t_ocean_month", "salinity_ppt_month"):
        assert np.array_equal(res[key], res2[key]), key
    print("monthly ok", res["u_month"].shape)


def test_aliases():
    g = _make_graph()
    n = g.n_domains
    a = do.ocean_transport(g, u_wind=np.zeros(n), v_wind=np.zeros(n),
                           t_sfc=np.full(n, 10.0))
    b = do.run_ocean(g, u_wind=np.zeros(n), v_wind=np.zeros(n),
                     t_sfc=np.full(n, 10.0))
    assert np.array_equal(a["u"], b["u"])
    print("aliases ok")


def test_hooks():
    g = _make_graph()
    n = g.n_domains
    # ice mask excludes all -> no water
    res = do.ocean_circulation_domains(g, ice_mask=np.zeros(n, dtype=bool))
    assert int(res["diagnostics"]["n_water"]) == 0
    # mixed layer clamp
    res2 = do.ocean_circulation_domains(g, mixed_layer_m=0.0)
    assert res2["mixed_layer_m"] > 0.0
    print("hooks ok")


def test_hooks_flux():
    g = _make_graph()
    n = g.n_domains
    u = np.zeros(n)
    v = np.zeros(n)
    t = np.full(n, 10.0)
    water = np.asarray(do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t)["water_mask"], dtype=bool)
    # external_flux size n -> u on water += ef, also in wind-only mode
    ef = 0.7
    res = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, external_flux=np.full(n, ef))
    base = do.ocean_circulation_domains(g, u_wind=u, v_wind=v, t_sfc=t)
    assert np.allclose(res["u"][water], base["u"][water] + ef)
    # external_flux size E -> flux_total += ef
    edge_ef = 0.01
    res2 = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t,
        external_flux=np.full(g.n_edges, edge_ef))
    assert np.allclose(res2["flux_total"], base["flux_total"] + edge_ef)
    # thermohaline_flux only in thermohaline mode
    th = 0.5
    res_th = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=True,
        thermohaline_flux=np.full(n, th))
    base_th = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=True)
    assert np.allclose(res_th["u"][water], base_th["u"][water] + th)
    # in wind-only mode thermohaline_flux is ignored
    res_wo = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=False,
        thermohaline_flux=np.full(n, th))
    base_wo = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=False)
    assert np.allclose(res_wo["u"], base_wo["u"])
    # external_flux works in wind-only mode
    res_wo2 = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=False,
        external_flux=np.full(n, ef))
    base_wo2 = do.ocean_circulation_domains(
        g, u_wind=u, v_wind=v, t_sfc=t, thermohaline=False)
    assert np.allclose(res_wo2["u"][water], base_wo2["u"][water] + ef)
    print("hooks_flux ok")


if __name__ == "__main__":
    test_flux_divergence_conservation()
    test_helmholtz_divergence()
    test_uv_finite_speed_limit()
    test_sst_salinity_ranges()
    test_ocean_mask_excludes_land_inland()
    test_determinism()
    test_monthly_shape()
    test_aliases()
    test_hooks()
    test_hooks_flux()
    print("ALL OK")
