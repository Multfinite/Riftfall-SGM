"""Import planet.state/1 into map levels L1/L2/L3 documents (plan P2/P3).

Contract: docs/contracts/planet-map-l1-l2-l3.md
  - L1 `planet.topology-l1/1`: nodes (levels 1..5), edges, polygons, corridors.
  - L3 world stub: one projection table per imported world (cylinder 2:1,
    1 cell == 1 chunk == 16 blocks in this importer).
  - L2 `planet.map-plan-l2/1`: chunk plan with feature-aware field sampling
    (contract section 4.1): continuous fields smooth only inside one terrain
    form; categorical fields nearest-cell; rivers/lakes from registered objects.

Settlements are deliberately NOT imported (postponed: no subject service).
"""
from __future__ import annotations

import hashlib
import math
from collections import deque
from typing import Any

L1_SCHEMA = "planet.topology-l1/1"
L2_SCHEMA = "planet.map-plan-l2/1"
L3_SCHEMA = "planet.projection-l3/1"

BLOCKS_PER_CELL = 16

LEVEL_NAMES = {1: "World", 2: "MacroLandOcean", 3: "LargeFeature", 4: "SmallFeature", 5: "LeafSegment"}


def _data(state, layer, field):
    v = (state.get("layers", {}).get(layer, {}) or {}).get(field)
    return v.get("data") if isinstance(v, dict) else None


def _grid(state, layer, field):
    g = _data(state, layer, field)
    if isinstance(g, list) and g and isinstance(g[0], list):
        return g
    return None


def _shape(g):
    return (len(g), len(g[0])) if g else (0, 0)


def cell_grid_shape(state, elev_raw=None):
    """Return (ny, nx) cell-grid size for a planet.state/1.

    Elevation may be stored on a (ny+1, nx+1) node grid (nodeGrid=True) while
    all other fields are on the (ny, nx) cell grid. Prefer an explicit state grid
    or a cell-based field; fall back to the elevation shape for legacy states.
    """
    g = state.get("grid") if isinstance(state.get("grid"), dict) else None
    if g is not None:
        try:
            nx = int(g.get("nx"))
            ny = int(g.get("ny"))
            if nx > 0 and ny > 0:
                return (ny, nx)
        except (TypeError, ValueError):
            pass
    for layer, field in (("static", "ocean_mask"), ("static", "land_mask"),
                         ("static", "hydrosphere.river_mask"),
                         ("diagnostic", "climate.koppen"),
                         ("diagnostic", "climate.biome_id")):
        raw = _grid(state, layer, field)
        if raw is not None:
            sh = _shape(raw)
            if sh[0] > 0 and sh[1] > 0:
                return sh
    if elev_raw is not None:
        sh = _shape(elev_raw)
        if sh[0] > 0 and sh[1] > 0:
            return sh
    return (0, 0)


def _elev_cell_grid(state, ny, nx):
    """Return elevation as a (ny, nx) cell grid, converting node grids."""
    raw = _grid(state, "static", "elevation_m")
    if raw is None:
        return None
    sh = _shape(raw)
    if sh == (ny, nx):
        return _numeric_grid(state, "static", "elevation_m", ny, nx)
    if sh == (ny + 1, nx + 1):
        out = []
        for j in range(ny):
            row = []
            for i in range(nx):
                vals = (float(raw[j][i]) + float(raw[j + 1][i]) +
                        float(raw[j][i + 1]) + float(raw[j + 1][i + 1]))
                row.append(vals / 4.0)
            out.append(row)
        return out
    # Fallback: try numeric grid (will default if shape mismatches).
    return _numeric_grid(state, "static", "elevation_m", ny, nx)


