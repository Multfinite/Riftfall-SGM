#!/usr/bin/env python3
"""R3: отчётные блоки orbit/seaIce и проброс льда в state/field export.

Проверки (контракты D1 `docs/contracts/orbit-season.md` и D2
`docs/contracts/sea-ice.md`):
- растровый конвейер: `climate["orbit"]`/`climate["ice"]` присутствуют,
  совпадают с `diagnostics["orbit"]`/`diagnostics["seaIce"]`, формы и поля
  контрактов на месте;
- полигональный (Mesh) конвейер: то же на срезах по ячейкам `(12,N)/(N,)`,
  а скомпилированный `mesh_map_report(...)["report_view"]` несёт
  `orbit`/`ice` в grid-форме `(12,ny,nx)/(ny,nx)`;
- `cli.fill_orbit_ice_report`: `report["orbit"]` = planet.orbit/1,
  `report["seaIce"]` = planet.sea-ice/1 (schema/months/fields/params),
  JSON-roundtrip без numpy-объектов; старый climate без orbit/ice не падает
  (null + причина); уже существующие блоки не затираются;
- state_export/field_export на выходе обоих путей получают `climate["ice"]`
  и экспортируют `cryosphere.*`/`ice.*` (не proxy).

Запуск (cwd tools/planet-gen): python tests/test_orbit_ice_reports.py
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

# D1: поля planet.orbit/1 (docs/contracts/orbit-season.md §3).
ORBIT_FIELDS = {
    "eccentricity", "obliquityDeg", "perihelionLongitudeDeg", "periodDays",
    "months", "monthBoundariesDays", "monthWeights", "solarConstantWm2",
    "timeWeighted",
}
# D2: поля planet.sea-ice/1 (docs/contracts/sea-ice.md, форма данных).
ICE_FIELDS = {
    "ice_fraction", "ice_thickness_m", "fast_ice_mask", "ice_bridge_mask",
    "flow_mask_month", "ice_fraction_annual", "ice_thickness_annual",
    "ice_bridge_mask_annual", "flow_mask_annual",
}
JSON_SCALARS = (str, int, float, bool, type(None))


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле генератора (ny+1)x(nx+1): океан в тропиках, суша у полюсов."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


def is_json_native(value) -> bool:
    """Рекурсивно: только встроенные типы JSON, без numpy-объектов."""
    if isinstance(value, dict):
        return all(isinstance(k, str) and is_json_native(v)
                   for k, v in value.items())
    if isinstance(value, (list, tuple)):
        return all(is_json_native(item) for item in value)
    return type(value) in JSON_SCALARS


def check_orbit_block(name: str, orbit: dict, params: PlanetParams) -> None:
    check(f"{name}: orbit присутствует и поля == planet.orbit/1",
          isinstance(orbit, dict) and set(orbit) == ORBIT_FIELDS,
          f"keys={sorted(orbit) if isinstance(orbit, dict) else orbit!r}")
    if not isinstance(orbit, dict):
        return
    check(f"{name}: months=12, timeWeighted=true",
          orbit.get("months") == 12 and orbit.get("timeWeighted") is True,
          f"months={orbit.get('months')!r} timeWeighted={orbit.get('timeWeighted')!r}")
    bounds = np.asarray(orbit.get("monthBoundariesDays", []), dtype=float)
    weights = np.asarray(orbit.get("monthWeights", []), dtype=float)
    check(f"{name}: 13 границ [0..P] и 12 весов с суммой 1",
          bounds.shape == (13,) and abs(bounds[0]) < 1e-12
          and abs(bounds[-1] - params.orbit_period_days) < 1e-9
          and weights.shape == (12,) and abs(float(weights.sum()) - 1.0) < 1e-12,
          f"bounds={bounds.shape} sum={weights.sum() if weights.size else 'n/a'}")
    check(f"{name}: e/ε/ϖ/P/S0 из параметров",
          orbit.get("eccentricity") == float(params.orbit_eccentricity)
          and orbit.get("obliquityDeg") == float(params.rotation_axis_tilt_deg)
          and orbit.get("perihelionLongitudeDeg")
          == float(params.orbit_perihelion_longitude_deg)
          and orbit.get("periodDays") == float(params.orbit_period_days)
          and float(orbit.get("solarConstantWm2", 0.0)) > 0.0,
          f"orbit={orbit}")


def check_ice_fields(name: str, ice: dict, spatial: tuple[int, ...]) -> None:
    check(f"{name}: ice присутствует и поля ⊇ planet.sea-ice/1",
          isinstance(ice, dict) and ICE_FIELDS <= set(ice),
          f"missing={sorted(ICE_FIELDS - set(ice or {}))}")
    if not isinstance(ice, dict):
        return
    shapes_ok = (
        np.asarray(ice["ice_fraction"]).shape == (12,) + spatial
        and np.asarray(ice["ice_thickness_m"]).shape == (12,) + spatial
        and np.asarray(ice["ice_bridge_mask"]).shape == (12,) + spatial
        and np.asarray(ice["flow_mask_month"]).shape == (12,) + spatial
        and np.asarray(ice["ice_fraction_annual"]).shape == spatial
        and np.asarray(ice["ice_thickness_annual"]).shape == spatial
        and np.asarray(ice["ice_bridge_mask_annual"]).shape == spatial
        and np.asarray(ice["flow_mask_annual"]).shape == spatial
    )
    check(f"{name}: формы (12,*spatial)/(*spatial)", shapes_ok,
          f"spatial={spatial}")
    frac = np.asarray(ice["ice_fraction"], dtype=float)
    frac_annual = np.asarray(ice["ice_fraction_annual"], dtype=float)
    check(f"{name}: ice_fraction конечна и в [0,1]",
          bool(np.all(np.isfinite(frac)) and np.all(np.isfinite(frac_annual))
               and frac.min() >= -1e-9 and frac.max() <= 1.0 + 1e-9
               and frac_annual.min() >= -1e-9
               and frac_annual.max() <= 1.0 + 1e-9),
          f"min/max={frac.min():.4f}/{frac.max():.4f}")
    flow = np.asarray(ice["flow_mask_annual"])
    check(f"{name}: flow_mask_annual uint8 0/1",
          flow.dtype == np.uint8 and set(np.unique(flow)) <= {0, 1},
          f"dtype={flow.dtype}")


def main() -> int:
    t_start = time.time()
    params = PlanetParams(grid=(NX, NY), rotation_axis_tilt_deg=23.44,
                          orbit_eccentricity=0.0167,
                          orbit_perihelion_longitude_deg=283.0)
    field = synthetic_field(NX, NY)

    # --- 1. Растровый путь -------------------------------------------------
    out = pipeline.run_pipeline(params, field, SEED, rng_algorithm="pcg32")
    climate = out["climate"]
    check("grid: climate['orbit'] есть", isinstance(climate.get("orbit"), dict))
    check("grid: climate['ice'] есть", isinstance(climate.get("ice"), dict))
    check("grid: climate['orbit'] == out['orbit'] == diagnostics['orbit']",
          climate.get("orbit") == out.get("orbit")
          == out.get("diagnostics", {}).get("orbit"))
    check("grid: climate['ice'] == out['ice']",
          climate.get("ice") is out.get("ice"))
    check_orbit_block("grid", climate.get("orbit") or {}, params)
    check_ice_fields("grid", climate.get("ice") or {}, (NY, NX))
    check("grid: diagnostics['seaIce'] содержит счётчики",
          isinstance(out["diagnostics"].get("seaIce"), dict)
          and "iceFractionAnnualMax" in out["diagnostics"]["seaIce"]
          and "flowMaskAnnualCount" in out["diagnostics"]["seaIce"])

    # --- 2. Полигональный (Mesh) путь --------------------------------------
    mesh = _mesh.build_mesh(radius_km=float(params.planet_radius_km),
                            freq=FREQ, refine_levels=0)
    mesh_out = pipeline.run_pipeline(params, field, SEED, rng_algorithm="pcg32",
                                     mesh_mode="polygon", mesh=mesh, **STEP_KW)
    n = int(mesh_out["n_cells"])
    mesh_climate = mesh_out["climate"]
    check("mesh: climate['orbit']/['ice'] есть",
          isinstance(mesh_climate.get("orbit"), dict)
          and isinstance(mesh_climate.get("ice"), dict))
    check("mesh: diagnostics['orbit'] == climate['orbit']",
          mesh_out["diagnostics"].get("orbit") == mesh_climate.get("orbit"))
    check("mesh: diagnostics['seaIce'] содержит счётчики",
          isinstance(mesh_out["diagnostics"].get("seaIce"), dict)
          and "iceFractionAnnualMax" in mesh_out["diagnostics"]["seaIce"])
    check_orbit_block("mesh", mesh_climate.get("orbit") or {}, params)
    check_ice_fields("mesh", mesh_climate.get("ice") or {}, (n,))

    report_view = mesh_pipeline.mesh_map_report(mesh_out, params)["report_view"]
    check("mesh report_view: orbit/ice проброшены",
          isinstance(report_view.get("orbit"), dict)
          and isinstance(report_view.get("ice"), dict))
    check_orbit_block("mesh report_view", report_view.get("orbit") or {}, params)
    check_ice_fields("mesh report_view", report_view.get("ice") or {}, (NY, NX))

    # --- 3. report.orbit/report.seaIce (cli) --------------------------------
    for name, source in (("grid", out), ("mesh report_view", report_view)):
        report: dict = {}
        cli.fill_orbit_ice_report(report, source, params)
        orbit = report.get("orbit")
        sea_ice = report.get("seaIce")
        check_orbit_block(f"report[{name}]", orbit or {}, params)
        check(f"report[{name}]: seaIce schema/months",
              isinstance(sea_ice, dict)
              and sea_ice.get("schema") == "planet.sea-ice/1"
              and sea_ice.get("months") == 12,
              repr(sea_ice)[:160])
        fields = (sea_ice or {}).get("fields") or {}
        ice = source["ice"]
        check(f"report[{name}]: fields содержат все ice-поля",
              set(fields) == set(ice),
              f"missing={sorted(set(ice) - set(fields))}")
        shapes_ok = all(
            fields[k].get("shape") == list(np.asarray(v).shape)
            and fields[k].get("dtype") == str(np.asarray(v).dtype)
            for k, v in ice.items() if k in fields)
        check(f"report[{name}]: fields.shape/dtype совпадают с полями",
              shapes_ok)
        params_block = (sea_ice or {}).get("params") or {}
        check(f"report[{name}]: params из PlanetParams",
              params_block.get("sea_ice_enabled") == params.sea_ice_enabled
              and params_block.get("ice_albedo_passes")
              == params.ice_albedo_passes
              and params_block.get("ice_ocean_passes")
              == params.ice_ocean_passes,
              repr(params_block)[:160])
        check(f"report[{name}]: JSON-native (нет numpy-объектов)",
              is_json_native(report))
        try:
            text = json.dumps(report, ensure_ascii=False)
            loaded = json.loads(text)
            roundtrip = loaded == report
        except (TypeError, ValueError) as err:  # noqa: BLE001
            text, roundtrip = "", False
            print(f"      json error: {err!r}")
        check(f"report[{name}]: JSON roundtrip", roundtrip)

    # --- 4. Старый climate без orbit/ice: null+причина, без падения ---------
    old_report: dict = {}
    cli.fill_orbit_ice_report(old_report, {"version": 1, "grid": [NX, NY]},
                              params)
    check("old climate: orbit=None + причина",
          old_report.get("orbit") is None
          and bool(old_report.get("orbitUnavailableReason")))
    check("old climate: seaIce=None + причина",
          old_report.get("seaIce") is None
          and bool(old_report.get("seaIceUnavailableReason")))
    check("old climate: report JSON-совместим",
          is_json_native(old_report)
          and isinstance(json.dumps(old_report, ensure_ascii=False), str))
    none_report: dict = {}
    try:
        cli.fill_orbit_ice_report(none_report, None, params)
        check("climate=None: не падает", none_report.get("orbit") is None)
    except Exception as err:  # noqa: BLE001
        check("climate=None: не падает", False, repr(err))
    kept = {"orbit": {"keep": 1}, "seaIce": {"keep": 2}}
    cli.fill_orbit_ice_report(kept, {}, params)
    check("существующие блоки report не затираются пустотой",
          kept.get("orbit") == {"keep": 1}
          and kept.get("seaIce") == {"keep": 2})

    # --- 5. state/field ice integration smoke -------------------------------
    for name, source in (("grid", out), ("mesh report_view", report_view)):
        state = state_export.build_t0_state(
            seed=SEED, epoch=f"{SEED:#x}@c1", params=params, field=field,
            climate=source, report={})
        initial = state["layers"]["initial"]
        sea = initial.get("cryosphere.sea_ice_fraction") or {}
        check(f"state[{name}]: cryosphere.sea_ice_fraction из модели (не proxy)",
              sea.get("proxy") is False,
              f"proxy={sea.get('proxy')!r}")
        bridge = initial.get("cryosphere.ice_bridge_mask") or {}
        check(f"state[{name}]: cryosphere.ice_bridge_mask есть",
              bridge.get("kind") == "mask" and bridge.get("proxy") is False,
              repr(bridge)[:120])
        ctx = field_export.FieldContext(source, params, field, SEED,
                                        rng_algorithm="pcg32", state=state)
        for field_id in ("ice.sea_ice_fraction", "ice.thickness_m",
                         "ice.bridge_mask", "ice.sea_ice_fraction.month.1"):
            doc = field_export.build_field_document(ctx, field_id)
            values = np.asarray(doc.get("data", {}).get("v"))
            check(f"field[{name}]: {field_id} → planet.field/1 (ny,nx)",
                  doc.get("schema") == "planet.field/1"
                  and values.shape == (NY, NX),
                  f"schema={doc.get('schema')!r} shape={values.shape}")

    # --- 6. Схемы не противоречат D1/D2 ------------------------------------
    check("D1: набор полей orbit ровно контрактный",
          set(climate["orbit"]) == ORBIT_FIELDS)
    check("D2: набор полей ice ровно контрактный",
          set(climate["ice"]) == ICE_FIELDS)

    elapsed = time.time() - t_start
    check("runtime < 60 s", elapsed < 60.0, f"{elapsed:.2f} s")
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
