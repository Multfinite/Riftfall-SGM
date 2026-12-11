"""Builtin SIM plugin: drainage/river routing proxy (W3, [Г]).

More physical than v0.1.0: consumes runoff_mm_day (water budget), computes D4 flow
direction and flow accumulation grids, derives per-basin outlet graph and enriches
river_network table. Still proxy (no dynamic channel hydraulics / no DEM depressions).
"""
from __future__ import annotations

ID = "hydrology.drainage_routing"
NAME = "DrainageRouting"
VERSION = "0.2.0"
SPHERE = "hydrology"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("hydrosphere.soil_moisture_bucket",)
PROVIDES = ("hydrosphere.river_discharge_m3s", "hydrosphere.drainage_flow_accum", "hydrosphere.flow_direction_d4")
READS = (
    "diagnostic.hydrology.runoff_mm_day",
    "initial.atmosphere.precipitation_mm_day",
    "diagnostic.atmosphere.precipitation_mm_day",
    "initial.hydrology.soil_moisture_m",
    "static.elevation_m",
    "static.hydrosphere.river_mask",
    "static.lithosphere.basin_id",
)
WRITES = (
    "diagnostic.hydrosphere.river_discharge_m3s",
    "diagnostic.hydrosphere.drainage_flow_accum",
    "diagnostic.hydrosphere.flow_direction_d4",
    "diagnostic.hydrosphere.river_discharge_m3s_grid",
    "diagnostic.hydrosphere.drainage_flow_accum_m3_day_grid",
    "diagnostic.hydrosphere.river_network",
    "diagnostic.hydrosphere.drainage_routing",
)
PARAMETERS = {"enabled": True, "runoff_coeff": 0.35, "cell_area_m2": 1000000.0}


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


