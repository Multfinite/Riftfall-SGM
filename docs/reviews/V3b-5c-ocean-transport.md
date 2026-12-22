# V3b-5c — Ocean surface transport on arbitrary vector domains

## Scope
Additive module `planetgen/vector_regions/domain_ocean.py` + tests
`tests/test_vector_ocean_transport.py`. Surface currents (wind-driven + simple
geostrophic/Ekman via the existing mesh-ocean core), SST, salinity, E-P and
mixed-layer proxy on arbitrary relief-anchored vector domains. Thermohaline
deep circulation and sea ice are NOT in this slice (V3b-5d/V4); hooks
`thermohaline_flux`/`ice_mask`/`flow_mask`/`external_flux` are provided
(default None = wind-driven only).

## API
- `ocean_circulation_domains(graph, ...)` (aliases: `ocean_transport`,
  `run_ocean`, `domain_ocean_transport`, `ocean_on_domains`, ...).
- Returns mesh-ocean result dict plus `water_mask`/`ocean_mask`/`is_water`,
  `diagnostics` (flux_residual, divergence before/after, speed_mean/max,
  sst_min/max, salinity_min/max, n_water, n_ocean_domains,
  mass_conservation, wind/temp source), `speed`, `mixed_layer_m`.
- Monthly mode returns (12, N) arrays: `u_month`, `v_month`,
  `u_wind_month`, `v_wind_month`, `u_th_month`, `v_th_month`,
  `t_ocean_month`/`sst_month`, `t_anomaly_month`,
  `salinity_ppt_month`, `current_kind_month`, `flux_month`,
  `flux_th_month`, `flux_total_month`, `phi_month`, plus solver monthly
  diagnostics.
- Helpers: `divergence`, `antisymmetry_check`, `flux_residual`.

Key parameters: `u_wind`/`v_wind` (or latitude proxy), `t_sfc` (or latitude
proxy), `is_water`, `height_m`, `mixed_layer_m` (clamped 1..1e4),
`salinity_ppt`, `e_minus_p_kgm2`, `flow_mask`/`ice_mask`,
`thermohaline` (bool), `thermohaline_flux`, `external_flux`,
`t_month`/`u_month`/`v_month`/`e_minus_p_month`/`flow_mask_month`/
`ice_mask_month` for (12, N) monthly mode.

## Reuse vs local operators

| Concern | Source |
| --- | --- |
| Domain graph / mesh-like bridge | `vector_regions.transport.as_mesh` (V3b-1) |
| Ocean physics (wind stress, stress vorticity, streamfunction/Helmholtz projection, thermohaline, SST advection, salinity, E-P, mixed layer, current kind) | `climate.ocean.ocean_circulation_mesh` (read-only) |
| Divergence / flux residual / antisymmetry | `vector_regions.transport` (V3b-1) |
| Water/ocean mask | `relief_builder` Domain.kind (V2); only `ocean`/`shelf`; inland water and land excluded |
| Height / temperature / wind proxies | local in `domain_ocean` (documented) |

No new physics operator was invented beyond proxies; the Helmholtz projection
and divergence-free recovery are delegated to `climate.ocean` +
`climate.solver` through the `_MeshLike` bridge.

## Helmholtz / terrain / CFL / ice hook decisions
- Helmholtz projection per connected water component is performed inside
  `ocean_circulation_mesh` (project_flux / flux_to_velocity), so divergence
  after projection is ~0 on the domain graph.
- Terrain: height is accepted and validated but, following `climate/ocean.py`
  decision 8, does not enter the ocean formulas (mask comes ready); height is
  only used for the temperature proxy when `t_sfc` is None.
- CFL sub-stepping is internal to `ocean_circulation_mesh` advection.
- Ice hook: `ice_mask`/`flow_mask`/`ice_mask_month`/`flow_mask_month` are
  forwarded as `flow_mask`/`flow_mask_month` to the mesh ocean core, so
  blocked cells are treated as land (no flow, zero currents).
- Thermohaline hook: default `thermohaline=False` (wind-driven only;
  `k_th -> 1e-12`); `thermohaline=True` enables the thermohaline
  contribution. `thermohaline_flux` is applied only when
  `thermohaline=True`; `external_flux` is applied in all modes (size n ->
  u on water cells; size E -> flux_total). Mask is `Domain.kind in
  ('ocean','shelf')` only; `is_water` override is intersected, so
  inland-water (lake) domains are never ocean.

## spherely / boundary findings
No new spherely calls; shared boundary lengths and normal azimuths come from
V3b-1 `enrich_boundary_edges`. Domain graph validation (area sum, edge
consistency) is inherited.

## Tests
- `tests/test_vector_ocean_transport.py`: conservation (zero/constant forcing),
  Helmholtz divergence ~0, finite u/v, SST/salinity ranges, ocean mask
  excludes land/inland water (incl. lake with is_water=True), determinism,
  monthly (12, N) shapes + finite + determinism, aliases, hooks (ice mask,
  mixed-layer clamp, external_flux size n/E in wind-only and thermohaline
  modes, thermohaline_flux gated on thermohaline).
- Required regressions (energy, water, transport bridge, domain aggregation,
  relief builder, foundation) rc=0.

## Deferred
- V3b-5d: thermohaline flux + sea-ice barrier implemented (see
  `docs/reviews/V3b-5d-thermohaline-ice.md`).
- V3c: vector export of ocean fields.
- V4: parity/switch/removal of legacy.
