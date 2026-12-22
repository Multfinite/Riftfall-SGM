# VEC-V4b-1: vector-domain moisture/precipitation transport (additive)

## Scope / boundaries
- Added only:
  - `tools/planet-gen/planetgen/vector_regions/domain_moisture.py` (new)
  - `tools/planet-gen/tests/test_vector_moisture_transport.py` (new)
  - `docs/reviews/V4b-1-moisture-transport.md` (this report)
- Did NOT modify: production climate (`mesh/solver/wind/moisture/ocean/mesh_pipeline/sampling/regions/polygons/field/hydro/isobands/ebalance.py/ice.py`), legacy `planetgen/vector.py`, existing `vector_regions` modules/tests. Read-only inspection only.
- No pip/network. Python used: `W:/Python/Python311/python.exe` (spherely 0.1.1 available globally per task). No git commit/push. No recursive Q:/ scan.

## API
`domain_moisture.moisture_budget_domains(graph, moisture0=None, *, w=None, wind_flux=None, u=None, v=None, height_m=None, source=None, source_rate=None, evap=None, evaporation=None, evap_rate=None, precipitation=None, precipitation_rate=None, temperature=None, t_sfc=None, is_water=None, pressure_pa=101325.0, gravity=9.81, dt_seconds=21600.0, steps=1, cfl_limit=0.8, w_max_mm=300.0, convergence_k=0.1, clip_negative=True) -> dict`

Inputs (tolerant/additive):
- `graph`: `DomainGraph` (or duck-typed) with domains/edges/area.
- `moisture0`/`w`: initial column water (mm), shape (N,).
- Transport driver: `wind_flux` edge flux a->b (N_edges,) OR `u,v` (N,) converted to edge flux.
- `height_m`: domain height (N,) for orographic upslope.
- `temperature`/`t_sfc`: C, for saturation/capacity (default 15C, marked in diagnostics).
- `is_water`: bool mask (or inferred from domain kind/is_water).
- Optional E-P/source rates (mm/s equivalent): `source/source_rate/evap/evap_rate/precipitation/precipitation_rate`.

Returns:
- `moisture`/`w` (N, mm)
- `precipitation`/`precipitation_mm_year` (N, mm/year equivalent) and `precipitation_mm_interval`
- `evaporation*`, `runoff*`, `source*` (year eq + interval)
- components: `p_ls_mm_year`, `p_conv_mm_year`, `p_oro_mm_year`
- `w_sat`, `q_sat`, `rh`, `cloudiness`
- mass/CFL diagnostics: `diagnostics` dict plus top-level `mass_residual*`, `n_sub`, `cfl_max`, `cfl_macro`, `orographic_fraction`.

## Real reused signatures (read-only) vs local operators

Reused (real signatures inspected):
- `planetgen.climate.moisture.saturation_vapor_pressure(t_c)` -> e_s Pa (Alduchov & Eskridge)
- `planetgen.climate.moisture.saturation_mixing_ratio(e_s_pa, pressure_pa)` -> q_s
- `planetgen.climate.moisture.saturation_water_mm(t_c, pressure_pa=..., gravity=...)` -> W_sat mm
- `planetgen.climate.moisture.condensation_rates(w_mm, w_sat_mm)` -> (P_ls, P_conv_th) mm/s
- `planetgen.climate.moisture.evaporation_rate(w_mm, w_sat_mm, is_water)` -> E mm/s
- `planetgen.climate.moisture.relative_humidity(w_mm, w_sat_mm)` / `cloudiness(rh)`
- `planetgen.vector_regions.transport.as_mesh(graph)` / `transport.velocity_to_flux(graph, velocity_xyz)` (velocity shape (N,3), returns (E,))
- `planetgen.vector_regions.domain_transport.cfl_substep_count(graph, flux, dt_seconds, cfl_limit, area, max_substeps)` -> dict (`n_sub`, `max_rate`, `cfl_macro`, `cfl_max`, `dt_sub`)
- `planetgen.vector_regions.domain_transport.upwind_mass_flux(graph, w, flux)` -> (E,) mass flux a->b
- `planetgen.vector_regions.transport.areas(graph)` (via domain_transport pattern)

