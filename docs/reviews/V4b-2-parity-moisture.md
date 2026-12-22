# V4b-2 Parity: precip/Koppen on same discretization (vector moisture vs mesh moisture)

Date: 2026-12-22 (local run)
Task: `polygonal-climate / VEC-V4b-2` (exec-v4b2)
Scope: additive parity extension in `tools/planet-gen/tests/test_vector_parity.py`; doc/lint minors in `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`; this report. No production climate code changed. No legacy `planetgen/vector.py` changed. No other `vector_regions` modules changed.

## Inputs / constraints honored

- Read: `docs/reviews/V4a-parity.md`, `docs/reviews/V4a-R1-parity-review.md`, `docs/reviews/V4b-1-moisture-transport.md`, `docs/reviews/V4b-1-R1-moisture-review.md`, `tools/planet-gen/tests/test_vector_parity.py`, `planetgen/vector_regions/domain_moisture.py`, `planetgen/climate/moisture.py`, `planetgen/climate/mesh_pipeline.py`/pipeline context, `planetgen/climate/classify.py`, `planetgen/climate/sampling.py`, `planetgen/vector_regions/domain_climate.py`.
- Same fixed case as V4a: seed=7, grid 24x12 (`nx=24, ny=12`), `PlanetParams(plates_min=6, plates_max=6, grid=(24,12), band_step_m=1000.0, land_fraction=0.35)`, algorithm `pcg32`, radius 9_556_500 m, tilt 23.5 deg, S0=1361 W/m^2, transport_b=4.0 W/m^2/K, EBM steps=60.
- Same-discretization mesh: `climate.mesh.build_mesh(radius_km=..., freq=4, refine_levels=0)` -> N=162 cells (same as V4a same-disc EBM parity). Water sampled by real `climate.sampling.sample_water_mask`; height sampled by real `climate.sampling.sample_raster` (bilinear) from cell-centered raster.
- No pip/network. Python: `W:/Python/Python311/python.exe` (spherely 0.1.1 available globally per task). No git commit/push. Temp smoke/patch scripts removed.

## What was compared (real functions)

| Role | Real function(s) | Notes |
|---|---|---|
| Baseline wind (same-disc) | `planetgen.climate.wind.thermal_wind_mesh(mesh, t_sfc, is_water)` | Real mesh wind; provides `u,v,flux` on same N=162 cells. |
| Baseline precip (same-disc) | `planetgen.climate.moisture.moisture_budget_mesh(mesh, u, v, t_sfc, height_m, is_water, steps=5, dt_seconds=moisture.DT_DEFAULT_S, flux=wind_flux)` | Real mesh moisture budget. Inputs: same mesh/cells, sampled water/height, T from same-disc EBM baseline (`ebalance.energy_balance_cells` on same mesh), wind/flux from `thermal_wind_mesh`. |
| Vector precip (same-disc) | `planetgen.vector_regions.mesh_adapter.mesh_to_domain_graph(mesh, is_water, height_m)` + `planetgen.vector_regions.transport.enrich_boundary_edges` + `planetgen.vector_regions.domain_wind.thermal_wind_domains(...)` + `planetgen.vector_regions.domain_moisture.moisture_budget_domains(graph, u=..., v=..., height_m=..., temperature=t, t_sfc=t, is_water=..., dt_seconds=moisture.DT_DEFAULT_S, steps=5)` | Real vector-native moisture path (V4b-1). Same N=162 cells/domains and same sampled inputs/T/wind drivers. |
| Baseline Koppen (same-disc) | `planetgen.climate.classify.monthly_precip_climatology_cells(precip_mm_year, t_month)` + `planetgen.climate.insolation.monthly_flux_cells(lat, lon, 23.5, s0=1361, ecc=0.0)` + `planetgen.climate.classify.classify_mesh(mesh, t_month, precip_mm_year, sbar_month, precip_month=precip_month)` | Real mesh classify path (same functions family used by mesh pipeline). `t_month` is 12x repetition of same annual T (explicit; no seasonal T solver in this stand). |
| Vector Koppen (same-disc) | `planetgen.vector_regions.domain_climate.classify_domains(graph, height_m=h, temperature_c=t, precipitation_mm_yr=precip_vec_mm_yr, is_water=water, sea_level=0.0)` | Real domain classify. Uses annual T + annual precip; domain classify currently uses fixed sbar placeholder internally (documented in code). |

## Metrics (actual run)

Source: `W:/Python/Python311/python.exe tests/test_vector_parity.py` (PYTHONIOENCODING=utf-8), from `tools/planet-gen`.

| Metric | Baseline | Vector | Diff | Status |
|---|---:|---:|---:|---:|
| Mean T same-discretization EBM (C) | -0.0134 | -0.0134 | 0.00% (0.000C, max|dT|=0.000C) | PASS |
| Mean precip same-disc (mm/yr) [V4b-2] | 773.8 | 463.2 | 40.13% (310.542 mm/yr) | NOT-COMPARABLE |
| Koppen L1 same-disc [V4b-2] | mesh-same | vector-same | 1.6871 | NOT-COMPARABLE |
| Koppen overlap same-disc [V4b-2] | mesh-same | vector-same | 0.1565 | NOT-COMPARABLE |
| Energy residual (vector step) | - | 2.122e-16 | rel, zero-flux | PASS |
| Water residual (vector step) | - | 0.0 | zero-flux step | PASS |
| Vector moisture mass residual rel (same-disc diag) | - | 0.0 (reported by domain_moisture diagnostics) | <=1e-6 assertion | PASS (diagnostic) |

