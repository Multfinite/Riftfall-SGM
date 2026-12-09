"""Builtin SIM plugin: freshwater/salinity proxy (E-P-runoff-ice hooks placeholder)."""
from __future__ import annotations

ID = "hydrosphere.freshwater_balance"
NAME = "FreshwaterBalance"
VERSION = "0.2.0"
SPHERE = "hydrosphere"
PHASES = ("simulation_tick",)
DEPENDS_ON = ("ocean.mixed_layer_thermal", "cryosphere.sea_ice", "atmosphere.precipitation")
PROVIDES = ("ocean.salinity_psu",)
READS = ("ocean.salinity_psu", "atmosphere.cloud_fraction", "atmosphere.surface_temp_c", "atmosphere.precipitation_rate_mm_day", "static.ocean_mask", "cryosphere.sea_ice_fraction")
WRITES = ("ocean.salinity_psu", "diagnostic.hydrology.freshwater_flux_proxy")
PARAMETERS = {"enabled": True, "relaxation": 0.01, "precip_mm_day_to_flux": 0.02, "evap_coeff": 0.015}


def activate(ctx):
    return True


def _get(state, layer, fid):
    obj = state.get("layers", {}).get(layer, {}).get(fid)
    return obj.get("data") if isinstance(obj, dict) else None


def step(ctx):
    st = ctx.state
    sal = _get(st, "initial", "ocean.salinity_psu")
    temp = _get(st, "initial", "atmosphere.surface_temp_c")
    clouds = _get(st, "initial", "atmosphere.cloud_fraction")
    precip_rate = _get(st, "diagnostic", "atmosphere.precipitation_rate_mm_day")
    ocean = _get(st, "static", "ocean_mask")
    ice = _get(st, "initial", "cryosphere.sea_ice_fraction")
    if temp is None:
        return
    ny=len(temp); nx=len(temp[0]) if ny else 0
    relax=float(ctx.params.get("relaxation",0.01))
    precip_to_flux=float(ctx.params.get("precip_mm_day_to_flux",0.02))
    evap_coeff=float(ctx.params.get("evap_coeff",0.015))
    dt_days=max(1e-9, float(getattr(ctx, "dt_seconds", 86400)) / 86400.0)
    out=[]; flux=[]
    total_fw=0.0; n_ocean=0
    for j in range(ny):
        row=[]; frow=[]
        for i in range(nx):
            is_ocean = bool(ocean[j][i]) if ocean is not None else True
            s = float(sal[j][i]) if sal is not None else 35.0
            if not is_ocean:
                row.append(s); frow.append(0.0); continue
            t=float(temp[j][i]); c=float(clouds[j][i]) if clouds is not None else 0.3
            icef=float(ice[j][i]) if ice is not None else 0.0
            # proxy: precip freshens, evaporation (warm/clear) salinizes, ice cover suppresses evap
            if precip_rate is not None:
                precip = max(0.0, float(precip_rate[j][i])) * precip_to_flux
            else:
                precip = max(0.0, c-0.2)
            evap = evap_coeff * max(0.0, (t+10)/80) * (1.0-c) * (1.0 - 0.8*max(0.0,min(1.0,icef)))
            melt = 0.0  # placeholder hook for cryosphere meltwater coupling
            fw = (precip - evap - melt) * dt_days
            s2 = s + relax * (-fw * 5.0)  # freshening lowers salinity
            s2 = max(0.0, min(45.0, s2))
            row.append(s2); frow.append(fw)
            total_fw += fw; n_ocean += 1
        out.append(row); flux.append(frow)
    st.setdefault("layers", {}).setdefault("initial", {})["ocean.salinity_psu"] = {"kind":"scalar","units":"psu","data":out,"proxy":True}
    st.setdefault("layers", {}).setdefault("diagnostic", {})["hydrology.freshwater_flux_proxy"] = {"kind":"scalar","units":"1","data":flux,"proxy":True}
    if n_ocean:
        ctx.fluxes["hydrosphere.freshwater_ocean_mean"] = total_fw / n_ocean
        ctx.fluxes["hydrosphere.freshwater_ocean_cells"] = float(n_ocean)
