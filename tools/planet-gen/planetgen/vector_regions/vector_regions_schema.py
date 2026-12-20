"""Schema draft for planet.vector-regions/1 (VEC-0/V1 additive).

No CLI/export wiring. Draft only.
"""
from __future__ import annotations

from typing import Any, Mapping

from .domain_graph import BoundaryEdge, Domain, DomainGraph

SCHEMA = "planet.vector-regions/1"
VERSION = 1
DEFAULT_STRATEGY = "relief-anchored"
AREA_REL_TOL = 1e-9


def to_dict(graph: DomainGraph, *, include_polygons: bool = True) -> dict[str, Any]:
    domains = []
    for d in graph.domains:
        item = {
            "id": int(d.id),
            "centroid": {"lon": float(d.centroid_lon), "lat": float(d.centroid_lat)},
            "area_m2": float(d.area_m2),
            "kind": d.kind,
            "elevation_m": {
                "min": d.elevation_min_m,
                "max": d.elevation_max_m,
                "mean": d.elevation_mean_m,
            },
            "landform_class": d.landform_class,
            "is_water": d.is_water,
            "internal_water": bool(getattr(d, "internal_water", False)),
            "internal_water_cells": [list(c) for c in getattr(d, "internal_water_cells", [])],
            "neighbors": [int(x) for x in d.neighbors],
        }
        if d.representative_xyz is not None:
            item["representative_xyz"] = [float(x) for x in d.representative_xyz]
        if include_polygons:
            item["polygon"] = d.polygon
        domains.append(item)
    edges = []
    for e in graph.edges:
        edges.append({
            "a": int(e.a),
            "b": int(e.b),
            "length_m": float(e.length_m),
            "shared_length_m": float(e.shared_length_m),
            "normal_azimuth_deg_a_to_b": e.normal_azimuth_deg_a_to_b,
            "kind": e.kind,
        })
    return {
        "schema": SCHEMA,
        "version": VERSION,
        "strategy": graph.strategy or DEFAULT_STRATEGY,
        "radius_m": float(graph.radius_m),
        "domains": domains,
        "edges": edges,
        "anchors": dict(getattr(graph, "anchors", {}) or {}),
        "provenance": dict(getattr(graph, "provenance", {}) or {}),
        "validate": graph.validate(),
        "params": dict(graph.params),
    }


def from_dict(data: Mapping[str, Any]) -> DomainGraph:
    if data.get("schema") != SCHEMA:
        raise ValueError(f"schema must be {SCHEMA!r}")
    if int(data.get("version", -1)) != VERSION:
        raise ValueError(f"version must be {VERSION}")
    domains = []
    for raw in data.get("domains", []):
        c = raw.get("centroid", {})
        elev = raw.get("elevation_m", {}) or {}
        domains.append(Domain(
            id=int(raw["id"]),
            centroid_lon=float(c["lon"]),
            centroid_lat=float(c["lat"]),
            area_m2=float(raw["area_m2"]),
            polygon=list(raw.get("polygon", [])),
            neighbors=[int(x) for x in raw.get("neighbors", [])],
            kind=str(raw.get("kind", "unknown")),
            elevation_min_m=elev.get("min"),
            elevation_max_m=elev.get("max"),
            elevation_mean_m=elev.get("mean"),
            landform_class=raw.get("landform_class"),
            representative_xyz=tuple(raw["representative_xyz"]) if raw.get("representative_xyz") is not None else None,
            is_water=raw.get("is_water"),
            internal_water=bool(raw.get("internal_water", False)),
            internal_water_cells=[list(c) for c in raw.get("internal_water_cells", [])],
        ))
    edges = []
    for raw in data.get("edges", []):
        edges.append(BoundaryEdge(
            a=int(raw["a"]),
            b=int(raw["b"]),
            length_m=float(raw["length_m"]),
            shared_length_m=float(raw["shared_length_m"]),
            normal_azimuth_deg_a_to_b=raw.get("normal_azimuth_deg_a_to_b"),
            kind=str(raw.get("kind", "internal")),
        ))
    params = dict(data.get("params", {}))
    anchors = data.get("anchors", None)
    if anchors is None:
        anchors = params.get("anchors", {})
    provenance = data.get("provenance", None)
    if provenance is None:
        provenance = params.get("provenance", {})
    return DomainGraph(
        radius_m=float(data["radius_m"]),
        strategy=str(data.get("strategy", DEFAULT_STRATEGY)),
        params=params,
        domains=domains,
        edges=edges,
        anchors=dict(anchors or {}),
        provenance=dict(provenance or {}),
    )
