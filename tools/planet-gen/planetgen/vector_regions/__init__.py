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
from . import transport
from . import graph_transport
from . import domain_transport
from .transport import (
    as_mesh, enrich_boundary_edges, to_graph_operators, divergence, gradient,
    project_flux, velocity_to_flux, flux_to_velocity, project_velocity,
    poisson_solve, flux_residual_sum, antisymmetry_check, is_finite_graph,
)
from .domain_transport import *
from . import domain_climate
from . import domain_energy
from . import domain_wind
from . import domain_ocean
from . import vector_export
from .domain_climate import *
from .domain_energy import *
from .domain_wind import *
from .domain_ocean import *
from .vector_export import *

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
    "transport", "graph_transport",
    "as_mesh", "enrich_boundary_edges", "to_graph_operators", "divergence", "gradient",
    "project_flux", "velocity_to_flux", "flux_to_velocity", "project_velocity",
    "poisson_solve", "flux_residual_sum", "antisymmetry_check", "is_finite_graph",
    "domain_transport",
]
from . import domain_transport as _dt
__all__ = __all__ + [n for n in getattr(_dt, "__all__", []) if n not in __all__]
from . import domain_climate as _dc
__all__ = __all__ + [n for n in getattr(_dc, "__all__", []) if n not in __all__]
from . import domain_energy as _de
__all__ = __all__ + [n for n in getattr(_de, "__all__", []) if n not in __all__]
from . import domain_wind as _dw
__all__ = __all__ + [n for n in getattr(_dw, "__all__", []) if n not in __all__]
from . import domain_ocean as _do
__all__ = __all__ + [n for n in getattr(_do, "__all__", []) if n not in __all__]
from . import vector_export as _ve
__all__ = __all__ + [n for n in getattr(_ve, "__all__", []) if n not in __all__]

from . import vector_pipeline
from .vector_pipeline import run_pipeline_vector, STAGE_MAP as VECTOR_PIPELINE_STAGE_MAP
__all__ = __all__ + ["vector_pipeline", "run_pipeline_vector", "VECTOR_PIPELINE_STAGE_MAP"]
