#!/usr/bin/env python3
"""VEC-V4b-3b: CLI ownership switch tests (script-style, no pytest required).

Checks:
- --climate-engine choices exist and default is vector (when no engine/mesh flag given)
- --climate-mesh is deprecated reference subset
- help contains modes
- vector branch calls run_pipeline_vector_cli
- explicit mesh/grid reference branches call run_pipeline (not vector)
- existing --dump-params/--set still works (smoke)
- V4b-3b-F2: real vector adapter calls build_weather_model (no mock), digest includes engine,
  legacy warning text, report fields for mesh/grid, vector kwargs.
"""
from __future__ import annotations

import io
import subprocess
import sys
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def run_cli(args: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, "-X", "utf8", "-m", "planetgen.cli", *args],
        cwd=ROOT, capture_output=True, encoding="utf-8", errors="replace",
    )


def _minimal_vector_climate(params):
    import numpy as np
    nx, ny = params.grid
    lat = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    shape = (ny, nx)
    zeros = np.zeros(shape)
    t_month = np.zeros((12, ny, nx))
    model = {"dummy": True}
    return {
        "version": 1, "mesh_mode": "vector", "climate_engine": "vector",
        "nx": nx, "ny": ny, "lat": lat, "lon": lon,
        "height_m": zeros, "is_water": np.zeros(shape, dtype=bool),
        "insolation": {"annual": zeros, "monthly": t_month},
        "temperature_c": zeros, "orbit": {},
        "surface": {"t_sfc": zeros, "t_month": t_month, "a_season": zeros, "f_c": zeros},
        "wind": {"u": zeros, "v": zeros, "u_month": t_month, "v_month": t_month},
        "wind_month": (t_month, t_month),
        "moisture": {"precip_mm_year": zeros, "evap_mm_year": zeros, "cloudiness": zeros, "w": zeros},
        "ocean": {"u": zeros, "v": zeros, "t_ocean": zeros, "t_anomaly": zeros, "salinity_ppt": np.full(shape, 35.0), "current_kind": np.zeros(shape, dtype=np.uint8)},
        "classify": {"koppen": np.zeros(shape, dtype=np.int32), "biome_id": np.zeros(shape, dtype=np.int32), "aridity": np.zeros(shape, dtype=np.uint8), "p_th": zeros, "mat": zeros, "t_max": zeros, "t_min": zeros, "p_ann": zeros},
        "precip_month": t_month, "weather_model": model,
        "diagnostics": {"engine": "vector"}, "config": {"s0Wm2":1361.0,"s0Scale":1.0,"s0Source":"t","starLuminosityLSun":1.0,"starDistanceAU":1.0,"tiltDeg":23.5,"periodSeconds":86400.0,"eccentricity":0.0,"greenhouseForcingWm2":0.0,"pressurePa":101325.0,"gravityMs2":9.81,"salinityPpt":35.0,"landAlbedo":0.2,"oceanAlbedo":0.06,"iceAlbedo":0.6,"cloudinessDefault":0.5,"moisturePrepassMode":"t","computeBackend":"cpu","transportDWm2K":0.0,"transportBWm2K":4.0,"radiusKm":9556.5,"tidalLock":False,"retrograde":False},
        "climate": {"orbit": {}, "ice": None},
        "vector": {"meta": {"pipeline":"vector-climate-pipeline","version":"v4b-3a","n_domains":1,"n_edges":0}, "provenance":{}, "config":{}},
    }


def _minimal_mesh_climate(params, mesh_mode="grid"):
    import numpy as np
    nx, ny = params.grid
    lat = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    shape = (ny, nx)
    zeros = np.zeros(shape)
    t_month = np.zeros((12, ny, nx))
    model = {"dummy": True}
    return {
        "version": 1, "mesh_mode": mesh_mode, "climate_engine": mesh_mode,
        "nx": nx, "ny": ny, "lat": lat, "lon": lon,
        "height_m": zeros, "is_water": np.zeros(shape, dtype=bool),
        "insolation": {"annual": zeros, "monthly": t_month},
        "temperature_c": zeros, "orbit": {},
        "surface": {"t_sfc": zeros, "t_month": t_month, "a_season": zeros, "f_c": zeros},
        "wind": {"u": zeros, "v": zeros, "u_month": t_month, "v_month": t_month},
        "wind_month": (t_month, t_month),
        "moisture": {"precip_mm_year": zeros, "evap_mm_year": zeros, "cloudiness": zeros, "w": zeros},
        "ocean": {"u": zeros, "v": zeros, "t_ocean": zeros, "t_anomaly": zeros, "salinity_ppt": np.full(shape, 35.0), "current_kind": np.zeros(shape, dtype=np.uint8)},
        "classify": {"koppen": np.zeros(shape, dtype=np.int32), "biome_id": np.zeros(shape, dtype=np.int32), "aridity": np.zeros(shape, dtype=np.uint8), "p_th": zeros, "mat": zeros, "t_max": zeros, "t_min": zeros, "p_ann": zeros},
        "precip_month": t_month, "weather_model": model,
        "diagnostics": {"engine": mesh_mode, "mesh": {"schema":"x","nCells":1,"nEdges":0,"freq":1,"refineLevels":0}},
        "config": {"s0Wm2":1361.0,"s0Scale":1.0,"s0Source":"t","starLuminosityLSun":1.0,"starDistanceAU":1.0,"tiltDeg":23.5,"periodSeconds":86400.0,"eccentricity":0.0,"greenhouseForcingWm2":0.0,"pressurePa":101325.0,"gravityMs2":9.81,"salinityPpt":35.0,"landAlbedo":0.2,"oceanAlbedo":0.06,"iceAlbedo":0.6,"cloudinessDefault":0.5,"moisturePrepassMode":"t","computeBackend":"cpu","transportDWm2K":0.0,"transportBWm2K":4.0,"radiusKm":9556.5,"tidalLock":False,"retrograde":False},
        "climate": {"orbit": {}, "ice": None},
    }


