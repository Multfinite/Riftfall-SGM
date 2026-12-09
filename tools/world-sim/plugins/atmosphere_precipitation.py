"""Atmosphere phenomenon plugin: precipitation with orographic uplift/rain-shadow proxy."""
from __future__ import annotations

ID = "atmosphere.precipitation"
NAME = "Precipitation"
VERSION = "0.2.1"
SPHERE = "atmosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.terrain_wind", "lithosphere.terrain_features")
PROVIDES = ("atmosphere.precipitation_rate_mm_day",)
READS = ("atmosphere.cloud_fraction", "atmosphere.surface_temp_c", "atmosphere.wind_u_ms", "atmosphere.wind_v_ms", "static.elevation_m")
WRITES = ("diagnostic.atmosphere.precipitation_rate_mm_day", "diagnostic.atmosphere.orographic_uplift")
PARAMETERS = {"enabled": True, "base_mm_day": 5.0, "orographic_coeff": 0.0008, "lee_coeff": 0.0005, "max_multiplier": 3.0}


def activate(ctx):
    return True


def _get(s, l, f):
    o = s.get("layers", {}).get(l, {}).get(f)
    return o.get("data") if isinstance(o, dict) else None


def _to_cell_grid(elev, grid):
    ny = len(elev); nx = len(elev[0]) if ny else 0
    gny = int((grid or {}).get("ny") or 0)
    gnx = int((grid or {}).get("nx") or 0)
    if gny and gnx and ny == gny + 1 and nx == gnx + 1:
        out = []
        for j in range(gny):
            row = []
            for i in range(gnx):
                row.append((float(elev[j][i]) + float(elev[j][i + 1]) + float(elev[j + 1][i]) + float(elev[j + 1][i + 1])) / 4.0)
            out.append(row)
        return out
    return [[float(v) for v in row] for row in elev]


def step(ctx):
    st = ctx.state
    c = _get(st, "initial", "atmosphere.cloud_fraction")
    t = _get(st, "initial", "atmosphere.surface_temp_c")
    u = _get(st, "initial", "atmosphere.wind_u_ms")
    v = _get(st, "initial", "atmosphere.wind_v_ms")
    elev = _get(st, "static", "elevation_m")
    if c is None:
        return
    grid = st.get("grid") or {}
    ny = len(c); nx = len(c[0]) if ny else 0
    elev_c = _to_cell_grid(elev, grid) if elev is not None else None
    if elev_c is not None and (len(elev_c) != ny or (ny and len(elev_c[0]) != nx)):
        elev_c = None
    if u is not None and (len(u) != ny or (ny and len(u[0]) != nx)):
        u = None
    if v is not None and (len(v) != ny or (ny and len(v[0]) != nx)):
        v = None

    params = getattr(ctx, "params", PARAMETERS)
    base_mm_day = float(params.get("base_mm_day", 5.0))
    oro_coeff = float(params.get("orographic_coeff", 0.0008))
    lee_coeff = float(params.get("lee_coeff", 0.0005))
    max_mult = float(params.get("max_multiplier", 3.0))

    out = []
    uplift_out = []
    for j, row in enumerate(c):
        rr = []
        ur = []
        for i, cv in enumerate(row):
            tv = float(t[j][i]) if t is not None else 15.0
            rate = max(0.0, base_mm_day * max(0.0, float(cv) - 0.2) * (1.0 + max(0.0, tv) / 60.0))
            uplift = 0.0
            if elev_c is not None and u is not None and v is not None:
                hL = float(elev_c[j][i - 1]) if i > 0 else float(elev_c[j][i])
                hR = float(elev_c[j][i + 1]) if i + 1 < nx else float(elev_c[j][i])
                hU = float(elev_c[j - 1][i]) if j > 0 else float(elev_c[j][i])
                hD = float(elev_c[j + 1][i]) if j + 1 < ny else float(elev_c[j][i])
                dh_dx = (hR - hL) / 2.0
                dh_dy = (hD - hU) / 2.0
                uu = float(u[j][i]); vv = float(v[j][i])
                uplift = uu * dh_dx + vv * dh_dy
                mult = 1.0 + oro_coeff * max(0.0, uplift) - lee_coeff * max(0.0, -uplift)
                mult = max(0.1, min(max_mult, mult))
                rate *= mult
            rr.append(rate)
            ur.append(uplift)
        out.append(rr)
        uplift_out.append(ur)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["atmosphere.precipitation_rate_mm_day"] = {"kind": "scalar", "units": "mm/day", "data": out, "proxy": True}
    diag["atmosphere.orographic_uplift"] = {"kind": "scalar", "units": "m*m/s_proxy", "data": uplift_out, "proxy": True}
