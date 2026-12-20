"""Read-only adapter: climate.mesh.Mesh -> vector.DomainGraph.

Does not modify Mesh/solver/wind/moisture/ocean/polygons. It only maps existing
mesh cells/edges into the VEC-0 DomainGraph shape.
"""
from __future__ import annotations

import math
from typing import Sequence

from planetgen.climate import mesh as mesh_mod
from planetgen.climate.mesh import Mesh

from .domain_graph import BoundaryEdge, Domain, DomainGraph

# Provenance label for the legacy icosahedral mesh reference adapter.
# "relief-anchored" (design §3) is reserved for V2 relief-built vector-regions
# products; a mesh-derived debug/reference graph must not claim relief origin.
MESH_ADAPTER_STRATEGY = "mesh-adapter"


def _xyz_from_lonlat(lon_deg: float, lat_deg: float) -> tuple[float, float, float]:
    lon = math.radians(float(lon_deg))
    lat = math.radians(float(lat_deg))
    clat = math.cos(lat)
    return (clat * math.cos(lon), clat * math.sin(lon), math.sin(lat))


def _normal_azimuth_deg_a_to_b(lon_a: float, lat_a: float, lon_b: float, lat_b: float) -> float:
    # Approximate local azimuth from A to B on sphere (degrees from north, east-positive).
    lon1 = math.radians(lon_a)
    lat1 = math.radians(lat_a)
    lon2 = math.radians(lon_b)
    lat2 = math.radians(lat_b)
    dlon = lon2 - lon1
    x = math.sin(dlon) * math.cos(lat2)
    y = math.cos(lat1) * math.sin(lat2) - math.sin(lat1) * math.cos(lat2) * math.cos(dlon)
    az = math.degrees(math.atan2(x, y))
    return (az + 360.0) % 360.0


def mesh_to_domain_graph(mesh: Mesh, *, is_water: Sequence[bool] | None = None,
                         landform_class: Sequence[int] | None = None,
                         height_m: Sequence[float] | None = None,
                         strategy: str = MESH_ADAPTER_STRATEGY) -> DomainGraph:
    n = mesh.n_cells
    if is_water is not None and len(is_water) != n:
        raise ValueError("is_water length mismatch")
    if landform_class is not None and len(landform_class) != n:
        raise ValueError("landform_class length mismatch")
    if height_m is not None and len(height_m) != n:
        raise ValueError("height_m length mismatch")

    domains: list[Domain] = []
    for i, c in enumerate(mesh.cells):
        water = bool(is_water[i]) if is_water is not None else None
        kind = "ocean" if water is True else ("land" if water is False else "unknown")
        elev = float(height_m[i]) if height_m is not None else None
        domains.append(Domain(
            id=int(c.id),
            centroid_lon=float(c.center_lon),
            centroid_lat=float(c.center_lat),
            area_m2=float(c.area_m2),
            polygon=c.polygon,
            neighbors=[int(x) for x in c.neighbors],
            kind=kind,
            elevation_min_m=elev,
            elevation_max_m=elev,
            elevation_mean_m=elev,
            landform_class=int(landform_class[i]) if landform_class is not None else None,
            representative_xyz=_xyz_from_lonlat(c.center_lon, c.center_lat),
            is_water=water,
        ))

    edges: list[BoundaryEdge] = []
    for e in mesh.edges:
        ca = mesh.cells[e.a]
        cb = mesh.cells[e.b]
        edges.append(BoundaryEdge(
            a=int(e.a),
            b=int(e.b),
            length_m=float(e.length_m),
            shared_length_m=float(e.shared_length_m),
            normal_azimuth_deg_a_to_b=_normal_azimuth_deg_a_to_b(
                ca.center_lon, ca.center_lat, cb.center_lon, cb.center_lat),
            kind="internal",
        ))

    params = {
        "source_schema": getattr(mesh_mod, "SCHEMA", "planet.climate-mesh/1"),
        "source_strategy": getattr(mesh, "strategy", None),
        "source_params": dict(getattr(mesh, "params", {}) or {}),
    }
    return DomainGraph(radius_m=float(mesh.radius_m), strategy=strategy, params=params,
                       domains=domains, edges=edges)
