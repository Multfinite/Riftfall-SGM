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
PROVIDES = ("hydrosphere.river_discharge_m3s", "hydrosphere.drainage_flow_accum", "hydrosphere.flow_direction_d8")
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
PARAMETERS = {"enabled": True, "runoff_coeff": 0.35, "cell_area_m2": 1000000.0, "max_river_segments": 64}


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

    # river network segments: trace top river/accum cells downstream to sink
    max_segments = max(1, int(ctx.params.get("max_river_segments", 64)))
    candidates = river_idx if river_idx else list(range(n))
    candidates = sorted(candidates, key=lambda p: (-accum[p], p))[:max_segments]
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
    ocean_obj = {"type": "water_body_inflow", "body": "ocean", "inflow_m3_day": round(float(ocean_inflow), 6), "inflow_m3s": round(float(ocean_inflow)/86400.0, 9), "proxy": True}
    lake_obj = {"type": "water_body_inflow", "body": "lake", "inflow_m3_day": round(float(lake_inflow), 6), "inflow_m3s": round(float(lake_inflow)/86400.0, 9), "proxy": True}
    river_network.append(ocean_obj)
    river_network.append(lake_obj)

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
            "basin_flow_accum": grid["basin_flow_accum_m3_day"],
        },
    }


def init_state(ctx):
    step(ctx)
