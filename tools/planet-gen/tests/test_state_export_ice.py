#!/usr/bin/env python3
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import PlanetParams
from planetgen.state_export import build_t0_state, write_t0_state


def check(name, ok, detail=""):
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    return 0 if ok else 1


def _base_climate(ny=4, nx=8):
    return {
        "version": 1,
        "grid": [nx, ny],
        "is_water": np.array([
            [1, 1, 1, 0, 0, 1, 1, 1],
            [1, 1, 0, 0, 0, 0, 1, 1],
            [1, 0, 0, 0, 0, 0, 0, 1],
            [1, 1, 1, 0, 0, 1, 1, 1],
        ], dtype=np.uint8),
        "t_annual": np.full((ny, nx), 10.0, dtype=np.float32),
        "albedo": np.full((ny, nx), 0.2, dtype=np.float32),
        "moisture": {
            "cloudiness": np.full((ny, nx), 0.4, dtype=np.float32),
            "p_annual": np.full((ny, nx), 500.0, dtype=np.float32),
            "e_annual": np.full((ny, nx), 450.0, dtype=np.float32),
            "w": np.full((ny, nx), 12.0, dtype=np.float32),
        },
        "ocean": {
            "t_ocean": np.full((ny, nx), 9.0, dtype=np.float32),
            "salinity": np.full((ny, nx), 35.0, dtype=np.float32),
        },
        "diagnostics": {"moisture": {"balanceRatio": 1.0}},
    }


def _build_state(climate):
    params = PlanetParams()
    ny, nx = climate["grid"][1], climate["grid"][0]
    field = [[0.0 for _ in range(nx + 1)] for _ in range(ny + 1)]
    report = {"pluginSummaries": []}
    return build_t0_state(seed=0x5EED, epoch="0x5eed@c1", params=params, field=field, climate=climate, report=report)


