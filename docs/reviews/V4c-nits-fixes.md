# V4c-nits-fixes (micro-sweep, non-blocking)

- Slot: `exec-nits1` (team `polygonal-climate`)
- Model passport: `commandcode/glyph-cluster:free` (independent from reviewer `flint-v1.1:free`; no `gpt-oss-small`)
- Scope: only requested cosmetic/minor nits + characterizing tests. No git commit/push. No heavy parallel background.

## 1) overlays.py — dead `write_overlays` removed

- **Was:** `def write_overlays(...)` at `tools/planet-gen/planetgen/overlays.py:220-246` (after `build_manifest`, before `_is_color`). Wrote graticule + built/validated/wrote `maps/overlays.json`.
- **Proof of deadness:** grep `write_overlays` in `tools/planet-gen/**/*.py` = 0 definition/call/import references; only `tools/planet-gen/tests/test_vector_writers.py:100` mentioned it in a comment.
- **Change:** removed only `write_overlays` (surgical byte-range delete, kept file encoding/CRLF style untouched otherwise). No other helpers removed.
- **Kept (confirmed still used):** `build_manifest`, `validate_manifest`, `write_graticule_files`, `_sha256_file`, `_registry_entry`, `_is_color`, `_iter_sequences`, `_validate_layer_file` (used by `cli.py`/`field_export.py`/`temperature.py`/`wind.py`/tests; grep-confirmed). Also left unrelated pre-existing `mesh_mode == "polygon"` branches in `field_export.py:1011` and `state_export.py:833` untouched (see boundaries).
- **Comment updated:** `tools/planet-gen/tests/test_vector_writers.py:100` wording changed from "cli-level write_overlays(extra=[])..." to "a stale overlays-manifest rewrite..." (no behavior change).
- **Post-check:** grep `write_overlays` over `tools/planet-gen` (py+md) = only `docs/uml/planet-generation-activity.md:86` diagram label (doc/diagram text, not code; left as-is to avoid doc-scope creep) and no Python refs.

## 2) cache_store.py — stale docstring updated

- **Was:** `tools/planet-gen/planetgen/cache_store.py:1-6` said full climate is saved by `run_pipeline` as `climate_full`, old cache.pkl has only preview `climate` and is incompatible for export-only (honest error). Mentioned removed `run_pipeline` framing.
- **Now:** docstring states export-only uses `climate_full` from `cache.pkl`; preview-only cache without `climate_full` is incompatible (user error). Notes vector pipeline stores full climate in `cache.pkl` via `cache_pipeline_fields` / vector_result path.
- **Logic:** unchanged (only module docstring text).

## 3) vector_cli.py — vestigial `mesh_mode: "vector"` removed

- **Was:** `tools/planet-gen/planetgen/vector_regions/vector_cli.py:151` emitted `"mesh_mode": "vector"` in climate dict.
- **Now:** key removed; `"climate_engine": "vector"` remains (`:151` area).
- **Boundary honored:** did NOT touch polygon branches in `field_export.py:1011` / `state_export.py:833` / `climate/polygons.py:641-645` (they branch on `== "polygon"`, not on `vector`; kept modules with tests, out of micro-sweep).
- **Test fixture:** `tools/planet-gen/tests/test_cli_vector_engine.py:52` contained `"mesh_mode": "vector"` in minimal fixture; removed it (fixture only; no assertion depended on it). Test still passes.

## 4) world-sim node-grid elevation averaging test (b2b)

- **New test:** `tools/world-sim/tests/test_map_import_grid.py` (script-style, sys.path bootstrap like existing tests).
- **Covers:**
  - `2x2` node elevation -> `1x1` cell grid, value is average of 4 corners (`_elev_cell_grid`).
  - `5x7` node elevation -> `4x6` cell grid, spot/full checks = average of 4 corners.
  - `cell_grid_shape` priority: `state.grid` wins; else cell-field shape (`ocean_mask`) wins; else elevation shape fallback.
  - Wrong-shape elevation (not `ny,nx` and not `ny+1,nx+1`) -> defensive fallback returns default numeric grid (zeros) with no exception (`_numeric_grid` shape mismatch default).
  - Wrong-shape ocean mask -> characterized defensive fallback (no exception): `import_state_to_l1` and `build_chunk_plan` both detect mismatch and derive ocean from elevation `< 0` (characterized; not a logic change).
