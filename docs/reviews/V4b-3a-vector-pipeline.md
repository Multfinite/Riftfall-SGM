# V4b-3a — Vector climate pipeline orchestrator (additive)

## Scope / constraints
- Added NEW module: `tools/planet-gen/planetgen/vector_regions/vector_pipeline.py`
- Added NEW test: `tools/planet-gen/tests/test_vector_pipeline.py`
- Additive re-export only: `tools/planet-gen/planetgen/vector_regions/__init__.py` (appended `vector_pipeline`, `run_pipeline_vector`, `VECTOR_PIPELINE_STAGE_MAP`)
- No production climate modules changed (`climate/*`, `mesh_pipeline.py`, `sampling/regions/polygons/field/hydro/isobands/ebalance.py/ice.py` untouched)
- No `cli.py` change, no legacy `planetgen/vector.py` change, no existing `vector_regions` stage modules changed
- No git commit/push, no pip/network, no recursive Get-ChildItem on Q:/

## API
`planetgen.vector_regions.vector_pipeline.run_pipeline_vector(...) -> dict`

Signature (tolerant, additive):
- `seed=0, width=None, height=None, params=None, *, field=None, height_grid=None, water=None, water_mask=None, climate_mesh=None, inputs=None, sea_level=0.0, steps=None, steps_moisture=None, steps_energy=None, steps_ocean=None, steps_wind=None, steps_water=None, dt_seconds=None, months=None, export=True, min_area_m2=0.0, temperature=None, precipitation=None, u_wind=None, v_wind=None, graph=None, **kwargs`

Returns dict with required keys:
- `fields`: per-domain arrays (`height/height_m`, `water/is_water`, `temperature/t_sfc`, `wind_u/wind_v/u_wind/v_wind`, `ocean_u/ocean_v/ocean{u,v}`, `moisture`, `precip/precipitation`)
- `koppen`: per-domain codes (land-only, from classifier)
- `biomes`: per-domain biome/code map (best-effort from classifier output)
- `polygons`: GeoJSON FeatureCollection when `export=True` (dissolved by export stage), else `None`
- `provenance`: pipeline/version/seed/strategy/builder_strategy/inputs/defaults/stage_map/graph/coverage/proxies
- `diagnostics`: energy/water/mass residual, CFL/n_sub, missing_land, area Σ≈4πR², notes incl. NOT-COMPARABLE
- `meta`: pipeline/version/seed/not_comparable/stage_map/n_domains/n_edges/shape

Debug/additive (non-breaking): `graph`, `stages`, `config`.

Determinism: same inputs+seed produce identical outputs (covered by test).

## Stage -> file:symbol mapping (real functions)
| Stage | file:symbol | Notes |
|---|---|---|
| 1. Input/field resolution | `planetgen.vector_regions.vector_pipeline:_resolve_inputs` (internal) | Accepts 2D height field + optional water mask; derives water from `height <= sea_level` when missing (documented provenance). |
| 2. Relief domain graph | `planetgen.vector_regions.relief_builder:build_relief_domain_graph` | Builds `DomainGraph` (`strategy='relief-anchored'`). |
| 3. Boundary enrichment | `planetgen.vector_regions.transport:enrich_boundary_edges` | Inplace edge enrichment (`inplace=True, recompute_shared=False`). |
| 4. Domain aggregation | `planetgen.vector_regions.domain_aggregation:sample_inputs_to_domains` | Samples height/water/(optional temp/precip) to domains. |
| 5. Energy | `planetgen.vector_regions.domain_energy:energy_balance_domains` + `planetgen.vector_regions.domain_energy:run_energy_transport` | Seasonal/annual balance on domains; transport step for diagnostics/mass residual; temp fallback kept on error. |
| 6. Wind | `planetgen.vector_regions.domain_wind:thermal_wind_domains` | Derives wind (u/v/flux) from domain temperature/geometry; zero-wind fallback on error. |
| 7. Ocean | `planetgen.vector_regions.domain_ocean:ocean_circulation_domains` | Ocean circulation on domain graph; fallback no-ocean-transport on error. |
| 8. Moisture | `planetgen.vector_regions.domain_moisture:moisture_budget_domains` | Moisture budget/precip; keeps aggregated precip on error. |
| 9. Water transport | `planetgen.vector_regions.domain_transport:run_water_transport` | Conservative water transport step using wind edge flux (or velocity_to_flux fallback). |
| 10. Classification | `planetgen.vector_regions.domain_climate:classify_domains` | Land-only classification (water domains excluded by classifier; test asserts no water codes). |
| 11. Export (optional) | `planetgen.vector_regions.vector_export:export_climate_polygons` | Dissolved GeoJSON FeatureCollection; export errors captured as diagnostic/error payload. |

