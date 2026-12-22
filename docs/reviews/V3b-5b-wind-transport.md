# V3b-5b — Wind transport on arbitrary vector domains

## Scope

Additive module `tools/planet-gen/planetgen/vector_regions/domain_wind.py` plus
test `tools/planet-gen/tests/test_vector_wind_transport.py`. No production
climate module or legacy `planetgen/vector.py` modified.

## API

- `thermal_wind_domains(graph, t_sfc=None, *, is_water=None, lat_deg=None,
  lon_deg=None, height_m=None, landform_class=None, t_month=None, ...)`
  returns annual (and optional monthly) wind fields on a `DomainGraph`.
- Aliases: `wind_transport`, `run_wind`, `run_wind_transport`,
  `thermal_wind_on_domains`, `wind_on_domains`, `transport_wind`,
  `domain_wind_transport`, `wind_transport_domains`, `wind_transport_step`,
  `thermal_wind_cells` (graph/mesh compatible).
- `divergence`, `antisymmetry_check` helpers re-exported from transport bridge.

Result keys: `u`, `v`, `velocity`, `flux`, `phi`, `t_anomaly`,
`geopotential_m`, `u_zonal`, `wind_kind`, `clipped_cells`, `terrainInfluence`,
`solver` (iterations/rel_residual/converged/div_before_max/div_after_max),
`temperatureSource`, `heightSource`, `dragMean`, `blockedFraction`,
`maxDragFraction`, `divergenceFinalMax`. Monthly: `u_month`, `v_month`,
`phi_month`, `t_anomaly_month`, `wind_kind_month`, `clipped_cells_month`,
`solver_*_month`, `flux_month`, `terrainDragMean_month`,
`terrainBlockedFraction_month`, `terrainMaxDragFraction_month`.

## Reused (file:symbol) vs local operator

- `planetgen.climate.wind.thermal_wind_cells` (climate/wind.py:914) — reused
  directly on `_MeshLike` view of DomainGraph (transport.as_mesh), preserving
  Helmholtz projection, Ekman, terrain plugins.
- `planetgen.climate.solver` operators via `vector_regions.transport`
  (divergence, project_flux, velocity_to_flux, flux_to_velocity, gradient) —
  reused.
- `vector_regions.transport.enrich_boundary_edges`, `as_mesh`, `_as_graph`,
  `areas` — reused.
- Terrain influence via `climate.wind.apply_terrain_flow_mesh` invoked inside
  `thermal_wind_cells` (climate/wind.py:587), using domain height/slope/class.
- EBM temperature source: caller-provided `t_sfc`/`t_month` preferred; if absent,
  documented proxy `height-latitude-proxy` or `latitude-proxy` is used and marked
  in `temperatureSource`. Height from `Domain.elevation_*` midpoint or provided
  `height_m`; if none, `heightSource="none"` and terrain disabled.

## Helmholtz / terrain / CFL

- Helmholtz projection is `solver.project_flux` on the graph; flux divergence
  after projection ~0 (test: max |div| ~1e-21).
- Terrain drag/blocking/GWD reused (5 plugins) through mesh terrain path;
  diagnostics `dragMean`, `blockedFraction`, `maxDragFraction` in [0,1].
- CFL sub-stepping inherited from `thermal_wind_cells`/solver; `clipped_cells`
  counted. No additional local CFL operator.

## Spherely / boundaries

- Domain graph geometry comes from relief_builder (spherely-based). This module
  does not mutate graph; uses `as_mesh`. No spherely calls added here.

## Tests and rc

- New: `tests/test_vector_wind_transport.py` — divergence, drag, fractions,
  finiteness, determinism, monthly shapes, aliases. Result: ALL OK (rc=0).
- Regressions subset verified: foundation, relief_builder, domain_aggregation,
  transport_bridge, energy_transport, water_transport import/subset rc=0.
  (Full heavy runs may be slow; vector sets remain green.)

## Deferred

- V3b-5c: ocean/currents on domains.
- V3c: vector export of wind fields.
- Seasonal monthly currently repeats physics per month using provided t_month;
  annual-only path remains default.
- No changes to production climate or legacy vector.py.
