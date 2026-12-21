# V3b-1 Transport bridge review note

## Scope

VEC-V3b-1 (additive): geometry of shared boundaries + conservative flux/divergence
adapters over a V2 `DomainGraph`.  No wind/moisture/ocean/ebalance port, no
vector export (V3b-2 / V3c).

## New files

- `tools/planet-gen/planetgen/vector_regions/transport.py` (primary)
- `tools/planet-gen/planetgen/vector_regions/graph_transport.py` (alias)
- `tools/planet-gen/tests/test_vector_transport_bridge.py`
- `docs/reviews/V3b-1-transport-bridge.md`

## Reuse of `climate/solver.py`

Where signatures already match, the adapter delegates to `climate.solver` instead
of reimplementing:

- `climate.solver.mesh_graph` via `_MeshLike` view (`as_mesh`) ->
  `to_graph_operators` (cached `GraphOperators`).
- `divergence`, `edge_difference`, `edge_gradient`, `gradient`,
  `weighted_laplacian`, `poisson_solve`, `project_flux`, `velocity_to_flux`,
  `flux_to_velocity`, `project_velocity`.

`_MeshLike` exposes `.cells` (=`graph.domains`, with `area_m2`, `center_lon`,
`center_lat`, `representative_xyz`) and `.edges` (=`graph.edges`, with `a`,
`b`, `length_m`, `shared_length_m`), so `climate.solver` code paths run
unchanged.  No production climate module is modified.

## Minimal local operators

Where `climate.solver` cannot apply directly (DomainGraph-specific geometry):

- `enrich_boundary_edges` / `enrich_graph` / `ensure_normals`:
  fills `BoundaryEdge.normal_azimuth_deg_a_to_b` (reusing
  `vector_regions.mesh_adapter._normal_azimuth_deg_a_to_b`) and, when missing,
  `shared_length_m` via `spherely` shared-boundary intersection
  (`spherical_ops.shared_boundary_length_m`), and `length_m` via haversine.
- `compute_shared_boundary_length`, `compute_normal_azimuth_deg`.
- `conductance`, `edge_lengths`, `shared_lengths`, `normal_azimuths`,
  `edge_a`, `edge_b`, `areas`, `zero_flux`, `ones_flux`.
- `flux_residual_sum` (Σ area·div), `antisymmetry_check`, `is_finite_graph`.

## Invariants verified (test_vector_transport_bridge.py)

- edge orientation `a < b`, finite `length_m` / `shared_length_m` / normals;
- area sum ≈ 4πR² within `AREA_REL_TOL`;
- zero flux -> divergence 0 and Σ area·div = 0;
- antisymmetry: `div(-F) = -div(F)`;
- constant potential -> zero divergence;
- `project_flux` converges and projected divergence ≈ 0;
- shared lengths / normals finite;
- velocity round-trip shapes and tangency;
- alias module `graph_transport` re-exports `transport`;
- determinism.

## spherely 0.1.1 findings

- `shared_boundary_length_m` works on relief-builder polygons (already used by
  V2); normal azimuth is derived from domain centroids (consistent with
  `mesh_adapter`), not from the shared-boundary midpoint, to stay consistent
  with the mesh adapter convention.
- No new spherely limitations encountered; no pip/network used.

## Regression

- `test_vector_foundation.py` rc=0
- `test_vector_relief_builder.py` rc=0
- `test_vector_domain_aggregation.py` rc=0
- `test_vector_transport_bridge.py` rc=0

## Deferred

- Full wind/moisture/ocean/ebalance ports -> V3b-2.
- Vector export -> V3c.
