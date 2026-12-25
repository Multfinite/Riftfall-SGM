#!/usr/bin/env python3
"""V4c-s1-F1: sea-ice normalization/projection regressions (script-style).

Covers:
- warm/no-cold or all-zero annual hook result -> vector pipeline keeps sea_ice
  stage/diag but normalizes result['sea_ice'] to None (no fake zero ice block).
- vector_cli projection then leaves climate['ice']=None so state_export stays on
  temperature-proxy/unavailable path (proxy True), not proxy=False.
- cold/nonzero annual -> real ice block projected, climate['ice'] present,
  state_export uses real source (proxy False) with clipped fraction.
- wrong-shape / wrong-length annual is rejected (no silent resize/truncation).
"""
from __future__ import annotations

import os
import sys

import numpy as np

TESTS = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(TESTS)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

from planetgen.params import PlanetParams  # noqa: E402
from planetgen.state_export import build_t0_state  # noqa: E402
from planetgen.vector_regions import domain_ocean, vector_pipeline as vp  # noqa: E402
from planetgen.vector_regions.vector_cli import vector_result_to_cli_climate  # noqa: E402


FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


class _D:
    def __init__(self, i, lat, lon):
        self.id = i
        self.centroid_lat = lat
        self.centroid_lon = lon


class _G:
    n_domains = 2
    radius_m = 6_371_000.0
    domains = [_D(0, 10.0, 20.0), _D(1, -10.0, -20.0)]


def _climate_with_ice(ice_block, ny=3, nx=4):
    is_water = np.ones((ny, nx), dtype=bool)
    t = np.full((ny, nx), 10.0, dtype=np.float32)
    return {
        "version": 1,
        "grid": [nx, ny],
        "is_water": is_water,
        "t_annual": t,
        "ice": ice_block,
        "ocean": {"t_ocean": np.full((ny, nx), 9.0, dtype=np.float32)},
    }


def _cryosphere_from_climate(climate):
    params = PlanetParams()
    ny, nx = climate["grid"][1], climate["grid"][0]
    field = [[0.0 for _ in range(nx + 1)] for _ in range(ny + 1)]
    state = build_t0_state(seed=0x5EED, epoch="0x5eed@c1", params=params, field=field, climate=climate, report={"pluginSummaries": []})
    return state["layers"]["initial"]


def _vector_result(sea_ice_result):
    g = _G()
    n = g.n_domains
    return {
        "graph": g,
        "fields": {
            "temperature": np.array([15.0, 5.0]),
            "precip": np.array([800.0, 200.0]),
            "u_wind": np.array([1.0, -1.0]),
            "v_wind": np.array([0.5, -0.5]),
            "ocean_u": np.array([0.1, -0.1]),
            "ocean_v": np.array([0.0, 0.0]),
            "is_water": np.array([0.0, 1.0]),
            "height_m": np.array([100.0, -200.0]),
        },
        "diagnostics": {},
        "meta": {"pipeline": "vector-climate-pipeline", "version": "v4b-3a", "n_domains": n, "n_edges": 1},
        "provenance": {},
        "config": {"width": 24, "height": 12},
        "koppen": {0: 1, 1: 2},
        "biomes": {0: 3, 1: 4},
        "sea_ice": sea_ice_result,
        "stages": {"sea_ice": sea_ice_result},
    }


class _Params:
    grid = (24, 12)
    rotation_period_seconds = 86400.0
    p0_hpa = 1013.25
    gravity_m_s2 = 9.81
    planet_radius_km = 6371.0
    rotation_axis_tilt_deg = 23.5
    orbit_eccentricity = 0.0
    rotation_tidal_lock = False
    rotation_retrograde = False


