# F01R Fixes Report - residual doc/contract mismatches after F01 (V03R blocker 3)

Date: 2026-12-16
Branch/worktree: `ensemble-riftfall-sgm-polygonal-climate#dr00q2-fixer2`
Task: `task_mxqjiifm_0057_mscrg2` (F01R)
Role: HYAI/Fixer/Executor (fixer2)

## Scope

Point fixes only (comments/docstrings/contract/plan). No logic changes; raster/grid path untouched.

## Changes (file:line -> what changed -> verification)

| File:line (before) | Change | Verification |
|---|---|---|
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1092-1097` | `mesh_map_report` docstring: `climate-points.json` is mandatory grid-form `planet.climate-points/1`; `climate-points-mesh.json` is optional separate mesh-form with `cell_index`. | Matches `polygons.py` (`_mesh_points_grid_doc` writes mandatory grid, `write_climate_points_mesh` optional mesh file) and contract §5/§5.2. |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1106-1111` | Docstring: removed `psi = phi` / `helmholtzPhi` claims. States native mesh Helmholtz potential is `phi` (solver=`helmholtz-phi`, provenance in `diagnostics.compat.nativeProvenance`); `psi`/`zeta_tau` not computed on mesh and absent (R-1); export skips `psi_annual`/`zetaTau_annual` by unavailable+reason. | Matches `wind.py`/`ocean.py` (no `psi` key in mesh outputs) and `diagnostics.compat` actual structure. |
| `tools/planet-gen/planetgen/climate/mesh_pipeline.py:1154-1155` | Comment: `phi` is native Helmholtz potential; `psi` absent on mesh output (not aliased), export skips it. | Code behavior unchanged; R-1. |
| `tools/planet-gen/planetgen/climate/polygons.py:16` | Module docstring: mandatory `climate-points.json` is grid-form; mesh-form only separate optional `climate-points-mesh.json`. | Matches contract §5/§5.2 and actual writer. |
| `tools/planet-gen/planetgen/climate/polygons.py:409` | `mesh_points_doc` docstring: clarified as optional mesh table for separate `climate-points-mesh.json`, not replacement for mandatory grid `climate-points.json`. | Matches actual usage. |
| `tools/planet-gen/planetgen/field_export.py:462-464` | `wind.psi_annual` comment: grid keeps native `psi`; mesh-source R-1 marks unavailable (no phi alias), so direct read is grid/compat only. | `unavailable_fields()` already skips mesh psi; no logic change. |
| `tools/planet-gen/planetgen/field_export.py:485-487` | `currents.psi_annual`/`currents.zetaTau_annual` comments: same R-1 semantics (mesh unavailable/skip+reason; no alias/no fake zero). | Same. |
| `docs/contracts/climate-map-format.md:331` | Q-T12-2 marked resolved (R-1/F01): `psi != phi` on mesh, no alias; `phi` native with `helmholtz-phi` provenance; psi/zetaTau annual absent in field/1 for mesh (unavailable/null+provenance, skip+reason); grid keeps `psi`. | Contract matches actual behavior. |
| `docs/contracts/climate-map-format.md:346` | §9 verification text updated: wind/ocean give native Helmholtz potential `phi` (solver=`helmholtz-phi`); psi/zetaTau absent on mesh. | Matches code. |
| `docs/plans/polygonal-climate-transition-plan.md:202,216` | Journal entries annotated: V03 blocker was erroneous implementation; R-1/F01 fixed (phi native, psi/zetaTau unavailable); T12 alias note marked erroneous/fixed by F01/R-1. | Historical record preserved but no longer reads as current truth. |

## Grep check (contradictory claims)

Command: `Select-String -Path tools/planet-gen/planetgen/climate/mesh_pipeline.py,tools/planet-gen/planetgen/climate/polygons.py,tools/planet-gen/planetgen/field_export.py,docs/contracts/climate-map-format.md,docs/plans/polygonal-climate-transition-plan.md -Pattern "psi = phi|psi=phi|helmholtzPhi"`

Result: only historical plan journal lines remain, explicitly annotated as erroneous/fixed by F01/R-1:
- `docs/plans/polygonal-climate-transition-plan.md:212` (V03 blocker described + marked erroneous/fixed)
- `docs/plans/polygonal-climate-transition-plan.md:226` (T12 note marked erroneous, fixed by F01/R-1)

No contradictory claims remain in code/docstrings/contract.

## Tests

Run from `tools/planet-gen` (per task constraint, no full run_tests.py / no heavy 1440 tests):

| Command | rc | Result | Time |
|---|---:|---|---:|
| `python tests/test_climate_pipeline_mesh.py` | 0 | ALL PASS (41 ok, 1 skip: CLIMATE_MESH_CLI_FULL=1 not set) | 22.81s |
| `python tests/test_climate_outputs_mesh.py` | 0 | ALL PASS | 56.66s |

## Residual / out of scope

- No remaining code-path contradiction found for R-1 in scanned mesh code/docs.
- Historical V03/V03R review docs still describe the original bug (expected as review records); not edited.
- Other deferred V01/V02/Q-T12 items unchanged (non-blocking, out of scope).
