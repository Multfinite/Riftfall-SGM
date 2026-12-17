#!/usr/bin/env python3
"""E2E: orbit/season/sea-ice on grid and polygon (R1a/R1b/R2a/R2b/R3).

Checks (standalone, cwd tools/planet-gen):
- grid 16x8 and polygon mesh (freq=8) full run with tilt=23.44, e=0.0167,
  sea_ice_enabled=True on a cold synthetic field: climate["orbit"] (planet.orbit/1),
  climate["ice"] (shapes/ranges/flow_mask), diagnostics, determinism.
- report.orbit/report.seaIce via cli.fill_orbit_ice_report (JSON-native).
- field_export/state_export smoke for ice.* fields.
- sea_ice_enabled=False gives zero ice / flow==water (R1a compat).
- different orbits change seasonal cycle (t_month amplitude).
- D1/D2 contract fields present.

Run: python tests/test_orbit_ice_e2e.py
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen import cli, field_export, state_export  # noqa: E402
from planetgen.climate import mesh as _mesh  # noqa: E402
from planetgen.climate import mesh_pipeline  # noqa: E402
from planetgen.climate import pipeline  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
NX, NY = 16, 8
SEED = 0x5EED
FREQ = 8
STEP_KW = dict(steps_moisture=5, steps_energy_balance=5, steps_ocean=2)

# D1 planet.orbit/1 required fields (docs/contracts/orbit-season.md)
ORBIT_FIELDS = {
    "eccentricity", "obliquityDeg", "perihelionLongitudeDeg", "periodDays",
    "months", "monthBoundariesDays", "monthWeights", "solarConstantWm2",
    "timeWeighted",
}
# D2 planet.sea-ice/1 data fields
ICE_FIELDS = {
    "ice_fraction", "ice_thickness_m", "fast_ice_mask", "ice_bridge_mask",
    "flow_mask_month", "ice_fraction_annual", "ice_thickness_annual",
    "ice_bridge_mask_annual", "flow_mask_annual",
}
JSON_SCALARS = (str, int, float, bool, type(None))


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    status = "ok  " if ok else "FAIL"
    msg = f"[{status}] {name}"
    if not ok and detail:
        msg += f" - {detail}"
    print(msg)
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int, cold: bool = True) -> list[list[float]]:
    """Cold field (ny+1)x(nx+1): deep ocean at low lats, land at high lats.
    cold=True biases to colder (more ice) by raising high-lat land and keeping ocean.
    """
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    # ocean equator/mid, land caps/polar for ice formation on water near cold zones
    nodes = np.where(np.abs(lats)[:, None] < 35.0, -3500.0, 300.0)
    ridge = 1200.0 * np.exp(-((lons - 30.0) ** 2) / 500.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 35.0)
    if cold:
        # make a cold polar ocean ring to allow sea ice
        polar_ocean = (np.abs(lats)[:, None] >= 55.0) & (np.abs(lats)[:, None] <= 75.0)
        nodes = np.where(polar_ocean, -2000.0, nodes)
    return nodes.tolist()


def is_json_native(value) -> bool:
    if isinstance(value, dict):
        return all(isinstance(k, str) and is_json_native(v) for k, v in value.items())
    if isinstance(value, (list, tuple)):
        return all(is_json_native(item) for item in value)
    return type(value) in JSON_SCALARS


def seasonal_amp(t_month: np.ndarray) -> np.ndarray:
    arr = np.asarray(t_month, dtype=float)
    return arr.max(axis=0) - arr.min(axis=0)


def run_grid(params: PlanetParams, field):
    return pipeline.run_pipeline(params, field, SEED, rng_algorithm="pcg32")


def run_mesh(params: PlanetParams, field):
    mesh = _mesh.build_mesh(radius_km=float(params.planet_radius_km), freq=FREQ, refine_levels=0)
    out = pipeline.run_pipeline(params, field, SEED, rng_algorithm="pcg32",
                                mesh_mode="polygon", mesh=mesh, **STEP_KW)
    return out, mesh


def check_orbit(name: str, orbit: dict, params: PlanetParams) -> None:
    check(f"{name}: orbit has planet.orbit/1 keys",
          isinstance(orbit, dict) and ORBIT_FIELDS <= set(orbit),
          f"missing={sorted(ORBIT_FIELDS - set(orbit or {}))}")
    if not isinstance(orbit, dict):
        return
    check(f"{name}: orbit months=12 timeWeighted=true",
          orbit.get("months") == 12 and orbit.get("timeWeighted") is True,
          f"months={orbit.get('months')!r} timeWeighted={orbit.get('timeWeighted')!r}")
    bounds = np.asarray(orbit.get("monthBoundariesDays", []), dtype=float)
    weights = np.asarray(orbit.get("monthWeights", []), dtype=float)
    check(f"{name}: 13 boundaries [0..P] and 12 weights sum=1",
          bounds.shape == (13,) and abs(float(bounds[0])) < 1e-9
          and abs(float(bounds[-1]) - float(params.orbit_period_days)) < 1e-6
          and weights.shape == (12,) and abs(float(weights.sum()) - 1.0) < 1e-12,
          f"bounds={bounds.shape} last={bounds[-1] if bounds.size else None} wsum={float(weights.sum()) if weights.size else None}")
    check(f"{name}: orbit e/obliquity/varpi/period match params",
          abs(float(orbit.get("eccentricity", -1)) - float(params.orbit_eccentricity)) < 1e-12
          and abs(float(orbit.get("obliquityDeg", -1)) - float(params.rotation_axis_tilt_deg)) < 1e-12
          and abs(float(orbit.get("perihelionLongitudeDeg", -1)) - float(params.orbit_perihelion_longitude_deg)) < 1e-12
          and abs(float(orbit.get("periodDays", -1)) - float(params.orbit_period_days)) < 1e-12,
          f"orbit={ {k: orbit.get(k) for k in ('eccentricity','obliquityDeg','perihelionLongitudeDeg','periodDays')} }")
    check(f"{name}: solarConstantWm2 > 0 finite",
          isinstance(orbit.get("solarConstantWm2"), (int, float))
          and np.isfinite(float(orbit.get("solarConstantWm2", 0)))
          and float(orbit.get("solarConstantWm2", 0)) > 0.0,
          f"S0={orbit.get('solarConstantWm2')!r}")


def check_ice(name: str, ice: dict, spatial: tuple[int, ...], *, expect_nonzero: bool) -> None:
    check(f"{name}: ice has D2 fields",
          isinstance(ice, dict) and ICE_FIELDS <= set(ice),
          f"missing={sorted(ICE_FIELDS - set(ice or {}))}")
    if not isinstance(ice, dict):
        return
    shapes_ok = (
        np.asarray(ice["ice_fraction"]).shape == (12,) + spatial
        and np.asarray(ice["ice_thickness_m"]).shape == (12,) + spatial
        and np.asarray(ice["fast_ice_mask"]).shape == (12,) + spatial
        and np.asarray(ice["ice_bridge_mask"]).shape == (12,) + spatial
        and np.asarray(ice["flow_mask_month"]).shape == (12,) + spatial
        and np.asarray(ice["ice_fraction_annual"]).shape == spatial
        and np.asarray(ice["ice_thickness_annual"]).shape == spatial
        and np.asarray(ice["ice_bridge_mask_annual"]).shape == spatial
        and np.asarray(ice["flow_mask_annual"]).shape == spatial
    )
    check(f"{name}: ice shapes (12,*spatial)/(*spatial)", shapes_ok, f"spatial={spatial}")
    frac = np.asarray(ice["ice_fraction"], dtype=float)
    thick = np.asarray(ice["ice_thickness_m"], dtype=float)
    flow = np.asarray(ice["flow_mask_month"])
    flow_a = np.asarray(ice["flow_mask_annual"])
    frac_a = np.asarray(ice["ice_fraction_annual"], dtype=float)
    check(f"{name}: ice ranges finite [0,1]/[0,max] and masks 0/1",
          bool(np.all(np.isfinite(frac)) and np.all(np.isfinite(thick))
               and frac.min() >= -1e-9 and frac.max() <= 1.0 + 1e-9
               and thick.min() >= -1e-9
               and frac_a.min() >= -1e-9 and frac_a.max() <= 1.0 + 1e-9
               and set(np.unique(flow)).issubset({0, 1})
               and set(np.unique(flow_a)).issubset({0, 1})),
          f"frac[{frac.min():.3f},{frac.max():.3f}] thick[{thick.min():.3f},{thick.max():.3f}]")
    if expect_nonzero:
        check(f"{name}: some ice present on cold field",
              float(frac.max()) > 0.0 and float(thick.max()) > 0.0,
              f"max frac={float(frac.max()):.4f} max thick={float(thick.max()):.4f}")
    else:
        check(f"{name}: ice is zero when disabled",
              float(np.abs(frac).max()) < 1e-12 and float(np.abs(thick).max()) < 1e-12,
              f"max frac={float(frac.max()):.6g} max thick={float(thick.max()):.6g}")


def check_report(name: str, source: dict, params: PlanetParams) -> None:
    report: dict = {}
    cli.fill_orbit_ice_report(report, source, params)
    orbit = report.get("orbit")
    sea_ice = report.get("seaIce")
    check(f"{name}: report.orbit present", isinstance(orbit, dict), repr(type(orbit)))
    check(f"{name}: report.seaIce schema planet.sea-ice/1",
          isinstance(sea_ice, dict) and sea_ice.get("schema") == "planet.sea-ice/1"
          and sea_ice.get("months") == 12,
          repr(sea_ice)[:200] if isinstance(sea_ice, dict) else repr(sea_ice))
    if isinstance(orbit, dict):
        check(f"{name}: report.orbit has D1 fields", ORBIT_FIELDS <= set(orbit),
              f"missing={sorted(ORBIT_FIELDS - set(orbit))}")
    if isinstance(sea_ice, dict):
        fields = sea_ice.get("fields") or {}
        ice = source.get("ice") or {}
        check(f"{name}: report.seaIce.fields cover ice keys", set(fields) == set(ice),
              f"missing={sorted(set(ice)-set(fields))} extra={sorted(set(fields)-set(ice))}")
        params_block = sea_ice.get("params") or {}
        check(f"{name}: report.seaIce.params has key params",
              "sea_ice_enabled" in params_block and "ice_albedo_passes" in params_block,
              f"keys={sorted(params_block.keys())[:8]}")
    check(f"{name}: report JSON-native", is_json_native(report))
    try:
        payload = json.dumps(report, ensure_ascii=False)
        roundtrip = json.loads(payload) == report
    except Exception as err:  # noqa: BLE001
        roundtrip = False
        print(f"  json error: {err!r}")
    check(f"{name}: report JSON roundtrip", roundtrip)


def _climate_for_ctx(out: dict) -> dict:
    climate = out.get("climate") or {}
    cl = dict(climate)
    # grid pipeline keeps nx/ny/height_m/is_water/lat at top level
    for k, v in out.items():
        if k != "climate" and k not in cl:
            cl[k] = v
    # also ensure grid key exists for state_export
    if "grid" not in cl and "nx" in cl and "ny" in cl:
        cl["grid"] = [cl["nx"], cl["ny"]]
    return cl


def check_field_export_smoke(name: str, out: dict, params: PlanetParams, field) -> None:
    climate = out["climate"]
    cl = _climate_for_ctx(out)
    ctx = field_export.FieldContext(cl, params, field, SEED, rng_algorithm="pcg32",
                                    state=None)
    ice = climate.get("ice") or {}
    for fid, key in (("ice.sea_ice_fraction", "ice_fraction_annual"),
                     ("ice.thickness_m", "ice_thickness_annual"),
                     ("ice.bridge_mask", "ice_bridge_mask_annual")):
        try:
            doc = field_export.build_field_document(ctx, fid)
            ok = True
        except Exception as err:  # noqa: BLE001
            doc = None
            ok = False
            print(f"  field_export {fid} error: {err!r}")
        check(f"{name}: field_export builds {fid}", ok)
        if not ok or doc is None:
            continue
        data = doc.get("data") or {}
        # payload key may be 'values' or 'v' depending on format
        raw = data.get("values") if "values" in data else data.get("v")
        ref = np.asarray(ice.get(key), dtype=float)
        if raw is None:
            # at least schema/fieldId present
            check(f"{name}: field_export {fid} has data payload", False, f"keys={list(data.keys())[:5]}")
        else:
            vals = np.asarray(raw, dtype=float)
            check(f"{name}: field_export {fid} matches ice.{key}",
                  vals.shape == ref.shape and np.allclose(vals, ref, atol=1e-6, rtol=0),
                  f"shape {vals.shape} vs {ref.shape}")


def check_state_export_smoke(name: str, out: dict, params: PlanetParams, field) -> None:
    climate = out["climate"]
    cl = _climate_for_ctx(out)
    report: dict = {}
    cli.fill_orbit_ice_report(report, climate, params)
    state = state_export.build_t0_state(
        seed=SEED, epoch=f"{SEED:#x}@e2e", params=params, field=field,
        climate=cl, report=report,
    )
    layers = state.get("layers") or {}
    initial = layers.get("initial") or {}
    diag = layers.get("diagnostic") or {}
    # sea_ice_fraction may be in initial or diagnostic depending on export
    def _find_layer(key):
        for container in (initial, diag, layers, state):
            if isinstance(container, dict) and key in container:
                return container[key]
        # nested dicts
        for container in (initial, diag):
            if isinstance(container, dict):
                for v in container.values():
                    if isinstance(v, dict) and key in v:
                        return v[key]
        return None
    frac_obj = _find_layer("cryosphere.sea_ice_fraction")
    if frac_obj is None:
        # sometimes stored as plain key
        frac_obj = _find_layer("sea_ice_fraction")
    has_frac = frac_obj is not None
    check(f"{name}: state has cryosphere.sea_ice_fraction", has_frac,
          f"initial keys={list(initial.keys())[:8]}")
    if has_frac:
        # object may be {"kind":..., "data": ...} or raw
        raw = frac_obj.get("data") if isinstance(frac_obj, dict) and "data" in frac_obj else frac_obj
        frac = np.asarray(raw, dtype=float)
        check(f"{name}: state sea_ice_fraction shape (ny,nx) finite [0,1]",
              frac.shape == (NY, NX) and np.all(np.isfinite(frac))
              and frac.min() >= -1e-6 and frac.max() <= 1.0 + 1e-6,
              f"shape={frac.shape} min={float(frac.min()):.3f} max={float(frac.max()):.3f}")
    bridge_obj = _find_layer("cryosphere.ice_bridge_mask")
    has_bridge = bridge_obj is not None
    check(f"{name}: state has cryosphere.ice_bridge_mask", has_bridge,
          f"initial keys={list(initial.keys())[:8]}")


def main() -> int:
    t_start = time.time()
    field = synthetic_field(NX, NY, cold=True)
    params = PlanetParams(
        grid=(NX, NY),
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=283.0,
        sea_ice_enabled=True,
        s0_scale=0.5,  # cold enough for sea ice; default S0~8710 gives no ice
    )

    # --- grid full run ---
    grid = run_grid(params, field)
    g_climate = grid["climate"]
    check("grid: orbit present", isinstance(g_climate.get("orbit"), dict))
    check("grid: ice present", isinstance(g_climate.get("ice"), dict))
    check("grid: diagnostics orbit/seaIce present",
          isinstance(grid.get("diagnostics", {}).get("orbit"), dict)
          and isinstance(grid.get("diagnostics", {}).get("seaIce"), dict))
    check("grid: climate orbit == diagnostics orbit",
          g_climate.get("orbit") == grid.get("diagnostics", {}).get("orbit"))
    check_orbit("grid", g_climate.get("orbit") or {}, params)
    check_ice("grid", g_climate.get("ice") or {}, (NY, NX), expect_nonzero=True)

    # seasonal amplitude > 0 when tilt!=0
    tm = np.asarray(grid["surface"]["t_month"], dtype=float)
    amp = seasonal_amp(tm)
    check("grid: t_month shape (12,ny,nx)", tm.shape == (12, NY, NX), str(tm.shape))
    check("grid: seasonal amplitude > 0 for tilted orbit",
          float(amp.max()) > 0.01, f"max amp={float(amp.max()):.4g}")

    # determinism grid
    grid2 = run_grid(params, field)
    check("grid: determinism (orbit/ice/t_month)",
          g_climate.get("orbit") == grid2["climate"].get("orbit")
          and np.array_equal(np.asarray(g_climate["ice"]["ice_fraction"]),
                             np.asarray(grid2["climate"]["ice"]["ice_fraction"]))
          and np.array_equal(np.asarray(grid["surface"]["t_month"]),
                             np.asarray(grid2["surface"]["t_month"])))

    # report/exports for grid
    check_report("grid report", g_climate, params)
    check_field_export_smoke("grid", grid, params, field)
    check_state_export_smoke("grid", grid, params, field)

    # --- polygon/mesh full run ---
    poly, _mesh_obj = run_mesh(params, field)
    p_climate = poly["climate"]
    n = int(poly["n_cells"])
    check("mesh: orbit present", isinstance(p_climate.get("orbit"), dict))
    check("mesh: ice present", isinstance(p_climate.get("ice"), dict))
    check("mesh: diagnostics orbit/seaIce present",
          isinstance(poly.get("diagnostics", {}).get("orbit"), dict)
          and isinstance(poly.get("diagnostics", {}).get("seaIce"), dict))
    check("mesh: climate orbit == diagnostics orbit",
          p_climate.get("orbit") == poly.get("diagnostics", {}).get("orbit"))
    check_orbit("mesh", p_climate.get("orbit") or {}, params)
    check_ice("mesh", p_climate.get("ice") or {}, (n,), expect_nonzero=True)

    tm_m = np.asarray(poly["surface"]["t_month"], dtype=float)
    amp_m = seasonal_amp(tm_m)
    check("mesh: t_month shape (12,N)", tm_m.shape == (12, n), str(tm_m.shape))
    check("mesh: seasonal amplitude > 0 for tilted orbit",
          float(amp_m.max()) > 0.01, f"max amp={float(amp_m.max()):.4g}")

    # determinism mesh
    poly2, _ = run_mesh(params, field)
    check("mesh: determinism (orbit/ice/t_month)",
          p_climate.get("orbit") == poly2["climate"].get("orbit")
          and np.array_equal(np.asarray(p_climate["ice"]["ice_fraction"]),
                             np.asarray(poly2["climate"]["ice"]["ice_fraction"]))
          and np.array_equal(np.asarray(poly["surface"]["t_month"]),
                             np.asarray(poly2["surface"]["t_month"])))

    # report_view (mesh_map_report) has grid-shaped orbit/ice
    report_view = mesh_pipeline.mesh_map_report(poly, params)["report_view"]
    check("mesh report_view: orbit/ice present",
          isinstance(report_view.get("orbit"), dict) and isinstance(report_view.get("ice"), dict))
    check_orbit("mesh report_view", report_view.get("orbit") or {}, params)
    check_ice("mesh report_view", report_view.get("ice") or {}, (NY, NX), expect_nonzero=True)
    check_report("mesh report_view report", report_view, params)

    # --- sea_ice_enabled=False => zeros/flow==water (R1a compat style) ---
    params_noice = PlanetParams(
        grid=(NX, NY),
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=283.0,
        sea_ice_enabled=False,
        s0_scale=0.5,
    )
    grid_noice = run_grid(params_noice, field)
    ice0 = grid_noice["climate"]["ice"]
    check_ice("grid sea_ice_enabled=False", ice0, (NY, NX), expect_nonzero=False)
    # flow mask should be water mask when disabled
    water = np.asarray(grid_noice.get('is_water') if 'is_water' in grid_noice else grid_noice['climate']['is_water'])
    flow_a = np.asarray(ice0["flow_mask_annual"])
    check("grid sea_ice_enabled=False: flow_mask_annual == is_water",
          flow_a.shape == water.shape and np.array_equal(flow_a.astype(bool), water.astype(bool)),
          f"flow_sum={int(flow_a.sum())} water_sum={int(water.sum())}")

    # --- different orbits change seasonal cycle ---
    params_b = PlanetParams(
        grid=(NX, NY),
        rotation_axis_tilt_deg=23.44,
        orbit_eccentricity=0.0167,
        orbit_perihelion_longitude_deg=100.0,  # different perihelion
        sea_ice_enabled=True,
        s0_scale=0.5,
    )
    grid_b = run_grid(params_b, field)
    tm_b = np.asarray(grid_b["surface"]["t_month"], dtype=float)
    # same amplitude magnitude roughly, but phase/values differ
    diff = float(np.max(np.abs(tm - tm_b)))
    check("different orbit (varpi) changes seasonal t_month",
          diff > 0.01, f"max abs diff={diff:.4g}")
    check("different orbit keeps amplitude > 0",
          float(seasonal_amp(tm_b).max()) > 0.01)

    dt = time.time() - t_start
    print(f"Summary: failures={FAILURES}, time={dt:.2f}s")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    raise SystemExit(main())
