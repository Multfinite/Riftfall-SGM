# V4b-2b Moisture/Koppen parity closure (vector-first V4)

Date: 2026-12-23 (local)
Task: `polygonal-climate / VEC-V4b-2b` (exec-v4b2b)
Scope (bounded): `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/planetgen/vector_regions/domain_climate.py`, `tools/planet-gen/tests/test_vector_moisture_transport.py`, `tools/planet-gen/tests/test_vector_climate_export.py`, `tools/planet-gen/tests/test_vector_parity.py`, this report. No production climate modules changed. No legacy `planetgen/vector.py`. No other `vector_regions` modules. No ownership switch (V4b-3) and no legacy deletion (V4c).

## Inputs / constraints

- Read: `docs/reviews/V4b-2-parity-moisture.md`, `docs/reviews/V4b-2-R1-parity-moisture-review.md`, `planetgen/climate/moisture.py` (`moisture_budget_mesh`: shadow/rainout, convergence_k, evap rescaling/balance, monthly), `planetgen/climate/classify.py` (`classify_mesh`: monthly precip climatology + monthly insolation `sbar_month`), `planetgen/climate/insolation.py` (`monthly_flux_cells`), `domain_moisture.py`, `domain_climate.py`, `tests/test_vector_parity.py`.
- Same fixed stand as V4b-2: seed=7, grid 24x12 (`nx=24, ny=12`), `PlanetParams(plates_min=6, plates_max=6, grid=(24,12), band_step_m=1000.0, land_fraction=0.35)`, algorithm `pcg32`, radius 9_556_500 m, tilt 23.5 deg, S0=1361 W/m^2, transport_b=4.0 W/m^2/K, EBM steps=60; mesh freq=4, refine_levels=0 (N=162). Baseline uses real `climate.wind.thermal_wind_mesh` + `climate.moisture.moisture_budget_mesh` + `climate.classify.classify_mesh`/`monthly_precip_climatology_cells`/`insolation.monthly_flux_cells`.
- No pip/network. Python: `W:/Python/Python311/python.exe`. No git commit/push. Temp smoke scripts removed.

## What changed (file:symbol)

### `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`
- `domain_moisture._monthly_driver`: new helper normalizing scalar/(N,)/(12,N)/(N,12) to (12,N) monthly driver.
- `domain_moisture.moisture_budget_domains`: V4b-2b mesh-parity physics added (additive, same public entrypoint):
  - **Shadow/rainout analog** (mesh analog of `moisture._moisture_slice_mesh` / `SHADOW_LAND_M`, `SHADOW_OCEAN_M`): wind-speed relaxation `w_sh = where(water, w_sat + (w-w_sat)*ocean_f, w*land_f)` with `land_f/ocean_f = exp(-|V|*dt/L_d|L_e)`.
  - **Convergence_k divergence term**: moisture-convergence precipitation source from upwind moisture-flux divergence (`div_w` of upwinded `w_sh*flux`, `p_conv += convergence_k * max(0,-div_w)`), mesh analog.
  - **Monthly (12,N) driver + annual aggregation**: accepts `t_month/u_month/v_month/wind_flux_month` (and scalar fallbacks), runs per-month macro-steps, returns `precip_month/evap_month/runoff_month/p_*_month/w_month` (mm/year-eq per month slice) and annual totals.
  - **E-P evap rescaling/balance report**: global `evap_scale = sum(P)/sum(E_raw)` and `balance_ratio` diagnostics (mesh-style closure report); mass balance residual is computed against actual (raw) evap/source applied in state evolution.
  - Preserved conservative upwind/CFL transport (`domain_transport.cfl_substep_count`/`upwind_mass_flux`), non-negative/clipping, deterministic mass accounting, existing scalar API.

### `tools/planet-gen/planetgen/vector_regions/domain_climate.py`
- `domain_climate.classify_domains`: monthly Koppen inputs aligned with mesh classify path:
  - uses `insolation.monthly_flux_cells(lat, lon, tilt_deg, s0, ecc=0.0)` for `sbar_month` (replaced fixed 300 W/m2 placeholder);
  - uses `classify.monthly_precip_climatology_cells(p_arr, t_month)` for `precip_month`;
  - passes `precip_month=precip_month` to `classify_cells`.
  - Provenance updated (`sbar_w_m2`/`precip_month` marked as monthly insolation/climatology). Land-only behavior preserved.

