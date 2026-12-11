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
    if not isinstance(g, (list, tuple)) or not g or not isinstance(g[0], (list, tuple)):
        return (0, 0)
    return (len(g), len(g[0]))


def _checked(ctx, value, field, ny, nx):
    """Return a 2D input only when it matches the driving grid; else report why."""
    if value is None:
        return None
    vy, vx = _shape(value)
    if vy == 0 or vx == 0:
        ctx.degrade("empty-grid", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    if (vy, vx) != (ny, nx):
        ctx.degrade("shape-mismatch", field=field, expected=[ny, nx], actual=[vy, vx], action="ignored")
        return None
    return value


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
    if c is None:
        ctx.skip("missing-input", field="initial.atmosphere.cloud_fraction")
        return
    grid = st.get("grid") or {}
    cy, cx = _shape(c)
    if cy == 0 or cx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.cloud_fraction", actual=[cy, cx])
        return
    ny, nx = cy, cx
    t = _checked(ctx, _get(st, "initial", "atmosphere.surface_temp_c"),
                 "initial.atmosphere.surface_temp_c", ny, nx)
    u = _checked(ctx, _get(st, "initial", "atmosphere.wind_u_ms"),
                 "initial.atmosphere.wind_u_ms", ny, nx)
    v = _checked(ctx, _get(st, "initial", "atmosphere.wind_v_ms"),
                 "initial.atmosphere.wind_v_ms", ny, nx)
    elev = _get(st, "static", "elevation_m")
    if elev is not None:
        ey, ex = _shape(elev)
        gny = int(grid.get("ny") or 0); gnx = int(grid.get("nx") or 0)
        cell_aligned = bool(gny and gnx and ey == gny + 1 and ex == gnx + 1)
        expected = [gny + 1, gnx + 1] if cell_aligned else [ny, nx]
        if (ey, ex) != tuple(expected):
            reason = "empty-grid" if (ey == 0 or ex == 0) else "shape-mismatch"
            ctx.degrade(reason, field="static.elevation_m", expected=expected,
                        actual=[ey, ex], action="ignored")
            elev = None
    elev_c = _to_cell_grid(elev, grid) if elev is not None else None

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