def test_pipeline_all_zero_normalized_to_none():
    # Synthetic warm/no-cold case: hook returns annual all zeros (valid shape).
    orig = domain_ocean.sea_ice_fields_domains
    calls = {}

    def fake(*args, **kwargs):
        calls["n"] = len(kwargs.get("is_water"))
        n = calls["n"]
        return {
            "ice_fraction_annual": np.zeros(n, dtype=np.float64),
            "ice_thickness_annual": np.zeros(n, dtype=np.float64),
            "ice_fraction": np.zeros((12, n), dtype=np.float64),
        }

    domain_ocean.sea_ice_fields_domains = fake
    try:
        # Tiny deterministic raster (same shape as existing pipeline tests) to keep it cheap.
        h, w = np.array([[-200.0, -100.0, 100.0, 200.0], [-150.0, -50.0, 50.0, 150.0], [-120.0, -80.0, 80.0, 120.0]]), None
        water = (h <= 0.0).astype(np.uint8)
        r = vp.run_pipeline_vector(seed=42, width=4, height=3, field=h, water=water, sea_level=0.0, export=False)
    finally:
        domain_ocean.sea_ice_fields_domains = orig

    check("pipeline all-zero: sea_ice stage present", "sea_ice" in r.get("stages", {}))
    check("pipeline all-zero: sea_ice diag present", "sea_ice" in r.get("diagnostics", {}))
    check("pipeline all-zero: result['sea_ice'] is None", r.get("sea_ice") is None, r.get("sea_ice"))
    check("pipeline all-zero: stages['sea_ice'] is None", r.get("stages", {}).get("sea_ice") is None,
          r.get("stages", {}).get("sea_ice"))
    diag = r.get("diagnostics", {}).get("sea_ice", {})
    check("pipeline all-zero: fallback diag marked", diag.get("fallback") in ("all_zero", "no_sea_ice"), diag)
    # field placeholder remains a numeric vector (contract-safe) but top-level/consumer block is absent.
    sf = np.asarray(r.get("fields", {}).get("sea_ice_fraction"))
    check("pipeline all-zero: field placeholder finite zeros", sf.ndim == 1 and np.all(np.isfinite(sf)) and float(np.max(np.abs(sf))) == 0.0,
          (sf.shape, float(np.max(np.abs(sf))) if sf.size else None))

    climate = vector_result_to_cli_climate(r, field=h, params=_Params(), seed=42)
    check("cli all-zero: climate['ice'] is None", climate.get("ice") is None, climate.get("ice"))
    check("cli all-zero: climate.climate.ice is None", (climate.get("climate") or {}).get("ice") is None,
          (climate.get("climate") or {}).get("ice"))

    cry = _cryosphere_from_climate(_climate_with_ice(climate.get("ice")))
    sea = cry.get("cryosphere.sea_ice_fraction", {})
    check("state_export all-zero: proxy True (not fake real-ice)", sea.get("proxy") is True, sea)
    check("state_export all-zero: no bridge mask key", "cryosphere.ice_bridge_mask" not in cry, list(cry.keys()))


