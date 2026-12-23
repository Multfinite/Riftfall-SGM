# V4b-3b-F2 Fix Report (ownership switch CLI)

Date: 2026-12-23
Role: Fixer | Executor (polygonal-climate)
Scope: `tools/planet-gen/planetgen/vector_regions/vector_cli.py`, `tools/planet-gen/planetgen/cli.py`, `tools/planet-gen/tests/test_cli_vector_engine.py`, this report only.

## Blocker (fixed)

**Source:** `docs/reviews/V4b-3b-R1-ownership-review.md` B1 (`vector_cli.py:62`).

- **Was:** `moisture_out` passed to `planetgen.climate.weather.build_weather_model` contained only `{"cloudiness": np.zeros(shape), "w": np.maximum(precip / 50.0, 0.0)}`. `build_weather_model` reads `moisture_out["precip_mm_year"]` (real signature/consumer checked in `tools/planet-gen/planetgen/climate/weather.py`, function `build_weather_model`), so real vector CLI path raised `KeyError: 'precip_mm_year'`. Existing test mocked the vector call and did not catch it.
- **Now:** `vector_cli.py` builds `moisture_out` with required keys expected by `build_weather_model`:
  - `precip_mm_year`: annual precipitation (mm/year) projected from vector result field `fields["precip"]` (same grid-projected array used in climate dict).
  - `cloudiness`: zeros `float64` grid (adapter-level approximation; no domain cloudiness field in current vector result).
  - `w`: `max(precip/50, 0)` as before.
  Also passes `f_c` as `float64` zeros for dtype consistency. No invented extra keys; keys match actual consumer.
- **No-mock proof:** `tests/test_cli_vector_engine.py` now includes a real `vector_result_to_cli_climate(...)` call (no monkeypatch of `build_weather_model`) with a minimal vector_result graph/fields/config. It asserts no exception, `weather_model` is present and is not a mock dict, and moisture keys `precip_mm_year/cloudiness/w` exist with expected grid shape.

## Minors addressed

- `cli.py` report `climateEngine.default`: was hardcoded `"vector"` even when mesh/grid explicitly selected. Now `default` reflects the actual resolved engine when explicitly selected (`grid`/`mesh`), and is `"vector"` when default path applied. Added `defaultApplied` boolean for honesty (`True` only when neither `--climate-engine` nor `--climate-mesh` was provided).
- `cli.py` vector meshMode: vector engine no longer reports misleading default `"polygon"`. `mesh_mode` is set to `None` for vector engine; report includes note "meshMode is only meaningful for reference mesh/grid engines." Digest still records `climateMesh` value passed for traceability.
- `cli.py` `_build_inputs_digest` default: `climate_engine` default changed from `"mesh"` to `"vector"` (matches actual CLI default). Test asserts default digest == explicit vector digest and differs from mesh digest.
- Vector branch params not passed (`lakes/reporter/checkpoint/checkpoint_path/inputs_digest/checkpoint_every/on_layer_ready`): added explicit code comment in vector branch documenting they are reference mesh/grid pipeline concerns and intentionally not passed to `run_pipeline_vector_cli` (vector_pipeline signature does not accept them). No silent omission.
- Tests strengthened (`tests/test_cli_vector_engine.py`):
  - asserts legacy `--climate-mesh` deprecation warning text (`[WARN] --climate-mesh is deprecated`) and "reference/debug engine 'grid'" + backward compat mention.
  - asserts digest includes engine and default uses vector.
  - asserts report fields for mesh/grid explicit selection (`engine`, `meshMode`, `default`, `defaultApplied`, `legacyClimateMeshFlag`).
  - asserts vector-branch kwargs include `seed/field/params/rng_algorithm/sea_level/steps/steps_moisture/steps_energy/steps_ocean/dt_seconds/export/min_area_m2` and key values.
  - keeps real adapter no-mock blocker regression.

## Not changed (out of scope / not applicable)

- No changes to `vector_pipeline.py`, climate physics (`mesh/solver/wind/moisture/ocean/mesh_pipeline/sampling/regions/polygons/field/hydro/isobands/ebalance/ice`), or legacy `planetgen/vector.py`.
- Did not pass mesh-only checkpoint/lakes/reporter callbacks into vector pipeline because `run_pipeline_vector` does not accept them; documented in code.

## Tests / evidence

Commands run from `\\workstation\e\Sessions\service_sim_topology\repos\Riftfall-SGM-clone\tools\planet-gen` with `PYTHONIOENCODING=utf-8`:

- `W:/Python/Python311/python.exe -c "from planetgen.vector_regions.vector_cli import run_pipeline_vector_cli; print('IMPORT OK')"` => `IMPORT OK`, rc=0
- `W:/Python/Python311/python.exe tests/test_cli_vector_engine.py` => `Итого: все ок`, rc=0
- `W:/Python/Python311/python.exe tests/test_cli_orbit_ice.py` => `итого: всё прошло`, rc=0

Temp smoke dirs created by tests were under system temp with prefix `pg_v4b3b_` and cleaned by test teardown (`shutil.rmtree` in finally blocks). No recursive Get-ChildItem on Q:/ used. No git commit/push.
