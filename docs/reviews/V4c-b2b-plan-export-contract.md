# V4c-b2b - Plan export contract alignment (world-sim -> Riftfall-Topology-Planet)

Model passport: `commandcode/beam-contributor:free` (large-context coding executor;
chosen for b2b multi-file contract migration + test iteration; gpt-oss-120b-small
was rejected after V4c-b2a-F1 context exhaustion / false all-pass report).

## 0. Scope

- Additive only. No climate physics changes. No Java edited, no commits.
- Files changed:
  - `tools/world-sim/worldsim/map_import.py` (cell-grid handling + null-safe field reads)
  - `tools/world-sim/worldsim/plan_export.py` (cell-grid sizing)
  - `tools/world-sim/tests/test_map_l1_l3.py` (sea_ice fixture shape corrected to 4x6)
  - `tools/world-sim/tests/test_plan_export_contract.py` (new)

## 1. Exact mod contract (PlanSource.java, read-only)

File: `../Riftfall-Topology-Planet/src/main/java/com/multfinite/riftfall/topology/PlanSource.java`

- `read(cx,cz)` ~72-95: file `config/riftfall_topology/plans/<worldId>/c<cx>_<cz>.json`;
  top-level `fields` object; schema `planet.map-plan-l2/1`.
- Required 16x16: `elevation_m` (float[][]), `ocean_mask`, `river_mask` (mask: >0.5 true;
  null element false; missing array all false). `grid()` ~144, `mask()` ~176.
- Optional int 16x16: `surface_class`, `koppen`, `biome_id`. `surfaceGrid()` ~157 fills -1 on null,
  but a JSON-null *array* throws IllegalStateException -> outer catch ~92 -> Optional.empty()
  -> procedural fallback. So: valid int array or absent key; never JSON null inside.
- `sea_ice_fraction`: float 16x16, 0..1. ~89-90: absent or JsonNull -> ice=null (no ice, not an error).
  `SgmChunkGenerator` ~141-146 places SEA_ICE only when iceFraction>0.5 and water present.
  PlanSource reads flat `fields.sea_ice_fraction` (not nested). Comment in SgmChunkGenerator about
  cryosphere/planet.sea-ice/1 refers to world-sim state layer, not plan JSON nesting.
- Extra fields ignored. `world.json`: schema `planet.map-plans/1`, keys
  schema/worldId/widthChunks/heightChunks/sourceDataVersion/projectionVersion/epoch/deltaWatermark/
  planCount/filePattern already match `plan_export.py` meta ~43-56.

## 2. Current emitter

- `tools/world-sim/worldsim/plan_export.py`: `export_plans(state,out_dir,...)` drives
  `import_state_to_l1` + `build_chunk_plan` per chunk, writes `c<cx>_<cz>.json` + `world.json`.
- `tools/world-sim/worldsim/map_import.py`: `import_state_to_l1`, `build_chunk_plan` (the main work file),
  `_sample_continuous`/`_sample_nearest`, `_numeric_grid`/`_numeric_grid_raw`, `cell_grid_shape` (new),
  `_elev_cell_grid` (new).

## 3. Gap matrix

| Mod field | world-sim state source | Previous emission | Status now |
|---|---|---|---|
| elevation_m (float 16x16) | static.elevation_m (node grid ny+1,nx+1) | cell grid wrong size (ny+1 x nx+1 chunks); elevation treated as cells | FIXED: cell_grid_shape + node->cell averaging; now ny x nx chunks |
| ocean_mask (mask) | static.ocean_mask (ny,nx) | raw grid, no shape guard; size mismatch with node-grid elevation | FIXED: shape-validated, fallback |
| river_mask (mask) | static.hydrosphere.river_mask (ny,nx) | same | FIXED |
| surface_class (int 16x16) | computed from koppen group (no state field) | always int array | OK (unchanged) |
| koppen (int 16x16) | diagnostic.climate.koppen (ny,nx) | -1 (shape mismatch vs node-grid elevation) | FIXED: now real values |
| biome_id (int 16x16) | diagnostic.climate.biome_id (ny,nx) | -1 (same) | FIXED |
| sea_ice_fraction (float 16x16) | initial.cryosphere.sea_ice_fraction (ny,nx) | present but on wrong-sized grid; now correctly sized | FIXED sizing; null when absent |
| ice_bridge_mask / flow_mask | initial.cryosphere.* (ny,nx) | present on wrong-sized grid | FIXED sizing |
| world.json | plan_export meta | correct schema/keys | unchanged |