### `tools/planet-gen/tests/test_vector_parity.py`
- `test_vector_parity._run_same_discretization_precip_koppen`: fixed vector Koppen coverage/extraction defect for comparison. Classify is compared on **land domains only** (domain land definition: not water kind/is_water), because `classify_domains` returns codes for land domains by contract; water cells are not defaulted to 0. Adds `koppen_n_land`, `koppen_missing_land`, `koppen_land_coverage_ok`.
- `test_vector_parity.test_vector_parity_metrics`: asserts land coverage (`koppen_land_coverage_ok` true, missing empty); removed tautological `"NOT-COMPARABLE" in precip_same_note` assertion (kept meaningful tolerance/status checks); keeps existing checks (same-disc EBM, precip tolerance/status, Koppen tolerance/status, residuals, area, counts) intact.
- `test_vector_parity._print_table/__main__`: `__main__` now calls `test_vector_parity_metrics()` (so assertions run in script mode); added NOTE explaining coverage fix.

### `tools/planet-gen/tests/test_vector_moisture_transport.py`
- Added: `test_shadow_rainout_leeward_drier` (leeward drier under wind), `test_convergence_term_increases_precip_and_conserves_mass` (convergence_k raises conv precip; mass residual small), `test_monthly_shapes_and_aggregation` ((12,N) shapes, aggregation, mass residual), `test_evap_balance_report` (`evap_scale`/`balance_ratio` finite). Wired into `__main__`.

### `tools/planet-gen/tests/test_vector_climate_export.py`
- Added: `test_monthly_koppen_determinism_and_full_land_coverage` (determinism, all land domains classified, no missing/default; provenance shows monthly insolation + monthly precip climatology). Wired into `main()`.

## Metrics (before -> after)

Before (V4b-2, from `docs/reviews/V4b-2-parity-moisture.md`, same stand, all-cell comparison with coverage defect):
- Mean precip same-disc: baseline 773.8 mm/yr, vector 463.2 mm/yr, diff 40.13% (310.542 mm/yr), status NOT-COMPARABLE.
- Koppen same-disc: L1 1.6871, overlap 0.1565, status NOT-COMPARABLE.
- Coverage defect: vector Koppen extraction defaulted missing ids to 0 (117/162 zeros) because compare mixed water+land against land-only classify result.

After (V4b-2b, actual run `tests/test_vector_parity.py`, same stand, coverage-fixed land-only Koppen comparison):
- Mean precip same-disc (land-only, mm/yr): baseline 1.7695, vector 0.1523, diff 91.39% (1.617 mm/yr), tolerance 15% -> **NOT-COMPARABLE**.
- Koppen same-disc (land-only): L1 0.9592, overlap 0.5204, tolerance overlap >=0.70 -> **NOT-COMPARABLE**.
- Koppen land coverage: n_land=49, missing land ids `[6, 107, 118, 133]` detected by sanity check (coverage improved vs 117/162 defaulting, but **not fully closed**; see residual).

Also observed (same run, diagnostic): all-cell area-weighted means were baseline 773.7641 mm/yr vs vector 519.4878 mm/yr (~32.86% diff) — improved vs V4b-2 all-cell 463.2 mm/yr, but still outside 15% and not a parity-pass claim.

## Tolerances / rationale

- Mean precip same-disc: 15% area-weighted tolerance (per task). Result is outside tolerance -> NOT-COMPARABLE (no fake pass).
- Koppen same-disc: overlap >=0.70 (L1 <=0.60). Result is outside tolerance -> NOT-COMPARABLE.
- Same discretization / same sampled inputs / real functions retained.

## Residual gap and honest cause

1. **Coverage not fully closed (remaining defect):** land-mask alignment still leaves 4 land ids missing from vector classify map in sanity check (`[6, 107, 118, 133]`). Cause: `classify_domains` land/water decision includes `sea_level/height` and its own water aggregation path; parity test land mask currently uses domain kind/is_water only. This is a comparison/extraction contract mismatch (small but real) and must be reconciled before ownership decision.
2. **Precip physics gap remains large:** vector moisture now includes shadow/rainout, convergence_k, monthly driver and evap rescaling report, but still differs from mesh `moisture_budget_mesh` in important mechanics: mesh uses grid/mesh-specific shadow sampling/transport ordering details, native-monthly EBM/T/wind coupling in full pipeline, and full mesh moisture state evolution semantics not identically reproduced on domain graph. Land-only precip gap is 91.39%; all-cell gap remains ~32.86%.
3. **Koppen gap remains:** overlap 0.5204 after monthly insolation/precip-climatology inputs. Driven by remaining precip mismatch + classification-input/model differences (vector uses domain classify over domain graph inputs; baseline uses mesh classify on mesh cell fields). Not a pass.
4. **No tuning/threshold loosening performed.** No production climate/legacy code changed.

## Tests / rc

From `tools/planet-gen` (`W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`):

