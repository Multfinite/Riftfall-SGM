"""Builtin SIM plugin: freshwater/salinity proxy (E-P-runoff-ice hooks placeholder)."""
from __future__ import annotations

ID = "hydrosphere.freshwater_balance"
NAME = "FreshwaterBalance"
VERSION = "0.4.0"
SPHERE = "hydrosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("ocean.mixed_layer_thermal", "cryosphere.sea_ice", "atmosphere.precipitation", "hydrosphere.soil_moisture_bucket", "cryosphere.snowpack")
PROVIDES = ("ocean.salinity_psu",)
READS = (
    "ocean.salinity_psu",
    "atmosphere.cloud_fraction",
    "atmosphere.surface_temp_c",
    "atmosphere.precipitation_rate_mm_day",
    "atmosphere.precipitation_rain_mm_day",
    "atmosphere.precipitation_snow_mm_day",
    "hydrology.runoff_mm_day",
    "cryosphere.snow_melt_mm_day",
    "static.ocean_mask",
    "cryosphere.sea_ice_fraction",
)
WRITES = ("ocean.salinity_psu", "diagnostic.hydrology.freshwater_flux_proxy")
PARAMETERS = {
    "enabled": True,
    "relaxation": 0.01,
    "precip_mm_day_to_flux": 0.02,
    "evap_coeff": 0.015,
    "runoff_to_ocean_frac": 0.35,
}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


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


def step(ctx):
    st = ctx.state
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    if temp is None:
        ctx.skip("missing-input", field="initial.atmosphere.surface_temp_c")
        return
    ny, nx = _shape(temp)
    if ny == 0 or nx == 0:
        ctx.skip("empty-grid", field="initial.atmosphere.surface_temp_c", actual=[ny, nx])
        return
    sal = _checked(ctx, _get(st, "initial", "ocean.salinity_psu"), "initial.ocean.salinity_psu", ny, nx)
    clouds = _checked(ctx, _get(st, "initial", "atmosphere.cloud_fraction"),
                      "initial.atmosphere.cloud_fraction", ny, nx)
    precip_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_rate_mm_day"),
                           "diagnostic.atmosphere.precipitation_rate_mm_day", ny, nx)
    rain_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_rain_mm_day"),
                         "diagnostic.atmosphere.precipitation_rain_mm_day", ny, nx)
    snow_rate = _checked(ctx, _get(st, "diagnostic", "atmosphere.precipitation_snow_mm_day"),
                         "diagnostic.atmosphere.precipitation_snow_mm_day", ny, nx)
    runoff_mm_day = _checked(ctx, _get(st, "diagnostic", "hydrology.runoff_mm_day"),
                             "diagnostic.hydrology.runoff_mm_day", ny, nx)
    snow_melt_mm_day = _checked(ctx, _get(st, "diagnostic", "cryosphere.snow_melt_mm_day"),
                                "diagnostic.cryosphere.snow_melt_mm_day", ny, nx)
    ocean = _checked(ctx, _get(st, "static", "ocean_mask"), "static.ocean_mask", ny, nx)
    ice = _checked(ctx, _get(st, "initial", "cryosphere.sea_ice_fraction"),
                   "initial.cryosphere.sea_ice_fraction", ny, nx)
    relax=float(ctx.params.get("relaxation",0.01))
    precip_to_flux=float(ctx.params.get("precip_mm_day_to_flux",0.02))
    evap_coeff=float(ctx.params.get("evap_coeff",0.015))
    runoff_to_ocean=float(ctx.params.get("runoff_to_ocean_frac",0.35))
    dt_days=max(1e-9, float(getattr(ctx, "dt_seconds", 86400)) / 86400.0)
    out=[]; flux=[]
    total_fw=0.0; n_ocean=0
    total_precip=0.0; total_evap=0.0; total_runoff=0.0
    for j in range(ny):
        row=[]; frow=[]
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else True
            s = float(sal[j][i]) if sal is not None else 35.0
            t=float(temp[j][i]); c=float(clouds[j][i]) if clouds is not None else 0.3
            icef=max(0.0,min(1.0,float(ice[j][i]))) if ice is not None else 0.0
            if not is_ocean:
                # land runoff contributes to ocean budget proxy via global mean term below
                row.append(s); frow.append(0.0)
                if runoff_mm_day is not None:
                    total_runoff += max(0.0, float(runoff_mm_day[j][i])) * dt_days
                continue
            # proxy: precip freshens, evaporation (warm/clear) salinizes, ice cover suppresses evap
            if rain_rate is not None or snow_rate is not None:
                pr = max(0.0, float(rain_rate[j][i])) if rain_rate is not None else 0.0
                ps = max(0.0, float(snow_rate[j][i])) if snow_rate is not None else 0.0
                precip_mm = pr + ps
            elif precip_rate is not None:
                precip_mm = max(0.0, float(precip_rate[j][i]))
            else:
                precip_mm = max(0.0, c-0.2) / max(1e-9, precip_to_flux)
            precip = precip_mm * precip_to_flux
            evap = evap_coeff * max(0.0, (t+10)/80) * (1.0-c) * (1.0 - 0.8*icef)
            melt = 0.0  # placeholder hook for cryosphere meltwater coupling
            fw = (precip - evap - melt) * dt_days
            s2 = s + relax * (-fw * 5.0)  # freshening lowers salinity
            s2 = max(0.0, min(45.0, s2))
            row.append(s2); frow.append(fw)
            total_fw += fw; n_ocean += 1
            total_precip += precip_mm * dt_days
            total_evap += (evap / max(1e-9, precip_to_flux)) * dt_days
        out.append(row); flux.append(frow)

    # apply a small distributed runoff-to-ocean freshening proxy (budget coupling hook)
    if n_ocean and total_runoff > 0:
        runoff_mean = (total_runoff * runoff_to_ocean / n_ocean) * precip_to_flux
        for j in range(ny):
            for i in range(nx):
                is_ocean = bool(ocean[j][i]) if ocean is not None else True
                if not is_ocean:
                    continue
                s = out[j][i]
                s = max(0.0, min(45.0, s + relax * (-runoff_mean * 5.0)))
                out[j][i] = s
                flux[j][i] += runoff_mean
        total_fw += runoff_mean * n_ocean

    st.setdefault("layers", {}).setdefault("initial", {})["ocean.salinity_psu"] = {"kind":"scalar","units":"psu","data":out,"proxy":True}
    st.setdefault("layers", {}).setdefault("diagnostic", {})["hydrology.freshwater_flux_proxy"] = {"kind":"scalar","units":"1","data":flux,"proxy":True}
    if n_ocean:
        ctx.fluxes["hydrosphere.freshwater_ocean_mean"] = total_fw / n_ocean
        ctx.fluxes["hydrosphere.precip_ocean_mm_mean"] = total_precip / n_ocean
        ctx.fluxes["hydrosphere.evap_ocean_mm_proxy_mean"] = total_evap / n_ocean
        ctx.fluxes["hydrosphere.runoff_land_mm_sum"] = total_runoff
        ctx.fluxes["hydrosphere.freshwater_ocean_cells"] = float(n_ocean)
