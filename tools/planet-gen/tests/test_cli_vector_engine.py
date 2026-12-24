#!/usr/bin/env python3
"""VEC-V4c-b1: CLI ownership after reference mesh/grid retirement (script-style).

Checks:
- --climate-engine accepts auto|vector only (mesh/grid rejected)
- --climate-mesh flag is removed
- default engine is vector
- vector branch calls run_pipeline_vector_cli
- explicit mesh/grid engine is rejected with clear error
- digest includes engine; default == vector
- real vector adapter smoke (no mock)
- --dump-params still works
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
        "vector": {"graph": {"domains": [], "n_domains": 0, "radius_m": 1.0}, "meta": {"pipeline":"vector-climate-pipeline","version":"v4b-3a","n_domains":1,"n_edges":0}, "provenance":{}, "config":{}},
    }


def main() -> int:
    # 1) help
    r = run_cli(["--help"])
    out = (r.stdout or "") + (r.stderr or "")
    check("help rc=0", r.returncode == 0, f"rc={r.returncode}")
    check("help mentions --climate-engine", "--climate-engine" in out)
    check("help mentions vector mode", "vector" in out)
    check("help does not offer mesh engine choice", "mesh (reference/debug polygon mesh)" not in out)
    check("help does not offer --climate-mesh", "--climate-mesh" not in out)
    check("help says retired/rejected", "retired" in out.lower() or "rejected" in out.lower())

    # 2) default uses vector branch
    from planetgen import cli as cli_mod
    captured = {}

    def fake_run_pipeline_vector_cli(**kwargs):
        captured["vector"] = kwargs
        return _minimal_vector_climate(kwargs["params"])

    import planetgen.vector_regions.vector_cli as vp
    orig_v = vp.run_pipeline_vector_cli
    orig_vw = None
    try:
        import planetgen.vector_regions.vector_writers as _vw
        orig_vw = _vw.write_vector_pipeline_artifacts
    except Exception:
        orig_vw = None
    se = __import__('planetgen.state_export', fromlist=['build_budget_report'])
    orig_budget = se.build_budget_report
    orig_t0 = se.build_t0_state
    orig_wt0 = se.write_t0_state
    vp.run_pipeline_vector_cli = fake_run_pipeline_vector_cli
    import planetgen.vector_regions.vector_writers as _vw
    _vw_overlays = {"file": "maps/overlays.json", "bytes": 1, "layers": 9, "engine": "vector"}
    _vw.write_vector_pipeline_artifacts = lambda *a, **k: {"windField": {}, "climatePolygons": [], "currentsLines": {}, "temperatureField": None, "overlays": _vw_overlays, "layers": []}
    se.build_budget_report = lambda **kw: {"schema":"planet.budget-report/1","status":"ok","checks":[]}
    se.build_t0_state = lambda **kw: {"schema":"planet.state/1","provenance":{}}
    def _fake_write_t0(path, state):
        Path(path).write_text('{"schema":"planet.state/1"}', encoding='utf-8')
    se.write_t0_state = _fake_write_t0
    try:
        from planetgen.params import PlanetParams
        import tempfile, shutil
        params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
        td = Path(tempfile.mkdtemp(prefix="pg_v4c1_"))
        try:
            report = cli_mod.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                      export_fields="none", resume=False, checkpoint_every=0)
            check("default engine uses vector branch", "vector" in captured)
            vk = captured.get("vector", {})
            for key in ["seed", "field", "params", "rng_algorithm", "sea_level", "steps",
                        "steps_moisture", "steps_energy", "steps_ocean", "dt_seconds", "export", "min_area_m2"]:
                check(f"vector kwargs has {key}", key in vk, f"keys={sorted(vk.keys())}")
            ce = report.get("climateEngine", {})
            check("report.climateEngine.engine == vector", ce.get("engine") == "vector")
            check("report.climateEngine.defaultApplied is True", ce.get("defaultApplied") is True)
            check("report has climateVector", isinstance(report.get("climateVector"), dict))
            check("report has no climateMesh block", "climateMesh" not in report)
            check("report.overlays comes from vector writer (not skeleton rewrite)", report.get("overlays") == _vw_overlays)
        finally:
            shutil.rmtree(td, ignore_errors=True)
    finally:
        vp.run_pipeline_vector_cli = orig_v
        import planetgen.vector_regions.vector_writers as _vw
        if orig_vw is not None:
            _vw.write_vector_pipeline_artifacts = orig_vw
        se.build_budget_report = orig_budget
        se.build_t0_state = orig_t0
        se.write_t0_state = orig_wt0

    # 3) explicit mesh/grid rejected
    from planetgen.params import PlanetParams
    params = PlanetParams(plates_min=6, plates_max=6, grid=(24, 12), band_step_m=1000.0, land_fraction=0.35)
    for bad in ["mesh", "grid"]:
        try:
            import tempfile, shutil
            td = Path(tempfile.mkdtemp(prefix="pg_v4c1_"))
            try:
                cli_mod.generate(7, td, params, width=360.0, height=180.0, algorithm="pcg32",
                                 export_fields="none", resume=False, checkpoint_every=0,
                                 climate_engine=bad)
                check(f"explicit {bad} rejected", False, "no exception")
            finally:
                shutil.rmtree(td, ignore_errors=True)
        except ValueError as e:
            msg = str(e)
            check(f"explicit {bad} rejected", "retired" in msg.lower() or "vector" in msg.lower(), msg[:200])
        except Exception as e:
            check(f"explicit {bad} rejected with ValueError", False, f"{type(e).__name__}: {e}")

    # 4) digest
    d_vec = cli_mod._build_inputs_digest(seed=1, width=360.0, height=180.0, algorithm="pcg32", params=params,
                                         export_fields="none", field_format="json", climate_engine="vector")
    d_default = cli_mod._build_inputs_digest(seed=1, width=360.0, height=180.0, algorithm="pcg32", params=params,
                                             export_fields="none", field_format="json")
    check("digest default uses vector engine", d_default == d_vec)

    # 5) real adapter smoke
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
            "fields": {"temperature": np.array([15.0, 5.0]), "precip": np.array([800.0, 200.0]),
                       "u_wind": np.array([1.0, -1.0]), "v_wind": np.array([0.5, -0.5]),
                       "ocean_u": np.array([0.1, -0.1]), "ocean_v": np.array([0.0, 0.0]),
                       "is_water": np.array([0.0, 1.0]), "height_m": np.array([100.0, -200.0])},
            "diagnostics": {},
            "meta": {"pipeline":"vector-climate-pipeline","version":"v4b-3a","n_domains":2,"n_edges":1},
            "provenance": {}, "config": {"width": 24, "height": 12},
            "koppen": {0: 1, 1: 2}, "biomes": {0: 3, 1: 4},
        }
        climate = vector_result_to_cli_climate(vector_result, field=None, params=params, seed=7, rng_algorithm="pcg32")
        check("real adapter returns dict", isinstance(climate, dict))
        check("real adapter has weather_model", "weather_model" in climate)
    except Exception as e:
        check("real adapter smoke", False, f"{type(e).__name__}: {e}")

    # 6) dump-params
    r = run_cli(["--dump-params"])
    check("dump-params rc=0", r.returncode == 0, f"rc={r.returncode} err={(r.stderr or '')[-200:]}")

    print(f"\nИтого: {'все ок' if FAILURES == 0 else f'провалено {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
