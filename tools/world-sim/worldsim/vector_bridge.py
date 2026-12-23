"""E1/E2: one-way vector -> grid adapter for SIM diagnostics (explicit cache).

Vector-native GEN writes boundary/fault information as vector-feature records
(``MultiLineString`` Euler arcs) instead of raster grids. Several SIM plugins
consume the legacy diagnostic grids ``boundary_type`` / ``strain_rate`` /
``fault_density``. This module rasterizes the ALREADY-VECTOR arcs into those
grids as an explicit, regenerable derived cache:

* direction is one-way: ``vector features -> grids``; nothing here feeds back
  into vector geometry, and the vector table stays canonical;
* the cache is keyed by a digest of the vector table; a changed table is
  re-derived, an unchanged one is reused (no silent staleness);
* if the vector table is absent, nothing is written - plugins then skip
  honestly instead of receiving fake zero grids;
* every derived field carries ``proxy: True`` and ``derivedFrom`` provenance,
  and each derivation appends a record to ``provenance.derivedInputs``.

This is deliberately NOT a fallback: the grids are never a source of truth and
never persisted as GEN output; they exist only inside a running SIM state.
"""
from __future__ import annotations

import hashlib
import json
from typing import Any, Iterable

SECONDS_PER_YEAR = 365.25 * 86400.0

# Canon boundary codes (planet-gen `litoform_maps.BOUNDARY_CODES`,
# geology-data-contract §5.2): 0 undefined, 1 divergent, 2 convergent,
# 3 subduction, 4 collision, 5 transform, 6 passive, 7 fracture_zone, ...
BOUNDARY_CODES = {
    "undefined": 0, "divergent": 1, "convergent": 2, "subduction": 3,
    "collision": 4, "transform": 5, "passive": 6, "fracture_zone": 7,
    "triple_junction": 8, "intraplate": 9, "accretionary": 10,
    "back_arc": 11, "other": 12,
}

# Litoform -> canon boundary code. Only motion-arc litoforms (edge features
# between plates) are listed; intraplate litoforms (volcano, LIP, ...) do not
# describe a boundary and are ignored.
LITOFORM_BOUNDARY_CODE: dict[str, str] = {
    "MidOceanRidge": "divergent",
    "ContinentalRift": "divergent",
    "SubductionZone": "subduction",
    "IslandArc": "convergent",
    "Suture": "collision",
    "OrogenicBelt": "collision",
    "Transform": "transform",
    "FractureZone": "fracture_zone",
    "PassiveContinentalBoundary": "passive",
    "TerraneBoundary": "accretionary",
    "AseismicRidge": "other",
}

# Proxy relative-motion magnitude (mm/yr) per canon boundary code. These are
# representative speeds standing in for the Euler approach speed that the
# removed GEN ny×nx loop computed per cell; they feed the strain-rate proxy
# formula unchanged: strain = speed_mm_yr * 1e-3 / SECONDS_PER_YEAR / cell_m.
BOUNDARY_SPEED_MM_YR = {
    BOUNDARY_CODES["divergent"]: 20.0,
    BOUNDARY_CODES["convergent"]: 50.0,
    BOUNDARY_CODES["subduction"]: 70.0,
    BOUNDARY_CODES["collision"]: 45.0,
    BOUNDARY_CODES["transform"]: 30.0,
    BOUNDARY_CODES["passive"]: 5.0,
    BOUNDARY_CODES["fracture_zone"]: 10.0,
    BOUNDARY_CODES["accretionary"]: 25.0,
    BOUNDARY_CODES["other"]: 10.0,
}

VECTOR_FEATURE_FIELDS = (
    "lithosphere.vector_features",
    "lithosphere.plate_outlines",
    "hydrosphere.river_network",
    "hydrosphere.lakes",
)

DERIVED_FIELDS = (
    "lithosphere.boundary_type",
    "lithosphere.strain_rate",
    "lithosphere.fault_density",
    "lithosphere.fault_id",
    "lithosphere.fault_type",
    "lithosphere.fault_slip_rate_mm_yr",
)