## 4. Sea-ice finding (b) - honest unavailable gap

- `vector_regions/vector_cli.py:127`: climate dict is built with `"climate": {"orbit": {}, "ice": None}`.
  `run_pipeline_vector` (vector_pipeline.py) never calls `domain_ocean.sea_ice_fields_domains` /
  `ice_fraction_domains` (grep: no callers in the pipeline). So no real vector sea-ice field
  end-to-end.
- `state_export.py:801-824`: when `climate["ice"]` is None, `sea_ice` stays None then falls back to a
  temperature proxy (`np.where(water>0, clip((-2-t)/10), 0)`) with `sea_ice_proxy=True`.
  So `cryosphere.sea_ice_fraction` is emitted as a proxy, not real sea-ice physics.
- `field_export.py` marks `ice.*` unavailable when `climate["ice"]` is None (V4c-b1-F1 B1).
- Therefore this wave is case (b): no real vector sea-ice field exists end-to-end. We did NOT add
  physics or fabricate ice in plan export; `map_import.build_chunk_plan` only propagates
  `initial.cryosphere.sea_ice_fraction` when a shape-valid grid exists, else `None` (mod-safe).
  The proxy remains state_export's existing behavior; plan's sea_ice_fraction reflects it
  (proxy=True in source state). Documented as known honest gap, not a blocker, analogous to
  ICE-unavailable semantics in V4c-b1-F1.

Evidence file:line:
- `tools/planet-gen/planetgen/vector_regions/vector_cli.py:120-128` (ice=None)
- `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py` (no sea_ice calls)
- `tools/planet-gen/planetgen/state_export.py:801-824` (proxy fallback)
- `tools/planet-gen/planetgen/domain_ocean.py:578-660` (hooks exist but unwired)

## 5. Changed files and before/after

- `tools/world-sim/worldsim/map_import.py`:
  - added `cell_grid_shape()` (uses state.grid nx/ny or a cell-based field) and `_elev_cell_grid()`
    (averages 4 corner nodes when elevation is (ny+1,nx+1)).
  - `import_state_to_l1` and `build_chunk_plan` now size the chunk grid from cell dimensions,
    not elevation node dimensions.
  - field reads are shape-validated (temp/ocean/river/ice/bridge/flow) to avoid out-of-range
    sampling and fabrication.
- `tools/world-sim/worldsim/plan_export.py`:
  - `export_plans` derives ny,nx via `cell_grid_shape` instead of `len(elev_g)`.
- `tools/world-sim/tests/test_map_l1_l3.py`:
  - corrected sea_ice/bridge/flow fixture grids from 2x3 to 4x6 (matching the 4x6 state).
- `tools/world-sim/tests/test_plan_export_contract.py` (new):
  - synthetic state with ice: 16x16 fields, int grids, float sea_ice propagated.
  - synthetic state without ice: sea_ice_fraction null/absent, int grids valid, no null cells.
  - synthetic state without climate ids: koppen/biome absent-or-int, surface_class int.

## 6. Tests run (foreground, PYTHONIOENCODING=utf-8, W:\Python\Python311\python.exe)

| cwd | command | rc |
|---|---|---:|
| tools/world-sim | `python tests/test_map_l1_l3.py` | 0 |
| tools/world-sim | `python tests/test_plan_export_contract.py` | 0 |
| tools/world-sim | `python tests/test_real_climate_gen_to_sim_e2e.py` | 0 |
| tools/world-sim | real vector state -> export_plans smoke (12x6, koppen/biome populated, sea_ice present) | 0 |

