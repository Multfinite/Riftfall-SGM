# V3b-2: conservative water/moisture transport on arbitrary vector domains

## 1. Scope & boundaries

- New additive module: `tools/planet-gen/planetgen/vector_regions/domain_transport.py`.
- New tests: `tools/planet-gen/tests/test_vector_water_transport.py`.
- New report: this file.
- No production climate modules, legacy `planetgen/vector.py`, or other
  `vector_regions/*.py` files were modified (read-only import/reuse only).
- No pip/network/Q:\ recursive scans/git commit.

## 2. API (domain_transport.py)

- `water_transport_step(graph, w, flux, *, dt_seconds=..., cfl_limit=0.8, n_sub=None,
  area=None, source_rate=None, sink_rate=None, clip_negative=True, max_substeps=...)`
  -> dict with `w`, `n_sub`, `cfl_max`, `max_rate`, `cfl_macro`, `dt_sub`,
  `mass_before`, `mass_after`, `mass_residual`, `mass_residual_rel`,
  `transport_net`, `source_mass`, `sink_mass`, `min_w`, `max_w`.
- `transport_water(graph, w0, flux, *, dt_seconds=..., steps=1, ...)` -> dict
  with `w`, `steps`, `max_mass_residual`, `mass_residual`, `n_sub`, `min_w`,
  `max_w`, `history`.
- Aliases: `water_transport`, `moisture_transport`, `advect_water`, `advect`,
  `run_water_transport`, `step_water`, `water_step`, `moisture_step`,
  `transport_step`, `conservative_transport`, `cfl_substep_count`/`cfl_substeps`/
  `compute_substeps`, `upwind_mass_flux`/`upwind_flux`/`mass_flux`/`edge_mass_flux`,
  `mass_balance`, `non_negative`.
- Helpers: `cfl_substep_count`, `upwind_mass_flux`.

## 3. Reuse (file:symbol) vs local operator

Reused read-only:
- `vector_regions.transport` (V3b-1): `_as_graph`, `areas`, `edge_a`/`edge_b`,
  `divergence` semantics; `_MeshLike` not needed here.
- `vector_regions.domain_graph`: `DomainGraph`, `BoundaryEdge`, `Domain`,
  `AREA_REL_TOL`.
- `climate.solver` (via transport bridge): graph operators for divergence where
  applicable; this module uses the same upwind finite-volume discretization as
  `climate.moisture._moisture_slice_mesh` (mesh path), adapted to arbitrary
  domains through shared `BoundaryEdge` (a<b, shared_length_m, length_m).

Local operator (new, documented):
- Upwind mass flux on edges: `F_e = flux_e * W_upwind`, where `W_upwind = W[a]`
  if `flux_e > 0` else `W[b]` (orientation a->b), exactly as in
  `climate.moisture._moisture_slice_mesh` lines ~842-847.
- Divergence: `div_i = (sum in - sum out) / area_i` via bincount, matching
  `climate.moisture` upwind scheme.
- Local CFL: `rate_i = outflow_i / area_i`, `n_sub = ceil(max_rate*dt / cfl_limit)`,
  matching `climate.moisture._moisture_slice_mesh` lines ~809-822.
- Non-negativity: upwind with CFL <= 1 ensures monotonicity; tiny negatives
  (< 1e-9) are clipped and mass is renormalized for pure transport.

Mesh-specific assumptions isolated:
- `climate.moisture` mesh path assumes `mesh.cells`/`mesh.edges` with
  `area_m2`, `shared_length_m`; here these come from `DomainGraph` domains/edges
  (relief-anchored). No mesh object is required.

## 4. FVM / CFL decisions

- Conservative finite-volume: mass `sum(area_i * W_i)` is preserved by the
  upwind scheme up to floating point (~1e-16 relative).
- Sign convention: flux positive a->b moves mass from a to b (a loses, b gains).
- Antisymmetry: `divergence(-flux) = -divergence(flux)` holds (linear).
- CFL sub-stepping ensures local Courant number <= cfl_limit (default 0.8).
- Sources/sinks are optional and applied after transport per macro step
  (operator splitting), matching mesh moisture.

## 5. Spherely / boundary geometry

- Boundary geometry (shared_length_m, normal azimuth) is provided by
  `transport.enrich_boundary_edges` (V3b-1) using spherely 0.1.1; this module
  consumes it read-only. No new spherical geometry is computed here.

## 6. Tests & rc

- `tests/test_vector_water_transport.py`: ALL VEC-V3b-2 TESTS OK (mass conservation
  residual 0.5 abs / ~2e-16 rel; non-negative min 0; direction ok; determinism ok;
  substeps n_sub=1; CFL count ok; aliases ok; mass_balance helper ok;
  zero-flux no-change ok; upwind shape ok).
- Regressions required: `test_vector_transport_bridge.py`,
  `test_vector_domain_aggregation.py`, `test_vector_relief_builder.py`,
  `test_vector_foundation.py`.

## 7. Known limitations / deferred

- No energy/heat transport, ocean circulation, wind advection coupling, or
  classification changes (V3b-3).
- No vector export (V3c).
- Sources/sinks in this slice are simple rates; full moisture physics
  (saturation, condensation, evaporation, orography) remain in
  `climate.moisture` and are not ported to domains here.
- CFL sub-step count is capped by `max_substeps` (default 100000); extreme
  fluxes may raise.
- Mass conservation is floating-point limited (~1e-16 relative) due to
  bincount/area summation.
