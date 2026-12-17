# F02 — fixes report (T13 currents-lines, V04 minors)

Role: HYAI/Fixer/Executor (fixer3, polygonal-climate). Task: `task_mxr4nw7c_006g_ngy1yr`.
Scope: only `tools/planet-gen/planetgen/climate/currents_lines.py`, `tools/planet-gen/planetgen/cli.py` (minimal export-only guard), `docs/contracts/climate-map-format.md` §10, `tools/planet-gen/tests/test_currents_lines.py`, this report. No physics/ocean/wind/field_export/state_export changes, no deps.

## V04 minor fixes (file:line -> change -> proof)

| V04 | Location (before) | Change | Proof |
| --- | --- | --- | --- |
| 1 | `climate/currents_lines.py:461` (`write_currents_lines` took unused `params`, no shape guard) | `write_currents_lines` now validates `params.grid` (when present) and enforces `ocean.u/v/current_kind` shape `(ny, nx)` consistent with grid + with each other; clear `ValueError` on mismatch. `params` is now actually used (grid contract). | `tests/test_currents_lines.py` new check `(а/V04-1)` passes (`params.grid` mismatch -> ValueError). Existing generate/export paths still pass (they pass correct params). |
| 2 | `cli.py:1319-1323` (`export_only` called writer; old cache missing `current_kind` -> traceback) | In `export_only`, when `ocean` has `u/v/t_anomaly` but no `current_kind`, reconstruct `current_kind` via `ocean.classify_current_kind(speed, t_anomaly, is_water)` (same rule as ocean.py), record `report["currentsLinesRecovered"]="current_kind"`, then write lines. Minimal, no contract break, no traceback. (Generate path already produces current_kind; grid compatibility untouched.) | New test `(в/V04-2)`: cache stripped of `current_kind` -> `export_only` rc=0, `currents-lines.geojson` written, report has `currentsLinesRecovered=="current_kind"`. |
| 3 | `climate/currents_lines.py:537-545,552-553` (`write_currents_overlay` silently replaced broken manifest; assumed dict items) | On existing `overlays.json`: parse error / non-object / wrong schema / `layers` not list => explicit `ValueError` (file NOT overwritten). On valid manifest: merge keeps other layers and only replaces `currents.lines` (filters by dict+id). | New tests `(б/V04-3)`: broken JSON => ValueError and file unchanged; wrong schema => ValueError. Existing merge test still passes. |
| 4 | `climate/currents_lines.py:332-343` + contract §10.2 p.5 (`total_len` included kind==0 segments) | `classify_piece` now counts length/weight only for nonzero segments (`kind in {1,2,3}`); kind==0 contributes neither to color choice nor to `minLengthDeg`. Contract §10.2 p.5 clarified to match (nonzero-segment length). | Code inspection + unit suite green; contract wording aligned. (Behavior preserved for normal ocean segments; only land/zero segments excluded from threshold.) |
| 5 | `tests/test_currents_lines.py` missing cases | Added: (a/V04-1) writer shape-guard; (б/V04-3) broken/foreign manifest; (в/V04-5) merge into existing manifest keeps foreign layer + adds currents.lines; (в/V04-5) export-only writes `state.t000000.json` and report.state; (в/V04-2) export-only with missing `current_kind` recovers. Also kept existing empty-map case (`(б) всесуша: пустой GeoJSON, layer=None, манифест не пишется`). | `python tests/test_currents_lines.py` => all passed (see below). |

## Contract / behavior preserved

- Colors/levels unchanged: `1 warm #d62728`, `2 cold #1f4fd8`, `3 neutral #111111`, `0` not drawn.
- `generate` and `export-only` still produce identical `currents-lines.geojson` bytes (existing determinism checks pass for grid+polygon) and valid `overlays.json`.
- Empty currents map: file is valid empty FeatureCollection, layer not added to manifest (`overlay=None`).
- No changes to ocean.py/wind.py physics, field_export/state_export registries, deps.

## Test run (targeted, as required)

Command (cwd `tools/planet-gen`):
`python tests/test_currents_lines.py`

Result: `Итог: все прошло (63.15 с)` (rc 0). Counts: 29 `[ok]` lines total in run (includes 5 new V04 checks) / 0 FAIL. Time 63.15 s (< 90 s). Also `python -m py_compile planetgen/climate/currents_lines.py planetgen/cli.py tests/test_currents_lines.py` => OK.

Notes: no full `run_tests.py`, no heavy 1440-generation.

## Files changed

- `tools/planet-gen/planetgen/climate/currents_lines.py`
- `tools/planet-gen/planetgen/cli.py`
- `tools/planet-gen/tests/test_currents_lines.py`
- `docs/contracts/climate-map-format.md` (§10.2 p.5 wording)
- `docs/reviews/F02-fixes-report.md` (this report)

## Remaining / risks

- V04-2 fix reconstructs `current_kind` from `u/v/t_anomaly` (+ `is_water` or all-water fallback) using the canonical `classify_current_kind`; this matches ocean.py. If a very old cache also lacked `t_anomaly`, export-only will still raise the existing clear ValueError (same as before) — outside V04 scope.
- I did not run broader regression suites (field_export etc.) per instructions; targeted test covers the touched surface.
