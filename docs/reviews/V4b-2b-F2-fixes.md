# V4b-2b-F2 — Fixes for V4b-2b-R1 (moisture parity review)

Date: 2026-12-23 (local)
Role: Fixer | Executor (polygonal-climate)
Task: V4b-2b-F2 (fix V4b-2b-R1 blockers/minors).
Scope (only): `tools/planet-gen/planetgen/vector_regions/domain_moisture.py`, `tools/planet-gen/tests/test_vector_moisture_transport.py`, `tools/planet-gen/tests/test_vector_parity.py` (notes/minors), `docs/reviews/V4b-2b-moisture-parity.md` (truthful addendum), this report. No production climate modules, no legacy `planetgen/vector.py`, no `domain_climate.py`, no other `vector_regions` modules, no pip/network, no git commit/push.

## Blockers fixed

### B1 — `wind_flux_month` normalized by domain count (wrong axis)
- File:symbol: `planetgen.vector_regions.domain_moisture.moisture_budget_domains` (`tools/planet-gen/planetgen/vector_regions/domain_moisture.py`).
- Before (R1 evidence): line 328 `flux_month_arr = _monthly_driver(wind_flux_month, n, "wind_flux_month") ...` with `n = g.n_domains`; edge flux is per-edge (`g.n_edges`). `(12, n_edges)` rejected by driver; `(12, n_domains)` could pass driver then fail later in `_coerce_wind_flux` (`expected (n_edges,)`).
- After: line 328 uses `g.n_edges`: `_monthly_driver(wind_flux_month, g.n_edges, "wind_flux_month")`.
- Test: `tests/test_vector_moisture_transport.py::test_wind_flux_month_uses_edge_count_not_domain_count` (synthetic graph n_domains=3, n_edges=2): `(12,n_edges)` accepted, run completes, mass residual <=1e-9; `(12,n_domains)` raises `ValueError` mentioning `wind_flux_month/wind_flux` (not silently accepted).

### B2 — monthly slice scaling inconsistent with `annual == mean(monthly)`
- File:symbol: `planetgen.vector_regions.domain_moisture.moisture_budget_domains` (`domain_moisture.py` monthly output block).
- Before (R1 evidence): monthly outputs scaled by `to_year` only (`precip_month * to_year` etc., lines ~589-594), while `total_time_s = steps*dt*months_n` and annual total is `sum(monthly_intervals)*to_year` => annual == sum(monthly_slices) (ratio 12 for months_n=12), contradicting test/doc intent "mm/year-eq per month slice" / `annual == mean(monthly)`. Old test passed only because precip was zero.
- After: `to_year_month = to_year * float(months_n)`; monthly mm/year-eq slices scaled by `to_year_month` (each slice covers `steps*dt`). Therefore `mean(monthly_mm_year_eq) == annual_mm_year`.
- Test: `tests/test_vector_moisture_transport.py::test_monthly_shapes_and_aggregation` made non-trivial (varying `t_month`, nonzero precip, ptp>1e-9) and asserts for `precip/evap/runoff/p_ls/p_conv/p_oro`: `mean(monthly) == annual` within 1e-9*max(1,|annual|,|mean|) AND `sum(monthly)/annual ~= 12` when annual nonzero (guards against wrong-sum regression).

## Minors fixed

- `tests/test_vector_parity.py` stale notes updated (lines ~301-304 docstring, precip_same_note, koppen_same_note): no longer claim "without shadow/convergence/monthly forcing" or "fixed sbar placeholder"; now state V4b-2b domain_moisture has shadow/rainout analog + convergence_k + monthly driver + evap rescaling/balance report (applied-budget closure), and domain_climate uses monthly insolation + monthly precip climatology; remaining mismatch described honestly (mesh shadow sampling/order + coupled monthly T/wind/moisture state evolution / land-mask contract).
- `tests/test_vector_moisture_transport.py::test_convergence_term_increases_precip_and_conserves_mass`: assertion moved from node 1 (always 0) to nodes 0 and 2 where convergence actually increases convective precip (`r1[0/2] > r0[0/2]+1e-6`, node 1 unchanged).
- `tests/test_vector_moisture_transport.py::test_applied_budget_closure_with_sources_sinks_and_clipping`: strengthened to expose all applied members (adds `transport_net`,`neg_clip_mass` presence+finite checks; asserts `source_applied_mass != 0` via explicit `source_rate` input) while keeping identity over all applied terms.

## Preserved green / regressions

From `tools/planet-gen` (`W:/Python/Python311/python.exe`, `PYTHONIOENCODING=utf-8`):

- `python -m py_compile planetgen/vector_regions/domain_moisture.py tests/test_vector_moisture_transport.py tests/test_vector_parity.py` -> `PY_COMPILE_RC=0`
- `tests/test_vector_moisture_transport.py` -> `OK 14/14`, rc=0 (was 13/13; +B1 test, B2/monthly test made non-trivial)
- `tests/test_vector_parity.py` -> `VEC-V4b-2 parity: OK`, rc=0 (strict mass residual <=1e-6 preserved; precip/koppen still NOT-COMPARABLE by numbers, no threshold changes)
- `tests/test_vector_domain_aggregation.py` -> `ALL VEC-V3a TESTS OK`, rc=0
- `tests/test_vector_relief_builder.py` -> `ALL VEC-V2 TESTS OK`, rc=0
- `tests/test_vector_energy_transport.py` -> `ALL VEC-V3b-5a TESTS OK`, rc=0
- `tests/test_vector_foundation.py` -> `ALL VEC-V1a/V1b TESTS OK`, rc=0

Mass residual on parity stand remains machine-precision (F1 closure intact, applied-budget basis unchanged).

## Not changed / remaining

- No production climate modules, no legacy `planetgen/vector.py`, no `domain_climate.py`, no other `vector_regions` modules.
- V4b-3 owner decision still pending (precip/koppen NOT-COMPARABLE; 4 missing land ids contract mismatch noted in V4b-2b report). V4c legacy deletion only after owner confirm.
- No commit/push. Temp scripts cleaned.
