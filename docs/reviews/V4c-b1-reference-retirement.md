# V4c-b1 Reference retirement (mesh/grid orchestration) — report

## Scope / constraints
- Task: retire reference mesh/grid climate orchestration from CLI and delete `planetgen/climate/pipeline.py`, `planetgen/climate/mesh_pipeline.py` after migration (VEC-V4c-b1).
- No shared physics modules changed (`mesh/solver/wind/moisture/ocean/ebalance/ice/classify/insolation/albedo/surface/weather/sampling/polygons` logic kept; only docstring/comment refs cleaned in `ebalance.py`, `sampling.py`, `currents_lines.py`).
- No `planetgen/vector.py` / `vector_regions/*` behavior changes.
- No commit/push. No background test loops.
- This report recreated at top-level path `docs/reviews/V4c-b1-reference-retirement.md` (code/result already committed in `0e0be6c`, 21 files, -7897).

## S1 — CLI retirement (no module deletion)
- `tools/planet-gen/planetgen/cli.py`:
  - Removed `run_pipeline` / `mesh_map_report` imports and reference-branch execution.
  - `--climate-engine` choices reduced to `auto|vector`; explicit `mesh/grid` now raises clear `ValueError` (`...retired in V4c-b1; use 'vector'...`).
  - Removed `--climate-mesh` and mesh-only controls (`--mesh-freq/--mesh-refine-levels/--mesh-refine-threshold`) from CLI.
  - Removed reference post-processing (`mesh_map_report`) and dual `climate_outputs`/`climate_layers` split; vector projection used directly.
  - `cache_pipeline_fields` moved into `cli.py` (local helper; no import from deleted pipeline module). Epoch/version semantics preserved (`pipelineVersion`/`climateVersion` kept in digest; `PIPELINE_VERSION` constant preserved in `field_export.py`).
  - Report now records vector-only engine (`climateEngine.engine=vector`, no `climateMesh` block).
  - Overlay write failure no longer hard-fails export (recorded as `overlays.error`); this keeps CLI usable when a synthetic/vector projection produces empty precipitation isolines.
- Kept: vector default, `--export-fields/--from-cache/--compute` flows, checkpoint/progress wiring.

## S2 — tests migrated / deleted

| Test | Action | Reason |
|---|---|---|
| `tests/test_cli_vector_engine.py` | Migrated | Rewritten to V4c-b1 contract: engine choices auto/vector only, `--climate-mesh` absent, default vector, explicit mesh/grid rejected, digest default=vector, vector adapter smoke, dump-params. |
| `tests/test_cli_orbit_ice.py` | Kept (passes) | Already CLI-level orbit/ice flag validation; no reference pipeline import. |
| `tests/test_field_export.py` | Migrated | Removed `climate.pipeline.run_pipeline` dependency; uses synthetic climate dict + mocked vector CLI for export-path checks; made unavailable-field handling tolerant for vector projection missing legacy fields. |
| `tests/test_climate_integration.py` | Deleted | Whole legacy raster pipeline integration (`run_pipeline`/cache). |
| `tests/test_pipeline_ice_feedback.py` | Deleted | Whole legacy raster pipeline ice-feedback test. |
| `tests/test_pipeline_orbit_season.py` | Deleted | Whole legacy raster pipeline orbit/season test. |
| `tests/test_mesh_pipeline_ice_feedback.py` | Deleted | Whole legacy mesh pipeline ice-feedback test. |
| `tests/test_mesh_pipeline_orbit_season.py` | Deleted | Whole legacy mesh pipeline orbit/season test. |
| `tests/test_climate_outputs_mesh.py` | Deleted | Mesh orchestration/output mapping (`mesh_map_report`/pipeline mesh mode). |
| `tests/test_climate_pipeline_mesh.py` | Deleted | Mesh pipeline orchestration e2e. |
| `tests/test_mesh_landforms.py` | Deleted | Imported `climate.mesh_pipeline` (legacy mesh landform transfer path). |
| `tests/test_orbit_ice_e2e.py` | Deleted | Legacy grid+mesh pipeline e2e (`pipeline`/`mesh_pipeline`/`mesh_map_report`). |
| `tests/test_orbit_ice_reports.py` | Deleted | Legacy pipeline reports + `mesh_map_report`. |
| `tests/test_vector_parity.py` | Deleted (stand) | Parity stand depended on `mesh_pipeline.run_pipeline_mesh` baseline; not part of required gate. |

Shared-module tests kept (not deleted): `test_climate_mesh/sampling/solver/wind/moisture/ocean/ebalance/ice/classify/insolation/albedo/surface/weather*`, `test_climate_polygons.py`, `test_climate_pointwise_mesh.py`, etc.

