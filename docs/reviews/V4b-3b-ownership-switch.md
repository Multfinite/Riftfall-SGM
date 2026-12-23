# V4b-3b Ownership switch (CLI default = vector)

Date: 2026-12-23 (local)
Task: `polygonal-climate / VEC-V4b-3b` (board `task_mxztahbh_0026_w7lmb5`, exec-v4b3b)
Scope: CLI ownership switch only. No legacy deletion (V4c). No physics changes. CLI adapter placed in new `vector_cli.py` (no touch to `vector_pipeline.py` per V4b-3a boundary).

## Decision / contract

- D1 (`docs/plans/vector-regions-design.md` §11): `vector-regions` is the target production climate semantics/target; `mesh/grid` are debug/reference, physical deletion only in V4 after gates/confirmation.
- V4a/V4b-2b status is `NOT-COMPARABLE` for coarse-domain parity metrics (documented in `docs/reviews/V4a-parity.md`, `docs/reviews/V4b-2b-moisture-parity.md`). This switch changes CLI ownership/default, not parity claims.

## What changed (real files/symbols)

### `tools/planet-gen/planetgen/cli.py`
- Added CLI arg `--climate-engine` (`auto|vector|mesh|grid`, default `None` -> resolves to `vector`).
  - `vector` / `auto` = domain/relief-anchored vector pipeline (DEFAULT).
  - `mesh` = reference/debug polygon mesh pipeline (legacy `run_pipeline` with `mesh_mode=polygon`).
  - `grid` = reference/debug raster grid pipeline (legacy `run_pipeline` with `mesh_mode=grid`).
- Kept `--climate-mesh polygon|grid` as deprecated reference subset (`default=None`).
  - Backward compat: if `--climate-mesh` is passed **without** `--climate-engine`, CLI selects reference engine (`grid` or `mesh`) and prints a warning. This preserves old explicit reference behavior.
  - Breaking/semantic change (documented): default without flags is now `vector` (was polygon mesh path via `--climate-mesh` default). Explicit old reference runs must pass `--climate-engine mesh|grid` (preferred) or legacy `--climate-mesh`.
- `generate(...)`: added `climate_engine` arg; resolves engine; includes `climateEngine` in inputs digest.
- Climate stage branch:
  - vector: calls `planetgen.vector_regions.vector_pipeline.run_pipeline_vector_cli(...)` (additive adapter; real `run_pipeline_vector` inside).
  - mesh/grid: calls existing `planetgen.climate.pipeline.run_pipeline(...)` unchanged.
- Report records ownership: `report["climateEngine"]` (`engine`, `meshMode`, default, legacy flag, note). Vector adds `report["climateVector"]` (pipeline/version/domain counts/projection note). Existing `climateMesh` block preserved for polygon reference runs.

### `tools/planet-gen/planetgen/vector_regions/vector_cli.py` (new, additive)
- Added `vector_result_to_cli_climate(...)`: adapter that projects domain-native `run_pipeline_vector()` output to grid-shaped CLI climate dict expected by existing artifact/state/budget code.
  - Projection: nearest domain centroid -> grid cell (deterministic). Labeled `NOT-COMPARABLE`/projection in diagnostics/provenance.
  - No physics changes; no existing stage modified.
- Added `run_pipeline_vector_cli(...)`: convenience wrapper (imports public `run_pipeline_vector` from `vector_pipeline.py`, then adapts). This is the CLI entrypoint. `vector_pipeline.py` was NOT modified (owned by parallel V4b-3a wave).

## How to run each mode

From `tools/planet-gen` (Windows Python 3.11 per task):

```powershell
# Default (vector, V4b-3b ownership default)
W:/Python/Python311/python.exe -m planetgen.cli --seed 0x5eed --out <dir> --export-fields none

# Explicit vector
W:/Python/Python311/python.exe -m planetgen.cli --seed 0x5eed --out <dir> --climate-engine vector --export-fields none

# Reference/debug polygon mesh (legacy path)
W:/Python/Python311/python.exe -m planetgen.cli --seed 0x5eed --out <dir> --climate-engine mesh --export-fields none

# Reference/debug raster grid (legacy path)
W:/Python/Python311/python.exe -m planetgen.cli --seed 0x5eed --out <dir> --climate-engine grid --export-fields none

# Legacy compat (deprecated): explicit old flag without --climate-engine selects reference mode + warning
W:/Python/Python311/python.exe -m planetgen.cli --seed 0x5eed --out <dir> --climate-mesh grid --export-fields none
```

## Tests

Environment: `W:/Python/Python311/python.exe` (Python 3.11.9), `PYTHONIOENCODING=utf-8`, cwd `tools/planet-gen`.

| Test | Command | Result |
|---|---|---|
| New CLI ownership switch (script-style) | `W:/Python/Python311/python.exe tests/test_cli_vector_engine.py` | PASS (all ok). Checks: help shows modes/default/deprecated; default generate() calls vector branch (monkeypatch) and not mesh pipeline; report has `climateEngine.engine==vector` and `climateVector`; explicit `mesh`/`grid` call reference pipeline with expected mesh_mode; legacy `--climate-mesh grid` without engine selects reference grid (warning); `--dump-params` rc=0. |
| Existing CLI orbit/ice (script-style) | `W:/Python/Python311/python.exe tests/test_cli_orbit_ice.py` | PASS (`Итого: все ок`). |

Notes:
- No pytest in this Python env (`python -m pytest` unavailable); script-style tests were run directly (consistent with existing `test_cli_orbit_ice.py`).
- No full heavy end-to-end climate generation was run in this task (only monkeypatched generate paths + existing script tests) to keep scope/budget bounded.

## Guardrails respected

- No legacy code deleted.
- No physics modules changed (`climate/*` physics, solver/mesh/grid operators untouched).
- `planetgen/vector.py` not touched.
- Existing `vector_regions` stage modules not modified; only additive adapter/wrapper added in `vector_pipeline.py`.
- No git commit/push. No pip/network. No recursive `Get-ChildItem` over `Q:/`.

## V4c deletion candidates (only after V4 gates/confirmation)

Do **not** delete now. Candidates for V4c review after parity/gates/owner confirmation:

- CLI legacy reference wiring in `planetgen/cli.py`: `--climate-mesh` flag, `climate_engine` reference branches (`mesh`/`grid`) and related mesh/grid arg plumbing once vector artifacts are fully native.
- Legacy climate pipelines/adapters kept as reference: `planetgen/climate/pipeline.py` grid path usage, `planetgen/climate/mesh_pipeline.py` mesh path usage, `planetgen/climate/mesh_grid_compat`-era compatibility paths if still present/used.
- Grid/mesh-only artifact compatibility projections once vector-native export/state contracts are accepted (including nearest-centroid CLI adapter in `vector_pipeline.py`, if replaced by native domain artifact writer).
- Reference debug-only mesh/grid tests/artifacts/docs after replacement by vector-native equivalents.

V4c must be a separate, explicitly approved cleanup pass; D1 requires physical removal only after V4 gates/confirmation.
