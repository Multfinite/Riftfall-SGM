"""Transport bridge for vector-first domains (VEC-V3b-1, additive).

This module is the *geometry + conservative flux/divergence adapter* layer on
top of a V2 ``DomainGraph``.  It does **not** port wind/moisture/ocean/ebalance
and does **not** perform vector export (those are V3b-2/V3c).  It provides:

* enrichment of ``BoundaryEdge`` shared-boundary length + normal azimuth;
* a mesh-like view of a ``DomainGraph`` so the existing ``climate.solver``
  finite-volume operators (``divergence``, ``gradient``, ``project_flux``,
  ``velocity_to_flux``, ``flux_to_velocity``, ``project_velocity``,
  ``poisson_solve``) can be reused wherever their signatures already match;
* thin local helpers for conductance, flux arrays and residual diagnostics.

All climate/solver access is **read-only** (import only).  No production
climate module is modified.
"""
from __future__ import annotations

import math
from typing import Any, Sequence

import numpy as np

from . import spherical_ops as _so
from .domain_graph import BoundaryEdge, Domain, DomainGraph, AREA_REL_TOL
from .mesh_adapter import _normal_azimuth_deg_a_to_b

# Read-only reuse of the climate solver (finite-volume operators on a graph).
from planetgen.climate import solver as _solver


EARTH_RADIUS_M = 6_371_000.0


# ---------------------------------------------------------------------------
# Mesh-like view of a DomainGraph (lets climate.solver reuse its code paths).
# ---------------------------------------------------------------------------
class _MeshLike:
    """Duck-typed Mesh view over a DomainGraph.

    ``climate.solver.mesh_graph`` only needs ``.cells`` (with ``area_m2``,
    ``center_lon``, ``center_lat``) and ``.edges`` (with ``a``, ``b``,
    ``length_m``, ``shared_length_m``) plus ``.radius_m``.  ``Domain`` and
    ``BoundaryEdge`` already expose those names, so no data is copied.
    """

    __slots__ = ("radius_m", "cells", "edges", "strategy", "params")

    def __init__(self, graph: DomainGraph):
        self.radius_m = float(graph.radius_m)
        self.cells = list(graph.domains)
        self.edges = list(graph.edges)
        self.strategy = getattr(graph, "strategy", None)
        self.params = dict(getattr(graph, "params", {}) or {})

    @property
    def n_cells(self) -> int:
        return len(self.cells)

    @property
    def n_edges(self) -> int:
        return len(self.edges)


def as_mesh(graph: Any) -> _MeshLike:
    """Return a read-only Mesh-like view of a DomainGraph."""
    if isinstance(graph, _MeshLike):
        return graph
    if not (hasattr(graph, "domains") and hasattr(graph, "edges")
            and hasattr(graph, "radius_m")):
        raise ValueError("as_mesh: expected DomainGraph (or duck-typed graph)")
    return _MeshLike(graph)


# Aliases for discoverability.
domain_graph_as_mesh = as_mesh
to_mesh = as_mesh
mesh_like = as_mesh
to_mesh_like = as_mesh


def _as_graph(graph: Any) -> DomainGraph:
    if isinstance(graph, DomainGraph):
        return graph
    if hasattr(graph, "domains") and hasattr(graph, "edges") \
            and hasattr(graph, "radius_m"):
        return DomainGraph(
            radius_m=float(graph.radius_m),
            strategy=getattr(graph, "strategy", "transport-bridge"),
            params=dict(getattr(graph, "params", {}) or {}),
            anchors=dict(getattr(graph, "anchors", {}) or {}),
            provenance=dict(getattr(graph, "provenance", {}) or {}),
            domains=list(graph.domains),
            edges=list(graph.edges),
        )
    raise ValueError("expected DomainGraph (or duck-typed graph)")