- **map_import logic:** NOT changed. Characterization confirmed by running against current code.

## 5) S1 non-gate (minimal)

- **(a) Annual thickness wrong-length characterization:** added `test_cli_projection_bad_annual_thickness_length_component_only` in `tools/planet-gen/tests/test_sea_ice_normalization.py`. Confirms current safe behavior: wrong-length annual `ice_thickness_annual` is skipped component-only; valid annual `ice_fraction_annual` remains projected (shape/value preserved), no exception, no silent resize.
- **(b) n_domains==0 graceful diag:** `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` sea-ice stage now guards `int(n) == 0` before calling `domain_ocean.sea_ice_fields_domains`; sets `_sea_ice_raw=None` and falls through to existing `no_sea_ice` diag (`enabled=True, fallback=no_sea_ice, n_domains=0, note=no ice_fraction_annual`). No exception, no fake ice block. Valid-path unchanged.
- **Not touched:** established-field generic proj resize helper in `vector_cli.py` (~36-52, pre-existing V4b-3b adapter behavior) left as-is.

## Commands + RC

All foreground, `W:\Python\Python311\python.exe`, `PYTHONIOENCODING=utf-8`.

Planet-gen (cwd `tools/planet-gen`):
- `python tests/test_vector_writers.py` -> RC 0 (`OK`)
- `python tests/test_cli_vector_engine.py` -> RC 0 (`Итого: все ок`)
- `python tests/test_field_export.py` -> RC 0 (`OK`, script-style 32/32 ok incl. F6/CLI checks)
- `python tests/test_vector_pipeline.py` -> RC 0 (`Ran 4 tests ... OK`, 25.8s)
- `python tests/test_sea_ice_normalization.py` -> RC 0 (`Itog: vse proshlo`, includes new bad-annual-thickness-len case)
- `python tests/test_vector_climate_export.py` -> RC 0 (`ALL VEC-V3b-4 TESTS OK`)
- `python tests/test_climate_polygons.py` -> RC 0 (`categorical ok / banded ok / write ok / clip ok / point ok`)
- `python tests/test_climate_weather_mesh.py` -> RC 0 (`Итог: все прошло`)

World-sim (cwd `tools/world-sim`, `PYTHONPATH=.`):
- `python tests/test_plan_export_contract.py` -> RC 0
- `python tests/test_map_l1_l3.py` -> RC 0
- `python tests/test_map_import_grid.py` -> RC 0 (new)
- `python tests/test_real_climate_e2e.py` -> NOT RUN (file not present in this worktree; requested "if quick")

Not run / not target: `tests/test_climate_ocean.py` (known pre-existing fail, explicitly out of scope).

## Not touched (by design)

- `ocean.py` / `tests/test_climate_ocean.py` (pre-existing fail, separate).
- `climate/ice.py` and other climate physics.
- Polygon branches in `field_export.py`, `state_export.py`, `climate/polygons.py` (kept modules/tests).
- Deleted `artifacts.py` / `currents_lines.py` (not restored).
- Live `regions/terrain_flow/point/mesh/polygons/vector.py`.
- External `Riftfall-Topology-Planet` module (read-only, not committed).
- world-sim `map_import` / `plan_export` logic (tests only; no bug forced a code change).
- `vector_cli` generic proj `np.resize` adapter (~36-52) left as-is.

## Risk / notes

- `docs/uml/planet-generation-activity.md:86` still contains the text `write_overlays` (diagram label). I did not edit it (doc outside requested py/test scope; no code impact). Can be renamed in a doc pass.
- `test_sea_ice_normalization.py` final summary line was normalized to ASCII-safe `Itog: vse proshlo` because the file contains mojibake-copied Cyrillic in nearby literals; test logic unchanged.
- `cache_store.py` keeps its original Russian comments below docstring; only the top docstring was replaced (UTF-8 text).
