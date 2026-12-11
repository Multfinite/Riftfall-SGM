"""Builtin SIM plugin: drainage/river routing proxy (W3, [Г]).

More physical than v0.1.0: consumes runoff_mm_day (water budget), computes D8 flow
direction on priority-flood-filled elevation, flow accumulation/discharge grids,
per-basin outlet graph and river-network segments to ocean/lake sinks.
Still proxy (no dynamic channel hydraulics, no sediment transport).
"""
from __future__ import annotations

import heapq

ID = "hydrology.drainage_routing"
NAME = "DrainageRouting"
VERSION = "0.3.0"
SPHERE = "hydrology"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("hydrosphere.soil_moisture_bucket",)
PROVIDES = ("hydrosphere.river_discharge_m3s", "hydrosphere.drainage_flow_accum", "hydrosphere.flow_direction_d8", "hydrosphere.river_reaches", "hydrosphere.catchments", "hydrosphere.water_bodies")
READS = (
    "diagnostic.hydrology.runoff_mm_day",
    "initial.atmosphere.precipitation_mm_day",
    "diagnostic.atmosphere.precipitation_mm_day",
    "initial.hydrology.soil_moisture_m",
    "static.elevation_m",
    "static.ocean_mask",
    "static.lake_mask",
    "static.hydrosphere.river_mask",
    "static.lithosphere.basin_id",
)
WRITES = (
    "diagnostic.hydrosphere.river_discharge_m3s",
    "diagnostic.hydrosphere.drainage_flow_accum",
    "diagnostic.hydrosphere.flow_direction_d4",
    "diagnostic.hydrosphere.flow_direction_d8",
    "diagnostic.hydrosphere.river_discharge_m3s_grid",
    "diagnostic.hydrosphere.drainage_flow_accum_m3_day_grid",
    "diagnostic.hydrosphere.river_network",
    "diagnostic.hydrosphere.drainage_routing",
)
PARAMETERS = {"enabled": True, "runoff_coeff": 0.35, "cell_area_m2": 1000000.0, "max_river_segments": 100000, "reach_width_coeff": 2.3, "reach_depth_coeff": 0.35, "min_width_m": 0.5, "min_depth_m": 0.1, "max_width_m": 200.0, "max_depth_m": 12.0, "max_velocity_m_s": 10.0, "lake_depth_proxy_m": 3.0, "evap_coeff": 0.04}


def activate(ctx):
    return True


def _get(state, cls, field):
    v = (state.get("layers", {}).get(cls, {}) or {}).get(field)
    return v.get("data") if isinstance(v, dict) else None


def _flat_num(v):
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        x = float(v)
        return [x] if (x == x and abs(x) != float("inf")) else []
    if isinstance(v, list):
        out = []
        for it in v:
            out.extend(_flat_num(it))
        return out
    return []


def _mean(v, default=0.0):
    xs = _flat_num(v)
    return (sum(xs) / len(xs)) if xs else default


def _as_grid(v):
    if not isinstance(v, list) or not v:
        return None
    if isinstance(v[0], list):
        return v
    return [v]


def _as_num_grid(v, ny, nx, default=0.0):
    g = _as_grid(v)
    if g is None or len(g) != ny:
        return [[float(default) for _ in range(nx)] for _ in range(ny)]
    out = []
    for j in range(ny):
        row = g[j] if isinstance(g[j], list) else []
        if len(row) != nx:
            return [[float(default) for _ in range(nx)] for _ in range(ny)]
        rr = []
        for i in range(nx):
            x = row[i]
            rr.append(float(x) if isinstance(x, (int, float)) and not isinstance(x, bool) else float(default))
        out.append(rr)
    return out


def _neighbors8(j, i, ny, nx):
    for dj in (-1, 0, 1):
        for di in (-1, 0, 1):
            if dj == 0 and di == 0:
                continue
            jj, ii = j + dj, i + di
            if 0 <= jj < ny and 0 <= ii < nx:
                yield jj, ii


def _priority_flood(elev, sink_mask):
    """Return filled elevation so every non-sink drains to a sink/edge (proxy)."""
    ny = len(elev); nx = len(elev[0]) if ny else 0
    filled = [row[:] for row in elev]
    seen = [[False] * nx for _ in range(ny)]
    pq = []
    # sinks and border as outlets
    for j in range(ny):
        for i in range(nx):
            if sink_mask[j][i] or j == 0 or j == ny - 1 or i == 0 or i == nx - 1:
                heapq.heappush(pq, (filled[j][i], j, i))
                seen[j][i] = True
    while pq:
        z, j, i = heapq.heappop(pq)
        for jj, ii in _neighbors8(j, i, ny, nx):
            if seen[jj][ii]:
                continue
            seen[jj][ii] = True
            nz = filled[jj][ii]
            if nz < z:
                filled[jj][ii] = z  # fill depression
            heapq.heappush(pq, (filled[jj][ii], jj, ii))
    return filled