def _numeric_grid_raw(state, layer, field, ny, nx, default=-1):
    """Сетка чисел из state; отсутствующее поле даёт сетку из default."""
    g = _grid(state, layer, field)
    if g is None or _shape(g) != (ny, nx):
        return [[default] * nx for _ in range(ny)]
    out = []
    for row in g:
        r = []
        for v in row:
            r.append(int(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else default)
        out.append(r)
    return out


def _numeric_grid(state, layer, field, ny, nx, default=0.0):
    g = _grid(state, layer, field)
    if g is None or _shape(g) != (ny, nx):
        return [[float(default)] * nx for _ in range(ny)]
    out = []
    for row in g:
        r = []
        for v in row:
            r.append(float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else float(default))
        out.append(r)
    return out


def components(mask, ny, nx):
    """4-connected components of truthy cells; returns list of cell lists."""
    seen = [[False] * nx for _ in range(ny)]
    comps = []
    for j in range(ny):
        for i in range(nx):
            if mask[j][i] and not seen[j][i]:
                q = deque([(j, i)])
                seen[j][i] = True
                cells = []
                while q:
                    cj, ci = q.popleft()
                    cells.append((cj, ci))
                    for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                        jj, ii = cj + dj, ci + di
                        if 0 <= jj < ny and 0 <= ii < nx and mask[jj][ii] and not seen[jj][ii]:
                            seen[jj][ii] = True
                            q.append((jj, ii))
                comps.append(cells)
    comps.sort(key=lambda c: (-len(c), min(c)))
    return comps


def terrain_classes(elev, ny, nx, mountain_m=1500.0, hill_m=300.0, depression_m=-50.0):
    cls = []
    for j in range(ny):
        row = []
        for i in range(nx):
            h = elev[j][i]
            if h >= mountain_m:
                row.append(3)
            elif h >= hill_m:
                row.append(2)
            elif h <= depression_m:
                row.append(-1)
            else:
                row.append(1)
        cls.append(row)
    return cls


def _ref(kind, n):
    return f"SGM/Topo/{kind}/{n}"


def _bbox_ring(cells, cell_blocks=BLOCKS_PER_CELL):
    js = [c[0] for c in cells]
    is_ = [c[1] for c in cells]
    j0, j1, i0, i1 = min(js), max(js), min(is_), max(is_)
    x0, x1 = i0 * cell_blocks, (i1 + 1) * cell_blocks
    z0, z1 = j0 * cell_blocks, (j1 + 1) * cell_blocks
    return [[x0, z0], [x1, z0], [x1, z1], [x0, z1]]


def import_state_to_l1(state, *, world_id="earth-0", world_name="Imported Planet",
                       source_data_version=1, seed=0):
    """Build L1 document (+ minimal L3 stub) from a planet.state/1 dict."""
    elev_g = _grid(state, "static", "elevation_m")
    if elev_g is None:
        raise ValueError("state has no static.elevation_m grid")
    ny, nx = cell_grid_shape(state, elev_g)
    if ny == 0 or nx == 0:
        ny, nx = _shape(elev_g)
    elev = _elev_cell_grid(state, ny, nx)
    if elev is None:
        raise ValueError("state has no static.elevation_m grid")
    _ocean_raw = _grid(state, "static", "ocean_mask")
    ocean_g = _numeric_grid(state, "static", "ocean_mask", ny, nx, 0.0) if (_ocean_raw is not None and _shape(_ocean_raw) == (ny, nx)) else None
    ocean = [[(ocean_g[j][i] > 0.5) if ocean_g else (elev[j][i] < 0.0) for i in range(nx)] for j in range(ny)]
    land = [[not ocean[j][i] for i in range(nx)] for j in range(ny)]

    diag_cls = _grid(state, "diagnostic", "terrain.class")
    tcls = diag_cls if (diag_cls is not None and _shape(diag_cls) == (ny, nx)) else terrain_classes(elev, ny, nx)

    nodes, polygons, corridors, edges = [], [], [], []
    counter = {1: 0, 2: 0, 3: 0, 4: 0, 5: 0}

    def add_node(level, parent_ref, kind, name, medium, cells=None, priority=0):
        counter[level] += 1
        ref = _ref(kind, counter[level])
        if cells:
            cx = int(sum(c[1] for c in cells) / len(cells)) * BLOCKS_PER_CELL
            cz = int(sum(c[0] for c in cells) / len(cells)) * BLOCKS_PER_CELL
        else:
            cx = cz = 0
        nodes.append({
            "ref": ref, "shortRef": ref, "parentRef": parent_ref or "",
            "level": level, "kind": kind, "name": name, "medium": medium,
            "yMin": -64, "yMax": 320, "priority": priority,
            "cityStyle": "wilderness", "centerX": cx, "centerZ": cz,
        })
        return ref

    world_ref = add_node(1, "", "WORLD", world_name, "LAND")

    # Level 2: continents and ocean basins from land/ocean components.
    parents2 = {}  # cell -> node ref (for child parenting)
    ocean_refs = []
    for n, cells in enumerate(components(ocean, ny, nx), 1):
        ref = add_node(2, world_ref, "OCEAN_BASIN", f"Ocean {n}", "WATER_SURFACE", cells)
        ocean_refs.append(ref)
        for c in cells:
            parents2[c] = ref
        polygons.append({"ref": ref, "name": f"Ocean {n}", "kind": "OCEAN_BASIN", "medium": "WATER_SURFACE",
                         "priority": 1, "yMin": -64, "yMax": 320, "blendThickness": 4,
                         "cityStyle": "wilderness", "crossesSeam": False, "vertices": _bbox_ring(cells)})
    continent_of = {}
    for n, cells in enumerate(components(land, ny, nx), 1):
        ref = add_node(2, world_ref, "CONTINENT", f"Continent {n}", "LAND", cells, priority=2)
        for c in cells:
            parents2[c] = ref
            continent_of[c] = ref
        polygons.append({"ref": ref, "name": f"Continent {n}", "kind": "CONTINENT", "medium": "LAND",
                         "priority": 2, "yMin": -64, "yMax": 320, "blendThickness": 4,
                         "cityStyle": "wilderness", "crossesSeam": False, "vertices": _bbox_ring(cells)})
    # CONNECTS edges between adjacent level-2 regions.
    seen_edges = set()
    for j in range(ny):
        for i in range(nx):
            a = parents2.get((j, i))
            if a is None:
                continue
            for dj, di in ((0, 1), (1, 0)):
                jj, ii = j + dj, i + di
                if jj >= ny or ii >= nx:
                    continue
                b = parents2.get((jj, ii))
                if b and b != a:
                    key = tuple(sorted((a, b)))
                    if key not in seen_edges:
                        seen_edges.add(key)
                        edges.append({"fromRef": key[0], "toRef": key[1], "medium": "WATER_SURFACE",
                                      "travelCost": 1.0, "bidirectional": True,
                                      "antipodalPole": False, "label": "adjacent"})

    def parent_for(cells):
        votes = {}
        for c in cells:
            r = parents2.get(c)
            if r:
                votes[r] = votes.get(r, 0) + 1
        return max(votes.items(), key=lambda kv: (kv[1], kv[0]))[0] if votes else world_ref

    # Level 3: mountain ranges from terrain class 3 components.
    mountain_mask = [[tcls[j][i] == 3 for i in range(nx)] for j in range(ny)]
    for n, cells in enumerate(components(mountain_mask, ny, nx), 1):
        ref = add_node(3, parent_for(cells), "MOUNTAIN_RANGE", f"Mountains {n}", "LAND", cells, priority=10)
        polygons.append({"ref": ref, "name": f"Mountains {n}", "kind": "MOUNTAIN_RANGE", "medium": "LAND",
                         "priority": 10, "yMin": 0, "yMax": 320, "blendThickness": 4,
                         "cityStyle": "wilderness", "crossesSeam": False, "vertices": _bbox_ring(cells)})

    # Lakes: diagnostic/state lake objects if present.
    lake_grid = _grid(state, "diagnostic", "hydrosphere.water_bodies")
    lake_mask_g = _grid(state, "static", "lake_mask") or _grid(state, "static", "hydrosphere.lake_id")
    if lake_mask_g is not None and _shape(lake_mask_g) == (ny, nx):
        lm = [[bool(lake_mask_g[j][i]) for i in range(nx)] for j in range(ny)]
        for n, cells in enumerate(components(lm, ny, nx), 1):
            ref = add_node(3, parent_for(cells), "LAKE", f"Lake {n}", "WATER_SURFACE", cells, priority=5)
            polygons.append({"ref": ref, "name": f"Lake {n}", "kind": "ANOMALY_ZONE", "medium": "WATER_SURFACE",
                             "priority": 5, "yMin": -64, "yMax": 320, "blendThickness": 4,
                             "cityStyle": "wilderness", "crossesSeam": False, "vertices": _bbox_ring(cells)})

    # Rivers: registered reaches if present, else river_mask components.
    reaches = _data(state, "diagnostic", "hydrosphere.river_reaches")
    reach_list = reaches if isinstance(reaches, list) else []
    if reach_list:
        for r in reach_list:
            path = r.get("path_cells_ij") or r.get("path_ij") or []
            pts = [[int(p[0]) * BLOCKS_PER_CELL + 8, int(p[1]) * BLOCKS_PER_CELL + 8] for p in path
                   if isinstance(p, (list, tuple)) and len(p) >= 2]
            if len(pts) < 2:
                continue
            counter[3] += 1
            node_ref = _ref("RIVER_CHAIN", counter[3])
            src_cells = []
            try:
                src_cells = [(int(r["source_j"]), int(r["source_i"]))]
            except Exception:
                pass
            par = parent_for(src_cells) if src_cells else world_ref
            nodes.append({"ref": node_ref, "shortRef": node_ref, "parentRef": par, "level": 3,
                          "kind": "RIVER_CHAIN", "name": str(r.get("reach_id") or node_ref),
                          "medium": "WATER_SURFACE", "yMin": -64, "yMax": 320, "priority": 5,
                          "cityStyle": "wilderness",
                          "centerX": pts[0][0], "centerZ": pts[0][1]})
            corridors.append({"ref": node_ref, "name": str(r.get("reach_id") or node_ref),
                              "kind": "RIVER", "medium": "WATER_SURFACE",
                              "halfWidth": max(1, int(round(float(r.get("width_m") or 1.0) / 2))),
                              "deckY": 64, "points": pts})
            # Leaf segment: whole reach as one WATER_SEGMENT under the chain.
            counter[5] += 1
            leaf_ref = _ref("WATER_SEGMENT", counter[5])
            nodes.append({"ref": leaf_ref, "shortRef": leaf_ref, "parentRef": node_ref, "level": 5,
                          "kind": "WATER_SEGMENT", "name": node_ref, "medium": "WATER_SURFACE",
                          "yMin": -64, "yMax": 320, "priority": 5, "cityStyle": "wilderness",
                          "centerX": pts[-1][0], "centerZ": pts[-1][1]})
    else:
        river_g = _grid(state, "static", "hydrosphere.river_mask")
        if river_g is not None and _shape(river_g) == (ny, nx):
            rm = [[bool(river_g[j][i]) for i in range(nx)] for j in range(ny)]
            for n, cells in enumerate(components(rm, ny, nx), 1):
                if len(cells) < 2:
                    continue
                ref = add_node(3, parent_for(cells), "RIVER_CHAIN", f"River {n}", "WATER_SURFACE", cells, priority=5)
                pts = [[i * BLOCKS_PER_CELL + 8, j * BLOCKS_PER_CELL + 8] for j, i in sorted(cells)]
                corridors.append({"ref": ref, "name": f"River {n}", "kind": "RIVER",
                                  "medium": "WATER_SURFACE", "halfWidth": 1, "deckY": 64, "points": pts})

    # NOTE: settlements intentionally not created (postponed, no subject service).
    width_blocks = nx * BLOCKS_PER_CELL
    radius = int(round(width_blocks / (2.0 * math.pi))) if width_blocks else 0
    l1 = {
        "schema": L1_SCHEMA, "abiVersion": 1, "worldId": world_id, "worldRef": world_ref,
        "sourceDataVersion": int(source_data_version), "seed": int(seed),
        "nodes": nodes, "edges": edges, "polygons": polygons, "corridors": corridors,
        "proxy": False, "source": "imported",
    }
    l3 = {
        "schema": L3_SCHEMA, "abiVersion": 1, "world": world_id,
        "projectionVersion": 1, "planetRadiusBlocks": radius,
        "widthChunks": nx, "heightChunks": ny, "profile": "FLAT_TORUS",
        "seams": [
            {"seamId": "seam-u0", "kind": "Meridian", "axis": "U", "at": 0, "shiftU": nx, "shiftV": 0, "yaw": 0, "targetWorld": world_id},
            {"seamId": "seam-u1", "kind": "Meridian", "axis": "U", "at": nx, "shiftU": -nx, "shiftV": 0, "yaw": 180, "targetWorld": world_id},
        ],
        "caps": [],
    }
    return {"l1": l1, "l3": l3}


def validate_l1(l1):
    """Contract invariants: unique refs, level rise along parent, ref targets exist."""
    errors = []
    by_ref = {}
    for n in l1.get("nodes", []):
        ref = n.get("ref")
        if not ref or ref in by_ref:
            errors.append(f"duplicate/missing ref {ref}")
        by_ref[ref] = n
    for n in l1.get("nodes", []):
        par = n.get("parentRef") or ""
        if par:
            if par not in by_ref:
                errors.append(f"missing parent {par} for {n.get('ref')}")
            elif not (by_ref[par].get("level", 0) < n.get("level", 0)):
                errors.append(f"level does not rise {par} -> {n.get('ref')}")
        if n.get("level") not in LEVEL_NAMES:
            errors.append(f"bad level {n.get('level')} for {n.get('ref')}")
    for e in l1.get("edges", []):
        for k in ("fromRef", "toRef"):
            if e.get(k) not in by_ref:
                errors.append(f"edge missing node {e.get(k)}")
    # cycle check along parents
    for ref in by_ref:
        seen, cur = set(), ref
        while cur and cur in by_ref:
            if cur in seen:
                errors.append(f"CONTAINS cycle at {cur}")
                break
            seen.add(cur)
            cur = by_ref[cur].get("parentRef") or ""
    return errors


# --------------------------------------------------------------------------- #
# L2 chunk plan with feature-aware sampling (contract section 4.1)
# --------------------------------------------------------------------------- #
def _sample_continuous(grid, tcls, fj, fi):
    """Bilinear inside one terrain form; nearest across a terrain-class boundary."""
    ny = len(grid)
    nx = len(grid[0]) if ny else 0
    j0 = int(math.floor(fj))
    i0 = int(math.floor(fi))
    j1 = min(ny - 1, j0 + 1)
    i1 = min(nx - 1, i0 + 1)
    j0 = max(0, min(ny - 1, j0))
    i0 = max(0, min(nx - 1, i0))
    classes = {tcls[j0][i0], tcls[j0][i1], tcls[j1][i0], tcls[j1][i1]}
    if len(classes) != 1:
        # nearest cell (crest / boundary preservation)
        jj = max(0, min(ny - 1, int(round(fj))))
        ii = max(0, min(nx - 1, int(round(fi))))
        return float(grid[jj][ii])
    tj = min(1.0, max(0.0, fj - j0))
    ti = min(1.0, max(0.0, fi - i0))
    top = grid[j0][i0] * (1 - ti) + grid[j0][i1] * ti
    bot = grid[j1][i0] * (1 - ti) + grid[j1][i1] * ti
    return float(top * (1 - tj) + bot * tj)


def _sample_nearest(grid, fj, fi):
    ny = len(grid)
    nx = len(grid[0]) if ny else 0
    jj = max(0, min(ny - 1, int(round(fj))))
    ii = max(0, min(nx - 1, int(round(fi))))
    return grid[jj][ii]


class ChunkPlanCache:
    """L2 delivery cache: key includes world, chunk, versions and delta watermark."""

    def __init__(self):
        self._store = {}
        self.hits = 0
        self.misses = 0

    @staticmethod
    def key(world_id, cx, cz, source_data_version, projection_version, epoch, delta_watermark):
        raw = f"{world_id}|{cx}|{cz}|{source_data_version}|{projection_version}|{epoch}|{delta_watermark}"
        return hashlib.sha256(raw.encode("utf-8")).hexdigest()

    def get(self, key):
        v = self._store.get(key)
        if v is None:
            self.misses += 1
        else:
            self.hits += 1
        return v

    def put(self, key, value):
        self._store[key] = value

    def invalidate_world(self, world_id):
        # Keys are hashed; simplest correct invalidation is clearing all entries
        # for the world is impossible from hashes, so callers bump epoch/version.
        self._store.clear()


def build_chunk_plan(state, l1, *, world_id, cx, cz, source_data_version=1,
                     projection_version=1, epoch=0, delta_watermark=0,
                     cache=None, abi_version=1):
    """Build one L2 plan document. 1 state cell == 1 chunk == 16 blocks."""
    elev_g = _grid(state, "static", "elevation_m")
    if elev_g is None:
        raise ValueError("state has no static.elevation_m grid")
    ny, nx = cell_grid_shape(state, elev_g)
    if ny == 0 or nx == 0:
        ny, nx = _shape(elev_g)
    if not (0 <= cx < nx and 0 <= cz < ny):
        return None
    key = None
    if cache is not None:
        key = cache.key(world_id, cx, cz, source_data_version, projection_version, epoch, delta_watermark)
        hit = cache.get(key)
        if hit is not None:
            return hit

    elev = _elev_cell_grid(state, ny, nx)
    if elev is None:
        raise ValueError("state has no static.elevation_m grid")
    diag_cls = _grid(state, "diagnostic", "terrain.class")
    tcls = diag_cls if (diag_cls is not None and _shape(diag_cls) == (ny, nx)) else terrain_classes(elev, ny, nx)
    _raw_temp = _grid(state, "initial", "atmosphere.surface_temp_c")
    temp_g = _numeric_grid(state, "initial", "atmosphere.surface_temp_c", ny, nx, 15.0) \
        if (_raw_temp is not None and _shape(_raw_temp) == (ny, nx)) else None
    _raw_ocean = _grid(state, "static", "ocean_mask")
    ocean_g = _raw_ocean if (_raw_ocean is not None and _shape(_raw_ocean) == (ny, nx)) else None
    _raw_river = _grid(state, "static", "hydrosphere.river_mask")
    river_g = _raw_river if (_raw_river is not None and _shape(_raw_river) == (ny, nx)) else None
    koppen_g = _numeric_grid_raw(state, "diagnostic", "climate.koppen", ny, nx, -1)
    biome_g = _numeric_grid_raw(state, "diagnostic", "climate.biome_id", ny, nx, -1)
    _raw_ice = _grid(state, "initial", "cryosphere.sea_ice_fraction")
    ice_g = _numeric_grid(state, "initial", "cryosphere.sea_ice_fraction", ny, nx, 0.0) \
        if (_raw_ice is not None and _shape(_raw_ice) == (ny, nx)) else None
    _raw_bridge = _grid(state, "initial", "cryosphere.ice_bridge_mask")
    bridge_g = _raw_bridge if (_raw_bridge is not None and _shape(_raw_bridge) == (ny, nx)) else None
    _raw_flow = _grid(state, "initial", "cryosphere.flow_mask")
    flow_g = _raw_flow if (_raw_flow is not None and _shape(_raw_flow) == (ny, nx)) else None
    orbit_meta = (state.get("meta") or {}).get("orbit") if isinstance(state.get("meta"), dict) else None

    # Registered river reaches override sampling along their path cells.
    river_cells = set()
    reaches = _data(state, "diagnostic", "hydrosphere.river_reaches")
    if isinstance(reaches, list):
        for r in reaches:
            for p in (r.get("path_cells_ij") or r.get("path_ij") or []):
                if isinstance(p, (list, tuple)) and len(p) >= 2:
                    river_cells.add((int(p[1]), int(p[0])))

    elev_blocks, temp_blocks, ocean_blocks, river_blocks, surface_blocks = [], [], [], [], []
    ice_blocks, bridge_blocks, flow_blocks = [], [], []
    for bz in range(BLOCKS_PER_CELL):
        gz = cz + (bz + 0.5) / BLOCKS_PER_CELL - 0.5
        row_e, row_t, row_o, row_r, row_s = [], [], [], [], []
        row_i, row_b, row_f = [], [], []
        for bx in range(BLOCKS_PER_CELL):
            gx = cx + (bx + 0.5) / BLOCKS_PER_CELL - 0.5
            height = round(_sample_continuous(elev, tcls, gz, gx), 4)
            temp = round(_sample_continuous(temp_g, tcls, gz, gx), 4) if temp_g else None
            ocean = int(bool(_sample_nearest(ocean_g, gz, gx))) if ocean_g else (1 if height < 0 else 0)
            is_river = 1 if ((cz, cx) in river_cells or (river_g is not None and bool(_sample_nearest(river_g, gz, gx)))) else 0
            ice_frac = round(_sample_continuous(ice_g, tcls, gz, gx), 4) if ice_g else None
            is_bridge = int(bool(_sample_nearest(bridge_g, gz, gx))) if bridge_g is not None else 0
            is_flow = int(bool(_sample_nearest(flow_g, gz, gx))) if flow_g is not None else 0
            row_i.append(ice_frac)
            row_b.append(is_bridge)
            row_f.append(is_flow)
            row_e.append(height)
            row_t.append(temp)
            row_o.append(ocean)
            row_r.append(is_river)
            # surface_class: 0 вода, 1 песок, 2 трава, 3 камень, 4 снег (контракт 4.1).
            # Приоритет — карта Кёппена планеты: группа E (полярный) -> снег,
            # группа B (сухой) -> песок; без карты работает правило по температуре.
            koppen = koppen_g[cz][cx] if cz < ny and cx < nx else -1
            group = (int(koppen) >> 5) if koppen and koppen > 0 else 0
            if ocean or is_river or height <= 63:
                row_s.append(1)
            elif group == 5:
                row_s.append(4)
            elif group == 2:
                row_s.append(1)
            elif temp is not None and temp < -5.0:
                row_s.append(4)
            elif height > 140:
                row_s.append(3)
            else:
                row_s.append(2)
        elev_blocks.append(row_e)
        temp_blocks.append(row_t)
        ocean_blocks.append(row_o)
        river_blocks.append(row_r)
        surface_blocks.append(row_s)
        ice_blocks.append(row_i)
        bridge_blocks.append(row_b)
        flow_blocks.append(row_f)

    x0, z0 = cx * BLOCKS_PER_CELL, cz * BLOCKS_PER_CELL
    x1, z1 = x0 + BLOCKS_PER_CELL, z0 + BLOCKS_PER_CELL

    def bbox_of(points):
        xs = [pt[0] for pt in points]
        zs = [pt[1] for pt in points]
        return min(xs), min(zs), max(xs), max(zs)

    districts = []
    for poly in l1.get("polygons", []):
        verts = poly.get("vertices") or []
        if not verts:
            continue
        px0, pz0, px1, pz1 = bbox_of(verts)
        if px1 >= x0 and px0 < x1 and pz1 >= z0 and pz0 < z1:
            districts.append({"ref": poly["ref"], "kind": poly.get("kind", ""), "name": poly.get("name", ""),
                              "priority": poly.get("priority", 0), "yMin": poly.get("yMin", -64),
                              "yMax": poly.get("yMax", 320)})
    districts.sort(key=lambda d: (-d["priority"], d["ref"]))

    corridors = []
    for cor in l1.get("corridors", []):
        pts = cor.get("points") or []
        if not pts:
            continue
        hw = int(cor.get("halfWidth") or 0)
        hit = any(x0 - hw <= pt[0] < x1 + hw and z0 - hw <= pt[1] < z1 + hw for pt in pts)
        if hit:
            corridors.append({"ref": cor["ref"], "kind": cor.get("kind", ""), "medium": cor.get("medium", ""),
                              "halfWidth": hw, "deckY": cor.get("deckY", 64)})
    corridors.sort(key=lambda c: c["ref"])

    plan = {
        "schema": L2_SCHEMA, "abiVersion": abi_version, "worldId": world_id,
        "worldRef": l1.get("worldRef", ""), "cx": cx, "cz": cz, "foldedCx": cx,
        "topologyProfile": "CYLINDER_ANTIPODAL_1B", "baseSurfaceY": 68,
        "cityStyle": "wilderness",
        "sourceDataVersion": int(source_data_version), "projectionVersion": int(projection_version),
        "epoch": int(epoch), "deltaWatermark": int(delta_watermark),
        "orbit": orbit_meta,
        "fields": {
            "elevation_m": elev_blocks,
            "surface_temp_c": temp_blocks if temp_g else None,
            "ocean_mask": ocean_blocks,
            "river_mask": river_blocks,
            "surface_class": surface_blocks,
            "koppen": [[int(koppen_g[cz][cx]) for _ in range(BLOCKS_PER_CELL)] for _ in range(BLOCKS_PER_CELL)],
            "biome_id": [[int(biome_g[cz][cx]) for _ in range(BLOCKS_PER_CELL)] for _ in range(BLOCKS_PER_CELL)],
            "sea_ice_fraction": ice_blocks if ice_g else None,
            "ice_bridge_mask": bridge_blocks if bridge_g is not None else None,
            "flow_mask": flow_blocks if flow_g is not None else None,
            "sampling": "mixed-feature-aware",
        },
        "districts": districts, "corridors": corridors,
        "excessMarkers": [], "networkAnchors": [],
    }
    if cache is not None and key is not None:
        cache.put(key, plan)
    return plan
