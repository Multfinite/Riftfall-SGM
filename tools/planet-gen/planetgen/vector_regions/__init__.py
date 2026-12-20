"""Vector-first domain graph foundation (V1a, additive)."""

from .domain_graph import BoundaryEdge, Domain, DomainGraph, AREA_REL_TOL
from .mesh_adapter import mesh_to_domain_graph
from .vector_regions_schema import SCHEMA, VERSION, to_dict, from_dict
from . import spherical_ops
from .policy import CoveragePolicy, DissolvePolicy
from .dissolve import dissolve_pieces
from .coverage import validate_coverage, validate_topology
from .relief_builder import (
    build_relief_domain_graph, build_relief_domains, build_domains,
    build_relief_anchored_domains, build_relief_graph, ReliefAnchoredBuilder,
    build_relief, relief_build, build_relief_builder,
)

__all__ = [
    "BoundaryEdge", "Domain", "DomainGraph", "AREA_REL_TOL",
    "mesh_to_domain_graph", "SCHEMA", "VERSION", "to_dict", "from_dict",
    "spherical_ops", "CoveragePolicy", "DissolvePolicy", "dissolve_pieces",
    "validate_coverage", "validate_topology",
    "build_relief_domain_graph", "build_relief_domains", "build_domains",
    "build_relief_anchored_domains", "build_relief_graph", "ReliefAnchoredBuilder",
    "build_relief", "relief_build", "build_relief_builder",
]