def _lake_ids(lake_grid, lake_id_grid, ny, nx):
    """Per-cell lake object id: explicit lake_id field if usable, else D8 connected component."""
    ids = [[None]*nx for _ in range(ny)]
    if lake_id_grid is not None and len(lake_id_grid)==ny and isinstance(lake_id_grid[0], list) and len(lake_id_grid[0])==nx:
        for j in range(ny):
            for i in range(nx):
                if lake_grid[j][i] > 0.5:
                    v = lake_id_grid[j][i]
                    ids[j][i] = str(v) if v not in (None, "", 0, "0") else "lake_0"
        if any(v is not None for row in ids for v in row):
            return ids
    seen = [[False]*nx for _ in range(ny)]
    cc = 0
    for j in range(ny):
        for i in range(nx):
            if lake_grid[j][i] > 0.5 and not seen[j][i]:
                stack=[(j,i)]; cells=[]
                seen[j][i]=True
                while stack:
                    cj,ci = stack.pop(); cells.append((cj,ci))
                    for jj,ii in _neighbors8(cj,ci,ny,nx):
                        if not seen[jj][ii] and lake_grid[jj][ii] > 0.5:
                            seen[jj][ii]=True; stack.append((jj,ii))
                lid = f"lake_cc_{cc}"
                for cj,ci in cells: ids[cj][ci]=lid
                cc+=1
    return ids


def _upstream_counts(downstream, n):
    """Number of cells draining through each cell (reverse graph count, excluding self)."""
    upstream = [0]*n
    # topological order by elevation already used for accum; here do full DFS iteratively
    from collections import deque
    children = [[] for _ in range(n)]
    for p,d in enumerate(downstream):
        if 0 <= d < n and d != p:
            children[d].append(p)
    for p in range(n):
        # count descendants via BFS
        seen=set(); dq=deque(children[p])
        seen.update(children[p])
        while dq:
            cur=dq.popleft()
            for c in children[cur]:
                if c not in seen:
                    seen.add(c); dq.append(c)
        upstream[p]=len(seen)
    return upstream


