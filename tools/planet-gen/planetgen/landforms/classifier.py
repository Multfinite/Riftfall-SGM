"""Landform classifier (single writer: topography.landform_classifier).

Reads:
- relief.height (grid [ny][nx] of height values, meters)

Writes:
- topography.landform_class (grid [ny][nx] of LandformClass int codes)
- topography.landform_id (grid [ny][nx] of stable instance ids)

Classification is deterministic and based only on height + local slope/relief.
No tectonic inputs. The classifier is the sole writer for its outputs.

Reserved codes IMPACT_CRATER=9 / DUNE_FIELD=10 (LF-TD/F) are intentionally not
emitted by this geometric classifier (no reliable height/slope signal). Masks
is_impact_crater / is_dune_field stay available; future assignment should come
from explicit form labels/events, not a stretched heuristic.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from .schema import (
    CLASSIFIER_ID,
    CLASSIFIER_READS,
    CLASSIFIER_WRITES,
    LandformClass,
    classifier_manifest,
)


@dataclass(frozen=True)
class LandformThresholds:
    """Thresholds for height/slope classification (meters, m/m)."""

    # Land / sea split
    sea_level_m: float = 0.0
    shelf_depth_m: float = -200.0

    # Land classes
    mountain_height_m: float = 1500.0
    mountain_slope: float = 0.02
    hill_height_m: float = 300.0
    hill_slope: float = 0.008
    plateau_height_m: float = 800.0
    plateau_max_slope: float = 0.01
    basin_depth_m: float = -50.0  # relative to local mean (negative = depression)
    ridge_prominence_m: float = 200.0
    ridge_slope: float = 0.015
    canyon_depth_m: float = 150.0
    canyon_slope: float = 0.02

    # Ocean classes
    trench_depth_m: float = -5000.0
    mid_ocean_ridge_height_m: float = -2500.0
    mid_ocean_ridge_prominence_m: float = 400.0
    rift_depth_m: float = 200.0
    abyssal_hill_prominence_m: float = 80.0
    abyssal_hill_slope: float = 0.003

    # Local window (cells)
    window: int = 1


def _grid_size(field: list[list[float]]) -> tuple[int, int]:
    ny = len(field)
    nx = len(field[0]) if ny else 0
    return ny, nx


def node_grid_to_cell(field: list[list[float]]) -> list[list[float]]:
    """Average a node-centered elevation grid onto cell centers.

    Converts a node grid of shape ``[ny+1][nx+1]`` (the form produced by
    ``build_field`` / ``solve_planet``, where row/col ``ny``/``nx`` are the
    duplicated seam/meridian) into a cell-centered grid of shape
    ``[ny][nx]``. Each cell value is the mean of its four corner nodes::

        cell[j][i] = 0.25 * (node[j][i] + node[j+1][i]
                             + node[j][i+1] + node[j+1][i+1])

    This is the same node->cell convention used by the sampling/preview
    path (``cli.py`` eager layer export). The design contract (landforms
    design §4.1, open question Q-LF4) is that the new geofields
    (``topography.landform_class`` / ``landform_id``) are cell ``[ny][nx]``,
    while ``elevation_m`` stays node ``[ny+1][nx+1]``. Degenerate empty /
    single-row inputs are returned as a shallow copy (nothing to average).
    """
    ny_n = len(field)
    nx_n = len(field[0]) if ny_n else 0
    if ny_n < 2 or nx_n < 2:
        return [list(row) for row in field]
    ny = ny_n - 1
    nx = nx_n - 1
    return [
        [
            0.25 * (
                field[j][i]
                + field[j + 1][i]
                + field[j][i + 1]
                + field[j + 1][i + 1]
            )
            for i in range(nx)
        ]
        for j in range(ny)
    ]


def _slope_and_relief(field: list[list[float]], j: int, i: int, nx: int, ny: int,
                      dx_m: float, dy_m: float) -> tuple[float, float, float, float, float]:
    """Return (slope, local_mean, local_min, local_max, laplacian_like).

    Slope is max absolute gradient magnitude over available neighbors.
    Laplacian-like is center - local_mean (positive = ridge-like, negative = basin-like).
    """
    z = field[j][i]
    # neighbor indices (clamped at edges; lon wraps)
    i_l = (i - 1) % nx
    i_r = (i + 1) % nx
    j_u = j - 1 if j > 0 else j
    j_d = j + 1 if j < ny - 1 else j

    z_l = field[j][i_l]
    z_r = field[j][i_r]
    z_u = field[j_u][i]
    z_d = field[j_d][i]

    # gradient (central where possible)
    ddx = (z_r - z_l) / (2.0 * dx_m) if dx_m > 0 else 0.0
    if j_u == j_d:
        ddy = 0.0
    else:
        ddy = (z_d - z_u) / (2.0 * dy_m) if dy_m > 0 else 0.0
    slope = (ddx * ddx + ddy * ddy) ** 0.5

    # local window stats (3x3 clamped/wrapped)
    vals = []
    for dj in (-1, 0, 1):
        jj = j + dj
        if jj < 0 or jj >= ny:
            jj = j
        for di in (-1, 0, 1):
            ii = (i + di) % nx
            vals.append(field[jj][ii])
    local_mean = sum(vals) / len(vals)
    local_min = min(vals)
    local_max = max(vals)
    lap = z - local_mean
    return slope, local_mean, local_min, local_max, lap


def _classify_cell(z: float, slope: float, local_mean: float, local_min: float,
                   local_max: float, lap: float, t: LandformThresholds) -> int:
    """Classify a single cell. Deterministic, height/slope only."""
    prominence = z - local_mean
    depression = local_mean - z
    relief = local_max - local_min

    if z >= t.sea_level_m:
        # Land
        # Canyon: locally low, steep-ish, below neighbors
        if depression >= t.canyon_depth_m and slope >= t.canyon_slope * 0.5:
            return LandformClass.CANYON
        # Ridge: locally high and elongated-ish proxy (high prominence + slope)
        if prominence >= t.ridge_prominence_m and slope >= t.ridge_slope and z >= t.hill_height_m:
            return LandformClass.RIDGE
        # Mountain
        if z >= t.mountain_height_m and (slope >= t.mountain_slope or prominence >= t.ridge_prominence_m):
            return LandformClass.MOUNTAIN
        # Plateau: high, relatively flat
        if z >= t.plateau_height_m and slope <= t.plateau_max_slope and prominence >= -50.0:
            return LandformClass.PLATEAU
        # Basin on land: depression
        if depression >= abs(t.basin_depth_m) and prominence < -20.0:
            return LandformClass.BASIN
        # Hill
        if z >= t.hill_height_m or (slope >= t.hill_slope and z >= 100.0):
            return LandformClass.HILL
        # Low land defaults
        if prominence >= 30.0 and slope >= t.hill_slope * 0.5:
            return LandformClass.HILL
        return LandformClass.NONE

    # Ocean
    # Trench: very deep
    if z <= t.trench_depth_m:
        return LandformClass.TRENCH
    # Shelf: shallow ocean
    if z >= t.shelf_depth_m:
        return LandformClass.SHELF
    # Mid-ocean ridge: local high in ocean, not too deep
    if prominence >= t.mid_ocean_ridge_prominence_m and z >= t.mid_ocean_ridge_height_m - 1500.0:
        # distinguish rift (depression along ridge) vs ridge
        if depression >= t.rift_depth_m and slope >= t.abyssal_hill_slope:
            return LandformClass.RIFT
        return LandformClass.MID_OCEAN_RIDGE
    # Rift: local depression in ocean
    if depression >= t.rift_depth_m and slope >= t.abyssal_hill_slope:
        return LandformClass.RIFT
    # Abyssal hill: some local relief
    if relief >= t.abyssal_hill_prominence_m or slope >= t.abyssal_hill_slope:
        return LandformClass.ABYSSAL_HILL
    return LandformClass.NONE


def classify_landforms(field: list[list[float]], *, width: float = 360.0, height: float = 180.0,
                       radius_m: float = 6_371_000.0,
                       thresholds: LandformThresholds | None = None,
                       input_is_node: bool = False) -> dict[str, Any]:
    """Classify a height grid into landform_class and landform_id grids.

    The output grids are always **cell-centered** ``[ny][nx]`` (design §4.1,
    Q-LF4). The input height grid is cell-centered ``[ny][nx]`` by default.

    Args:
        field: height grid in meters. By default a cell-centered ``[ny][nx]``
               grid. If the caller holds the node-centered elevation grid
               ``[ny+1][nx+1]`` produced by ``build_field`` / ``solve_planet``,
               pass ``input_is_node=True``: it is averaged onto cell centers
               via :func:`node_grid_to_cell` (4-corner mean, same convention as
               the sampling/preview path) before classification. The
               node->cell transform is explicit rather than auto-detected
               because shape alone cannot distinguish a node grid from a
               genuine one-row/one-col-smaller cell grid.
        width/height: domain size in degrees (used for dx/dy approximation).
        radius_m: planet radius for metric slope approximation.
        thresholds: classification thresholds.
        input_is_node: when True, ``field`` is ``[ny+1][nx+1]`` node-centered
               and is converted to ``[ny][nx]`` cell-centered first. Default
               False (``field`` is already cell-centered).

    Returns dict with:
        landform_class: list[list[int]], cell shape ``[ny][nx]``
        landform_id: list[list[int]], cell shape ``[ny][nx]``
        manifest: classifier manifest dict
        stats: counts per class
    """
    t = thresholds or LandformThresholds()
    if input_is_node:
        field = node_grid_to_cell(field)
    ny, nx = _grid_size(field)
    if ny == 0 or nx == 0:
        return {
            "landform_class": [],
            "landform_id": [],
            "manifest": classifier_manifest().to_dict(),
            "stats": {},
        }

    # approximate metric cell size (equirectangular, use mean lat factor 2/pi avg? use 1.0 safe)
    # For slope we need a reasonable scale; use equatorial-ish approximation.
    dx_m = (2.0 * 3.141592653589793 * radius_m) * (width / 360.0) / max(1, nx)
    dy_m = (3.141592653589793 * radius_m) * (height / 180.0) / max(1, ny)
    if dx_m <= 0:
        dx_m = 1.0
    if dy_m <= 0:
        dy_m = 1.0

    classes: list[list[int]] = [[LandformClass.NONE] * nx for _ in range(ny)]
    for j in range(ny):
        row = field[j]
        for i in range(nx):
            z = float(row[i])
            slope, local_mean, local_min, local_max, lap = _slope_and_relief(
                field, j, i, nx, ny, dx_m, dy_m
            )
            classes[j][i] = _classify_cell(z, slope, local_mean, local_min, local_max, lap, t)

    ids = label_components(classes)
    stats: dict[str, int] = {}
    for row in classes:
        for v in row:
            stats[str(int(v))] = stats.get(str(int(v)), 0) + 1

    return {
        "landform_class": classes,
        "landform_id": ids,
        "manifest": classifier_manifest().to_dict(),
        "stats": stats,
    }


def label_components(classes: list[list[int]]) -> list[list[int]]:
    """Assign stable component ids per contiguous same-class region.

    4-neighborhood, deterministic scan order (row then col), lon wraps, lat clamped.
    Ids start at 1 within the whole grid; 0 means NONE class.
    """
    ny = len(classes)
    nx = len(classes[0]) if ny else 0
    out = [[0] * nx for _ in range(ny)]
    next_id = 1
    for j in range(ny):
        for i in range(nx):
            cls = classes[j][i]
            if cls == LandformClass.NONE or out[j][i] != 0:
                continue
            # flood fill
            stack = [(j, i)]
            out[j][i] = next_id
            while stack:
                cj, ci = stack.pop()
                for dj, di in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    nj = cj + dj
                    ni = (ci + di) % nx
                    if nj < 0 or nj >= ny:
                        continue
                    if out[nj][ni] == 0 and classes[nj][ni] == cls:
                        out[nj][ni] = next_id
                        stack.append((nj, ni))
            next_id += 1
    # keep NONE as 0; non-none but unvisited shouldn't happen
    return out


def apply_classifier_to_extras(field: list[list[float]], extras: dict[str, Any] | None,
                               *, width: float = 360.0, height: float = 180.0,
                               radius_m: float = 6_371_000.0,
                               thresholds: LandformThresholds | None = None,
                               input_is_node: bool = False) -> dict[str, Any]:
    """Run the single landform classifier and optionally store in ``extras``.

    The classifier always computes and returns the cell-centered ``[ny][nx]``
    ``landform_class`` / ``landform_id`` grids in the result dict. When
    ``extras`` is a dict, the same grids plus the classifier manifest/stats
    are written into it (``extras`` is the diagnostic output channel used by
    ``solve_planet`` / ``cli.py``). When ``extras`` is None, nothing is stored
    and the layer is only available via the returned dict: ``solve_planet``
    materializes this diagnostic layer exclusively through ``extras`` and
    keeps its ``(plates, field)`` return contract unchanged, so callers that
    need the layer must pass an extras mapping (the production CLI does).

    ``input_is_node=True`` means ``field`` is the node-centered ``[ny+1][nx+1]``
    elevation grid and is averaged to cell centers before classification;
    see :func:`node_grid_to_cell`. Single writer: the classifier manifest
    (``topography.landform_classifier``) is the only writer of
    ``topography.landform_class`` / ``topography.landform_id``.
    """
    result = classify_landforms(field, width=width, height=height, radius_m=radius_m,
                                thresholds=thresholds, input_is_node=input_is_node)
    if extras is not None:
        extras["landform_class"] = result["landform_class"]
        extras["landform_id"] = result["landform_id"]
        extras["landform_classifier"] = {
            "manifest": result["manifest"],
            "stats": result["stats"],
        }
    return result
