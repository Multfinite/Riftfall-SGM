#!/usr/bin/env python3
"""VEC-V4b-3b: CLI ownership switch tests (script-style, no pytest required).

Checks:
- --climate-engine choices exist and default is vector (when no engine/mesh flag given)
- --climate-mesh is deprecated reference subset
- help contains modes
- vector branch calls run_pipeline_vector_cli
- explicit mesh/grid reference branches call run_pipeline (not vector)
- existing --dump-params/--set still works (smoke)
"""
from __future__ import annotations

import subprocess
import sys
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
        # minimal climate-shaped dict expected by generate post-processing
        params = kwargs["params"]
        nx, ny = params.grid
        import numpy as np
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

    def fake_run_pipeline(*args, **kwargs):
        captured["mesh"] = {"args": args, "kwargs": kwargs}
        # return minimal grid/polygon pipeline-like dict? easier to raise to prove not called
        raise AssertionError("mesh/grid run_pipeline should not be called in this test")

    # patch
    import planetgen.vector_regions.vector_pipeline as vp
    orig_v = vp.run_pipeline_vector_cli
    orig_m = cli_mod.run_pipeline
    orig_art = cli_mod.write_pipeline_artifacts
    orig_poly = cli_mod.write_climate_polygon_layers
    orig_cur = cli_mod.write_currents_lines
    orig_ov = cli_mod.write_overlays
    orig_budget = __import__('planetgen.state_export', fromlist=['build_budget_report']).build_budget_report
    orig_t0 = __import__('planetgen.state_export', fromlist=['build_t0_state']).build_t0_state
    orig_wt0 = __import__('planetgen.state_export', fromlist=['write_t0_state']).write_t0_state
    vp.run_pipeline_vector_cli = fake_run_pipeline_vector_cli
    cli_mod.run_pipeline = fake_run_pipeline
    cli_mod.write_pipeline_artifacts = lambda *a, **k: ({}, {}, [])
    cli_mod.write_climate_polygon_layers = lambda *a, **k: ({"ok": True}, [])
    cli_mod.write_currents_lines = lambda *a, **k: ({"ok": True}, None)
    cli_mod.write_overlays = lambda *a, **k: {"ok": True, "layers": []}
    se = __import__('planetgen.state_export', fromlist=['build_budget_report'])
    se.build_budget_report = lambda **kw: {"schema":"planet.budget-report/1","status":"ok","checks":[]}
    se.build_t0_state = lambda **kw: {"schema":"planet.state/1","provenance":{}}
    def _fake_write_t0(path, state):
        from pathlib import Path as _P
        _P(path).write_text('{"schema":"planet.state/1"}', encoding='utf-8')
    se.write_t0_state = _fake_write_t0
    try:
        from planetgen.params import PlanetParams
        import tempfile, os
        params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            report = cli_mod.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                      export_fields="none", resume=False, checkpoint_every=0)
            check("default engine uses vector branch", "vector" in captured)
            check("default engine does not call mesh pipeline", "mesh" not in captured)
            check("report.climateEngine.engine == vector", report.get("climateEngine", {}).get("engine") == "vector")
            check("report has climateVector", isinstance(report.get("climateVector"), dict))
        finally:
            # cleanup temp dir
            import shutil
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

    # 3) explicit reference modes resolve to mesh/grid (no real run, just check resolution logic)
    # We test by calling generate with a fake run_pipeline that records mode.
    captured2 = {}
    def fake_run_pipeline2(*args, **kwargs):
        captured2["kwargs"] = kwargs
        # return a minimal structure that won't survive full generate; so just record and raise
        raise RuntimeError("STOP_AFTER_CAPTURE")

    from planetgen import cli as cli_mod2
    import planetgen.vector_regions.vector_pipeline as vp2
    orig_v2 = vp2.run_pipeline_vector_cli
    orig_m2 = cli_mod2.run_pipeline
    cli_mod2.run_pipeline = fake_run_pipeline2
    vp2.run_pipeline_vector_cli = lambda **kw: (_ for _ in ()).throw(AssertionError("vector should not be called"))
    try:
        from planetgen.params import PlanetParams
        import tempfile, shutil
        params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            try:
                cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                  export_fields="none", resume=False, checkpoint_every=0,
                                  climate_engine="grid")
            except RuntimeError as e:
                check("explicit grid calls mesh pipeline", str(e) == "STOP_AFTER_CAPTURE" and "kwargs" in captured2)
                check("explicit grid mesh_mode=grid", captured2.get("kwargs", {}).get("mesh_mode") == "grid")
        finally:
            shutil.rmtree(td, ignore_errors=True)
        captured2.clear()
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            try:
                cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                  export_fields="none", resume=False, checkpoint_every=0,
                                  climate_engine="mesh")
            except RuntimeError as e:
                check("explicit mesh calls pipeline", str(e) == "STOP_AFTER_CAPTURE" and "kwargs" in captured2)
                check("explicit mesh mesh_mode=polygon", captured2.get("kwargs", {}).get("mesh_mode") == "polygon")
        finally:
            shutil.rmtree(td, ignore_errors=True)
        # legacy --climate-mesh without engine => reference mode + warning
        captured2.clear()
        td = Path(tempfile.mkdtemp(prefix="pg_v4b3b_"))
        try:
            try:
                cli_mod2.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                  export_fields="none", resume=False, checkpoint_every=0,
                                  climate_mesh="grid")
            except RuntimeError as e:
                check("legacy --climate-mesh grid (no engine) uses reference grid", captured2.get("kwargs", {}).get("mesh_mode") == "grid")
        finally:
            shutil.rmtree(td, ignore_errors=True)
    finally:
        cli_mod2.run_pipeline = orig_m2
        vp2.run_pipeline_vector_cli = orig_v2

    # 4) existing dump-params still works
    r = run_cli(["--dump-params"])
    check("dump-params rc=0", r.returncode == 0, f"rc={r.returncode} err={(r.stderr or '')[-200:]}")

    print(f"\nИтого: {'все ок' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