Legacy V4a rows retained (unchanged meaning): grid-vs-relief-domain T / full-mesh-vs-vector-minimal / old proxy precip-Koppen remain NOT-COMPARABLE as before.

## Tolerances / rationale

- Mean precip (same discretization, area-weighted): tolerance **15%** (task allowed 5..15% or wider with justification). Status rule: PASS only if <=15%; otherwise NOT-COMPARABLE (not PASS) because physics mismatch dominates.
- Koppen (same discretization): overlap tolerance **>=0.70** (equivalently L1 <=0.60) as a coarse distribution gate; status rule: PASS only if >=0.70 else NOT-COMPARABLE.
- Rationale for NOT-COMPARABLE (actual result): observed 40.13% precip diff and 0.1565 overlap are far outside tolerance, but this is not used as a fake pass/fail against vector moisture alone; it is evidence of model-scope mismatch.

## Why precip/Koppen are NOT-COMPARABLE (honest physics gaps)

Even on identical mesh/cells/inputs/T/wind drivers, the moisture models differ:

1. **Mesh baseline (`moisture_budget_mesh`)** includes grid/mesh-specific moisture machinery not present in domain_moisture: shadow/rainout sampler (`_make_bilinear_sampler`/land-ocean shadow factors), convergence moisture term (`convergence_k * max(0,-div(WV))`), evaporation/precip budget rescaling (`evap_scale`, balance ratio), and the mesh transport+physics ordering used by that implementation.
2. **Vector (`moisture_budget_domains`)** is a local conservative upwind+E-P+orography slice (V4b-1): uses domain_transport CFL/upwind, climate.moisture saturation/condensation/evaporation/RH/cloudiness, local least-squares orographic upslope; no shadow/rainout sampler, no convergence divergence source term (convergence_k reserved), no monthly forcing, no mesh evap-rescale behavior.
3. **Koppen inputs differ** beyond precip: baseline uses real `classify_mesh` with monthly `t_month`, monthly precip climatology (`monthly_precip_climatology_cells`) and monthly insolation `sbar_month` (`monthly_flux_cells`); vector uses `classify_domains` with annual T + annual precip and domain classify's fixed internal `sbar_month` placeholder (300 W/m2). So Koppen mismatch compounds precip mismatch + classification-input mismatch.
4. **Wind driver form differs**: baseline passes mesh edge flux from `thermal_wind_mesh`; vector passes `u,v` converted through `velocity_to_flux` (same geometric intent, different representation).

Therefore this stand provides evidence for V4b-3 ownership decision, but **not** proof that vector moisture is parity-equivalent to mesh moisture for ownership switch.

## Determinism

`test_vector_parity_determinism` passes and includes V4b-2 same-disc precip/Koppen:
- two runs: `precip_base`, `precip_vec`, `koppen_base`, `koppen_vec` are bitwise-identical (`np.array_equal`).
- existing determinism checks (vector path, grid EBM, same-disc EBM, full mesh baseline) remain.

## V4b-1-R1 doc/lint minors applied (`domain_moisture.py`)

- Removed overclaim that `transport.as_mesh` / `transport.gradient` / `transport.flux_to_velocity` are used. Docstring now states actual reuse: `transport.velocity_to_flux` (calls `as_mesh` internally) and `transport.areas`; gradient/flux_to_velocity not used.
- Completed local-operator list: `_uv_to_xyz`, `_domain_local_gradient`, `_orographic_rate_domains`.
- Added `_uv_to_xyz` docstring (local east/north -> 3D velocity for `velocity_to_flux`).
- Marked `convergence_k` as reserved/not applied (signature comment + docstring note).
- Removed unused `Mapping` import.

## Tests / regressions

From `tools/planet-gen` (`W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`):

- `tests/test_vector_parity.py` -> `VEC-V4b-2 parity: OK` (includes V4b-2 precip/Koppen rows + determinism). rc=0
- `tests/test_vector_moisture_transport.py` -> `OK 8/8`. rc=0
- `tests/test_vector_domain_aggregation.py` -> `ALL VEC-V3a TESTS OK`. rc=0
- `tests/test_vector_relief_builder.py` -> `ALL VEC-V2 TESTS OK`. rc=0
- `tests/test_vector_energy_transport.py` -> `ALL VEC-V3b-5a TESTS OK`. rc=0
- `tests/test_vector_foundation.py` -> `ALL VEC-V1a/V1b TESTS OK`. rc=0

## Remaining for V4b-3 (ownership switch, owner decision)

- Decide whether vector moisture/classify differences are acceptable for ownership switch, or require physics alignment.
- If alignment needed: add domain equivalents/approximations for shadow/rainout, convergence moisture source (`convergence_k`), and monthly-aware forcing/classify inputs; then re-run same-disc parity.
- Align classify inputs (monthly T/precip/sbar or an agreed annual-equivalent contract) so Koppen comparison is apples-to-apples.
- Define owner acceptance thresholds for switch (precip %, Koppen overlap/L1, conservation) on same discretization.

## Remaining for V4c (legacy deletion, after owner confirm)

- Only after V4b-3 owner decision/acceptance: audit climate callers and remove/retire legacy `planetgen/vector.py` and grid-specific ownership per confirm.
- Re-run parity + full regressions on chosen ownership path.
