# V4c-b2c1-F1 Fixes (legacy purge blocker/minors)

## Slot / model passport
- Slot: `fixer-p1f1` (HYAI/Fixer/Executor), team `polygonal-climate`.
- Model (actual): `commandcode/glyph-cluster:free` (executor). Independent from P1 author (`commandcode/beam-contributor:free`) and reviewer (`flint-v1.1:free`). NOT `opencode-go/iceman-contributor`.
- Scope: fix V4c-b2c1-R1 blocker + minors only; no commit/push.

## Blocker (fixed): overlays.json clobbered by skeleton rewrite

**Was (R1 evidence, confirmed):** `tools/planet-gen/planetgen/cli.py` (generate artifact stage, ~1168-1186 before fix) called `write_overlays(maps, seed, rng, extra=[])` after `vector_writers.write_vector_pipeline_artifacts(...)`, and on exception rebuilt a skeleton manifest via `build_manifest(..., extra=[])` and wrote it directly to `maps/overlays.json`. `overlays.build_manifest` emits only the 4 skeleton layers + `extra`; with `extra=[]` this dropped `temperature.annual, precipitation.annual, wind.stems, wind.heads, currents.lines` from `overlays.json` (while `layers.json` remained full because the vector writer wrote it).

**Root owner:** `tools/planet-gen/planetgen/vector_regions/vector_writers.py` already owns the full manifest:
- `write_vector_overlays()` (lines ~460-472) writes `maps/overlays.json` via `build_manifest` + `validate_manifest` and returns the full overlays block.
- `write_vector_pipeline_artifacts()` (lines ~556-597) passes `extra=[climate_layers + wind_layers + currents_layer]`, writes overlays, then writes `layers.json` from the same manifest, and returns `overlays`/`layers`.

**Fix (preferred "remove duplicate" option):** `tools/planet-gen/planetgen/cli.py`
- Removed the duplicate `write_overlays(..., extra=[])` call and the skeleton `build_manifest` fallback that overwrote `maps/overlays.json`.
- Removed now-dead `climate_layers_list` (minor 1) and removed unused `write_overlays` import.
- `report["overlays"]` now comes from the writer result: `report["overlays"] = _vw_result.get("overlays")` (same source of truth as the writer-produced file).
- Error handling kept honest: `vector_writers.write_vector_overlays()` still validates and raises `ValueError("overlay manifest validation failed: ...")` on invalid manifests (no silent masking added). Currents empty-feature case remains explicitly allowed by the writer (`currents.lines: ...` validation filtered) per V4c-b1-F1 contract.

**Why this preserves contract:** writer builds manifest with all vector layers (temperature/precipitation/wind/currents) and writes both overlays.json and layers.json from that same full set; CLI no longer has a second writer.

## Minors

1. `cli.py` dead `climate_layers_list` removed (was assigned from `_vw_result.get("layers")` but unused after legacy removal). No behavior change.
2. `tools/planet-gen/planetgen/climate/polygons.py` `node_grid` / `_sample_points` (~766-807 after fix): restored type hints and short docstrings; logic unchanged (same bilinear node sampling, same (ny+1)x(nx+1) lattice).
3. `tools/planet-gen/planetgen/vector_regions/vector_writers.py` migrated helpers annotated/docstringed: `_round_coord`, `validate_seed_step_deg`, `_kind_counts`, `currents_layer_entry` (lines ~60-116 after fix). Logic/constants unchanged (`KIND_*`, `CURRENTS_*`, `WIND_*`, `SPEED_NONE_MS`, `SEED_STEP_DEG`, etc.).
4. `LOOP_CELL_DEG` / `LOOP_MIN_STEPS` / `LOOP_TOL_DEG` and `_wrap_lon` / `_approx_dist_deg` were not ported: confirmed unused (grep) and belong to removed grid-streamline integrator; intentionally not restored. Dead/irrelevant for vector writer.
5. P2 registry correction: updated `docs/reviews/V4c-b2c1-legacy-purge.md` P2 section. `climate/regions.py`, `climate/terrain_flow.py`, `climate/point.py` are **not** zero-importer dead modules (flint evidence: `regions.py <- climate/polygons.py:316`; `terrain_flow.py <- climate/wind.py:302,425,631,846`; `point.py <- tests/test_climate_polygons.py:101`). Marked retained shared/test-utility; no deletion. Zero-importer sweep exhausted after P1 (no obvious deletable legacy reference modules remain; physics kept per keep-list).
6. Regression test added: `tools/planet-gen/tests/test_vector_writers.py::test_vector_overlays_manifest_not_clobbered_by_skeleton_rewrite`.