## 7. Mod not edited

- `Riftfall-Topology-Planet` was read-only for contract verification. No files modified there,
  no commits. Java contract confirmed: PlanSource reads flat `fields.sea_ice_fraction`,
  16x16, float, absent/null safe. No Java change expected or made.

## 8. Deferred

- Wiring real vector sea-ice (V3b-5d hooks) into `vector_pipeline` / `state_export` is out of
  scope (physics change); tracked as known gap (b).
- ice_bridge_mask / flow_mask consumption by mod is future (mod ignores them today).
- Visualization/wind-grid consumers untouched.

## V4c-b2b-R1 review (независимая проверка 354a05a)

Verdict: **pass**.

Required line (для pass):
`V4c-b2b plan export contract ACCEPTED (real vector sea-ice wiring and b2c writer retirement remain).`

### Проверено

- Контракт мода (read-only): `PlanSource.java:72-95` читает `elevation_m`/`ocean_mask`/`river_mask` через `grid()`/`mask()` (16x16, mask: >0.5), `surface_class`/`koppen`/`biome_id` через `surfaceGrid` (~144-190; отсутствие ключа или null-строка -> -1 без throw); `sea_ice_fraction` (flat) absent/JsonNull -> ice=null (~89-90); `SgmChunkGenerator.java:141-146` ставит SEA_ICE только ice>0.5 && вода. `git -C ../Riftfall-Topology-Planet status --porcelain` — пусто (мод не редактирован).
- node->cell: `cell_grid_shape` priority (state.grid nx/ny -> cell-поля ocean_mask/land_mask/river_mask/koppen/biome_id -> shape elevation); `_elev_cell_grid` для (ny+1,nx+1) усредняет 4 угла (проверено: node 2x2 -> среднее 4 углов = 4.0; без state.grid, ocean_mask 4x6 -> cell (4,6)); (ny,nx) используется как есть; иначе numeric fallback.
- Shape-валидация temp/ocean/river/ice/bridge/flow: несовпавшие формы отбрасываются (temp/ice/bridge -> None; ocean -> fallback по elev<0 в `import_state_to_l1`, по height<0 в `build_chunk_plan`); отсутствие/несовпадение полей не бросает исключений (проверено минимальный state без ocean/temp/ice/koppen).
- Sea-ice proxy честен: `state_export.py:801-824,928` помечает `proxy: true` для температурной прокси; `map_import` распространяет только shape-валидный `initial.cryosphere.sea_ice_fraction` в плоский `fields.sea_ice_fraction`; иначе `sea_ice_fraction: null` (mod -> ice=null). Вектор ice отсутствует (`vector_cli.py:127` `"ice": None`) — не новая фабрикация.
- Эмиссия: `elevation_m`/`ocean_mask`/`river_mask` всегда 16x16; `surface_class`/`koppen`/`biome_id` int 16x16 (koppen/biome -1 заполняет мод); `sea_ice_fraction` 16x16 float без null или null; extras (`surface_temp_c`, `ice_bridge_mask`, `flow_mask`, `sampling`) игнорируются модом (PlanSource.read их не читает).
- Фикстура test_map_l1_l3 (sea_ice/bridge/flow 2x3 -> 4x6) соответствует state 4x6; ice/bridge/flow теперь распространяются (раньше shape mismatch -> None).
- Тесты rc=0: `tests/test_plan_export_contract.py`, `tests/test_map_l1_l3.py`, `tests/test_real_climate_gen_to_sim_e2e.py`, `tests/test_cli_gen_to_sim_smoke.py`.

### Миноры

1. Авто-тест node-grid (ny+1) -> (ny,nx) усреднения отсутствует (синтетика тестов cell-grid); проверено вручную.
2. Wrong-shaped elevation молча заменяется сеткой из default (0.0) через numeric fallback (не ошибка).
3. Wrong-shaped ocean молча отбрасывается, ocean = elev<0 (fallback), т.е. реальные данные не теряются, но не восстанавливаются.
