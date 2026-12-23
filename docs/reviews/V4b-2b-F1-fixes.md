# V4b-2b-F1 — Mass-balance closure fix (domain moisture)

Date: 2026-12-23 (local)
Role: Fixer | Executor (polygonal-climate)
Task: V4b-2b-F1 (high): устранить реальный дисбаланс массы vector-влаги на паритетном стенде.
Scope (only): `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/tests/test_vector_moisture_transport.py`, `tools/planet-gen/tests/test_vector_parity.py` (diagnostics only, no loosening), `docs/reviews/V4b-2b-moisture-parity.md` (truthful addendum), this report. No production climate modules, no legacy `planetgen/vector.py`, no `domain_climate.py`, no other `vector_regions` modules, no pip/network, no git commit/push.

## Diagnosis (cause of 7.9% residual)

Reproduced on the fixed parity stand (`tests/test_vector_parity.py`, `_run_same_discretization_precip_koppen`, same inputs: seed=7, grid 24x12, mesh freq=4 N=162, dt=21600s, steps=5, `climate.wind.thermal_wind_mesh` flux/u/v):

- Before fix: `vector_mass_residual_rel = 0.0789709520946883` (~7.897%), `mass_residual = 1.024546608682682e+15` (mm*m^2), `mass_before=0`, `mass_after=1.1957920423177318e+16`, `mass_rhs(evap_raw nominal)=1.297371478381346e+16`, `mass_lhs(mass_after+precip+runoff)=1.3998261392496142e+16`.
- The missing term was the **shadow/rainout relaxation mass delta**. In `domain_moisture.moisture_budget_domains` (file:symbol `planetgen.vector_regions.domain_moisture.moisture_budget_domains`) the step did:
  - `w_sh = where(water, w_sat + (w_state - w_sat)*ocean_f, w_state*land_f); w_sh = clip(w_sh,0,w_max)` (local analog of mesh `SHADOW_LAND_M/SHADOW_OCEAN_M`),
  - then applied E/P/runoff to `w_sh`,
  - but **never accounted `sum(area*(w_sh - w_state_after_advection))` in the budget**.
- Mesh reference does account it (`climate.moisture._moisture_slice_mesh`: `shadow_total += w_sh - w`, included in step closure). On this stand shadow is a net moisture source (ocean replenishment toward `w_sat` dominates): `shadow_applied_mass = 1.024546608682684e+15`, which matches the old residual to floating-point precision.
- Secondary accounting risks (fixed defensively, not the dominant cause on this stand): `source_total` was nominal (`ext_source_rate*dt*steps*months`) not actually applied (deficit-reduction can lower `src_rate`); `neg_clip_mass` (deficit clipped to 0) and advection-renorm correction were not in the budget equation; `wmax` clip after runoff was not tracked.

## Fix (file:symbol)

`tools/planet-gen/planetgen/vector_regions/domain_moisture.py` — `moisture_budget_domains`:
- Tracks **actual applied** mass terms per step (mm*m^2): `shadow_applied_mass` (`sum(area*(w_sh-w_state))` after shadow/rainout clip), `evap_applied_mass`, `source_applied_mass`, `precip_applied_mass`, `runoff_applied_mass` (all from rates actually applied to `w_next` after deficit reduction/scaling), `neg_clip_mass` (existing), `wmax_clip_mass` (post-runoff safety clip delta), `adv_renorm_mass` (diagnostic; advection renorm correction), `transport_net` (actual advection net after renorm).
- Budget closes on applied terms: `mass_residual = (mass_after-mass_before) - (transport_net + shadow_applied_mass + evap_applied_mass + source_applied_mass - precip_applied_mass - runoff_applied_mass + neg_clip_mass + wmax_clip_mass)`.
- `mass_residual_rel` normalized by total applied throughput (`mass_ref`) for stable denominator; keeps `mass_lhs/mass_rhs/mass_residual*` keys (applied basis) for compatibility.
- Diagnostics now expose all applied members + `source_nominal_mass`, `mass_applied_delta`, `mass_ref`, `budget_basis='applied_terms_v4b2b_f1'`.
- No physics change to precip/evap/runoff/shadow formulas; fix is accounting/closure + explicit applied-term reporting. Shadow remains the same mesh-analog relaxation (physically intended); it is now a named, budgeted source/sink.

## Residual before/after (same parity stand)

| Metric | Before | After |
|---|---:|---:|
| `vector_mass_residual_rel` | 0.0789709520946883 | 1.2469914490564594e-16 |
| `mass_residual` (mm*m^2) | 1.024546608682682e+15 | -2.0 |
| `mass_residual_abs` | 1.024546608682682e+15 | 2.0 |
| `shadow_applied_mass` (missing before) | (untracked) | 1.024546608682684e+15 |
| `evap_applied_mass` | (nominal in rhs) | 1.2973714783813458e+16 |
| `precip_applied_mass` | 2.0403409693188245e+15 | 2.0403409693188248e+15 |
| `transport_net` | 1.0 | 1.0 |
| `neg_clip_mass` | 2.762308298350601e-08 | 2.762308298350601e-08 |
| `budget_basis` | (none) | `applied_terms_v4b2b_f1` |

Residual is machine-precision (<=1e-9/1e-6 target met by margin); no threshold loosening.

## Tests

From `tools/planet-gen` (`W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`):

- `python -m py_compile planetgen/vector_regions/domain_moisture.py tests/test_vector_moisture_transport.py tests/test_vector_parity.py` -> `PY_COMPILE_RC=0`
- `tests/test_vector_moisture_transport.py` -> `OK 13/13`, rc=0 (includes new `test_applied_budget_closure_with_sources_sinks_and_clipping`: convergent wind + mixed water/land + ridge/orographic precip + warm near-saturation forcing; asserts applied-term closure residual <= 1e-9 rel and <=1e-6*ref abs, all applied keys present, non-negative/clipping invariants, precip/source actually exercised).
- `tests/test_vector_parity.py` -> `VEC-V4b-2 parity: OK`, rc=0; strict `vector_mass_residual_rel <= 1e-6` passes (now ~1.25e-16). Precip/Koppen remain NOT-COMPARABLE as before (no physics/threshold changes).
- Regressions (requested): `tests/test_vector_domain_aggregation.py` -> `ALL VEC-V3a TESTS OK` rc=0; `tests/test_vector_relief_builder.py` -> `ALL VEC-V2 TESTS OK` rc=0; `tests/test_vector_energy_transport.py` -> `ALL VEC-V3b-5a TESTS OK` rc=0; `tests/test_vector_foundation.py` -> `ALL VEC-V1a/V1b TESTS OK` rc=0.

Also updated: `tests/test_vector_parity.py` diagnostics expose applied mass terms (diagnostics-only).

## What remains (honest)

- V4b-3 (owner decision): ownership switch. Residual closure is fixed; precip/Koppen parity remain NOT-COMPARABLE on the same stand (precip 91.39% land-only diff, Koppen overlap 0.5204, 4 missing land ids per V4b-2b report) — not addressed here.
- V4c (after owner confirm): legacy `planetgen/vector.py` deletion/retirement per confirm; rerun parity+regressions.

No commit/push performed. Temp diag scripts removed.