# Код границы -> тип фаулта (как в GEN state_export._FAULT_OF).
FAULT_TYPE_OF_CODE = {
    BOUNDARY_CODES["transform"]: "strike_slip",
    BOUNDARY_CODES["fracture_zone"]: "transform_fault",
    BOUNDARY_CODES["subduction"]: "thrust",
    BOUNDARY_CODES["convergent"]: "thrust",
    BOUNDARY_CODES["collision"]: "reverse",
    BOUNDARY_CODES["divergent"]: "normal",
}
FAULT_TYPE_NAMES = (
    "unknown", "normal", "reverse", "thrust", "strike_slip",
    "strike_slip_normal", "strike_slip_reverse", "oblique", "detachment",
    "listric", "transform_fault", "other",
)


def _table_data(state: dict[str, Any], field_id: str) -> list:
    obj = state.get("layers", {}).get("static", {}).get(field_id)
    if isinstance(obj, dict) and isinstance(obj.get("data"), list):
        return obj["data"]
    return []


def _collect_arcs(state: dict[str, Any]) -> list[tuple[str, list[list[tuple[float, float]]]]]:
    """Yield ``(litoform, [polyline, ...])`` for every vector line record."""
    arcs: list[tuple[str, list[list[tuple[float, float]]]]] = []
    for field_id in VECTOR_FEATURE_FIELDS:
        for rec in _table_data(state, field_id):
            if not isinstance(rec, dict):
                continue
            props = rec.get("properties") or {}
            lito = props.get("litoform")
            if not lito or lito not in LITOFORM_BOUNDARY_CODE:
                continue
            geom = rec.get("geometry")
            if not isinstance(geom, dict):
                continue
            gtype = geom.get("type")
            coords = geom.get("coordinates")
            lines: list[list[tuple[float, float]]] = []
            if gtype == "LineString" and isinstance(coords, list):
                lines = [coords]
            elif gtype == "MultiLineString" and isinstance(coords, list):
                lines = coords
            for line in lines:
                pts = [(float(p[0]), float(p[1])) for p in line
                       if isinstance(p, (list, tuple)) and len(p) >= 2]
                if len(pts) >= 2:
                    arcs.append((str(lito), [pts]))
    return arcs


def _digest(payload: Any) -> str:
    text = json.dumps(payload, sort_keys=True, ensure_ascii=False,
                      separators=(",", ":"))
    return "sha256:" + hashlib.sha256(text.encode("utf-8")).hexdigest()


def _vector_digest(state: dict[str, Any]) -> str:
    tables = {fid: _table_data(state, fid) for fid in VECTOR_FEATURE_FIELDS}
    return _digest(tables)


def _walk_cells(p0: tuple[float, float], p1: tuple[float, float], ny: int, nx: int):
    """Grid cells crossed by a lon/lat segment; wraps across the antimeridian."""
    x0 = (p0[0] + 180.0) / 360.0 * nx
    y0 = (90.0 - p0[1]) / 180.0 * ny
    x1 = (p1[0] + 180.0) / 360.0 * nx
    y1 = (90.0 - p1[1]) / 180.0 * ny
    dx = x1 - x0
    if abs(dx) > nx / 2.0:  # shorter way is across the seam
        dx = dx - nx if dx > 0 else dx + nx
    dy = y1 - y0
    steps = max(1, int(round(max(abs(dx), abs(dy)) * 2)))
    for k in range(steps + 1):
        t = k / steps
        x = (x0 + dx * t) % nx
        y = y0 + dy * t
        i = int(x) % nx
        j = max(0, min(ny - 1, int(y)))
        yield j, i