def _step_grid(ctx):
    st = ctx.state
    elev = _as_grid(_get(st, "static", "elevation_m"))
    if elev is None or not elev or not isinstance(elev[0], list):
        return None
    ny = len(elev); nx = len(elev[0]) if ny else 0
    if ny <= 0 or nx <= 0:
        return None

    runoff_mm = _get(st, "diagnostic", "hydrology.runoff_mm_day")
    runoff_src = "diagnostic.hydrology.runoff_mm_day"
    if _as_grid(runoff_mm) is None:
        precip = _get(st, "diagnostic", "atmosphere.precipitation_mm_day")
        if precip is None:
            precip = _get(st, "initial", "atmosphere.precipitation_mm_day")
        if precip is None:
            py = _get(st, "diagnostic", "atmosphere.precipitation_mm_year")
            precip = (_mean(py, 0.0) / 365.0) if py is not None else 2.0
        precip_mm_day = max(0.0, min(1000.0, _mean(precip, 2.0)))
        soil = _get(st, "initial", "hydrology.soil_moisture_m")
        soil_m = _mean(soil, 0.0)
        coeff = float(ctx.params.get("runoff_coeff", 0.35))
        coeff = max(0.0, min(1.0, coeff * (0.5 + 0.5 * max(0.0, min(1.0, soil_m / 0.2))))) if soil is not None else max(0.0, min(1.0, coeff))
        runoff_mm = [[precip_mm_day * coeff for _ in range(nx)] for _ in range(ny)]
        runoff_src = "proxy.precip*coeff"

    runoff_mm_grid = _as_num_grid(runoff_mm, ny, nx, 0.0)
    elev_grid = _as_num_grid(elev, ny, nx, 0.0)
    ocean = _as_num_grid(_get(st, "static", "ocean_mask"), ny, nx, 0.0)
    lake = _as_num_grid(_get(st, "static", "lake_mask"), ny, nx, 0.0)
    river = _as_num_grid(_get(st, "static", "hydrosphere.river_mask"), ny, nx, 0.0)
    basin = _as_grid(_get(st, "static", "lithosphere.basin_id"))
    basin_grid = None
    if basin is not None and len(basin) == ny and isinstance(basin[0], list) and len(basin[0]) == nx:
        basin_grid = [[str(basin[j][i]) for i in range(nx)] for j in range(ny)]

    sink_mask = [[(ocean[j][i] > 0.5 or lake[j][i] > 0.5) for i in range(nx)] for j in range(ny)]
    filled = _priority_flood(elev_grid, sink_mask)
    cell_area = float(ctx.params.get("cell_area_m2", 1000000.0))
    n = ny * nx

    def idx(j, i): return j * nx + i

    # D8 flow direction on filled elevation (steepest descent; tie-break by lower original elev then index).
    downstream = [-1] * n
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            if sink_mask[j][i]:
                downstream[p] = -1
                continue
            z = filled[j][i]
            z0 = elev_grid[j][i]
            best = None
            for jj, ii in _neighbors8(j, i, ny, nx):
                q = idx(jj, ii)
                zn = filled[jj][ii]
                z0n = elev_grid[jj][ii]
                if zn < z or (zn == z and z0n < z0):
                    if best is None:
                        best = q
                    else:
                        zb = filled[best // nx][best % nx]
                        z0b = elev_grid[best // nx][best % nx]
                        if zn < zb or (zn == zb and z0n < z0b) or (zn == zb and z0n == z0b and q < best):
                            best = q
            downstream[p] = -1 if best is None else best

    # accumulation (m3/day)
    accum = [0.0] * n
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            runoff_m_day = max(0.0, runoff_mm_grid[j][i]) / 1000.0
            accum[p] = runoff_m_day * cell_area
    order = sorted(range(n), key=lambda p: (-filled[p // nx][p % nx], -elev_grid[p // nx][p % nx], p))
    for p in order:
        d = downstream[p]
        if d is not None and 0 <= d < n and d != p:
            accum[d] += accum[p]

    # basin graph + outlets
    basin_sums = {}
    basin_outlet = {}
    river_cells = 0
    ocean_inflow = 0.0
    lake_inflow = 0.0
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            if river[j][i] > 0.5:
                river_cells += 1
            bid = basin_grid[j][i] if basin_grid is not None else ("ocean" if ocean[j][i] > 0.5 else ("lake" if lake[j][i] > 0.5 else "land"))
            basin_sums[bid] = basin_sums.get(bid, 0.0) + accum[p]
            is_outlet = downstream[p] == -1 or (downstream[p] >= 0 and sink_mask[downstream[p] // nx][downstream[p] % nx])
            if is_outlet:
                prev = basin_outlet.get(bid)
                if prev is None or accum[p] > prev["accum_m3_day"] or (accum[p] == prev["accum_m3_day"] and p < prev["cell"]):
                    basin_outlet[bid] = {"cell": p, "i": i, "j": j, "accum_m3_day": accum[p], "sink": "ocean" if ocean[j][i] > 0.5 else ("lake" if lake[j][i] > 0.5 else "land")}
            # inflow to water bodies from terminal land cell
            d = downstream[p]
            if d >= 0 and not sink_mask[j][i]:
                if ocean[d // nx][d % nx] > 0.5:
                    ocean_inflow += accum[p] if downstream[d] == -1 or True else 0.0
                elif lake[d // nx][d % nx] > 0.5:
                    lake_inflow += accum[p]
    # better inflow estimate: sum accum of cells that directly drain into sink
    ocean_inflow = sum(accum[p] for p in range(n) if downstream[p] >= 0 and ocean[downstream[p] // nx][downstream[p] % nx] > 0.5 and not sink_mask[p // nx][p % nx])
    lake_inflow = sum(accum[p] for p in range(n) if downstream[p] >= 0 and lake[downstream[p] // nx][downstream[p] % nx] > 0.5 and not sink_mask[p // nx][p % nx])

    river_idx = [idx(j, i) for j in range(ny) for i in range(nx) if river[j][i] > 0.5]
    outlet_p = max(river_idx, key=lambda p: (accum[p], -p)) if river_idx else max(range(n), key=lambda p: (accum[p], -p))
    outlet_accum_m3_day = accum[outlet_p]
    outlet_discharge_m3s = max(0.0, outlet_accum_m3_day / 86400.0)

    flow_dir_grid = [[downstream[idx(j, i)] for i in range(nx)] for j in range(ny)]
    accum_m3_day_grid = [[round(accum[idx(j, i)], 6) for i in range(nx)] for j in range(ny)]
    discharge_m3s_grid = [[round(max(0.0, accum[idx(j, i)] / 86400.0), 9) for i in range(nx)] for j in range(ny)]

    # river network segments: ALL river cells as sources (D3); cap is safety only.
    max_segments = max(1, int(ctx.params.get("max_river_segments", 100000)))
    candidates = river_idx if river_idx else list(range(n))
    candidates = sorted(candidates, key=lambda p: (-accum[p], p))[:max_segments]
    _all_river_candidates = True
    river_network = []
    for rank, src in enumerate(candidates, start=1):
        path = []
        cur = src
        seen = set()
        while cur >= 0 and cur not in seen and len(path) < (ny * nx):
            seen.add(cur)
            j, i = divmod(cur, nx)
            path.append([i, j])
            if sink_mask[j][i]:
                break
            d = downstream[cur]
            if d < 0:
                break
            cur = d
        if len(path) < 2 and _all_river_candidates:
            # single-cell river cell: still emit a reach (source == mouth) in D3
            sj0, si0 = divmod(src, nx)
            if river[sj0][si0] > 0.5 or not river_idx:
                river_network.append({
                    "type": "river_segment",
                    "segment_id": f"seg-{rank}",
                    "basin_id": basin_grid[sj0][si0] if basin_grid is not None else None,
                    "source_i": int(si0), "source_j": int(sj0),
                    "mouth_i": int(si0), "mouth_j": int(sj0),
                    "mouth_sink": "ocean" if ocean[sj0][si0] > 0.5 else ("lake" if lake[sj0][si0] > 0.5 else "land"),
                    "cell_count": 1,
                    "path_ij": [[int(si0), int(sj0)]],
                    "discharge_m3s": round(max(0.0, accum[src] / 86400.0), 9),
                    "drainage_accum_m3_day": round(float(accum[src]), 6),
                    "proxy": True,
                })
            continue
        if len(path) < 2:
            continue
        sj, si = divmod(src, nx)
        tj, ti = divmod(path[-1][1] * 0 + path[-1][1], 1)  # dummy to keep lints calm
        end_i, end_j = path[-1]
        river_network.append({
            "type": "river_segment",
            "segment_id": f"seg-{rank}",
            "basin_id": basin_grid[sj][si] if basin_grid is not None else None,
            "source_i": int(si), "source_j": int(sj),
            "mouth_i": int(end_i), "mouth_j": int(end_j),
            "mouth_sink": "ocean" if ocean[end_j][end_i] > 0.5 else ("lake" if lake[end_j][end_i] > 0.5 else "land"),
            "cell_count": len(path),
            "path_ij": path[:256],
            "discharge_m3s": round(max(0.0, accum[src] / 86400.0), 9),
            "drainage_accum_m3_day": round(float(accum[src]), 6),
            "proxy": True,
        })

    # per-object inflow (lake/ocean mass-balance link)
    ocean_inlet_cells = [p2 for p2 in range(n) if downstream[p2] >= 0 and ocean[downstream[p2] // nx][downstream[p2] % nx] > 0.5 and not sink_mask[p2 // nx][p2 % nx]]
    ocean_obj = {"type": "water_body_inflow", "body": "ocean", "inflow_m3_day": round(float(ocean_inflow), 6), "inflow_m3s": round(float(ocean_inflow)/86400.0, 9), "inlet_cells_count": len(ocean_inlet_cells), "proxy": True}
    lake_obj = {"type": "water_body_inflow", "body": "lake", "inflow_m3_day": round(float(lake_inflow), 6), "inflow_m3s": round(float(lake_inflow)/86400.0, 9), "proxy": True}
    river_network.append(ocean_obj)
    river_network.append(lake_obj)

    # --- D2: catchments (per basin object) ---
    upstream_counts = _upstream_counts(downstream, n)
    cell_w = cell_area ** 0.5
    catchments = []
    basin_cells = {}
    basin_mouths = {}
    for j in range(ny):
        for i in range(nx):
            bid2 = basin_grid[j][i] if basin_grid is not None else ("ocean" if ocean[j][i] > 0.5 else ("lake" if lake[j][i] > 0.5 else "land"))
            basin_cells.setdefault(bid2, []).append((j, i))
            p2 = idx(j, i)
            d2 = downstream[p2]
            if d2 >= 0:
                dj, di = divmod(d2, nx)
                if sink_mask[dj][di]:
                    basin_mouths.setdefault(bid2, []).append((j, i))
    for bid2, cells in sorted(basin_cells.items(), key=lambda kv: str(kv[0])):
        out_p = basin_outlet.get(bid2)
        mouths = basin_mouths.get(bid2, [])
        # outlet = basin_outlet cell or mouth with max accum
        if out_p is not None:
            oj, oi = out_p["j"], out_p["i"]
            osink = out_p.get("sink", "land")
        elif mouths:
            mj, mi = max(mouths, key=lambda c: (accum[idx(c[0], c[1])], -idx(c[0], c[1])))
            oj, oi = mj, mi
            osink = "ocean" if ocean[mj][mi] > 0.5 else ("lake" if lake[mj][mi] > 0.5 else "land")
        else:
            # no mouth: terminal cell with accum max
            mj, mi = max(cells, key=lambda c: (accum[idx(c[0], c[1])], -idx(c[0], c[1])))
            oj, oi = mj, mi
            osink = "land"
        total_accum = sum(accum[idx(j, i)] for j, i in cells)
        catchments.append({
            "type": "catchment",
            "basin_id": bid2,
            "cell_count": len(cells),
            "area_m2": round(float(len(cells) * cell_area), 6),
            "outlet_i": int(oi), "outlet_j": int(oj),
            "sink": osink,
            "mouth_cells": [[int(i), int(j)] for j, i in mouths[:32]],
            "accum_m3_day": round(float(total_accum), 6),
            "proxy": True,
        })

    # --- D2: river reaches geometry (enrich segments) ---
    w_coeff = float(ctx.params.get("reach_width_coeff", 2.3))
    d_coeff = float(ctx.params.get("reach_depth_coeff", 0.35))
    min_w = float(ctx.params.get("min_width_m", 0.5))
    min_d = float(ctx.params.get("min_depth_m", 0.1))
    river_reaches = []
    for seg in list(river_network):
        if seg.get("type") != "river_segment":
            continue
        q_m3s = float(seg.get("discharge_m3s") or 0.0)
        # empirical proxy [Г]: w = coeff * Q^0.5, d = coeff * Q^0.4
        max_w = float(ctx.params.get("max_width_m", 200.0))
        max_d = float(ctx.params.get("max_depth_m", 12.0))
        max_v = float(ctx.params.get("max_velocity_m_s", 10.0))
        w_m = max(min_w, min(max_w, w_coeff * (q_m3s ** 0.5))) if q_m3s > 0 else min_w
        d_m = max(min_d, min(max_d, d_coeff * (q_m3s ** 0.4))) if q_m3s > 0 else min_d
        vel = (q_m3s / (w_m * d_m)) if w_m > 0 and d_m > 0 else 0.0
        vel = max(0.0, min(max_v, float(vel)))
        src_p = idx(int(seg["source_j"]), int(seg["source_i"]))
        up_cells = upstream_counts[src_p] + 1 if 0 <= src_p < n else 1
        catchment_area = float(up_cells * cell_area)
        path_len = float(seg.get("cell_count", 1)) * cell_w
        reach = dict(seg)
        reach["type"] = "river_reach"
        reach["reach_id"] = seg.get("segment_id")
        reach["catchment_area_m2"] = round(catchment_area, 6)
        reach["upstream_cells"] = int(up_cells)
        reach["width_m"] = round(float(w_m), 6)
        reach["depth_m"] = round(float(d_m), 6)
        reach["velocity_m_s"] = round(float(vel), 6)
        reach["path_length_m"] = round(float(path_len), 6)
        reach["path_cells_ij"] = seg.get("path_ij", [])
        river_reaches.append(reach)
        # mirror key fields back onto the segment record (compat + convenience)
        seg["reach_id"] = reach["reach_id"]
        seg["catchment_area_m2"] = reach["catchment_area_m2"]
        seg["width_m"] = reach["width_m"]
        seg["depth_m"] = reach["depth_m"]
        seg["velocity_m_s"] = reach["velocity_m_s"]
        seg["path_length_m"] = reach["path_length_m"]
        seg["path_cells_ij"] = reach["path_cells_ij"]

    # --- D2: per-lake water bodies ---
    lake_id_grid = _as_grid(_get(st, "static", "lake_id"))
    lake_ids = _lake_ids(lake, lake_id_grid, ny, nx)
    lake_inflow_by_id = {}
    lake_mouth_by_id = {}
    for p2 in range(n):
        d2 = downstream[p2]
        if d2 >= 0 and not sink_mask[p2 // nx][p2 % nx]:
            dj, di = divmod(d2, nx)
            lid = lake_ids[dj][di]
            if lid is not None and lake[dj][di] > 0.5:
                lake_inflow_by_id[lid] = lake_inflow_by_id.get(lid, 0.0) + accum[p2]
                lake_mouth_by_id.setdefault(lid, []).append([int(p2 % nx), int(p2 // nx)])
    water_bodies = []
    water_bodies.append({
        "type": "water_body",
        "body": "ocean",
        "inflow_m3_day": round(float(ocean_inflow), 6),
        "inflow_m3s": round(float(ocean_inflow) / 86400.0, 9),
        "inlet_cells_count": len(ocean_inlet_cells),
        "proxy": True,
    })
    for lid, infl in sorted(lake_inflow_by_id.items(), key=lambda kv: str(kv[0])):
        water_bodies.append({
            "type": "water_body",
            "body": "lake",
            "lake_id": lid,
            "inflow_m3_day": round(float(infl), 6),
            "inflow_m3s": round(float(infl) / 86400.0, 9),
            "mouth_cells": lake_mouth_by_id.get(lid, [])[:32],
            "proxy": True,
        })

    # --- D3: lake objects (volume/level/outlet proxy), basin graph, per-catchment budget ---
    lake_cells_by_id = {}
    for j2 in range(ny):
        for i2 in range(nx):
            lid2 = lake_ids[j2][i2]
            if lid2 is not None and lake[j2][i2] > 0.5:
                lake_cells_by_id.setdefault(lid2, []).append((j2, i2))
    lake_depth_proxy = float(ctx.params.get("lake_depth_proxy_m", 3.0))
    wb_by_lake = {w.get("lake_id"): w for w in water_bodies if w.get("body") == "lake"}
    for lid2, cells2 in sorted(lake_cells_by_id.items(), key=lambda kv: str(kv[0])):
        wb = wb_by_lake.get(lid2)
        if wb is None:
            continue
        area_lake = float(len(cells2) * cell_area)
        elevs = [elev_grid[j2][i2] for j2, i2 in cells2]
        level = float(max(elevs)) - lake_depth_proxy  # proxy spill/bottom [Г]
        # outlet: downstream cell of the lake cell with max accum still in lake? else first mouth to non-lake
        outlet_ij = None
        best_acc = -1.0
        for j2, i2 in cells2:
            d3 = downstream[idx(j2, i2)]
            if d3 >= 0 and not (lake[d3 // nx][d3 % nx] > 0.5):
                if accum[idx(j2, i2)] > best_acc:
                    best_acc = accum[idx(j2, i2)]
                    outlet_ij = [int(d3 % nx), int(d3 // nx)]
        wb["area_m2"] = round(area_lake, 6)
        wb["volume_m3_proxy"] = round(area_lake * lake_depth_proxy, 6)
        wb["level_m"] = round(float(level), 6)
        wb["spill_m"] = round(float(max(elevs)), 6)
        wb["outlet_ij"] = outlet_ij

    # basin graph: upstream basins per basin (mouth transitions across basin borders)
    upstream_basins = {bid2: set() for bid2 in basin_cells}
    for j2 in range(ny):
        for i2 in range(nx):
            d3 = downstream[idx(j2, i2)]
            if d3 >= 0:
                src_bid = basin_grid[j2][i2] if basin_grid is not None else None
                dst_bid = basin_grid[d3 // nx][d3 % nx] if basin_grid is not None else None
                if src_bid is not None and dst_bid is not None and src_bid != dst_bid:
                    upstream_basins.setdefault(dst_bid, set()).add(src_bid)
    for cat in catchments:
        cat["upstream_basins"] = sorted(str(x) for x in upstream_basins.get(cat.get("basin_id"), set()))

    # --- D3: Strahler order on river_reaches (by segment graph via source/mouth cells) ---
    # order(cell) proxy: 1 at sources, increment at confluence of equals (cell-level simplified).
    order_by_cell = {}
    # children map already implicit in downstream; compute Strahler bottom-up by accum order descending elev
    children = {}
    for p2 in range(n):
        d3 = downstream[p2]
        if 0 <= d3 < n and d3 != p2:
            children.setdefault(d3, []).append(p2)
    def strahler(cell):
        if cell in order_by_cell:
            return order_by_cell[cell]
        ch = children.get(cell, [])
        if not ch:
            order_by_cell[cell] = 1
            return 1
        child_orders = sorted((strahler(c) for c in ch), reverse=True)
        if len(child_orders) >= 2 and child_orders[0] == child_orders[1]:
            o = child_orders[0] + 1
        else:
            o = child_orders[0]
        order_by_cell[cell] = o
        return o
    for r in river_reaches:
        try:
            sp = idx(int(r["source_j"]), int(r["source_i"]))
            r["strahler_order"] = int(strahler(sp))
        except Exception:
            r["strahler_order"] = 1
        r.setdefault("upstream_cells_list", [])

    # per-catchment budget (precip/infil grid means within catchment cells; evap later)
    precip_g = _as_num_grid(_get(st, "diagnostic", "atmosphere.precipitation_mm_day") or _get(st, "initial", "atmosphere.precipitation_mm_day"), ny, nx, 0.0) if _as_grid(_get(st, "diagnostic", "atmosphere.precipitation_mm_day") or _get(st, "initial", "atmosphere.precipitation_mm_day")) is not None else None
    infil_g = _as_num_grid(_get(st, "diagnostic", "hydrology.infiltration_mm_day"), ny, nx, 0.0) if _as_grid(_get(st, "diagnostic", "hydrology.infiltration_mm_day")) is not None else None
    for cat in catchments:
        bid2 = cat.get("basin_id")
        cells2 = basin_cells.get(bid2, [])
        def _sum_mm(grid, cells):
            if grid is None:
                return None
            return float(sum(grid[j2][i2] for j2, i2 in cells) / 1000.0 * cell_area)
        cat["precip_m3_day"] = (round(float(_sum_mm(precip_g, cells2) or 0.0), 6) if precip_g is not None else None)
        cat["runoff_m3_day"] = round(float(sum(runoff_mm_grid[j2][i2] / 1000.0 * cell_area for j2, i2 in cells2)), 6)
        cat["infil_m3_day"] = (round(float(_sum_mm(infil_g, cells2) or 0.0), 6) if infil_g is not None else None)
        resid = None
        if cat["precip_m3_day"] is not None and cat["infil_m3_day"] is not None:
            resid = float(cat["precip_m3_day"] - cat["runoff_m3_day"] - cat["infil_m3_day"])
        cat["budget_residual_m3_day"] = (round(resid, 6) if resid is not None else None)

    # --- D2: routing budget inputs (precip/evap/infil means, grid when available) ---
    precip_grid_in = _get(st, "diagnostic", "atmosphere.precipitation_mm_day")
    if precip_grid_in is None:
        precip_grid_in = _get(st, "initial", "atmosphere.precipitation_mm_day")
    evap_grid_in = _get(st, "diagnostic", "hydrology.evaporation_mm_day")
    if evap_grid_in is None:
        evap_grid_in = _as_grid(_get(st, "initial", "hydrology.evaporation_mm_day"))
    if evap_grid_in is None:
        # proxy: evap from temp/cloud [Г]
        temp_g = _as_grid(_get(st, "initial", "atmosphere.surface_temp_c"))
        cloud_g = _as_grid(_get(st, "initial", "atmosphere.cloud_fraction"))
        evap_coeff = float(ctx.params.get("evap_coeff", 0.04))
        if temp_g is not None and len(temp_g) == ny and isinstance(temp_g[0], list) and len(temp_g[0]) == nx:
            eg = []
            for j3 in range(ny):
                row_e = []
                for i3 in range(nx):
                    t3 = float(temp_g[j3][i3]) if isinstance(temp_g[j3][i3], (int, float)) else 15.0
                    c3 = float(cloud_g[j3][i3]) if cloud_g is not None and j3 < len(cloud_g) and i3 < len(cloud_g[j3]) and isinstance(cloud_g[j3][i3], (int, float)) else 0.3
                    row_e.append(max(0.0, evap_coeff * max(0.0, t3 + 10.0) * (1.0 - max(0.0, min(1.0, c3)))))
                eg.append(row_e)
            evap_grid_in = eg
    infil_grid_in = _get(st, "diagnostic", "hydrology.infiltration_mm_day")
    precip_mm_mean = _mean(precip_grid_in, None) if _as_grid(precip_grid_in) is not None else None
    evap_mm_mean = _mean(evap_grid_in, None) if _as_grid(evap_grid_in) is not None else None
    infil_mm_mean = _mean(infil_grid_in, None) if _as_grid(infil_grid_in) is not None else None
    routing_total_m3_day = float(sum(runoff_mm_grid[j][i] / 1000.0 * cell_area for j in range(ny) for i in range(nx)))
    land_sink_m3_day = float(sum(accum[p2] for p2 in range(n) if downstream[p2] == -1 and not sink_mask[p2 // nx][p2 % nx]))
    closure_residual = float(ocean_inflow + lake_inflow + land_sink_m3_day - routing_total_m3_day)

    if basin_outlet:
        for bid, info in sorted(basin_outlet.items(), key=lambda kv: (-kv[1]["accum_m3_day"], str(kv[0])))[:max_segments]:
            river_network.append({
                "type": "river_basin_outlet",
                "basin_id": bid,
                "outlet_i": int(info["i"]),
                "outlet_j": int(info["j"]),
                "sink": info.get("sink", "land"),
                "drainage_accum_m3_day": round(float(info["accum_m3_day"]), 6),
                "discharge_m3s": round(max(0.0, float(info["accum_m3_day"]) / 86400.0), 9),
                "proxy": True,
            })

    mean_runoff_mm = _mean([v for row in runoff_mm_grid for v in row], 0.0)
    # expose budget fluxes
    ctx.fluxes["hydrology.ocean_inflow_m3_day"] = float(ocean_inflow)
    ctx.fluxes["hydrology.lake_inflow_m3_day"] = float(lake_inflow)
    ctx.fluxes["hydrology.routing_runoff_m3_day_total"] = float(sum(accum[p] for p in range(n) if downstream[p] == -1))
    ctx.fluxes["hydrology.land_sink_m3_day"] = float(land_sink_m3_day)
    ctx.fluxes["hydrology.routing_closure_residual_m3_day"] = float(closure_residual)
    _r_q = [float(r.get("discharge_m3s") or 0.0) for r in river_reaches] if 'river_reaches' in dir() else []
    if _r_q:
        ctx.fluxes["hydrology.river_discharge_m3s_mean"] = sum(_r_q) / len(_r_q)
        ctx.fluxes["hydrology.river_discharge_m3s_max"] = max(_r_q)
    ctx.fluxes["hydrology.catchment_precip_m3_day_sum"] = float(sum(float(c.get("precip_m3_day") or 0.0) for c in catchments)) if precip_g is not None else 0.0
    return {
        "mode": "grid_d8_priority_flood",
        "ny": ny, "nx": nx, "cell_area_m2": cell_area,
        "runoff_source": runoff_src,
        "precip_mm_day": round(mean_runoff_mm, 6),
        "runoff_mm_day_mean": round(mean_runoff_mm, 6),
        "runoff_m3_day_total": round(sum(accum[p] for p in range(n) if downstream[p] == -1), 6),
        "ocean_inflow_m3_day": round(float(ocean_inflow), 6),
        "lake_inflow_m3_day": round(float(lake_inflow), 6),
        "cell_count": n,
        "river_cells": river_cells,
        "basin_count": len(basin_sums),
        "outlet_cell": {"i": int(outlet_p % nx), "j": int(outlet_p // nx)},
        "outlet_accum_m3_day": round(float(outlet_accum_m3_day), 6),
        "basin_flow_accum_m3_day": {str(k): round(v, 6) for k, v in sorted(basin_sums.items(), key=lambda kv: str(kv[0]))},
        "flow_dir_grid": flow_dir_grid,
        "accum_m3_day_grid": accum_m3_day_grid,
        "discharge_m3s_grid": discharge_m3s_grid,
        "river_network": river_network,
        "river_reaches": river_reaches,
        "catchments": catchments,
        "water_bodies": water_bodies,
        "precip_mm_day_mean": (round(float(precip_mm_mean), 6) if precip_mm_mean is not None else None),
        "evap_mm_day_mean": (round(float(evap_mm_mean), 6) if evap_mm_mean is not None else None),
        "infil_mm_day_mean": (round(float(infil_mm_mean), 6) if infil_mm_mean is not None else None),
        "routing_total_m3_day": round(float(routing_total_m3_day), 6),
        "land_sink_m3_day": round(float(land_sink_m3_day), 6),
        "closure_residual_m3_day": round(float(closure_residual), 6),
        "flow_accum": round(float(outlet_accum_m3_day / max(1.0, cell_area)), 6),
        "discharge_m3s": round(float(outlet_discharge_m3s), 9),
    }


def step(ctx):
    st = ctx.state
    grid = _step_grid(ctx)
    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})

    if grid is None:
        precip = _get(st, "diagnostic", "atmosphere.precipitation_mm_day")
        if precip is None:
            precip = _get(st, "initial", "atmosphere.precipitation_mm_day")
        if precip is None:
            py = _get(st, "diagnostic", "atmosphere.precipitation_mm_year")
            precip = (_mean(py, 0.0) / 365.0) if py is not None else 2.0
        precip_mm_day = max(0.0, min(1000.0, _mean(precip, 2.0)))
        soil = _get(st, "initial", "hydrology.soil_moisture_m")
        soil_m = _mean(soil, 0.0)
        coeff = float(ctx.params.get("runoff_coeff", 0.35))
        coeff = max(0.0, min(1.0, coeff * (0.5 + 0.5 * max(0.0, min(1.0, soil_m / 0.2))))) if soil is not None else max(0.0, min(1.0, coeff))
        runoff_m_day = (precip_mm_day / 1000.0) * coeff
        cell_area = float(ctx.params.get("cell_area_m2", 1000000.0))
        river = _as_grid(_get(st, "static", "hydrosphere.river_mask"))
        river_cells = 0
        cell_count = 1
        if river is not None:
            flat = [1 for row in river for v in (row if isinstance(row, list) else [row]) if isinstance(v, (int, float)) and float(v) > 0.5]
            river_cells = len(flat)
            cell_count = max(1, sum(len(row) if isinstance(row, list) else 1 for row in river))
        flow_accum = runoff_m_day * max(1, river_cells)
        discharge = max(0.0, flow_accum * cell_area / 86400.0)
        meta = {"mode": "proxy", "precip_mm_day": round(precip_mm_day, 6), "runoff_coeff": round(coeff, 6), "runoff_m_day": round(runoff_m_day, 9), "cell_count": cell_count, "river_cells": river_cells, "basin_flow_accum": {}}
        diag["hydrosphere.river_discharge_m3s"] = {"kind": "scalar", "units": "m3/s", "data": round(discharge, 6), "proxy": True}
        diag["hydrosphere.drainage_flow_accum"] = {"kind": "scalar", "units": "m", "data": round(max(0.0, flow_accum), 6), "proxy": True}
        diag["hydrosphere.drainage_routing"] = {"kind": "meta", "units": "1", "data": meta, "proxy": True}
        return

    diag["hydrosphere.river_discharge_m3s"] = {"kind": "scalar", "units": "m3/s", "data": grid["discharge_m3s"], "proxy": True}
    diag["hydrosphere.drainage_flow_accum"] = {"kind": "scalar", "units": "m", "data": grid["flow_accum"], "proxy": True}
    diag["hydrosphere.flow_direction_d4"] = {"kind": "grid", "units": "cell_index", "data": grid["flow_dir_grid"], "proxy": True}
    diag["hydrosphere.flow_direction_d8"] = {"kind": "grid", "units": "cell_index", "data": grid["flow_dir_grid"], "proxy": True}
    diag["hydrosphere.river_discharge_m3s_grid"] = {"kind": "scalar", "units": "m3/s", "data": grid["discharge_m3s_grid"], "proxy": True}
    diag["hydrosphere.drainage_flow_accum_m3_day_grid"] = {"kind": "scalar", "units": "m3/day", "data": grid["accum_m3_day_grid"], "proxy": True}
    diag["hydrosphere.river_network"] = {"kind": "table", "units": "1", "data": grid["river_network"], "proxy": True, "source": "derived"}
    diag["hydrosphere.river_reaches"] = {"kind": "table", "units": "1", "data": grid.get("river_reaches", []), "proxy": True, "source": "derived"}
    diag["hydrosphere.catchments"] = {"kind": "table", "units": "1", "data": grid.get("catchments", []), "proxy": True, "source": "derived"}
    diag["hydrosphere.water_bodies"] = {"kind": "table", "units": "1", "data": grid.get("water_bodies", []), "proxy": True, "source": "derived"}
    diag["hydrosphere.drainage_routing"] = {
        "kind": "meta", "units": "1", "proxy": True,
        "data": {
            "mode": grid["mode"],
            "precip_mm_day": grid["precip_mm_day"],
            "runoff_mm_day_mean": grid["runoff_mm_day_mean"],
            "runoff_source": grid["runoff_source"],
            "cell_count": grid["cell_count"],
            "river_cells": grid["river_cells"],
            "basin_count": grid["basin_count"],
            "outlet_cell": grid["outlet_cell"],
            "outlet_accum_m3_day": grid["outlet_accum_m3_day"],
            "runoff_m3_day_total": grid["runoff_m3_day_total"],
            "ocean_inflow_m3_day": grid["ocean_inflow_m3_day"],
            "lake_inflow_m3_day": grid["lake_inflow_m3_day"],
            "precip_mm_day_mean": grid.get("precip_mm_day_mean"),
            "evap_mm_day_mean": grid.get("evap_mm_day_mean"),
            "infil_mm_day_mean": grid.get("infil_mm_day_mean"),
            "routing_total_m3_day": grid.get("routing_total_m3_day"),
            "land_sink_m3_day": grid.get("land_sink_m3_day"),
            "closure_residual_m3_day": grid.get("closure_residual_m3_day"),
            "basin_flow_accum": grid["basin_flow_accum_m3_day"],
        },
    }


def init_state(ctx):
    step(ctx)