def main() -> int:
    failures = 0

    # 1) ice present: sea_ice_fraction from ice_fraction_annual (clipped), bridge mask added
    climate = _base_climate()
    ice_frac = np.array([
        [-0.2, 0.0, 0.25, 0.5, 1.2, 0.75, 0.1, 0.0],
        [0.0, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7],
        [1.0, 0.9, 0.8, 0.7, 0.6, 0.5, 0.4, 0.3],
        [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
    ], dtype=np.float32)
    bridge = np.array([
        [0, 0, 1, 1, 1, 0, 0, 0],
        [0, 0, 0, 1, 1, 0, 0, 0],
        [1, 1, 0, 0, 0, 0, 0, 0],
        [0, 0, 0, 0, 0, 0, 0, 0],
    ], dtype=np.uint8)
    flow = np.array([
        [1, 1, 0, 0, 0, 1, 1, 1],
        [1, 0, 0, 0, 0, 0, 1, 1],
        [0, 0, 0, 0, 0, 0, 0, 1],
        [1, 1, 1, 0, 0, 1, 1, 1],
    ], dtype=np.uint8)
    climate["ice"] = {
        "ice_fraction_annual": ice_frac,
        "ice_bridge_mask_annual": bridge,
        "flow_mask_annual": flow,
    }
    state = _build_state(climate)
    init = state["layers"]["initial"]
    sea = init.get("cryosphere.sea_ice_fraction")
    failures += check("ice present: sea_ice field exists", isinstance(sea, dict), type(sea))
    sea_data = np.asarray(sea.get("data"), dtype=np.float32)
    expected = np.clip(ice_frac, 0.0, 1.0).astype(np.float32)
    failures += check("ice present: sea_ice uses ice_fraction_annual (clipped)", np.allclose(sea_data, expected), (sea_data.shape, expected.shape))
    failures += check("ice present: sea_ice proxy False", sea.get("proxy") is False, sea.get("proxy"))
    failures += check("ice present: sea_ice units", sea.get("units") == "1", sea.get("units"))
    failures += check("ice present: sea_ice kind", sea.get("kind") == "scalar", sea.get("kind"))

    bridge_field = init.get("cryosphere.ice_bridge_mask")
    failures += check("ice present: bridge mask exists", isinstance(bridge_field, dict), bridge_field)
    bridge_data = np.asarray(bridge_field.get("data"), dtype=np.uint8)
    failures += check("ice present: bridge mask equals annual mask uint8", np.array_equal(bridge_data, bridge.astype(np.uint8)), bridge_data.dtype)
    failures += check("ice present: bridge mask kind", bridge_field.get("kind") == "mask", bridge_field.get("kind"))
    failures += check("ice present: bridge mask units", bridge_field.get("units") == "1", bridge_field.get("units"))
    failures += check("ice present: bridge mask not proxy", bridge_field.get("proxy") is False, bridge_field.get("proxy"))
    failures += check("ice present: bridge mask grid shape", bridge_data.shape == bridge.shape, bridge_data.shape)

    flow_field = init.get("cryosphere.flow_mask")
    failures += check("ice present: flow mask exists", isinstance(flow_field, dict), flow_field)
    flow_data = np.asarray(flow_field.get("data"), dtype=np.uint8)
    failures += check("ice present: flow mask equals annual mask uint8", np.array_equal(flow_data, flow.astype(np.uint8)), flow_data.dtype)
    failures += check("ice present: flow mask kind mask/scalar", flow_field.get("kind") in ("mask", "scalar"), flow_field.get("kind"))
    failures += check("ice present: flow mask units", flow_field.get("units") == "1", flow_field.get("units"))
    failures += check("ice present: flow mask not proxy", flow_field.get("proxy") is False, flow_field.get("proxy"))
    failures += check("ice present: flow mask grid shape", flow_data.shape == flow.shape, flow_data.shape)

    # meta/grid not broken
    failures += check("meta schema", state.get("schema") == "planet.state/1", state.get("schema"))
    failures += check("meta t=0", state.get("meta", {}).get("t") == 0)
    failures += check("grid preserved", state.get("grid", {}).get("nx") == 8 and state.get("grid", {}).get("ny") == 4, state.get("grid"))

    # 2) ice absent: fallback proxy, no bridge mask key
    climate2 = _base_climate()
    # make cold water so proxy is non-zero
    t = np.full((4, 8), 10.0, dtype=np.float32)
    t[0, 0] = -12.0  # water cell -> proxy = clip((-2 - (-12))/10,0,1)=1.0
    t[0, 3] = -12.0  # land cell -> proxy should be 0
    climate2["t_annual"] = t
    state2 = _build_state(climate2)
    init2 = state2["layers"]["initial"]
    sea2 = init2.get("cryosphere.sea_ice_fraction")
    sea2_data = np.asarray(sea2.get("data"), dtype=np.float32)
    water = np.asarray(climate2["is_water"])
    expected_proxy = np.where(water > 0, np.clip((-2.0 - t) / 10.0, 0.0, 1.0), 0.0).astype(np.float32)
    failures += check("fallback: sea_ice equals previous proxy", np.allclose(sea2_data, expected_proxy), "mismatch")
    failures += check("fallback: proxy True", sea2.get("proxy") is True, sea2.get("proxy"))
    failures += check("fallback: no ice_bridge_mask key", "cryosphere.ice_bridge_mask" not in init2, list(init2.keys()))
    failures += check("fallback: land cell stays 0", float(sea2_data[0, 3]) == 0.0, sea2_data[0, 3])
    failures += check("fallback: cold water cell is 1.0", abs(float(sea2_data[0, 0]) - 1.0) < 1e-6, sea2_data[0, 0])

    # 3) ice present but no bridge mask -> no key added, sea_ice still from ice
    climate3 = _base_climate()
    climate3["ice"] = {"ice_fraction_annual": np.full((4, 8), 0.33, dtype=np.float32)}
    state3 = _build_state(climate3)
    init3 = state3["layers"]["initial"]
    failures += check("ice no-bridge: sea_ice from ice", np.allclose(np.asarray(init3["cryosphere.sea_ice_fraction"]["data"]), 0.33), None)
    failures += check("ice no-bridge: no bridge key", "cryosphere.ice_bridge_mask" not in init3, list(init3.keys()))

    # 4) 1D shape accepted when matches grid
    climate4 = _base_climate()
    n = 4 * 8
    climate4["ice"] = {
        "ice_fraction_annual": np.linspace(0, 1, n, dtype=np.float32),
        "ice_bridge_mask_annual": np.array([1 if i % 3 == 0 else 0 for i in range(n)], dtype=np.uint8),
    }
    state4 = _build_state(climate4)
    sea4 = np.asarray(state4["layers"]["initial"]["cryosphere.sea_ice_fraction"]["data"], dtype=np.float32)
    failures += check("1D ice fraction accepted and reshaped", sea4.shape == (4, 8), sea4.shape)
    bridge4 = np.asarray(state4["layers"]["initial"]["cryosphere.ice_bridge_mask"]["data"], dtype=np.uint8)
    failures += check("1D bridge mask accepted and reshaped", bridge4.shape == (4, 8), bridge4.shape)

    # 5) NaN -> ValueError
    climate5 = _base_climate()
    bad = np.full((4, 8), 0.5, dtype=np.float32)
    bad[1, 1] = np.nan
    climate5["ice"] = {"ice_fraction_annual": bad}
    try:
        _build_state(climate5)
        failures += check("NaN ice fraction raises ValueError", False, "no exception")
    except ValueError as e:
        failures += check("NaN ice fraction raises ValueError", True, str(e))

    # bad shape -> ValueError
    climate6 = _base_climate()
    climate6["ice"] = {"ice_fraction_annual": np.zeros((2, 2), dtype=np.float32)}
    try:
        _build_state(climate6)
        failures += check("bad shape raises ValueError", False, "no exception")
    except ValueError as e:
        failures += check("bad shape raises ValueError", True, str(e))

    # 6) JSON roundtrip still works
    climate7 = _base_climate()
    climate7["ice"] = {"ice_fraction_annual": np.full((4, 8), 0.2, dtype=np.float32),
                       "ice_bridge_mask_annual": np.zeros((4, 8), dtype=np.uint8)}
    state7 = _build_state(climate7)
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "state.t000000.json"
        write_t0_state(p, state7)
        loaded = json.loads(p.read_text(encoding="utf-8"))
        failures += check("json roundtrip with ice", loaded["layers"]["initial"]["cryosphere.ice_bridge_mask"]["kind"] == "mask")

    # 7) meta.orbit reflects camelCase planet.orbit/1 payload
    boundaries = [i * 365.2422 / 12.0 for i in range(13)]
    weights = [1.0 / 12.0] * 12
    orbit_payload = {
        "eccentricity": 0.0167,
        "obliquityDeg": 23.44,
        "perihelionLongitudeDeg": 283,
        "periodDays": 365.2422,
        "solarConstantWm2": 1361.0,
        "months": 12,
        "monthBoundariesDays": np.asarray(boundaries, dtype=np.float64),
        "monthWeights": np.asarray(weights, dtype=np.float64),
        "timeWeighted": True,
    }
    climate_o = _base_climate()
    climate_o["orbit"] = dict(orbit_payload)
    state_o = _build_state(climate_o)
    meta_o = state_o.get("meta", {})
    failures += check("orbit: meta['orbit'] present", "orbit" in meta_o, meta_o.get("orbit"))
    mo = meta_o.get("orbit", {})
    failures += check("orbit: schema", mo.get("schema") == "planet.orbit/1", mo.get("schema"))
    failures += check("orbit: eccentricity", abs(float(mo.get("eccentricity")) - 0.0167) < 1e-12, mo.get("eccentricity"))
    failures += check("orbit: obliquityDeg", abs(float(mo.get("obliquityDeg")) - 23.44) < 1e-12, mo.get("obliquityDeg"))
    failures += check("orbit: perihelionLongitudeDeg", abs(float(mo.get("perihelionLongitudeDeg")) - 283.0) < 1e-12, mo.get("perihelionLongitudeDeg"))
    failures += check("orbit: periodDays", abs(float(mo.get("periodDays")) - 365.2422) < 1e-12, mo.get("periodDays"))
    failures += check("orbit: solarConstantWm2", abs(float(mo.get("solarConstantWm2")) - 1361.0) < 1e-12, mo.get("solarConstantWm2"))
    failures += check("orbit: months is int 12", type(mo.get("months")) is int and mo.get("months") == 12, mo.get("months"))
    mb = mo.get("monthBoundariesDays")
    mw = mo.get("monthWeights")
    failures += check("orbit: monthBoundariesDays list of numbers", isinstance(mb, list) and len(mb) == 13 and all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in mb), type(mb))
    failures += check("orbit: monthWeights list of numbers", isinstance(mw, list) and len(mw) == 12 and all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in mw), type(mw))
    failures += check("orbit: monthBoundariesDays values", all(abs(float(mb[i]) - boundaries[i]) < 1e-9 for i in range(13)), mb)
    failures += check("orbit: monthWeights values", all(abs(float(mw[i]) - weights[i]) < 1e-12 for i in range(12)), mw)
    failures += check("orbit: timeWeighted bool True", mo.get("timeWeighted") is True, mo.get("timeWeighted"))
    # input not mutated
    failures += check("orbit: input payload not mutated", orbit_payload["monthBoundariesDays"] is not mb, None)

    # 8) snake_case fallback works
    orbit_snake = {
        "eccentricity": 0.0167,
        "obliquity_deg": 23.44,
        "perihelion_longitude_deg": 283,
        "period_days": 365.2422,
        "s0_wm2": 1361.0,
    }
    climate_s = _base_climate()
    climate_s["orbit"] = dict(orbit_snake)
    state_s = _build_state(climate_s)
    ms = state_s.get("meta", {}).get("orbit", {})
    failures += check("snake fallback: present", "orbit" in state_s.get("meta", {}), None)
    failures += check("snake fallback: eccentricity", abs(float(ms.get("eccentricity")) - 0.0167) < 1e-12, ms.get("eccentricity"))
    failures += check("snake fallback: obliquityDeg", abs(float(ms.get("obliquityDeg")) - 23.44) < 1e-12, ms.get("obliquityDeg"))
    failures += check("snake fallback: perihelionLongitudeDeg", abs(float(ms.get("perihelionLongitudeDeg")) - 283.0) < 1e-12, ms.get("perihelionLongitudeDeg"))
    failures += check("snake fallback: periodDays", abs(float(ms.get("periodDays")) - 365.2422) < 1e-12, ms.get("periodDays"))
    failures += check("snake fallback: solarConstantWm2", abs(float(ms.get("solarConstantWm2")) - 1361.0) < 1e-12, ms.get("solarConstantWm2"))

    # 9) without orbit -> meta['orbit'] absent
    climate_no = _base_climate()
    state_no = _build_state(climate_no)
    failures += check("no orbit: meta['orbit'] absent", "orbit" not in state_no.get("meta", {}), state_no.get("meta", {}).get("orbit"))

    # 10) JSON roundtrip with orbit
    climate_j = _base_climate()
    climate_j["orbit"] = dict(orbit_payload)
    state_j = _build_state(climate_j)
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "state.t000000.json"
        write_t0_state(p, state_j)
        loaded = json.loads(p.read_text(encoding="utf-8"))
        lo = loaded.get("meta", {}).get("orbit", {})
        failures += check("json roundtrip orbit present", isinstance(lo, dict) and lo.get("schema") == "planet.orbit/1", lo)
        failures += check("json roundtrip orbit eccentricity", abs(float(lo.get("eccentricity")) - 0.0167) < 1e-12, lo.get("eccentricity"))
        failures += check("json roundtrip monthBoundariesDays numbers", isinstance(lo.get("monthBoundariesDays"), list) and all(isinstance(x, (int, float)) for x in lo.get("monthBoundariesDays", [])), lo.get("monthBoundariesDays"))

    print(f"\nИтог: {'все прошло' if failures == 0 else f'провалов {failures}'}")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
