"""Coverage/topology validation helpers for vector regions (V1b)."""
from __future__ import annotations

import math
from typing import Any

from . import spherical_ops as _so
from .policy import CoveragePolicy
from .domain_graph import DomainGraph
from .dissolve import dissolve_pieces, _flatten_if_needed
from .spherical_ops import geography_from_pieces as _gfp, area_m2


def _policy(policy):
    if policy is None:
        return CoveragePolicy()
    if isinstance(policy, CoveragePolicy):
        return policy
    try:
        return CoveragePolicy(**policy)
    except Exception:
        return CoveragePolicy()


def remove_duplicate_edges(graph: DomainGraph) -> DomainGraph:
    seen = set()
    new_edges = []
    for e in graph.edges:
        a, b = int(e.a), int(e.b)
        if a == b:
            continue
        if a > b:
            a, b = b, a
        if (a, b) in seen:
            continue
        seen.add((a, b))
        # rebuild with canonical orientation if needed
        if int(e.a) != a:
            from .domain_graph import BoundaryEdge
            new_edges.append(BoundaryEdge(
                a=a, b=b, length_m=e.length_m, shared_length_m=e.shared_length_m,
                normal_azimuth_deg_a_to_b=e.normal_azimuth_deg_a_to_b, kind=e.kind,
            ))
        else:
            new_edges.append(e)
    graph.edges = new_edges
    return graph


def clean_edges(graph: DomainGraph) -> DomainGraph:
    return remove_duplicate_edges(graph)


def validate_coverage(graph: DomainGraph, *, check_overlaps: bool = False,
                     small_mesh: bool = False, policy=None, radius: float | None = None) -> dict:
    policy = _policy(policy)
    report = dict(graph.validate())
    errors = list(report.get("errors", []))
    overlaps_checked = bool(check_overlaps or small_mesh or getattr(policy, "check_overlaps", False))
    overlap_pairs = []
    if overlaps_checked:
        n = graph.n_domains
        for i in range(n):
            for j in range(i + 1, n):
                try:
                    gi = _gfp(graph.domains[i].polygon)
                    gj = _gfp(graph.domains[j].polygon)
                    inter = _so.intersection(gi, gj)
                    if _so.is_empty(inter):
                        ia = 0.0
                    else:
                        ia = area_m2(inter)
                except Exception as exc:
                    errors.append(f"overlap-check-error:{i}-{j}:{exc}")
                    continue
                tol = max(float(getattr(policy, "overlap_tolerance_m2", 1.0) or 1.0),
                          float(getattr(policy, "overlap_tolerance", 1.0) or 1.0),
                          float(getattr(policy, "min_area_m2", 0.0) or 0.0))
                if ia > tol:
                    overlap_pairs.append((i, j, float(ia)))
                    errors.append(f"overlap:{i}-{j}")
    report["coverage_checked"] = True
    report["overlaps_checked"] = overlaps_checked
    report["overlap_pairs"] = overlap_pairs
    report["coverage_ok"] = (len(overlap_pairs) == 0)
    report["errors"] = errors
    report["ok"] = (len(errors) == 0) and bool(report.get("ok", False) if "ok" in report else True)
    # preserve original ok if no new errors? recompute based on errors list
    report["ok"] = (len(errors) == 0)
    return report


def validate_topology(graph: DomainGraph, **kwargs) -> dict:
    return validate_coverage(graph, **kwargs)


# Method injection into DomainGraph
def _inject():
    _vc = globals()["validate_coverage"]
    _vt = globals()["validate_topology"]
    _rde = globals()["remove_duplicate_edges"]
    _ce = globals()["clean_edges"]

    def validate_coverage(self, *, check_overlaps=False, small_mesh=False, policy=None):
        return _vc(self, check_overlaps=check_overlaps, small_mesh=small_mesh, policy=policy)
    def validate_topology(self, *, check_overlaps=False, small_mesh=False, policy=None):
        return _vt(self, check_overlaps=check_overlaps, small_mesh=small_mesh, policy=policy)
    def remove_duplicate_edges(self):
        return _rde(self)
    def clean_edges(self):
        return _ce(self)
    DomainGraph.validate_coverage = validate_coverage
    DomainGraph.validate_topology = validate_topology
    DomainGraph.remove_duplicate_edges = remove_duplicate_edges
    DomainGraph.clean_edges = clean_edges


_inject()

__all__ = [
    "CoveragePolicy",
    "remove_duplicate_edges", "clean_edges",
    "validate_coverage", "validate_topology",
]