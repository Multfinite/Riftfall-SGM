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
from . import domain_aggregation
from .domain_aggregation import (
    sample_inputs_to_domains, aggregate_rasters_to_domains, aggregate_to_domains,
    centroid_sample_to_domains, area_weighted_sample_to_domains,
    domain_conservation_report, conservation_report, conservation_report_domains,
    sample_inputs_to_domain_graph, aggregate_domain_inputs, build_domain_attributes,
)

__all__ = [
    "BoundaryEdge", "Domain", "DomainGraph", "AREA_REL_TOL",
    "mesh_to_domain_graph", "SCHEMA", "VERSION", "to_dict", "from_dict",
    "spherical_ops", "CoveragePolicy", "DissolvePolicy", "dissolve_pieces",
    "validate_coverage", "validate_topology",
    "build_relief_domain_graph", "build_relief_domains", "build_domains",
    "build_relief_anchored_domains", "build_relief_graph", "ReliefAnchoredBuilder",
    "build_relief", "relief_build", "build_relief_builder",
    "domain_aggregation", "sample_inputs_to_domains", "aggregate_rasters_to_domains",
    "aggregate_to_domains", "centroid_sample_to_domains",
    "area_weighted_sample_to_domains", "domain_conservation_report",
    "conservation_report", "conservation_report_domains",
    "sample_inputs_to_domain_graph", "aggregate_domain_inputs", "build_domain_attributes",
]