## Regression test (minor 6)

**File:** `tools/planet-gen/tests/test_vector_writers.py`

**What it does (behavioral, small harness):** runs `_run_small()` vector pipeline, prepares skeleton maps, calls `write_vector_pipeline_artifacts(...)`, then asserts:
- `maps/overlays.json` contains required 9 layers: `hillshade, coast, meridians, parallels, temperature.annual, precipitation.annual, wind.stems, wind.heads, currents.lines` (currents.lines may be present with 0 features; writer/validator contract allows it).
- writer result `out["overlays"]["layers"] == 9` and `out["layers"]` contains the 5 vector layer ids (same source CLI now reports).
- `build_manifest(..., extra=[])` (the old bad clobber shape) produces only 4 skeleton layers - explicitly characterizes the bad behavior.
- `layers.json` ids match full overlays manifest ids.

**Why it catches the regression:** on the old behavior, a post-writer skeleton rewrite produced the 4-layer manifest; this test fails if overlays.json loses vector layers / shrinks to skeleton. It also guards writer-vs-layers.json consistency.

**Also updated:** `tests/test_cli_vector_engine.py` mock now returns writer-shaped `overlays` and asserts `report["overlays"]` comes from vector writer (not skeleton rewrite). `tests/test_field_export.py` monkeypatch updated to match removed `cli.write_overlays` symbol (test-only harness change; no runtime logic).

## Commands / RC (foreground)

CWD: `tools/planet-gen` (except where noted). Python: `W:\Python\Python311\python.exe`, `PYTHONIOENCODING=utf-8`.

| Command | RC | Result |
|---|---:|---|
| `python tests/test_vector_writers.py` | 0 | OK (includes new regression test) |
| `python tests/test_cli_vector_engine.py` | 0 | все ок |
| `python tests/test_field_export.py` | 0 | OK (after test-harness monkeypatch aligned with removed cli.write_overlays; re-run passed) |
| `python tests/test_field_export_ice.py` | 0 | All ice field_export checks passed |
| `python tests/test_field_export_vector_unavailable.py` | 0 | All vector-unavailable field_export checks passed |
| `python tests/test_climate_weather_mesh.py` | 0 | все прошло |
| `python tests/test_climate_polygons.py` | 0 | categorical/banded/write/clip/point ok |
| `python tests/test_climate_sampling.py` | 0 | все проверки sampling пройдены |
| `python tests/test_climate_solver.py` | 0 | ALL CLIMATE SOLVER TESTS OK |

Not run / deferred by scope: `test_climate_mesh.py` and `test_real_climate_gen_to_sim_e2e.py` (world-sim) not run (no world-sim code touched; mesh/e2e are slow; avoided duplicate/background runs). `test_climate_ocean` known pre-existing failure (`max|div|`) - not touched, ocean.py unchanged.

## Notes / remaining

- `python` not on PATH in this shell; used `W:\Python\Python311\python.exe` as specified.
- No git commit/push performed.
- No changes to Riftfall-Topology-Planet, no climate physics changes, no restoration of `climate/artifacts.py` or `currents_lines.py`.
- Kept `regions.py/terrain_flow.py/point.py` (live imports).
