# V3b-5d - Thermohaline flux and sea-ice barrier on vector ocean

## Scope
Additive completion of the ocean slice in
`tools/planet-gen/planetgen/vector_regions/domain_ocean.py`:
- (a) real thermohaline edge flux from density gradient (SST + salinity);
- (b) sea-ice mask from `planetgen/climate/ice.py` applied as a surface-current
  barrier (`flow_mask`), without changing relief `is_water`.

Production climate (`climate/ice.py`, `climate/ocean.py`, solver, ...) and legacy
`planetgen/vector.py` are read-only (import only).

## API
New helpers (all accept a `DomainGraph` or duck-typed graph):
- `thermohaline_flux(graph, t_sfc=None, salinity_ppt=None, *, is_water=None,
  water_mask=None, k_th=K_TH_DEFAULT, lat_deg=None, flow_mask=None)` ->
  `np.ndarray` shape `(n_edges,)`.
  Aliases: `compute_thermohaline_flux`, `thermohaline_flux_edges`,
  `density_gradient_flux`.
- `sea_ice_fields_domains(graph, t_month=None, t_sfc=None, is_water=None,
  cfg=None, params=None, month_days=None, adjacency=None)` -> dict from
  `climate.ice.sea_ice_fields`.
  Aliases: `sea_ice_fields_on_domains`, `sea_ice_on_domains`.
- `flow_mask(graph, ..., annual=True, month=None)` -> passable mask (1 = open,
  0 = blocked by ice). Aliases: `ice_mask`, `sea_ice_mask`,
  `compute_flow_mask`, `compute_ice_mask`, `ice_flow_mask`.
- `ice_bridge_mask_domains(...)` -> fast-ice bridge mask (1 = blocked).
  Alias: `ice_bridge_mask`.
- `ice_fraction_domains(...)` -> ice fraction.
  Alias: `ice_fraction`.

`ocean_circulation_domains(...)` keeps all V3b-5c parameters; `thermohaline_flux`
now also accepts an edge-flux array (size E) in addition to a per-domain speed
addition (size N). `None` keeps wind-driven-only behaviour.

## Reused real signatures
- `planetgen.climate.ice.SeaIceConfig`, `sea_ice_fields`, `ice_bridge_mask`.
- `planetgen.climate.ocean.density_water`, `SALINITY_REF_PPT`, `K_TH_DEFAULT`.
- `planetgen.vector_regions.transport.gradient`, `edge_a`, `edge_b`,
  `_coerce_ocean_water`.

## Flux formula
Per domain density:
`rho = RHO_WATER * (1 - alpha_T*(T - T0) + beta_S*(S - S0))`
with `alpha_T = THERMAL_EXPANSION_K`, `beta_S = HALINE_CONTRACTION_PPT`.

Edge flux (orientation as stored in edge: edge_a -> edge_b):
`flux_th[e] = -k_th * (shared_length_m[e] / length_m[e]) * (rho[b] - rho[a])`
on edges where both endpoints are ocean water and passable; 0 otherwise.
This is the vector analogue of `climate.ocean._thermohaline_mesh`. Antisymmetric
under a<->b and conservative (flux residual ~ 0).

## Sea ice
`climate.ice.sea_ice_fields` is called with the domain water mask and monthly
temperature (broadcast from `t_sfc` when `t_month` is None). The resulting
`flow_mask` (water & ~ice_bridge) is used as `flow_mask`/`ice_mask` hook in
`ocean_circulation_domains`, zeroing currents through ice. Relief `is_water`
(Domain.kind ocean/shelf) is never modified; only the effective water mask
`water_eff = water & flow` changes.

## Tests
- `tests/test_vector_ocean_transport.py`: existing 10 + thermohaline flux
  properties (shape, finite, antisymmetry, conservation), sign check,
  ice barrier (ocean_mask unchanged, effective water reduced, finite currents),
  relief is_water unchanged, determinism, None = wind-driven.
- Required regressions run with rc=0.

## Deferred
- V3c: vector export of ocean fields.
- V4: parity/switch/removal of legacy.