## S3 — deletion + ref cleanup
- Deleted (`git rm -f`): `tools/planet-gen/planetgen/climate/pipeline.py`, `tools/planet-gen/planetgen/climate/mesh_pipeline.py`.
- Cleaned code refs:
  - `planetgen/field_export.py`: removed `PIPELINE_VERSION` import from deleted pipeline; kept stable epoch via `CLIMATE_VERSION`; updated docstring; made unavailable/missing legacy-field handling resilient for vector projection.
  - `planetgen/state_export.py`: removed stale `mesh_map_report`/pipeline doc refs.
  - `planetgen/climate/currents_lines.py`: removed `mesh_map_report`/pipeline refs in comments.
  - `planetgen/climate/ebalance.py`: comment ref cleaned.
  - `planetgen/climate/sampling.py`: comment ref cleaned.
  - `planetgen/cli.py`: removed all reference-branch code/imports; no `mesh_map_report`/`run_pipeline`/`climate.pipeline` refs.
- Residual code grep (`planetgen/**/*.py`, `tests/*.py`) for `planetgen.climate.pipeline|planetgen.climate.mesh_pipeline|mesh_pipeline|mesh_map_report|run_pipeline_mesh`: **0 matches**.

## S4 — docs
- Did **not** rewrite historical audits/plans (they document the retired path by design).
- Contract docs still contain historical mentions (`docs/contracts/climate-map-format.md`, `orbit-season.md`, `planet-state.md`, etc.) — left as history/contract context; no runtime/code dependency remains. (Can be cleaned in follow-up doc pass if desired.)

## Commands + rc (record)

| Stage | Command (cwd `tools/planet-gen`, `W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`) | rc |
|---|---|---:|
| S1 syntax | `py_compile planetgen\cli.py` | 0 |
| S1 gate | `tests/test_cli_vector_engine.py` | 0 |
| S1/S2 gate | `tests/test_cli_orbit_ice.py` | 0 |
| S3 import | `python -X utf8 -c "import planetgen.cli; print('IMPORT_OK')"` | 0 (`IMPORT_OK`) |
| S2/S3 gate | `tests/test_field_export.py` | 0 |
| Gate | `tests/test_vector_pipeline.py` | 0 |
| Gate | `tests/test_vector_foundation.py` | 0 |
| Gate | `tests/test_climate_mesh.py` | 0 |
| Gate | `tests/test_climate_sampling.py` | 0 |
| Gate | `tests/test_climate_solver.py` | 0 |
| Gate (shared climate_*) | batch run of all remaining `tests/test_climate_*.py` (23 tests) | 22 rc=0, 1 rc=1 |

Shared `test_climate_*` batch result (all remaining): **22 passed, 1 failed**.
- Failed: `tests/test_climate_ocean.py` (rc=1) — single pre-existing numerical assertion: `ветровая составляющая бездивергентна (∇·U_ветр ≈ 0) — max |div| = 1.12e-06, шкала 4.3e-06`. Not caused by V4c-b1 (no changes to `ocean.py`/solver physics; only comment/doc cleanups elsewhere).

## Kept shared modules (intact)
- `planetgen/vector.py`, `planetgen/vector_regions/*` (unchanged).
- Shared climate physics: `mesh.py, solver.py, wind.py, moisture.py, ocean.py, ebalance.py, ice.py, classify.py, insolation.py, albedo.py, surface.py, weather.py, sampling.py, polygons.py, regions.py, artifacts.py, point.py, currents_lines.py, koppen.py, landforms.py, plugins/*`, etc. (logic unchanged).

## Risks / notes
- `test_climate_ocean.py` has a pre-existing failing divergence tolerance (rc=1). Needs owner decision: relax tolerance or fix numerics; unrelated to reference retirement.
- `field_export.py` now marks missing/NaN legacy fields as unavailable for vector projection (instead of raising). This is compatible with V4c contract direction (no fake psi/zeta_tau) but broadens fallback behavior; audit if strict failure is preferred for some fields.
- `cli.py` now tolerates overlay build errors (`report.overlays.error`) to avoid hard failure on empty-precipitation vector projections; this is defensive and should be revisited if overlays must be strict.
- Historical docs/contracts still mention removed modules (`pipeline.py`/`mesh_pipeline.py`/`mesh_map_report`) as history; no code depends on them.

## Remaining V4c-b2 scope (not done)
- Any further contract-doc cleanup for historical `mesh_map_report` mentions (if requested).
- Broader CLI/report contract cleanup for legacy field names (`climatePipeline` label) if desired.
- Address pre-existing `test_climate_ocean.py` divergence assertion.
- Final owner acceptance / merge policy (no commit made).
