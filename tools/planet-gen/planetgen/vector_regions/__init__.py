"""Vector-first domain graph foundation (V1a, additive)."""

from .domain_graph import BoundaryEdge, Domain, DomainGraph, AREA_REL_TOL
from .mesh_adapter import mesh_to_domain_graph
from .vector_regions_schema import SCHEMA, VERSION, to_dict, from_dict

__all__ = [
    "BoundaryEdge", "Domain", "DomainGraph", "AREA_REL_TOL",
    "mesh_to_domain_graph", "SCHEMA", "VERSION", "to_dict", "from_dict",
]