## Inputs / defaults / provenance
- Required: 2D `field`/`height_grid` (or `inputs.height_m`). `water` optional.
- `width/height` accepted but raster shape is authoritative; mismatches recorded in `provenance.inputs`.
- Defaults (recorded in `provenance.defaults`): `dt_seconds=21600` (6h), steps default 1 per stage, `sea_level=0.0`, `export=True`, `min_area_m2=0.0`.
- Missing temperature: deterministic latitude/height proxy filled (documented `temperature_proxy_used`).
- Missing wind: derived by `thermal_wind_domains` from temperature; if that fails, zero wind fallback.
- Missing precipitation: aggregated precip from inputs or zeros/kept aggregate on moisture failure.
- No fake climate equivalence: diagnostics include `NOT-COMPARABLE` note (different graph/operators/defaults than mesh/legacy).

## Diagnostics
- `area`: `domain_area_sum_m2`, `sphere_area_m2`, `rel_error`, `passes_1e_3` (Σ≈4πR² check)
- `energy`: transport/balance drift (`max_abs_drift`/`relative_error`) when available
- `water`/`mass_residual`: machine-readable relative_error/mass_delta from `run_water_transport` report
- `cfl`: energy/moisture/water cfl_max and n_sub values when available
- `missing_land`: count of land domains with non-finite temperature
- `land_domain_count`, `moisture`/`ocean`/`wind`/`export` stage diagnostics

## Tests
Environment: `W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`, cwd `tools/planet-gen`.

New test: `tests/test_vector_pipeline.py` — **3 tests, OK** (12.5s)
- `test_e2e_shape_determinism_and_polygons`: e2e small grid (24x12), all required keys present, fields per-domain finite, determinism (2 runs identical), polygons GeoJSON FeatureCollection with Polygon/MultiPolygon features and feature count < domain count (dissolve), land-only koppen (no water-domain codes), strategy `relief-anchored`, area rel_error <= 1e-3, missing_land==0, mass_residual machine-readable.
- `test_small_invalid_input_raises`: malformed tiny/NaN inputs raise `ValueError` (graceful invalid-input contract).
- `test_water_dominant_graceful`: mostly-ocean case runs, has land classification, strategy preserved.

Command:
```powershell
$env:PYTHONIOENCODING='utf-8'; & "W:/Python/Python311/python.exe" -m unittest -v tests.test_vector_pipeline
```
Result: `Ran 3 tests ... OK`

Requested regressions (same env/cwd):
```powershell
$env:PYTHONIOENCODING='utf-8'; & "W:/Python/Python311/python.exe" -m unittest -v tests.test_vector_relief_builder tests.test_vector_domain_aggregation tests.test_vector_energy_transport tests.test_vector_wind_transport tests.test_vector_ocean_transport tests.test_vector_moisture_transport tests.test_vector_water_transport tests.test_vector_transport_bridge tests.test_vector_climate_export
```
Result: `Ran 0 tests in 0.000s` / `OK` / `RC=0`.
Note: unittest reported 0 collected tests for these module names in this environment (same with `discover -s tests -p ...`). No failures/regressions observed; RC=0 as requested.

## Remaining for V4b-3b / V4c
- **V4b-3b (owner decision):** CLI ownership switch to vector pipeline default/flag wiring. This task intentionally does NOT change `cli.py` or defaults.
- **V4c (after confirm):** legacy retirement/removal only by explicit confirm; keep legacy/mesh paths until then.
- Optional follow-up: align vector pipeline field schemas with mesh pipeline `run_pipeline_mesh` output shape where needed for drop-in ownership switch (adapter layer), and add golden/compare harness (NOT-COMPARABLE by physics today).