def test_pipeline_nonzero_real_ice_preserved():
    orig = domain_ocean.sea_ice_fields_domains

    def fake(*args, **kwargs):
        is_water = np.asarray(kwargs.get("is_water"), dtype=bool).reshape(-1)
        n = int(is_water.size)
        annual = np.zeros(n, dtype=np.float64)
        # Put nonzero ice on a real water domain (normalization checks water domains).
        water_idx = np.where(is_water)[0]
        assert water_idx.size > 0
        annual[int(water_idx[0])] = 0.9
        return {
            "ice_fraction_annual": annual,
            "ice_thickness_annual": np.where(is_water, 1.2, 0.0).astype(np.float64),
            "ice_fraction": np.where(is_water[None, :], 0.5, 0.0).astype(np.float64) * np.ones((12, n), dtype=np.float64),
            "ice_thickness_m": np.where(is_water[None, :], 1.2, 0.0).astype(np.float64) * np.ones((12, n), dtype=np.float64),
            "ice_bridge_mask_annual": (annual > 0.5).astype(np.uint8),
            "flow_mask_annual": ((is_water) & (annual < 0.5)).astype(np.uint8),
        }

    domain_ocean.sea_ice_fields_domains = fake
    try:
        h = np.array([[-200.0, -100.0, 100.0, 200.0], [-150.0, -50.0, 50.0, 150.0], [-120.0, -80.0, 80.0, 120.0]])
        water = (h <= 0.0).astype(np.uint8)
        r = vp.run_pipeline_vector(seed=42, width=4, height=3, field=h, water=water, sea_level=0.0, export=False)
    finally:
        domain_ocean.sea_ice_fields_domains = orig

    check("pipeline nonzero: result['sea_ice'] dict present", isinstance(r.get("sea_ice"), dict), type(r.get("sea_ice")))
    diag = r.get("diagnostics", {}).get("sea_ice", {})
    check("pipeline nonzero: no fallback", "fallback" not in diag, diag)
    check("pipeline nonzero: max > 0", float(diag.get("ice_fraction_annual_max", 0.0)) > 0.0, diag)

    climate = vector_result_to_cli_climate(r, field=h, params=_Params(), seed=42)
    ice = climate.get("ice")
    check("cli nonzero: climate['ice'] present", isinstance(ice, dict), type(ice))
    ann = np.asarray((ice or {}).get("ice_fraction_annual"))
    check("cli nonzero: annual in [0,1]", ann.size > 0 and np.all(np.isfinite(ann)) and float(np.min(ann)) >= 0.0 and float(np.max(ann)) <= 1.0,
          (ann.min() if ann.size else None, ann.max() if ann.size else None))
    check("cli nonzero: annual has nonzero", float(np.max(ann)) > 0.0, float(np.max(ann)) if ann.size else None)
    thick = np.asarray((ice or {}).get("ice_thickness_annual"))
    check("cli nonzero: thickness finite non-negative", thick.size > 0 and np.all(np.isfinite(thick)) and float(np.min(thick)) >= 0.0,
          (thick.min() if thick.size else None, thick.max() if thick.size else None))
    for k in ("ice_bridge_mask_annual", "flow_mask_annual"):
        m = np.asarray((ice or {}).get(k))
        check(f"cli nonzero: {k} mask values subset of {{0,1}}", m.size > 0 and set(np.unique(m).tolist()).issubset({0, 1}),
              np.unique(m).tolist() if m.size else None)

    ice = climate.get("ice")
    ny, nx = int(np.asarray(ice.get("ice_fraction_annual")).shape[0]), int(np.asarray(ice.get("ice_fraction_annual")).shape[1])
    cry = _cryosphere_from_climate(_climate_with_ice(ice, ny=ny, nx=nx))
    sea = cry.get("cryosphere.sea_ice_fraction", {})
    check("state_export nonzero: proxy False (real source)", sea.get("proxy") is False, sea)
    sdata = np.asarray(sea.get("data"))
    check("state_export nonzero: fraction in [0,1]", np.all(np.isfinite(sdata)) and float(np.min(sdata)) >= 0.0 and float(np.max(sdata)) <= 1.0,
          (float(np.min(sdata)), float(np.max(sdata))))