Local operators (documented, not reusing mesh-only/grid internals):
- `_uv_to_xyz(u,v,lat,lon)`: local east/north -> 3D velocity for `transport.velocity_to_flux` (needed because solver expects (N,3) velocity).
- `_domain_local_gradient(graph, field)`: local least-squares gradient (east,north m) per domain from neighbor centroids; fallback zero for isolated/degenerate domains.
- `_orographic_rate_domains(...)`: `P_oro = (rho_a*q_sat/ORO_COLUMN_M_H)*max(0, V·grad(h))` (vector analogue of climate.moisture.orographic_rate, but uses domain local gradient instead of raster `derivatives`).
- Moisture macro-step operator split: conservative upwind advection substeps (using `domain_transport.upwind_mass_flux` + bincount divergence, mass renormalization guard) then explicit moisture physics (E, P_ls, P_conv, P_oro, limited by available water, runoff clamp to W_max, deficit-safe negative handling) with deterministic mass-balance accounting.

## Physics / simplifications / provenance
- Conservative transport: upwind donor flux on domain graph edges; CFL substeps via `domain_transport.cfl_substep_count` (same conservative in/outflow rate logic).
- Mass balance reported as `lhs = mass_after + precip + runoff`, `rhs = mass_before + source + evap` (mm*m2 units). Pure transport net tracked separately.
- Orography: windward upslope (`V·grad(h)>0`) produces P_oro proportional to q_sat and upslope; leeward downslope gives zero orographic component.
- Condensation/evaporation/capacity: reuses climate.moisture Magnus/W_sat/condensation/evaporation/RH/cloudiness (read-only). No grid shadow sampler (L_d/L_e land/ocean downwind depletion) and no W*V convergence divergence term from mesh moisture; convergence_k hook retained but not applied (documented limitation).
- Temperature fixed during step (v1); default 15C only when not provided and marked.
- Non-negativity: clip tiny negatives; precipitation limited by available water; deficit reduces evap/source first.
- Not a full climate parity replacement for mesh moisture; intended V4b-1 additive slice for V4b-2 precip/Köppen parity on single partition.

## Tests (new) and results
`tools/planet-gen/tests/test_vector_moisture_transport.py` (new, non-vacuous):
- mass balance (zero wind, no sources): residual rel ~1.3e-16
- non-negative/finite with random flux + random water mask
- orographic: windward upslope domain gets > leeward downslope (isolated with zero wind_flux, u/v retained for orography); `orographic_fraction > 0`
- zero wind => no transport net, only local E-P budget
- determinism
- CFL/substeps present (`n_sub>=1`, `cfl_max <= limit`)
- zero-source dry stays finite/non-negative/mass-balanced
- shapes/keys

Command (from `tools/planet-gen`, PYTHONIOENCODING=utf-8):
- `W:/Python/Python311/python.exe tests/test_vector_moisture_transport.py` => `OK 8/8`, rc=0

## Required regressions (all rc=0)
From `tools/planet-gen` with `W:/Python/Python311/python.exe`:
- `tests/test_vector_water_transport.py` => `ALL VEC-V3b-3 TESTS OK`, rc=0
- `tests/test_vector_wind_transport.py` => `ALL OK`, rc=0
- `tests/test_vector_energy_transport.py` => `ALL VEC-V3b-5a TESTS OK`, rc=0
- `tests/test_vector_transport_bridge.py` => `ALL VEC-V3b-1 TESTS OK`, rc=0
- `tests/test_vector_domain_aggregation.py` => `ALL VEC-V3a TESTS OK`, rc=0
- `tests/test_vector_relief_builder.py` => `ALL VEC-V2 TESTS OK`, rc=0
- `tests/test_vector_foundation.py` => `ALL VEC-V1a/V1b TESTS OK`, rc=0

## Deferred
- V4b-2: precip/Köppen parity on single partition (compare with climate/moisture mesh/raster path; tune/adapt source terms, shadow/rainout analogue, monthly climatology if needed).
- V4b-3: CLI ownership switch (owner decision) to expose domain moisture as selectable path; no CLI/production wiring changed here.
- V4c: legacy deletion only after owner confirm.
- Possible follow-up: add convergence/divergence moisture source term using domain wind flux divergence, monthly (12,N) driver support, and stronger cross-check vs `climate.moisture` on equivalent mesh/domain setup.

## Notes / hygiene
- No temp smoke files left behind.
- No changes to existing production/vector code; only new module+test+report.
