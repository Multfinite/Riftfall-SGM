"""Builtin SIM plugin: drainage/river discharge proxy (W3, [Г])."""
from __future__ import annotations

ID = "hydrology.drainage_routing"
NAME = "DrainageRouting"
VERSION = "0.1.0"
SPHERE = "hydrology"
PHASES = ("simulation_tick",)
DEPENDS_ON = ()
PROVIDES = ("hydrosphere.river_discharge_m3s", "hydrosphere.drainage_flow_accum")
READS = ("initial.atmosphere.precipitation_mm_day", "diagnostic.atmosphere.precipitation_mm_day", "initial.hydrology.soil_moisture_m", "static.elevation_m", "static.hydrosphere.river_mask", "static.lithosphere.basin_id")
WRITES = ("diagnostic.hydrosphere.river_discharge_m3s", "diagnostic.hydrosphere.drainage_flow_accum")
PARAMETERS = {"enabled": True, "runoff_coeff": 0.35, "cell_area_m2": 1000000.0}


def activate(ctx):
    return True


def _get(state, cls, field):
    v = (state.get("layers", {}).get(cls, {}) or {}).get(field)
    return v.get("data") if isinstance(v, dict) else None


def _flat_num(v):
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        x = float(v)
        return [x] if (x == x and abs(x) != float('inf')) else []
    if isinstance(v, list):
        out=[]
        for it in v: out.extend(_flat_num(it))
        return out
    return []


def _mean(v, default=0.0):
    xs=_flat_num(v)
    return (sum(xs)/len(xs)) if xs else default


def _as_grid(v):
    if not isinstance(v, list) or not v: return None
    if isinstance(v[0], list): return v
    return [v]


def step(ctx):
    st = ctx.state
    precip = _get(st, "diagnostic", "atmosphere.precipitation_mm_day")
    if precip is None: precip = _get(st, "initial", "atmosphere.precipitation_mm_day")
    if precip is None:
        # fallback from yearly
        py = _get(st, "diagnostic", "atmosphere.precipitation_mm_year")
        precip = (_mean(py, 0.0) / 365.0) if py is not None else 2.0
    precip_mm_day = _mean(precip, 2.0)
    precip_mm_day = max(0.0, min(1000.0, precip_mm_day))

    soil = _get(st, "initial", "hydrology.soil_moisture_m")
    soil_m = _mean(soil, 0.0)
    coeff = float(ctx.params.get("runoff_coeff", 0.35))
    # soil moisture slightly modulates runoff [Г]
    coeff = max(0.0, min(1.0, coeff * (0.5 + 0.5 * max(0.0, min(1.0, soil_m / 0.2))))) if soil is not None else max(0.0, min(1.0, coeff))

    elev = _get(st, "static", "elevation_m")
    river = _get(st, "static", "hydrosphere.river_mask")
    basin = _get(st, "static", "lithosphere.basin_id")

    runoff_m_day = (precip_mm_day / 1000.0) * coeff
    cell_area = float(ctx.params.get("cell_area_m2", 1000000.0))

    mode = "proxy"
    flow_accum = runoff_m_day
    discharge = 0.0
    cell_count = 1
    river_cells = 0
    basin_sums = {}

    eg = _as_grid(elev)
    if eg is not None:
        ny=len(eg); nx=len(eg[0]) if ny else 0
        if ny>0 and nx>0:
            mode = "grid"
            # flatten row-major
            vals=[float(eg[j][i]) if isinstance(eg[j][i],(int,float)) else 0.0 for j in range(ny) for i in range(nx)]
            n=len(vals)
            cell_count=n
            accum=[runoff_m_day for _ in range(n)]
            order=sorted(range(n), key=lambda i:(-vals[i], i))
            def neigh(i):
                r,c=divmod(i,nx); out=[]
                for dr,dc in ((-1,0),(1,0),(0,-1),(0,1)):
                    rr,cc=r+dr,c+dc
                    if 0<=rr<ny and 0<=cc<nx: out.append(rr*nx+cc)
                return out
            for i in order:
                best=None
                for nb in neigh(i):
                    if vals[nb] < vals[i] and (best is None or vals[nb] < vals[best] or (vals[nb]==vals[best] and nb<best)):
                        best=nb
                if best is not None:
                    accum[best]+=accum[i]
            # mask
            rm = _as_grid(river)
            if rm is not None and len(rm)==ny and len(rm[0])==nx:
                mask=[1 if float(rm[j][i])>0.5 else 0 for j in range(ny) for i in range(nx)]
            else:
                mask=[0]*n
            bg = _as_grid(basin)
            if bg is not None and len(bg)==ny and len(bg[0])==nx:
                basin_ids=[str(bg[j][i]) for j in range(ny) for i in range(nx)]
            else:
                basin_ids=[None]*n
            # outlet = max accum on river cells, else global max
            river_idx=[i for i,m in enumerate(mask) if m==1]
            river_cells=len(river_idx)
            outlet = max((accum[i] for i in river_idx), default=max(accum))
            flow_accum = outlet
            for i,a in enumerate(accum):
                bid=basin_ids[i]
                if bid is not None:
                    basin_sums[bid]=basin_sums.get(bid,0.0)+a
    else:
        # proxy: use river mask count if any
        rm=_as_grid(river)
        if rm is not None:
            flat=[1 for row in rm for v in (row if isinstance(row,list) else [row]) if float(v)>0.5]
            river_cells=len(flat); cell_count=max(1, sum(len(row) if isinstance(row,list) else 1 for row in rm))
            flow_accum = runoff_m_day * max(1, river_cells)
        else:
            flow_accum = runoff_m_day
    discharge = max(0.0, flow_accum * cell_area / 86400.0)
    flow_accum = max(0.0, flow_accum)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["hydrosphere.river_discharge_m3s"] = {"kind":"scalar","units":"m3/s","data": round(discharge,6), "proxy": True}
    diag["hydrosphere.drainage_flow_accum"] = {"kind":"scalar","units":"m","data": round(flow_accum,6), "proxy": True}
    diag["hydrosphere.drainage_routing"] = {"kind":"meta","units":"1","data":{"mode":mode,"precip_mm_day":round(precip_mm_day,6),"runoff_coeff":round(coeff,6),"runoff_m_day":round(runoff_m_day,9),"cell_count":cell_count,"river_cells":river_cells,"basin_flow_accum":{k:round(v,6) for k,v in basin_sums.items()}}, "proxy": True}

def init_state(ctx):
    step(ctx)