def main() -> int:
    # 1) help contains engine modes
    r = run_cli(["--help"])
    out = (r.stdout or "") + (r.stderr or "")
    check("help rc=0", r.returncode == 0, f"rc={r.returncode}")
    check("help mentions --climate-engine", "--climate-engine" in out)
    for mode in ["vector", "mesh", "grid", "auto"]:
        check(f"help mentions engine mode {mode}", mode in out)
    check("help marks vector as default", "DEFAULT" in out or "default is vector" in out.lower())
    check("help marks climate-mesh deprecated/reference", "DEPRECATED" in out or "deprecated" in out.lower())

    # 2) parse/default resolution via generate() monkeypatch (no heavy run)
    from planetgen import cli as cli_mod

    captured = {}

    def fake_run_pipeline_vector_cli(**kwargs):
        captured["vector"] = kwargs
        return _minimal_vector_climate(kwargs["params"])

    def fake_run_pipeline(*args, **kwargs):
        captured["mesh"] = {"args": args, "kwargs": kwargs}
        raise AssertionError("mesh/grid run_pipeline should not be called in this test")

    # patch
    import planetgen.vector_regions.vector_cli as vp
    orig_v = vp.run_pipeline_vector_cli
    orig_m = cli_mod.run_pipeline
    orig_art = cli_mod.write_pipeline_artifacts
    orig_poly = cli_mod.write_climate_polygon_layers
    orig_cur = cli_mod.write_currents_lines
    orig_ov = cli_mod.write_overlays
    se = __import__('planetgen.state_export', fromlist=['build_budget_report'])
    orig_budget = se.build_budget_report
    orig_t0 = se.build_t0_state
    orig_wt0 = se.write_t0_state
    vp.run_pipeline_vector_cli = fake_run_pipeline_vector_cli
    cli_mod.run_pipeline = fake_run_pipeline
    cli_mod.write_pipeline_artifacts = lambda *a, **k: ({}, {}, [])
    cli_mod.write_climate_polygon_layers = lambda *a, **k: ({"ok": True}, [])
    cli_mod.write_currents_lines = lambda *a, **k: ({"ok": True}, None)
    cli_mod.write_overlays = lambda *a, **k: {"ok": True, "layers": []}
    se.build_budget_report = lambda **kw: {"schema":"planet.budget-report/1","status":"ok","checks":[]}
    se.build_t0_state = lambda **kw: {"schema":"planet.state/1","provenance":{}}
    def _fake_write_t0(path, state):
        Path(path).write_text('{"schema":"planet.state/1"}', encoding='utf-8')
    se.write_t0_state = _fake_write_t0
    try:
        from planetgen.params import PlanetParams
        import tempfile, shutil
        params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            report = cli_mod.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                      export_fields="none", resume=False, checkpoint_every=0)
            check("default engine uses vector branch", "vector" in captured)
            check("default engine does not call mesh pipeline", "mesh" not in captured)
            # vector kwargs
            vk = captured.get("vector", {})
            for key in ["seed", "field", "params", "rng_algorithm", "sea_level", "steps",
                        "steps_moisture", "steps_energy", "steps_ocean", "dt_seconds", "export", "min_area_m2"]:
                check(f"vector kwargs has {key}", key in vk, f"keys={sorted(vk.keys())}")
            check("vector kwargs seed==7", vk.get("seed") == 7, str(vk.get("seed")))
            check("vector kwargs export==True", vk.get("export") is True, str(vk.get("export")))
            check("vector kwargs min_area_m2==0.0", vk.get("min_area_m2") == 0.0, str(vk.get("min_area_m2")))
            # report
            ce = report.get("climateEngine", {})
            check("report.climateEngine.engine == vector", ce.get("engine") == "vector")
            check("report.climateEngine.meshMode is None for vector", ce.get("meshMode") is None, str(ce.get("meshMode")))
            check("report.climateEngine.default == vector", ce.get("default") == "vector")
            check("report.climateEngine.legacyClimateMeshFlag is None", ce.get("legacyClimateMeshFlag") is None)
            check("report has climateVector", isinstance(report.get("climateVector"), dict))
        finally:
            shutil.rmtree(td, ignore_errors=True)
    finally:
        vp.run_pipeline_vector_cli = orig_v
        cli_mod.run_pipeline = orig_m
        cli_mod.write_pipeline_artifacts = orig_art
        cli_mod.write_climate_polygon_layers = orig_poly
        cli_mod.write_currents_lines = orig_cur
        cli_mod.write_overlays = orig_ov
        se.build_budget_report = orig_budget
        se.build_t0_state = orig_t0
        se.write_t0_state = orig_wt0

    # 3) explicit reference modes resolve to mesh/grid and report honest fields
    captured2 = {}

    def fake_run_pipeline2(*args, **kwargs):
        captured2["args"] = args
        captured2["kwargs"] = kwargs
        params_obj = kwargs.get("params", args[0] if args else None)
        # Return grid-safe climate to avoid mesh_map_report dependency in test;
        # we assert requested mesh_mode from kwargs and report from generate().
        return _minimal_mesh_climate(params_obj, mesh_mode="grid")

    from planetgen import cli as cli_mod2
    import planetgen.vector_regions.vector_cli as vp2
    orig_v2 = vp2.run_pipeline_vector_cli
    orig_m2 = cli_mod2.run_pipeline
    orig_art2 = cli_mod2.write_pipeline_artifacts
    orig_poly2 = cli_mod2.write_climate_polygon_layers
    orig_cur2 = cli_mod2.write_currents_lines
    orig_ov2 = cli_mod2.write_overlays
    se2 = __import__('planetgen.state_export', fromlist=['build_budget_report'])
    orig_budget2 = se2.build_budget_report
    orig_t02 = se2.build_t0_state
    orig_wt02 = se2.write_t0_state
    cli_mod2.run_pipeline = fake_run_pipeline2
    vp2.run_pipeline_vector_cli = lambda **kw: (_ for _ in ()).throw(AssertionError("vector should not be called"))
    cli_mod2.write_pipeline_artifacts = lambda *a, **k: ({}, {}, [])
    cli_mod2.write_climate_polygon_layers = lambda *a, **k: ({"ok": True}, [])
    cli_mod2.write_currents_lines = lambda *a, **k: ({"ok": True}, None)
    cli_mod2.write_overlays = lambda *a, **k: {"ok": True, "layers": []}
    se2.build_budget_report = lambda **kw: {"schema":"planet.budget-report/1","status":"ok","checks":[]}
    se2.build_t0_state = lambda **kw: {"schema":"planet.state/1","provenance":{}}
    se2.write_t0_state = _fake_write_t0
    try:
        from planetgen.params import PlanetParams
        import tempfile, shutil
        params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)

        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            report = cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                       export_fields="none", resume=False, checkpoint_every=0,
                                       climate_engine="grid")
            check("explicit grid calls mesh pipeline", "kwargs" in captured2)
            check("explicit grid mesh_mode=grid", captured2.get("kwargs", {}).get("mesh_mode") == "grid")
            ce = report.get("climateEngine", {})
            check("report.climateEngine.engine == grid", ce.get("engine") == "grid")
            check("report.climateEngine.meshMode == grid", ce.get("meshMode") == "grid")
            check("report.climateEngine.default reflects actual when explicitly selected", ce.get("default") == "grid")
            check("report.climateEngine.defaultApplied is False for explicit engine", ce.get("defaultApplied") is False)
            check("report.climateEngine.legacyClimateMeshFlag is None for explicit engine", ce.get("legacyClimateMeshFlag") is None)
        finally:
            shutil.rmtree(td, ignore_errors=True)

        captured2.clear()
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            report = cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                       export_fields="none", resume=False, checkpoint_every=0,
                                       climate_engine="mesh")
            check("explicit mesh calls pipeline", "kwargs" in captured2)
            check("explicit mesh mesh_mode=polygon", captured2.get("kwargs", {}).get("mesh_mode") == "polygon")
            ce = report.get("climateEngine", {})
            check("report.climateEngine.engine == mesh", ce.get("engine") == "mesh")
            check("report.climateEngine.meshMode == polygon", ce.get("meshMode") == "polygon")
        finally:
            shutil.rmtree(td, ignore_errors=True)

        # legacy --climate-mesh without engine => reference mode + warning
        captured2.clear()
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        buf = io.StringIO()
        try:
            with redirect_stdout(buf):
                report = cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                           export_fields="none", resume=False, checkpoint_every=0,
                                           climate_mesh="grid")
            warn_text = buf.getvalue()
            check("legacy --climate-mesh grid (no engine) uses reference grid", captured2.get("kwargs", {}).get("mesh_mode") == "grid")
            check("legacy --climate-mesh emits deprecation warning", "[WARN] --climate-mesh is deprecated" in warn_text, warn_text.strip()[-200:])
            check("legacy warning mentions backward compat/reference engine", "reference/debug engine 'grid'" in warn_text, warn_text.strip()[-200:])
            ce = report.get("climateEngine", {})
            check("legacy report.climateEngine.engine == grid", ce.get("engine") == "grid")
            check("legacy report.climateEngine.legacyClimateMeshFlag == grid", ce.get("legacyClimateMeshFlag") == "grid")
            check("legacy report.climateEngine.meshMode == grid", ce.get("meshMode") == "grid")
        finally:
            shutil.rmtree(td, ignore_errors=True)
    finally:
        cli_mod2.run_pipeline = orig_m2
        vp2.run_pipeline_vector_cli = orig_v2
        cli_mod2.write_pipeline_artifacts = orig_art2
        cli_mod2.write_climate_polygon_layers = orig_poly2
        cli_mod2.write_currents_lines = orig_cur2
        cli_mod2.write_overlays = orig_ov2
        se2.build_budget_report = orig_budget2
        se2.build_t0_state = orig_t02
        se2.write_t0_state = orig_wt02

    # 4) digest includes engine (default is vector) and differs by engine
    from planetgen.params import PlanetParams
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
    d_vec = cli_mod._build_inputs_digest(seed=1, width=360.0, height=180.0, algorithm="pcg32", params=params,
                                         export_fields="none", field_format="json", mesh_mode="grid",
                                         climate_engine="vector")
    d_mesh = cli_mod._build_inputs_digest(seed=1, width=360.0, height=180.0, algorithm="pcg32", params=params,
                                          export_fields="none", field_format="json", mesh_mode="grid",
                                          climate_engine="mesh")
    d_default = cli_mod._build_inputs_digest(seed=1, width=360.0, height=180.0, algorithm="pcg32", params=params,
                                             export_fields="none", field_format="json", mesh_mode="grid")
    check("digest differs by climate_engine", d_vec != d_mesh, f"vec={d_vec} mesh={d_mesh}")
    check("digest default uses vector engine", d_default == d_vec, f"default={d_default} vec={d_vec}")

    # 5) REAL adapter call (no mock of build_weather_model) - blocker regression
    try:
        import numpy as np
        from planetgen.vector_regions.vector_cli import vector_result_to_cli_climate

        class _D:
            def __init__(self, i, lat, lon):
                self.id = i
                self.centroid_lat = lat
                self.centroid_lon = lon

        class _G:
            n_domains = 2
            radius_m = 6_371_000.0
            domains = [_D(0, 10.0, 20.0), _D(1, -10.0, -20.0)]

        vector_result = {
            "graph": _G(),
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
            "meta": {"pipeline":"vector-climate-pipeline","version":"v4b-3a","n_domains":2,"n_edges":1},
            "provenance": {},
            "config": {"width": 24, "height": 12},
            "koppen": {0: 1, 1: 2},
            "biomes": {0: 3, 1: 4},
        }
        climate = vector_result_to_cli_climate(vector_result, field=None, params=params, seed=7, rng_algorithm="pcg32")
        check("real adapter call returns dict", isinstance(climate, dict))
        check("real adapter climate has weather_model", "weather_model" in climate)
        # ensure it was the real WeatherModel build (not a mock dict) - has expected attrs/methods shape
        wm = climate.get("weather_model")
        check("weather_model is not mock dict", not (isinstance(wm, dict) and wm.get("dummy") is True), type(wm).__name__)
        mo = climate.get("moisture", {})
        check("moisture_out carried precip_mm_year", "precip_mm_year" in mo)
        check("moisture_out carried cloudiness", "cloudiness" in mo)
        check("moisture_out carried w", "w" in mo)
        check("precip_mm_year shape matches grid", getattr(mo.get("precip_mm_year"), "shape", None) == (12, 24))
    except Exception as e:
        check("real adapter call (no mock build_weather_model) raises no exception", False, f"{type(e).__name__}: {e}")

    # 6) existing dump-params still works
    r = run_cli(["--dump-params"])
    check("dump-params rc=0", r.returncode == 0, f"rc={r.returncode} err={(r.stderr or '')[-200:]}")

    print(f"\nИтого: {'все ок' if FAILURES == 0 else f'провалено {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())