def test_cli_projection_rejects_wrong_shapes():
    # Wrong annual length -> no ice block (no silent resize).
    bad_len = _vector_result({"ice_fraction_annual": np.array([0.5, 0.2, 0.1])})
    climate = vector_result_to_cli_climate(bad_len, field=None, params=_Params(), seed=1)
    check("cli wrong annual len: ice None", climate.get("ice") is None, climate.get("ice"))

    # Wrong annual thickness length is skipped component-only; valid annual fraction remains.
    bad_thick_len = _vector_result({
        "ice_fraction_annual": np.array([0.0, 0.8]),
        "ice_thickness_annual": np.array([0.0, 1.5, 2.0]),  # wrong domain count
    })
    climate_t = vector_result_to_cli_climate(bad_thick_len, field=None, params=_Params(), seed=1)
    ice_t = climate_t.get("ice")
    check("cli bad annual thickness len: ice block present (fraction valid)", isinstance(ice_t, dict), type(ice_t))
    check("cli bad annual thickness len: annual fraction projected", np.asarray(ice_t.get("ice_fraction_annual")).shape == (12, 24), np.asarray((ice_t or {}).get("ice_fraction_annual")).shape)
    check("cli bad annual thickness len: bad thickness skipped", "ice_thickness_annual" not in (ice_t or {}), list((ice_t or {}).keys()))
    ann_t = np.asarray((ice_t or {}).get("ice_fraction_annual"))
    check("cli bad annual thickness len: fraction values preserved", float(np.max(ann_t)) > 0.0, float(np.max(ann_t)) if ann_t.size else None)

    # Wrong monthly shape is skipped component-only; valid annual remains.
    bad_month = _vector_result({
        "ice_fraction_annual": np.array([0.0, 0.8]),
        "ice_thickness_annual": np.array([0.0, 1.5]),
        "ice_fraction": np.zeros((11, 2), dtype=np.float64),  # wrong month count
        "ice_thickness_m": np.zeros((12, 3), dtype=np.float64),  # wrong domain count
    })
    climate2 = vector_result_to_cli_climate(bad_month, field=None, params=_Params(), seed=1)
    ice2 = climate2.get("ice")
    check("cli bad monthly: ice block present (annual valid)", isinstance(ice2, dict), type(ice2))
    check("cli bad monthly: annual projected", np.asarray(ice2.get("ice_fraction_annual")).shape == (12, 24), np.asarray(ice2.get("ice_fraction_annual")).shape)
    check("cli bad monthly: bad monthly ice_fraction skipped", "ice_fraction" not in ice2, list((ice2 or {}).keys()))
    check("cli bad monthly: bad monthly thickness skipped", "ice_thickness_m" not in ice2, list((ice2 or {}).keys()))
    check("cli bad monthly: annual thickness kept", "ice_thickness_annual" in ice2, list((ice2 or {}).keys()))


def test_cli_projection_bad_annual_thickness_length_component_only():
    # Characterizes S1: annual thickness wrong length is skipped (component-only),
    # while valid annual fraction remains projected (no exception, no silent resize).
    bad_thick_len = _vector_result({
        "ice_fraction_annual": np.array([0.0, 0.8]),
        "ice_thickness_annual": np.array([0.0, 1.5, 2.0]),  # wrong domain count
    })
    climate_t = vector_result_to_cli_climate(bad_thick_len, field=None, params=_Params(), seed=1)
    ice_t = climate_t.get("ice")
    check("cli bad annual thickness len: ice block present (fraction valid)", isinstance(ice_t, dict), type(ice_t))
    check("cli bad annual thickness len: annual fraction projected", np.asarray((ice_t or {}).get("ice_fraction_annual")).shape == (12, 24), np.asarray((ice_t or {}).get("ice_fraction_annual")).shape)
    check("cli bad annual thickness len: bad thickness skipped", "ice_thickness_annual" not in (ice_t or {}), list((ice_t or {}).keys()))
    ann_t = np.asarray((ice_t or {}).get("ice_fraction_annual"))
    check("cli bad annual thickness len: fraction values preserved", float(np.max(ann_t)) > 0.0, float(np.max(ann_t)) if ann_t.size else None)


def main() -> int:
    test_pipeline_all_zero_normalized_to_none()
    test_pipeline_nonzero_real_ice_preserved()
    test_cli_projection_rejects_wrong_shapes()
    test_cli_projection_bad_annual_thickness_length_component_only()
    print(f"\nItog: {'vse proshlo' if FAILURES == 0 else f'provalov {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
