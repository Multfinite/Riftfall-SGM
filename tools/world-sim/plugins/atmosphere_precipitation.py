"""Atmosphere phenomenon plugin: precipitation with orographic uplift/rain-shadow proxy."""
from __future__ import annotations

ID = "atmosphere.precipitation"
NAME = "Precipitation"
VERSION = "0.3.0"
SPHERE = "atmosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("atmosphere.terrain_wind", "lithosphere.terrain_features")
PROVIDES = ("atmosphere.precipitation_rate_mm_day", "atmosphere.precipitation_rain_mm_day", "atmosphere.precipitation_snow_mm_day")
READS = ("atmosphere.cloud_fraction", "atmosphere.surface_temp_c", "atmosphere.wind_u_ms", "atmosphere.wind_v_ms", "static.elevation_m")
WRITES = (
    "diagnostic.atmosphere.precipitation_rate_mm_day",
    "diagnostic.atmosphere.orographic_uplift",
    "diagnostic.atmosphere.precipitation_rain_mm_day",
    "diagnostic.atmosphere.precipitation_snow_mm_day",
)
PARAMETERS = {
    "enabled": True,
    "base_mm_day": 5.0,
    "orographic_coeff": 0.0008,
    "lee_coeff": 0.0005,
    "max_multiplier": 3.0,
    "snow_full_c": -2.0,
    "rain_full_c": 2.0,
}


def activate(ctx):
    return True


def _get(s, l, f):
    o = s.get("layers", {}).get(l, {}).get(f)
    return o.get("data") if isinstance(o, dict) else None


def _shape(g):
    if not isinstance(g, list) or not g or not isinstance(g[0], list):
        return (0, 0)
    return (len(g), len(g[0]))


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
    if ny == 0 or nx == 0:
        return
    if t is not None and _shape(t) != (ny, nx):
        t = None
    elev_c = _to_cell_grid(elev, grid) if elev is not None else None
    if elev_c is not None and _shape(elev_c) != (ny, nx):
        elev_c = None
    if u is not None and _shape(u) != (ny, nx):
        u = None
    if v is not None and _shape(v) != (ny, nx):
        v = None

    params = getattr(ctx, "params", PARAMETERS)
    base_mm_day = float(params.get("base_mm_day", 5.0))
    oro_coeff = float(params.get("orographic_coeff", 0.0008))
    lee_coeff = float(params.get("lee_coeff", 0.0005))
    max_mult = float(params.get("max_multiplier", 3.0))

    snow_full_c = float(params.get("snow_full_c", -2.0))
    rain_full_c = float(params.get("rain_full_c", 2.0))
    dt_days = max(1e-9, float(getattr(ctx, "dt_seconds", 86400)) / 86400.0)

    out = []
    uplift_out = []
    rain_out = []
    snow_out = []
    total_precip = 0.0
    total_rain = 0.0
    total_snow = 0.0
    n = 0
    for j, row in enumerate(c):
        rr = []
        ur = []
        rain_row = []
        snow_row = []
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

            # simple phase split by surface air temperature (proxy)
            if tv <= snow_full_c:
                snow_frac = 1.0
            elif tv >= rain_full_c:
                snow_frac = 0.0
            else:
                snow_frac = (rain_full_c - tv) / max(1e-6, (rain_full_c - snow_full_c))
            snow_rate = rate * snow_frac
            rain_rate = rate - snow_rate

            rr.append(rate)
            ur.append(uplift)
            rain_row.append(rain_rate)
            snow_row.append(snow_rate)
            total_precip += rate * dt_days
            total_rain += rain_rate * dt_days
            total_snow += snow_rate * dt_days
            n += 1
        out.append(rr)
        uplift_out.append(ur)
        rain_out.append(rain_row)
        snow_out.append(snow_row)

    diag = st.setdefault("layers", {}).setdefault("diagnostic", {})
    diag["atmosphere.precipitation_rate_mm_day"] = {"kind": "scalar", "units": "mm/day", "data": out, "proxy": True}
    diag["atmosphere.orographic_uplift"] = {"kind": "scalar", "units": "m*m/s_proxy", "data": uplift_out, "proxy": True}
    diag["atmosphere.precipitation_rain_mm_day"] = {"kind": "scalar", "units": "mm/day", "data": rain_out, "proxy": True}
    diag["atmosphere.precipitation_snow_mm_day"] = {"kind": "scalar", "units": "mm/day", "data": snow_out, "proxy": True}

    if n > 0:
        ctx.fluxes["atmosphere.precip_mm_mean"] = total_precip / n
        ctx.fluxes["atmosphere.rain_mm_mean"] = total_rain / n
        ctx.fluxes["atmosphere.snow_mm_mean"] = total_snow / n