# ---------------------------------------------------------------------------
# Boundary geometry enrichment (shared length + normal azimuth).
# ---------------------------------------------------------------------------
def _haversine(lon1, lat1, lon2, lat2, radius):
    p1 = math.radians(lat1)
    p2 = math.radians(lat2)
    dphi = math.radians(lat2 - lat1)
    dl = math.radians(lon2 - lon1)
    a = math.sin(dphi / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2.0 * radius * math.asin(min(1.0, math.sqrt(a)))


def _domain_geography(domain: Domain):
    return _so.geography_from_pieces(domain.polygon)


def compute_shared_boundary_length(domain_a: Domain, domain_b: Domain, *,
                                  radius_m: float) -> float:
    """Shared boundary length (m) between two domains via spherely."""
    try:
        ga = _domain_geography(domain_a)
        gb = _domain_geography(domain_b)
        return float(_so.shared_boundary_length_m(ga, gb, radius=radius_m))
    except Exception:
        return 0.0


def compute_normal_azimuth_deg(lon_a, lat_a, lon_b, lat_b):
    """Reuse mesh_adapter azimuth helper."""
    return float(_normal_azimuth_deg_a_to_b(lon_a, lat_a, lon_b, lat_b))


def enrich_boundary_edges(graph: Any, *, inplace: bool = False,
                          recompute_shared: bool = False) -> DomainGraph:
    """Fill ``normal_azimuth_deg_a_to_b`` (and optionally shared length).

    Returns a (possibly new) DomainGraph.  By default the input is not mutated.
    """
    g = _as_graph(graph)
    domains = list(g.domains)
    new_edges = []
    for ed in g.edges:
        a = domains[ed.a]
        b = domains[ed.b]
        normal = getattr(ed, "normal_azimuth_deg_a_to_b", None)
        if normal is None:
            normal = compute_normal_azimuth_deg(
                a.centroid_lon, a.centroid_lat, b.centroid_lon, b.centroid_lat)
        shared = float(ed.shared_length_m)
        if recompute_shared or not (math.isfinite(shared) and shared > 0.0):
            cand = compute_shared_boundary_length(a, b, radius_m=g.radius_m)
            if math.isfinite(cand) and cand > 0.0:
                shared = cand
        length = float(ed.length_m)
        if not (math.isfinite(length) and length > 0.0):
            length = _haversine(a.centroid_lon, a.centroid_lat,
                                b.centroid_lon, b.centroid_lat, g.radius_m)
            if not (math.isfinite(length) and length > 0.0):
                length = max(shared, 1.0)
        new_edges.append(BoundaryEdge(
            a=int(ed.a),
            b=int(ed.b),
            length_m=float(length),
            shared_length_m=float(shared),
            normal_azimuth_deg_a_to_b=float(normal) if normal is not None else None,
            kind=getattr(ed, "kind", "internal"),
        ))
    if inplace:
        g.edges[:] = new_edges
        return g
    return DomainGraph(
        radius_m=float(g.radius_m),
        strategy=getattr(g, "strategy", "transport-bridge"),
        params=dict(getattr(g, "params", {}) or {}),
        anchors=dict(getattr(g, "anchors", {}) or {}),
        provenance=dict(getattr(g, "provenance", {}) or {}),
        domains=domains,
        edges=new_edges,
    )


# Aliases.
enrich_graph = enrich_boundary_edges
add_boundary_normals = enrich_boundary_edges
fill_normals = enrich_boundary_edges
ensure_normals = enrich_boundary_edges
enrich_boundary_normals = enrich_boundary_edges
enrich_shared_lengths = lambda g, **kw: enrich_boundary_edges(g, recompute_shared=True, **kw)


# ---------------------------------------------------------------------------
# Graph operators (reuse climate.solver GraphOperators).
# ---------------------------------------------------------------------------
def to_graph_operators(graph: Any):
    """Build (or fetch cached) climate.solver.GraphOperators for a DomainGraph."""
    mesh_like = as_mesh(graph)
    return _solver.mesh_graph(mesh_like)


graph_operators = to_graph_operators
build_graph_operators = to_graph_operators
domain_graph_to_graph_operators = to_graph_operators


def _ops(graph: Any):
    return to_graph_operators(graph)


# ---------------------------------------------------------------------------
# Reused finite-volume operators (climate.solver signatures).
# ---------------------------------------------------------------------------
def divergence(graph: Any, flux: Any) -> np.ndarray:
    ops = _ops(graph)
    return np.asarray(_solver.divergence(ops, flux), dtype=np.float64)


def edge_difference(graph: Any, phi: Any) -> np.ndarray:
    ops = _ops(graph)
    return np.asarray(_solver.edge_difference(ops, phi), dtype=np.float64)


def edge_gradient(graph: Any, phi: Any) -> np.ndarray:
    ops = _ops(graph)
    return np.asarray(_solver.edge_gradient(ops, phi), dtype=np.float64)


def gradient(graph: Any, phi: Any) -> np.ndarray:
    ops = _ops(graph)
    return np.asarray(_solver.gradient(ops, phi), dtype=np.float64)


def weighted_laplacian(graph: Any, phi: Any) -> np.ndarray:
    ops = _ops(graph)
    return np.asarray(_solver.weighted_laplacian(ops, phi), dtype=np.float64)


laplacian = weighted_laplacian


def poisson_solve(graph: Any, rhs: Any, *, tol: float = _solver.DEFAULT_TOL,
                  max_iter: int = _solver.DEFAULT_MAX_ITER,
                  preconditioner: str = _solver.DEFAULT_PRECONDITIONER,
                  x0: Any = None) -> dict:
    ops = _ops(graph)
    return _solver.poisson_solve(ops, rhs, tol=tol, max_iter=max_iter,
                                 preconditioner=preconditioner, x0=x0)


def project_flux(graph: Any, flux: Any, *,
                 tol: float = _solver.DEFAULT_TOL,
                 max_iter: int = _solver.DEFAULT_MAX_ITER,
                 preconditioner: str = _solver.DEFAULT_PRECONDITIONER) -> dict:
    mesh_like = as_mesh(graph)
    return _solver.project_flux(mesh_like, flux, tol=tol, max_iter=max_iter,
                                preconditioner=preconditioner)


def velocity_to_flux(graph: Any, velocity: Any) -> np.ndarray:
    mesh_like = as_mesh(graph)
    return np.asarray(_solver.velocity_to_flux(mesh_like, velocity), dtype=np.float64)


def flux_to_velocity(graph: Any, flux: Any) -> np.ndarray:
    mesh_like = as_mesh(graph)
    return np.asarray(_solver.flux_to_velocity(mesh_like, flux), dtype=np.float64)


def project_velocity(graph: Any, velocity: Any, *,
                    tol: float = _solver.DEFAULT_TOL,
                    max_iter: int = _solver.DEFAULT_MAX_ITER,
                    preconditioner: str = _solver.DEFAULT_PRECONDITIONER) -> dict:
    mesh_like = as_mesh(graph)
    return _solver.project_velocity(mesh_like, velocity, tol=tol,
                                   max_iter=max_iter,
                                   preconditioner=preconditioner)


# ---------------------------------------------------------------------------
# Minimal local operators / diagnostics.
# ---------------------------------------------------------------------------
def conductance(graph: Any) -> np.ndarray:
    """k_e = shared_length_m / length_m for each edge."""
    g = _as_graph(graph)
    if g.n_edges == 0:
        return np.zeros(0, dtype=np.float64)
    L = np.asarray([e.length_m for e in g.edges], dtype=np.float64)
    S = np.asarray([e.shared_length_m for e in g.edges], dtype=np.float64)
    return S / L


def edge_lengths(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.asarray([e.length_m for e in g.edges], dtype=np.float64)


def shared_lengths(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.asarray([e.shared_length_m for e in g.edges], dtype=np.float64)


def normal_azimuths(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    out = []
    for e in g.edges:
        v = getattr(e, "normal_azimuth_deg_a_to_b", None)
        out.append(float(v) if v is not None and math.isfinite(v) else float("nan"))
    return np.asarray(out, dtype=np.float64)


def edge_a(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.asarray([e.a for e in g.edges], dtype=np.int64)


def edge_b(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.asarray([e.b for e in g.edges], dtype=np.int64)


def areas(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.asarray([d.area_m2 for d in g.domains], dtype=np.float64)


def zero_flux(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.zeros(g.n_edges, dtype=np.float64)


def ones_flux(graph: Any) -> np.ndarray:
    g = _as_graph(graph)
    return np.ones(g.n_edges, dtype=np.float64)


def flux_residual_sum(graph: Any, flux: Any) -> float:
    """Σ area_i * div_i (should be ~0 for any flux on closed graph)."""
    div = divergence(graph, flux)
    a = areas(graph)
    return float(np.sum(a * div))


def antisymmetry_check(graph: Any, flux: Any) -> bool:
    """Check that negating flux negates divergence (linear antisymmetry)."""
    f = np.asarray(flux, dtype=np.float64)
    d1 = divergence(graph, f)
    d2 = divergence(graph, -f)
    return bool(np.allclose(d1, -d2))


def is_finite_graph(graph: Any) -> bool:
    g = _as_graph(graph)
    if not (math.isfinite(g.radius_m) and g.radius_m > 0):
        return False
    for d in g.domains:
        if not (math.isfinite(d.centroid_lon) and math.isfinite(d.centroid_lat)
                and math.isfinite(d.area_m2) and d.area_m2 > 0):
            return False
        if d.representative_xyz is not None:
            if not all(math.isfinite(float(x)) for x in d.representative_xyz):
                return False
    for e in g.edges:
        if not (math.isfinite(e.length_m) and e.length_m > 0
                and math.isfinite(e.shared_length_m) and e.shared_length_m > 0):
            return False
        if e.normal_azimuth_deg_a_to_b is not None and not math.isfinite(e.normal_azimuth_deg_a_to_b):
            return False
    for d in g.domains:
        if not (math.isfinite(d.centroid_lon) and math.isfinite(d.centroid_lat)):
            return False
    return True


def normal_azimuth_deg_a_to_b(lon_a, lat_a, lon_b, lat_b):
    return compute_normal_azimuth_deg(lon_a, lat_a, lon_b, lat_b)


__all__ = [
    "as_mesh", "domain_graph_as_mesh", "to_mesh", "mesh_like", "to_mesh_like",
    "_MeshLike",
    "enrich_boundary_edges", "enrich_graph", "add_boundary_normals",
    "fill_normals", "ensure_normals", "enrich_boundary_normals",
    "enrich_shared_lengths",
    "compute_shared_boundary_length", "compute_normal_azimuth_deg",
    "to_graph_operators", "graph_operators", "build_graph_operators",
    "domain_graph_to_graph_operators",
    "divergence", "edge_difference", "edge_gradient", "gradient",
    "weighted_laplacian", "laplacian", "poisson_solve", "project_flux",
    "velocity_to_flux", "flux_to_velocity", "project_velocity",
    "conductance", "edge_lengths", "shared_lengths", "normal_azimuths",
    "edge_a", "edge_b", "areas", "zero_flux", "ones_flux",
    "flux_residual_sum", "antisymmetry_check", "is_finite_graph",
    "normal_azimuth_deg_a_to_b",
    "AREA_REL_TOL",
]