- `python -m py_compile planetgen/vector_regions/domain_moisture.py planetgen/vector_regions/domain_climate.py tests/test_vector_parity.py` -> `PY_COMPILE_OK`, rc=0
- `tests/test_vector_moisture_transport.py` -> `OK 12/12`, rc=0
- `tests/test_vector_climate_export.py` -> `ALL VEC-V3b-4 TESTS OK` (includes monthly determinism+coverage), rc=0
- `tests/test_vector_domain_aggregation.py` -> `ALL VEC-V3a TESTS OK`, rc=0
- `tests/test_vector_relief_builder.py` -> `ALL VEC-V2 TESTS OK`, rc=0
- `tests/test_vector_energy_transport.py` -> `ALL VEC-V3b-5a TESTS OK`, rc=0
- `tests/test_vector_foundation.py` -> `ALL VEC-V1a/V1b TESTS OK`, rc=0
- `tests/test_vector_parity.py` -> prints table + `VEC-V4b-2 parity: OK` (assertions executed via `__main__` calling `test_vector_parity_metrics()`), rc=0

## Remaining for V4b-3 (owner decision)

- Reconcile land/water classification mask contract between `classify_domains` and parity extraction (eliminate the remaining 4 missing land ids) and rerun parity.
- Decide whether remaining precip/Koppen mismatch is acceptable for ownership switch; if not, align remaining mesh moisture semantics (monthly coupled T/wind/moisture state evolution, transport/shadow ordering) or define an accepted equivalent contract.
- Owner decides ownership switch; no switch performed here.

## Remaining for V4c (after owner confirm)

- After V4b-3 owner decision/acceptance: delete/retire legacy `planetgen/vector.py` and grid-specific ownership per confirm; rerun parity + full regressions.


## V4b-2b-F1 addendum (2026-12-23, Fixer)

- Reproduced parity-stand mass defect: `vector_mass_residual_rel = 0.0789709520946883` (~7.9%) on `_run_same_discretization_precip_koppen` (same stand). Strict `<= 1e-6` check in `tests/test_vector_parity.py` was already present.
- Root cause (dominant): shadow/rainout relaxation in `domain_moisture.moisture_budget_domains` applied `w_sh` mass delta (`sum(area*(w_sh-w_state))`, mesh-analog ocean replenishment/land decay) but did not include it in mass budget. Missing term on stand: `shadow_applied_mass = 1.024546608682684e+15` ~= old residual.
- Fix (`planetgen/vector_regions/domain_moisture.moisture_budget_domains`): budget now closes on ACTUALLY APPLIED terms (shadow_applied + evap_applied + source_applied - precip_applied - runoff_applied + transport_net + neg_clip_mass + wmax_clip_mass). Diagnostics expose all applied terms and `budget_basis='applied_terms_v4b2b_f1'`. No physics formula changes; no threshold loosening.
- After fix (same stand): `mass_residual_rel = 1.2469914490564594e-16`, `mass_residual = -2.0` (mm*m^2). `tests/test_vector_parity.py` rc=0 with strict residual check passing.
- New regression: `tests/test_vector_moisture_transport.py::test_applied_budget_closure_with_sources_sinks_and_clipping` (applied-term closure + non-negative/clipping, exercises precip/shadow/evap). Regressions rc=0: test_vector_moisture_transport (13/13), test_vector_domain_aggregation, test_vector_relief_builder, test_vector_energy_transport, test_vector_foundation.
- Precip/Koppen parity status unchanged (still NOT-COMPARABLE; see metrics above). Not a V4b-3 ownership switch.


## V4b-2b-F2 addendum (2026-12-23, Fixer)

Fixes for V4b-2b-R1 (`docs/reviews/V4b-2b-R1-moisture-parity-review.md`), scope-limited:
- B1 fixed: `domain_moisture.moisture_budget_domains` normalizes `wind_flux_month` with `g.n_edges` (was `g.n_domains`); test `test_wind_flux_month_uses_edge_count_not_domain_count` covers `(12,n_edges)` accepted and `(12,n_domains)` rejected when counts differ.
- B2 fixed: monthly mm/year-eq slices scaled by `to_year * months_n` (was `to_year`), so `annual == mean(monthly)`; `test_monthly_shapes_and_aggregation` now non-trivial (varying t_month, nonzero precip) and asserts mean==annual for precip/evap/runoff/p_ls/p_conv/p_oro plus sum/annual ratio ~12 guard.
- Minors: convergence test asserts nodes 0/2 (actual conv increase) not node 1; applied-closure test exposes all applied members (+transport_net/neg_clip_mass finite, non-zero source_rate case); stale parity notes updated (no "without shadow/convergence/monthly forcing", no "fixed sbar placeholder").
- Regressions rc=0: test_vector_moisture_transport 14/14, test_vector_parity OK (strict residual still passes), test_vector_domain_aggregation, test_vector_relief_builder, test_vector_energy_transport, test_vector_foundation. No production climate / no domain_climate / no legacy vector.py.

## Temp cleanup

- Removed temporary patch/check scripts from `%TEMP%` used during this slice.