def _step_grid(ctx):
    st = ctx.state
    elev = _as_grid(_get(st, "static", "elevation_m"))
    if elev is None or not elev or not isinstance(elev[0], list):
        return None
    ny = len(elev)
    nx = len(elev[0]) if ny else 0
    if ny <= 0 or nx <= 0:
        return None

    # Runoff input: prefer water-budget runoff_mm_day grid; fallback to precip/soil proxy.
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
    river = _as_grid(_get(st, "static", "hydrosphere.river_mask"))
    river_grid = _as_num_grid(river, ny, nx, 0.0) if river is not None else [[0.0 for _ in range(nx)] for _ in range(ny)]
    basin = _as_grid(_get(st, "static", "lithosphere.basin_id"))
    basin_grid = None
    if basin is not None and len(basin) == ny and isinstance(basin[0], list) and len(basin[0]) == nx:
        basin_grid = [[str(basin[j][i]) for i in range(nx)] for j in range(ny)]

    cell_area = float(ctx.params.get("cell_area_m2", 1000000.0))
    n = ny * nx

    def idx(j, i):
        return j * nx + i

    # D4 flow direction: index of steepest downslope neighbor, else -1 (sink).
    downstream = [-1] * n
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            z = elev_grid[j][i]
            best = None
            best_z = z
            for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                jj, ii = j + dj, i + di
                if jj < 0 or jj >= ny or ii < 0 or ii >= nx:
                    continue
                q = idx(jj, ii)
                zn = elev_grid[jj][ii]
                if zn < best_z or (zn == best_z and best is not None and zn < elev_grid[best // nx][best % nx]):
                    pass
                if zn < z and (best is None or zn < elev_grid[best // nx][best % nx] or (zn == elev_grid[best // nx][best % nx] and q < best)):
                    best = q
            downstream[p] = -1 if best is None else best

    # Flow accumulation in m3/day.
    accum = [0.0] * n
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            runoff_m_day = max(0.0, runoff_mm_grid[j][i]) / 1000.0
            accum[p] = runoff_m_day * cell_area

    order = sorted(range(n), key=lambda p: (-elev_grid[p // nx][p % nx], p))
    for p in order:
        d = downstream[p]
        if d is not None and d >= 0:
            accum[d] += accum[p]

    # Basin graph / outlet summary.
    basin_sums = {}
    basin_outlet = {}
    river_cells = 0
    for j in range(ny):
        for i in range(nx):
            p = idx(j, i)
            if river_grid[j][i] > 0.5:
                river_cells += 1
            bid = basin_grid[j][i] if basin_grid is not None else None
            if bid is not None:
                basin_sums[bid] = basin_sums.get(bid, 0.0) + accum[p]
                prev = basin_outlet.get(bid)
                if prev is None or accum[p] > prev["accum_m3_day"] or (accum[p] == prev["accum_m3_day"] and p < prev["cell"]):
                    basin_outlet[bid] = {"cell": p, "i": i, "j": j, "accum_m3_day": accum[p]}

    river_idx = [idx(j, i) for j in range(ny) for i in range(nx) if river_grid[j][i] > 0.5]
    outlet_p = max(river_idx, key=lambda p: (accum[p], -p)) if river_idx else max(range(n), key=lambda p: (accum[p], -p))
    outlet_accum_m3_day = accum[outlet_p]
    outlet_discharge_m3s = max(0.0, outlet_accum_m3_day / 86400.0)

    # Build grids.
    flow_dir_grid = [[downstream[idx(j, i)] for i in range(nx)] for j in range(ny)]
    accum_m3_day_grid = [[round(accum[idx(j, i)], 6) for i in range(nx)] for j in range(ny)]
    discharge_m3s_grid = [[round(max(0.0, accum[idx(j, i)] / 86400.0), 9) for i in range(nx)] for j in range(ny)]

    # River network table (enriched proxy; links to basin and outlet discharge).
    river_network = []
    if basin_outlet:
        for bid, info in sorted(basin_outlet.items(), key=lambda kv: (-kv[1]["accum_m3_day"], str(kv[0]))):
            river_network.append({
                "type": "river_basin_outlet",
                "basin_id": bid,
                "outlet_i": int(info["i"]),
                "outlet_j": int(info["j"]),
                "drainage_accum_m3_day": round(float(info["accum_m3_day"]), 6),
                "discharge_m3s": round(max(0.0, float(info["accum_m3_day"]) / 86400.0), 9),
                "proxy": True,
            })
    else:
        # fallback single segment
        river_network.append({
            "type": "river_outlet",
            "basin_id": None,
            "outlet_i": int(outlet_p % nx),
            "outlet_j": int(outlet_p // nx),
            "drainage_accum_m3_day": round(float(outlet_accum_m3_day), 6),
            "discharge_m3s": round(float(outlet_discharge_m3s), 9),
            "proxy": True,
        })

    mean_runoff_mm = _mean([v for row in runoff_mm_grid for v in row], 0.0)
    return {
        "mode": "grid",
        "ny": ny, "nx": nx, "cell_area_m2": cell_area,
        "runoff_source": runoff_src,
        "precip_mm_day": round(mean_runoff_mm, 6),  # compat name in meta: effective runoff_mm_day
        "runoff_mm_day_mean": round(mean_runoff_mm, 6),
        "runoff_m3_day_total": round(sum(accum[p] for p in range(n) if downstream[p] == -1), 6),
        "cell_count": n,
        "river_cells": river_cells,
        "basin_count": len(basin_sums),
        "outlet_cell": {"i": int(outlet_p % nx), "j": int(outlet_p // nx)},
        "outlet_accum_m3_day": round(float(outlet_accum_m3_day), 6),
        "basin_flow_accum_m3_day": {k: round(v, 6) for k, v in sorted(basin_sums.items(), key=lambda kv: str(kv[0]))},
        "flow_dir_grid": flow_dir_grid,
        "accum_m3_day_grid": accum_m3_day_grid,
        "discharge_m3s_grid": discharge_m3s_grid,
        "river_network": river_network,
        # compat scalar (legacy used m-cell-equivalent units; keep also m3/day-based scalar)
        "flow_accum": round(float(outlet_accum_m3_day / max(1.0, cell_area)), 6),
        "discharge_m3s": round(float(outlet_discharge_m3s), 9),
    }


def step(ctx):
    st = ctx.state
    grid = _step_grid(ctx)
    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})

    if grid is None:
        # proxy fallback (no elevation grid)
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
            "basin_flow_accum": grid["basin_flow_accum_m3_day"],
        },
    }


def init_state(ctx):
    step(ctx)
