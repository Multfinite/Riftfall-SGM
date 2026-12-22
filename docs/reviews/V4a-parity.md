# V4a Parity (vector climate path vs mesh/grid baseline)

Date: 2026-12-22 (local run)
Task: `polygonal-climate / VEC-V4a parity stand` (board `task_mxyvla0i_001b_t9hky8`)
Author: exec-v4a2 (team `polygonal-climate`)

## Scope / constraints

- New artifacts only: `tools/planet-gen/tests/test_vector_parity.py`, `docs/reviews/V4a-parity.md`.
- No changes to production climate (`mesh/solver/wind/moisture/ocean/mesh_pipeline/sampling/regions/polygons/field/hydro/isobands/ebalance.py/ice.py`), no changes to legacy `planetgen/vector.py`, no changes to existing `vector_regions` modules/tests.
- No commit/push. No pip/network.

## What was compared (real functions, file:symbol)

Fixed deterministic inputs (same for all paths): `planetgen.field.solve_planet` (seed=7, 360x180, `PlanetParams(plates_min=6, plates_max=6, grid=(24,12), band_step_m=1000.0, land_fraction=0.35)`, algorithm `pcg32`), radius `R=9_556_500 m`, tilt `23.5°`, `S0=1361 W/m^2`, `transport_b=4.0 W/m^2/K`, `steps_eb=60`.

| Role | Real function(s) | Notes |
|---|---|---|
| Full mesh/grid baseline (context) | `planetgen.climate.mesh_pipeline.run_pipeline_mesh` | mesh freq=8, refine_levels=0, steps_moisture=5, steps_energy_balance=60, steps_ocean=5. Full coupled pipeline (albedo/EBM/moisture/ocean/wind/classify/weather). |
| Comparable EBM baseline (grid) | `planetgen.climate.insolation.annual_flux_cells`, `planetgen.climate.albedo.albedo_cells`, `planetgen.climate.ebalance.energy_balance_cells` | Regular 24x12 grid centers/areas, same insolation/albedo/water/radius/transport/B/steps. |
| Comparable EBM baseline (same discretization) | same as above on mesh cells + `planetgen.climate.sampling.mesh_center_latlon`, `planetgen.climate.sampling.sample_water_mask` | Same 162-cell mesh (`planetgen.climate.mesh.build_mesh`, freq=4). |
| Vector path (domain graph / relief) | `planetgen.vector_regions.relief_builder.build_relief_domain_graph` -> `planetgen.vector_regions.transport.enrich_boundary_edges` -> `planetgen.vector_regions.domain_aggregation.sample_inputs_to_domains` -> `planetgen.vector_regions.domain_energy.energy_balance_domains` -> `planetgen.vector_regions.domain_wind.thermal_wind_domains` -> `planetgen.vector_regions.domain_ocean.ocean_circulation_domains` -> `planetgen.vector_regions.domain_transport.water_transport_step` -> `planetgen.vector_regions.domain_climate.classify_domains` | Minimal comparable vector path; no vector moisture/precip transport exists. |
| Same-discretization vector wrapper | `planetgen.vector_regions.mesh_adapter.mesh_to_domain_graph` + `domain_energy.energy_balance_domains` | Isolates vector domain-energy wrapper on identical mesh cells/inputs. |

## Metrics (actual run)

Source: `tools/planet-gen/tests/test_vector_parity.py` (`python tests/test_vector_parity.py`, `PYTHONIOENCODING=utf-8`).

| Metric | Baseline | Vector | Diff | Status |
|---|---:|---:|---:|---:|
| Mean T same-discretization EBM (C) | -0.0134 | -0.0134 | 0.00% (0.000C, max|dT|=0.000C), N=162 | PASS |
| Mean T grid EBM (C) | -0.1433 | -8.2131 | 5631.62% (8.070C) | NOT-COMPARABLE |
| Mean T full mesh (C, ctx) | 38.2443 | -8.2131 | 121.48% | NOT-COMPARABLE |
| Mean precip (mm/yr) | 79.7160 | 698.6 (proxy) | 776.37% | NOT-COMPARABLE |
| Köppen L1 distance | mesh-full | vector-proxy-precip | 1.8972 | NOT-COMPARABLE |
| Köppen overlap | mesh-full | vector-proxy-precip | 0.0514 | NOT-COMPARABLE |
| Energy residual (mesh full) | NOT-COMPARABLE (no single-step residual exposed) | - | - | NOT-COMPARABLE |
| Energy residual (vector step) | - | 2.122e-16 (rel, zero-flux) | rel, zero-flux | PASS |
| Water balance (mesh full) | 0.0000 | - | ratio | INFO |
| Water residual (vector step) | - | 0.0000 | zero-flux step | PASS |
| Area rel err vs 4πR² (mesh) | 2.178e-16 | - | 2.178e-16 | PASS |
| Area rel err vs 4πR² (grid) | 0.0000 | - | 0.0000 | PASS |
| Area rel err vs 4πR² (vector) | - | 0.0000 | 0.0000 | PASS |
| Cell/domain count | mesh=642 grid=288 | 5 | vec-grid=-283 | INFO |
| Water fraction | grid=0.6690 | vec=0.6620 | 0.0070 | INFO |

