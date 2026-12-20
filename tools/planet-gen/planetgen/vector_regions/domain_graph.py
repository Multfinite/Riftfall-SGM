"""Vector-first domain graph (TO-BE VEC-0/V1, additive).

This module does NOT replace climate.mesh. It defines the target Domain/BoundaryEdge
shape from docs/plans/vector-regions-design.md §2 and a validate() with mesh-like
invariants. Mesh adapter builds this graph from existing Mesh objects.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

import numpy as np

EARTH_RADIUS_M = 6_371_000.0
AREA_REL_TOL = 1e-9
_FOUR_PI = 4.0 * math.pi
_DEG = math.pi / 180.0


@dataclass(frozen=True)
class Domain:
    id: int
    centroid_lon: float
    centroid_lat: float
    area_m2: float
    polygon: list
    neighbors: list[int] = field(default_factory=list)
    kind: str = "unknown"
    elevation_min_m: float | None = None
    elevation_max_m: float | None = None
    elevation_mean_m: float | None = None
    landform_class: int | None = None
    representative_xyz: tuple[float, float, float] | None = None
    is_water: bool | None = None
    internal_water: bool = False
    internal_water_cells: list = field(default_factory=list)

    @property
    def center_lon(self) -> float:
        return self.centroid_lon

    @property
    def center_lat(self) -> float:
        return self.centroid_lat


@dataclass(frozen=True)
class BoundaryEdge:
    a: int
    b: int
    length_m: float
    shared_length_m: float
    normal_azimuth_deg_a_to_b: float | None = None
    kind: str = "internal"


@dataclass
class DomainGraph:
    radius_m: float
    strategy: str = "relief-anchored"
    params: dict = field(default_factory=dict)
    anchors: dict = field(default_factory=dict)
    provenance: dict = field(default_factory=dict)
    domains: list[Domain] = field(default_factory=list)
    edges: list[BoundaryEdge] = field(default_factory=list)

    @property
    def n_domains(self) -> int:
        return len(self.domains)

    @property
    def n_edges(self) -> int:
        return len(self.edges)

    def neighbors(self, i: int) -> list[int]:
        return list(self.domains[i].neighbors)

    def _ensure_xyz(self) -> np.ndarray:
        xyz = []
        for d in self.domains:
            if d.representative_xyz is not None:
                xyz.append(d.representative_xyz)
            else:
                lon = math.radians(d.centroid_lon)
                lat = math.radians(d.centroid_lat)
                xyz.append((math.cos(lat) * math.cos(lon),
                            math.cos(lat) * math.sin(lon),
                            math.sin(lat)))
        return np.asarray(xyz, dtype=np.float64)

    def validate(self) -> dict:
        n = len(self.domains)
        ecount = len(self.edges)
        errors: list[str] = []
        ids_ok = all(d.id == i for i, d in enumerate(self.domains))
        if not ids_ok:
            errors.append("ids-not-sequential")
        coords_ok = True
        area_sum = 0.0
        for d in self.domains:
            if not (math.isfinite(d.centroid_lon) and math.isfinite(d.centroid_lat)):
                coords_ok = False
                errors.append(f"centroid-nonfinite:{d.id}")
            elif not (-180.0 <= d.centroid_lon <= 180.0 and -90.0 <= d.centroid_lat <= 90.0):
                coords_ok = False
                errors.append(f"centroid-out-of-range:{d.id}")
            if d.representative_xyz is not None:
                try:
                    _xyz_vals = [float(x) for x in d.representative_xyz]
                except (TypeError, ValueError):
                    _xyz_vals = None
                if (_xyz_vals is None or len(_xyz_vals) != 3
                        or not all(math.isfinite(v) for v in _xyz_vals)):
                    coords_ok = False
                    errors.append(f"representative-xyz-invalid:{d.id}")
            if not (math.isfinite(d.area_m2) and d.area_m2 > 0.0):
                errors.append(f"area-invalid:{d.id}")
            area_sum += float(d.area_m2)
            if not isinstance(d.polygon, list):
                errors.append(f"polygon-invalid:{d.id}")
            if any((j < 0 or j >= n or j == d.id) for j in d.neighbors):
                errors.append(f"neighbor-range:{d.id}")
            if list(d.neighbors) != sorted(set(d.neighbors)):
                errors.append(f"neighbors-not-sorted-unique:{d.id}")
        sphere_area = _FOUR_PI * float(self.radius_m) ** 2
        area_rel_error = abs(area_sum - sphere_area) / sphere_area if sphere_area > 0 else float("inf")
        if area_rel_error > AREA_REL_TOL:
            errors.append("area-sum-mismatch")
        neighbors_symmetric = True
        for i, d in enumerate(self.domains):
            for j in d.neighbors:
                if i not in self.domains[j].neighbors:
                    neighbors_symmetric = False
                    errors.append(f"neighbor-asym:{i}-{j}")
        edge_orientation_ok = True
        edges_match_cells = True
        lengths_ok = True
        seen = set()
        pairs_from_domains = set()
        for i, d in enumerate(self.domains):
            for j in d.neighbors:
                if i < j:
                    pairs_from_domains.add((i, j))
        for ed in self.edges:
            pair = (ed.a, ed.b)
            if not (0 <= ed.a < ed.b < n):
                edge_orientation_ok = False
                errors.append(f"edge-range:{pair}")
            if pair in seen:
                edges_match_cells = False
                errors.append(f"edge-dup:{pair}")
            seen.add(pair)
            if not (math.isfinite(ed.length_m) and ed.length_m > 0.0):
                lengths_ok = False
                errors.append(f"edge-length:{pair}")
            if not (math.isfinite(ed.shared_length_m) and ed.shared_length_m > 0.0):
                lengths_ok = False
                errors.append(f"edge-shared-length:{pair}")
        if seen != pairs_from_domains:
            edges_match_cells = False
            errors.append("edges-do-not-match-neighbors")
        report = {
            "ok": len(errors) == 0,
            "n_domains": n,
            "n_edges": ecount,
            "area_sum_m2": area_sum,
            "sphere_area_m2": sphere_area,
            "area_rel_error": area_rel_error,
            "ids_ok": ids_ok,
            "coords_ok": coords_ok,
            "neighbors_symmetric": neighbors_symmetric,
            "edge_orientation_ok": edge_orientation_ok,
            "edges_match_cells": edges_match_cells,
            "lengths_ok": lengths_ok,
            "errors": errors,
        }
        return report