def derive_vector_diagnostic_grids(
    state: dict[str, Any], *,
    planet_radius_km: float = 9556.5,
    force: bool = False,
) -> dict[str, Any]:
    """Rasterize vector arcs into SIM diagnostic grids as an explicit cache.

    Writes the derived fields into their contract layers only when the
    vector tables are present, and only when the cache is missing/stale
    (``force`` overrides): ``diagnostic.lithosphere.{boundary_type,
    strain_rate, fault_density, fault_id, fault_type}``,
    ``static.lithosphere.{fault_id, fault_type}`` and
    ``initial.lithosphere.fault_slip_rate_mm_yr``. Returns a summary dict;
    ``{"status": "no-vector-input"}`` when there is nothing to derive.
    """
    arcs = _collect_arcs(state)
    has_hydro = bool(_table_data(state, "hydrosphere.river_network")
                     or _table_data(state, "hydrosphere.lakes"))
    if not arcs and not has_hydro:
        return {"status": "no-vector-input"}

    digest = _vector_digest(state)
    diag = state.setdefault("layers", {}).setdefault("diagnostic", {})
    existing = diag.get("lithosphere.boundary_type")
    if (not force and isinstance(existing, dict)
            and (existing.get("derivedFromDigest") == digest)):
        return {"status": "cache-fresh", "digest": digest}

    grid = state.get("grid") or {}
    ny, nx = int(grid.get("ny", 0)), int(grid.get("nx", 0))
    if ny <= 0 or nx <= 0:
        return {"status": "no-grid"}

    cell_m = 3.141592653589793 * float(planet_radius_km) * 1000.0 / ny
    cell_km = max(1e-6, cell_m / 1000.0)

    boundary = [[0] * nx for _ in range(ny)]
    strain = [[0.0] * nx for _ in range(ny)]
    density = [[0.0] * nx for _ in range(ny)]
    slip = [[0.0] * nx for _ in range(ny)]
    cells_by_code: dict[int, int] = {}

    for lito, lines in arcs:
        code = BOUNDARY_CODES.get(LITOFORM_BOUNDARY_CODE[lito], 0)
        if code <= 0:
            continue
        speed = BOUNDARY_SPEED_MM_YR.get(code, 10.0)
        strain_val = speed * 1e-3 / SECONDS_PER_YEAR / cell_m
        for line in lines:
            for a, b in zip(line, line[1:]):
                for j, i in _walk_cells(a, b, ny, nx):
                    if code > boundary[j][i]:
                        boundary[j][i] = code
                    if strain_val > strain[j][i]:
                        strain[j][i] = strain_val
                    if 1.0 / cell_km > density[j][i]:
                        density[j][i] = 1.0 / cell_km
                    if speed > slip[j][i]:
                        slip[j][i] = speed
    # fault_type: код ячейки -> тип фаулта (0 = unknown). fault_id — это код
    # границы (proxy id разлома, не уникальный id сегмента), как в GEN.
    fault_type = [
        [FAULT_TYPE_NAMES.index(FAULT_TYPE_OF_CODE.get(v, "other")) if v else 0 for v in row]
        for row in boundary
    ]
    for row in boundary:
        for v in row:
            if v:
                cells_by_code[v] = cells_by_code.get(v, 0) + 1

    # ── гидросфера: векторные таблицы -> сетки (тот же однонаправленный кэш) ──
    hydro_rivers = _table_data(state, "hydrosphere.river_network")
    hydro_lakes = _table_data(state, "hydrosphere.lakes")
    if hydro_rivers or hydro_lakes:
        static_layer = state.setdefault("layers", {}).setdefault("static", {})
        initial_layer = state.setdefault("layers", {}).setdefault("initial", {})

        def _ring_contains(lon, lat, ring):
            inside = False
            j = len(ring) - 1
            for k in range(len(ring)):
                xi, yi = ring[k][0], ring[k][1]
                xj, yj = ring[j][0], ring[j][1]
                if (yi > lat) != (yj > lat):
                    xc = (xj - xi) * (lat - yi) / (yj - yi) + xi
                    if lon < xc:
                        inside = not inside
                j = k
            return inside

        lake_id_grid = [[0] * nx for _ in range(ny)]
        lake_level_grid = [[0.0] * nx for _ in range(ny)]
        for rec in hydro_lakes:
            if not isinstance(rec, dict):
                continue
            props = rec.get("properties") or {}
            lid = int(props.get("lakeId", 0) or 0)
            level = float(props.get("levelM", 0.0) or 0.0)
            geom = rec.get("geometry") or {}
            gtype = geom.get("type")
            coords = geom.get("coordinates") or []
            polys = coords if gtype == "MultiPolygon" else ([coords] if gtype == "Polygon" else [])
            for poly in polys:
                if not poly:
                    continue
                outer = poly[0]
                for j in range(ny):
                    lat = 90.0 - (j + 0.5) * 180.0 / ny
                    for i in range(nx):
                        lon = (i + 0.5) * 360.0 / nx - 180.0
                        if _ring_contains(lon, lat, outer):
                            lake_id_grid[j][i] = lid
                            lake_level_grid[j][i] = level

        river_mask_grid = [[0] * nx for _ in range(ny)]
        river_width_grid = [[0.0] * nx for _ in range(ny)]
        river_depth_grid = [[0.0] * nx for _ in range(ny)]
        river_flow_grid = [[0.0] * nx for _ in range(ny)]
        for rec in hydro_rivers:
            if not isinstance(rec, dict):
                continue
            geom = rec.get("geometry") or {}
            if geom.get("type") != "LineString":
                continue
            line = geom.get("coordinates") or []
            width = float(rec.get("widthM", 0.0) or 0.0)
            depth = float(rec.get("depthM", 0.0) or 0.0)
            flow = width * depth * 1.0
            for a, b in zip(line, line[1:]):
                for j, i in _walk_cells(a, b, ny, nx):
                    river_mask_grid[j][i] = 1
                    river_width_grid[j][i] = max(river_width_grid[j][i], width)
                    river_depth_grid[j][i] = max(river_depth_grid[j][i], depth)
                    river_flow_grid[j][i] = max(river_flow_grid[j][i], flow)

        hydro_meta = {
            "kind": "cell", "layout": "cell", "proxy": True, "source": "derived",
            "derivedFrom": ["hydrosphere.river_network", "hydrosphere.lakes"],
            "derivedFromDigest": digest,
            "cache": "derived-regenerable",
            "producer": "worldsim.vector_bridge@0.1.0",
        }
        static_layer["hydrosphere.river_mask"] = {"units": "code", "data": river_mask_grid,
                                                  "legend": {"0": "no river", "1": "river"},
                                                  **hydro_meta}
        static_layer["hydrosphere.river_width_m"] = {"units": "m", "data": river_width_grid, **hydro_meta}
        static_layer["hydrosphere.lake_id"] = {"units": "code", "data": lake_id_grid, **hydro_meta}
        initial_layer["hydrosphere.lake_level_m"] = {"units": "m", "data": lake_level_grid, **hydro_meta}
        initial_layer["hydrosphere.river_depth_m"] = {"units": "m", "data": river_depth_grid, **hydro_meta}
        initial_layer["hydrosphere.river_discharge_m3s"] = {"units": "m3/s", "data": river_flow_grid, **hydro_meta}

    meta = {
        "kind": "cell", "layout": "cell", "proxy": True,
        "source": "derived",
        "derivedFrom": list(VECTOR_FEATURE_FIELDS),
        "derivedFromDigest": digest,
        "cache": "derived-regenerable",
        "producer": "worldsim.vector_bridge@0.1.0",
    }
    diag["lithosphere.boundary_type"] = {
        "units": "1", "data": boundary, **meta,
    }
    diag["lithosphere.strain_rate"] = {
        "units": "1/s", "data": strain, **meta,
    }
    diag["lithosphere.fault_density"] = {
        "units": "1/km", "data": density, **meta,
    }
    # Поля дублируются в свои контрактные слои (geology-data-contract):
    # static fault_id/fault_type, initial fault_slip_rate_mm_yr. Все несут
    # cache-маркер и регенерируются из вектора на каждом тике.
    diag["lithosphere.fault_id"] = {
        "units": "code", "data": boundary, **meta,
    }
    diag["lithosphere.fault_type"] = {
        "units": "code", "data": fault_type, **meta,
    }
    static_layer = state.setdefault("layers", {}).setdefault("static", {})
    initial_layer = state.setdefault("layers", {}).setdefault("initial", {})
    static_layer["lithosphere.fault_id"] = {
        "units": "code", "data": boundary, **meta,
    }
    static_layer["lithosphere.fault_type"] = {
        "units": "code", "data": fault_type, **meta,
    }
    initial_layer["lithosphere.fault_slip_rate_mm_yr"] = {
        "units": "mm/year", "data": slip, **meta,
    }

    record = {
        "id": "runtime.vector-bridge",
        "status": "derived",
        "digest": digest,
        "arcRecords": sum(len(lines) for _, lines in arcs),
        "cellsByCode": {str(k): v for k, v in sorted(cells_by_code.items())},
        "note": ("one-way vector->grid cache; vector features remain canonical, "
                 "grids are regenerable and never GEN output"),
    }
    prov = state.setdefault("provenance", {})
    prov.setdefault("derivedInputs", []).append(record)
    return {"status": "derived", **record}