## Tolerances / rationale

- Mean T (same discretization, comparable): PASS if <=15% or <=2.0C absolute. Actual 0.00% / 0.000C (max|dT|=0.000C) on 162 identical mesh cells. This is the apples-to-apples EBM parity.
- Mean T (grid 288 cells vs 5 relief domains): **NOT-COMPARABLE**. `relief_builder.build_relief_domain_graph` on 24x12 produces 5 coarse semantic relief domains; grid EBM uses 288 equal-area latitude-band cells. Different discretization dominates the mean (and changes pole/equator averaging). Not fudged.
- Mean T (full mesh pipeline vs vector EBM): **NOT-COMPARABLE**. Full pipeline includes albedo-feedback passes, moisture, ocean, wind coupling, seasonal/surface corrections; vector path is EBM+wind+ocean+transport minimal with fixed alpha.
- Precip: **NOT-COMPARABLE**. Vector path has no moisture/precip transport; test passes a documented constant proxy (`800/500 mm/yr` by water flag) only so `domain_climate.classify_domains` can run.
- Köppen distribution: **NOT-COMPARABLE** for same reason (proxy precip + 5-domain coarse partition vs full mesh moisture+monthly precip classify). Reported as L1/overlap for visibility.
- Energy/water conservation: vector zero-flux transport steps (`domain_energy.energy_transport_step`, `domain_transport.water_transport_step`) must conserve mass/energy to machine precision (relative <=1e-9). Actual: energy rel 2.122e-16, water 0.0.
- Area: `Σ area ≈ 4πR²` relative error <=1e-5 for mesh/grid/vector.
- Determinism: two runs bitwise-identical for vector t/water/koppen and for grid EBM t and full mesh t/koppen.

## Pass / fail summary

- PASS: same-discretization mean T parity (0.00%); vector energy conservation residual (2.122e-16 rel); vector water conservation residual (0.0); area sums vs 4πR² (mesh/grid/vector); determinism.
- INFO: mesh full water balance ratio (0.0000); domain/cell counts; water-fraction delta (0.007 grid vs vector relief domains).
- NOT-COMPARABLE (reasoned): grid-vs-relief-domain mean T (discretization mismatch 288 vs 5); full mesh pipeline mean T vs vector minimal path (different physics scope); precip mean/distribution (no vector moisture transport; proxy only); Köppen L1/overlap (proxy precip + coarse partition); mesh full energy single-step residual (not exposed by pipeline).

## What remains

### V4b (ownership switch, owner decision)
- Decide ownership switch from mesh/grid climate path to vector-first domain path.
- Provide vector-native moisture/precip transport (or agreed equivalent) so precip/Köppen can be compared apples-to-apples.
- Provide comparable discretization/aggregation policy (mesh-adapter parity or domain partition aligned to baseline cell count) for global mean T/precip.
- Define acceptance thresholds for switched ownership (mean T %, precip %, Köppen overlap) on same discretization.

### V4c (audit / legacy removal, owner confirm)
- After V4b acceptance: audit all climate callers and remove/retire legacy `planetgen/vector.py` and grid-specific ownership per owner confirmation.
- Re-run parity + full regressions on the chosen ownership path; update invariants/gates.

## Regressions

Run from `tools/planet-gen` with `W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8` (see task log / test output). Required: `test_vector_foundation`, `test_vector_relief_builder`, `test_vector_domain_aggregation`, `test_vector_energy_transport`, `test_vector_wind_transport`, `test_vector_ocean_transport`, `test_vector_water_transport`, `test_vector_transport_bridge`.
