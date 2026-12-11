from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import numpy as np

SCHEMA = "planet.state/1"

# ── каркас геополей (W1-G1V1) ────────────────────────────────────────────────
# Источники: docs/contracts/geology-data-contract.md v0.2.0 [А],
# docs/contracts/planet-state-contract.md v0.2.0 [А],
# docs/plans/geology-foundation-plan.md §3.4 G1.0 [И/Г].
#
# [А] Q3: возраст/время геоистории — uint64 СЕКУНД геологической эпохи.
# 0 = нет данных / точка отсчёта. Это НЕ Ma и НЕ функция от meta.dtSeconds
# (dtSeconds — шаг симуляции, а не геологическое время).
GEO_TIME_UNITS = "s"
GEO_TIME_DTYPE = "uint64"
GEO_TIME_ZERO = 0
GEO_RECORD_SCHEMA = "planet.geology/record/1"

# [А] Q6: полные таксономии + `other`/`undefined`; код 0 = undefined/unknown.
BOUNDARY_TYPE_NAMES = [
    "undefined", "divergent", "convergent", "subduction", "collision",
    "transform", "passive", "fracture_zone", "triple_junction",
    "intraplate", "accretionary", "back_arc", "other",
]
FAULT_TYPE_NAMES = [
    "unknown", "normal", "reverse", "thrust", "strike_slip",
    "strike_slip_normal", "strike_slip_reverse", "oblique", "detachment",
    "listric", "transform_fault", "other",
]
BASIN_TYPE_NAMES = [
    "unknown", "ocean", "lake", "rift", "foreland", "intracratonic",
    "flexural", "depression", "other",
]
CRUST_TYPE_NAMES = ["oceanic", "continental", "mixed"]
PROVINCE_TYPE_NAMES = ["undifferentiated", "craton", "terrane", "other"]
SEISMIC_NAMES = ["none", "low", "moderate", "high", "very_high"]
LITHOLOGY_NAMES = [
    "unknown", "igneous", "sedimentary", "metamorphic", "unconsolidated",
    "water", "ice",
]
ORE_CLASS_NAMES = ["unknown", "barren", "low", "moderate", "high", "very_high", "other"]
RESOURCE_KIND_NAMES = [
    "unknown", "metallic_ore", "industrial_mineral", "energy_resource",
    "water_resource", "biomass", "carbon", "other",
]
DEPOSIT_CLASS_NAMES = [
    "unknown", "magmatic", "sedex", "skarn", "porphyry", "placer",
    "evaporite", "banded_iron", "laterite", "hydrothermal", "sedimentary",
    "other",
]

# [А] Q5/Q6/Q9/Q3: пояснения прокси и единиц для provenance состояния t=0.
GEO_PROXY_NOTES = {
    "plateId": "t0 placeholder: single global plate id=1 until plate-history bake-at-gen (I2.1); 0=unassigned",
    "crustType": "proxy from water mask: 0=oceanic, 1=continental (mixed reserved for G2.1)",
    "crustAge": "uint64 geological seconds, 0=no data/epoch; NOT Ma and NOT derived from meta.dtSeconds",
    "provinceType": "t0 placeholder: 0=undifferentiated province (terrane/craton reserved for G2.1)",
    "boundaryType": "t0 placeholder: 0=undefined; GEN convergent|divergent|transform mapping reserved for G2.2 [А] Q6",
    "strainRate": "t0 zero proxy (1/s); derived from boundary closing rate in G2.2",
    "faultDensity": "t0 zero proxy (km/km2); derived from fault segments in G2.2",
    "basins": "t0 zero placeholder: basin_id=0 means no basin; subsidence/sediment/lake_basin reserved for G2.3",
    "heatFlow": "constant 0.09 W/m2 geothermal baseline proxy (energy_volcanic_forcing)",
    "drainage": "t0 placeholders: river_mask=0, lake_id=0, empty river_network; routing reserved for G2.5",
    "resources": "generic extensible resources.* placeholder: enum contains other/unknown; real ores are plugin examples only [А] Q5",
}
GEO_UNIT_NOTES = {
    "crustAge": GEO_TIME_UNITS,
    "strainRate": "1/s",
    "faultDensity": "km/km2",
    "heatFlow": "W/m2",
    "sedimentThickness": "m",
    "orePotential": "1",
}
GEO_ALIASES = {
    "lithosphere.ore_class": "resources.ore_class",
    "lithosphere.ore_potential": "resources.ore_potential",
    "lithosphere.ore_deposit_class": "resources.deposit_class",
    "lithosphere.ore_confidence": "resources.confidence",
    "ore.enrichment_proxy": "resources.ore_potential",
    "hydrology.river_discharge_m3s": "hydrosphere.river_discharge_m3s",
    "hydrology.lake_level_m": "hydrosphere.lake_level_m",
    "groundwater_m": "hydrosphere.groundwater_m",
    "seismic.hazard_proxy": "lithosphere.seismic_potential",
    "ocean_basin_id": "lithosphere.basin_id",
    "lake_basin_id": "lithosphere.basin_id",
    "plate_history": "lithosphere.plate_history_ref",
}


def _geo_legend(names: list[str]) -> dict[str, str]:
    return {str(i): name for i, name in enumerate(names)}


def boundary_type_code(gen_kind: str, crust_a: str | None = None,
                       crust_b: str | None = None, *, has_slip: bool = True) -> int:
    """[А] Q6: обязательный маппинг GEN `_boundary_kind` → код канона §5.2.

    GEN (`field.py`) даёт `convergent|divergent|transform` [И]. Уточнения по
    коре/смещению — [Г] Q6: ocean/continent → `subduction`, continent/continent
    → `collision`, transform без смещения → `fracture_zone`. Неизвестное
    значение → `other`; `undefined` зарезервирован за отсутствием границы.
    """
    kind = str(gen_kind or "").strip().lower()
    if kind == "convergent":
        if crust_a == "continental" and crust_b == "continental":
            name = "collision"
        elif "oceanic" in (crust_a, crust_b):
            name = "subduction"
        else:
            name = "convergent"
    elif kind == "divergent":
        # ridge/rift — уточнение плагина [Г] Q6; канон §5.2 хранит `divergent`.
        name = "divergent"
    elif kind == "transform":
        name = "transform" if has_slip else "fracture_zone"
    elif kind in BOUNDARY_TYPE_NAMES:
        name = kind
    else:
        name = "other"
    return BOUNDARY_TYPE_NAMES.index(name)


def _geo_grid(ny: int, nx: int, value: Any, dtype: Any) -> list:
    """Cell-сетка [ny][nx] без NaN/Inf (G2/G14)."""
    return np.full((ny, nx), value, dtype=dtype).tolist()


def _geo_field(*, kind: str, units: str, data: Any, tier: str, **extra: Any) -> dict:
    """Карточка геополя: kind/units/data обязательны (G2), tier обязателен (G3)."""
    obj = {"kind": kind, "units": units, "data": data, "layout": "cell",
           "tier": tier, "source": extra.pop("source", "generated"),
           "proxy": bool(extra.pop("proxy", True))}
    obj.update(extra)
    return obj


def build_geology_scaffold(*, ny: int, nx: int, water: Any = None) -> dict[str, dict[str, dict]]:
    """Минимально валидные geo/water/resource-заглушки для `t=0` [Г].

    Все растровые поля — cell `[ny][nx]`; таблицы пустые или содержат по одному
    placeholder-объекту, чтобы ссылки `*Id` разрешались (G5).
    Реальные значения приходят в волнах G2.x; здесь только каркас по
    контрактным ID из geology-data-contract.md §4/§5.
    """
    crust = np.full((ny, nx), 1, dtype=np.uint8)  # 1 = continental (default)
    if water is not None:
        w = np.asarray(water)
        if w.shape == (ny, nx):
            crust = np.where(w > 0, 0, 1).astype(np.uint8)  # 0 = oceanic
    u8_zero = _geo_grid(ny, nx, 0, np.uint8)
    u64_zero = _geo_grid(ny, nx, GEO_TIME_ZERO, np.uint64)
    f32_zero = _geo_grid(ny, nx, 0.0, np.float32)
    heat = _geo_grid(ny, nx, 0.09, np.float32)  # базовый geothermal proxy

    plates_table = [{
        "recordId": "plate:1", "recordSchema": GEO_RECORD_SCHEMA, "type": "plate",
        "plateId": 1, "crust": "continental",
        "poleLat": 0.0, "poleLon": 0.0, "omegaDegMy": 0.0,
        "crustAgeS": GEO_TIME_ZERO, "ageUnit": GEO_TIME_UNITS,
        "proxy": True, "source": "generated", "producer": "lithosphere.plates@0.1.0",
    }]

    return {
        "static": {
            "lithosphere.plate_id": _geo_field(
                kind="mask", units="code", data=_geo_grid(ny, nx, 1, np.uint8),
                tier="must", producer="lithosphere.plates@0.1.0",
                legend={"0": "unassigned", "1": "single global plate (placeholder)"}),
            "lithosphere.crust_type": _geo_field(
                kind="mask", units="code", data=crust.tolist(), tier="must",
                producer="lithosphere.plates@0.1.0",
                legend=_geo_legend(CRUST_TYPE_NAMES)),
            "lithosphere.crust_age_s": _geo_field(
                kind="scalar", units=GEO_TIME_UNITS, data=u64_zero, tier="must",
                producer="lithosphere.plates@0.1.0", dtype=GEO_TIME_DTYPE,
                zero=GEO_TIME_ZERO,
                note="uint64 geological epoch seconds; 0=no data; NOT Ma; NOT dtSeconds"),
            "lithosphere.province_type": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="should",
                producer="lithosphere.plates@0.1.0",
                legend=_geo_legend(PROVINCE_TYPE_NAMES)),
            "lithosphere.plates": _geo_field(
                kind="table", units="1", data=plates_table, tier="must",
                producer="lithosphere.plates@0.1.0", recordSchema=GEO_RECORD_SCHEMA,
                appendOnly=False),
            "lithosphere.basin_id": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.basins@0.1.0", legend={"0": "no basin"}),
            "lithosphere.basin_type": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.basins@0.1.0",
                legend=_geo_legend(BASIN_TYPE_NAMES)),
            "lithosphere.fault_id": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.faults@0.1.0", legend={"0": "no fault"}),
            "lithosphere.fault_type": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.faults@0.1.0",
                legend=_geo_legend(FAULT_TYPE_NAMES)),
            "hydrosphere.river_mask": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="hydrosphere.rivers@0.1.0", legend={"0": "no river", "1": "river"}),
            "hydrosphere.river_width_m": _geo_field(
                kind="scalar", units="m", data=f32_zero, tier="must",
                producer="hydrosphere.rivers@0.1.0"),
            "hydrosphere.lake_id": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="hydrosphere.rivers@0.1.0", legend={"0": "no lake"}),
            "hydrosphere.river_network": _geo_field(
                kind="table", units="1", data=[], tier="must", proxy=False,
                producer="hydrosphere.rivers@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=False),
            "lithosphere.boundaries": _geo_field(
                kind="table", units="1", data=[], tier="must", proxy=False,
                producer="lithosphere.boundaries@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=False),
        },
        "initial": {
            "lithosphere.sediment_thickness_m": _geo_field(
                kind="scalar", units="m", data=f32_zero, tier="must",
                producer="lithosphere.basins@0.1.0"),
            "lithosphere.basin_subsidence_rate_mm_yr": _geo_field(
                kind="scalar", units="mm/year", data=f32_zero, tier="must",
                producer="lithosphere.basins@0.1.0"),
            "lithosphere.fault_slip_rate_mm_yr": _geo_field(
                kind="scalar", units="mm/year", data=f32_zero, tier="must",
                producer="lithosphere.faults@0.1.0"),
            "energy.heat_flow_wm2": _geo_field(
                kind="scalar", units="W/m2", data=heat, tier="must",
                producer="energy.heat_flow@0.1.0"),
            "hydrosphere.lake_level_m": _geo_field(
                kind="scalar", units="m", data=f32_zero, tier="must",
                producer="hydrosphere.rivers@0.1.0", proxy=False),
            "hydrosphere.river_discharge_m3s": _geo_field(
                kind="scalar", units="m3/s", data=f32_zero, tier="should",
                producer="hydrosphere.rivers@0.1.0"),
            "hydrosphere.river_depth_m": _geo_field(
                kind="scalar", units="m", data=f32_zero, tier="should",
                producer="hydrosphere.rivers@0.1.0"),
        },
        "diagnostic": {
            "lithosphere.boundary_type": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.boundaries@0.1.0",
                legend=_geo_legend(BOUNDARY_TYPE_NAMES)),
            "lithosphere.strain_rate": _geo_field(
                kind="scalar", units="1/s", data=f32_zero, tier="must",
                producer="lithosphere.boundaries@0.1.0"),
            "lithosphere.fault_density": _geo_field(
                kind="scalar", units="km/km2", data=f32_zero, tier="must",
                producer="lithosphere.faults@0.1.0"),
            "lithosphere.seismic_potential": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.seismicity@0.1.0",
                legend=_geo_legend(SEISMIC_NAMES)),
            "lithosphere.lithology_class": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="lithosphere.lithology@0.1.0",
                legend=_geo_legend(LITHOLOGY_NAMES)),
            "resources.ore_class": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="must",
                producer="resources.ore@0.1.0",
                legend=_geo_legend(ORE_CLASS_NAMES),
                aliasOf="lithosphere.ore_class"),
            "resources.ore_potential": _geo_field(
                kind="scalar", units="1", data=f32_zero, tier="must",
                producer="resources.ore@0.1.0",
                aliasOf="lithosphere.ore_potential"),
            "resources.resource_kind": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="should",
                producer="resources.ore@0.1.0",
                legend=_geo_legend(RESOURCE_KIND_NAMES)),
            "resources.deposit_class": _geo_field(
                kind="mask", units="code", data=u8_zero, tier="should",
                producer="resources.ore@0.1.0",
                legend=_geo_legend(DEPOSIT_CLASS_NAMES),
                aliasOf="lithosphere.ore_deposit_class"),
            "resources.confidence": _geo_field(
                kind="scalar", units="1", data=f32_zero, tier="should",
                producer="resources.ore@0.1.0",
                aliasOf="lithosphere.ore_confidence"),
        },
        "event": {
            "lithosphere.seismic_event": _geo_field(
                kind="table", units="1", data=[], tier="must", source="derived",
                producer="lithosphere.seismicity@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=True),
        },
        "history": {
            "lithosphere.plate_history_ref": _geo_field(
                kind="table", units="1", data=[], tier="must", source="imported",
                proxy=False, producer="plate-history-importer@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=True,
                interpolation="static"),  # [А] Q7/G16: кадров нет → static, не nearest
        },
    }


def _arr2(a: Any) -> list:
    if isinstance(a, np.ndarray):
        return a.tolist()
    if isinstance(a, list):
        return a
    return list(a)


def _f32_grid(field2d: Any) -> list[list[float]]:
    arr = np.asarray(field2d, dtype=np.float32)
    return [[float(x) for x in row] for row in arr]


def _u8_grid(field2d: Any) -> list[list[int]]:
    arr = np.asarray(field2d)
    return [[int(x) for x in row] for row in arr]


def _nonempty(v: Any) -> Any:
    if v is None:
        return None
    if isinstance(v, np.ndarray):
        return v if v.size > 0 else None
    if isinstance(v, list):
        return v if len(v) > 0 else None
    return v


def build_t0_state(*, seed: int, epoch: str, params: Any, field: list[list[float]], climate: dict[str, Any], report: dict[str, Any], mask: list[list[int]] | None = None) -> dict[str, Any]:
    """Build minimal planet.state/1 snapshot (t=0) from generation outputs.

    Stores compact but explicit initial/diagnostic layers needed by SIM-0 bootstrap.
    Heavy layers can also be exported as planet.field/1; this state focuses on
    simulation-relevant initial conditions.
    """
    ny1 = len(field)
    nx1 = len(field[0]) if ny1 else 0
    nx = max(0, nx1 - 1)
    ny = max(0, ny1 - 1)

    # climate arrays are (ny,nx). Support both snake_case and pipeline camelCase.
    water = _nonempty(climate.get("is_water"))
    if water is None:
        water = _nonempty(climate.get("isWater"))
    t_annual = _nonempty(climate.get("t_annual"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("temperature_c"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("t_surf"))
    if t_annual is None:
        surf = climate.get("surface") or {}
        t_annual = _nonempty(surf.get("t_sfc"))
    if t_annual is None:
        t_annual = _nonempty(climate.get("temperature_annual"))
    if t_annual is None:
        t_month = _nonempty(climate.get("tMonth"))
        if t_month is not None:
            t_annual = np.asarray(t_month, dtype=np.float32).mean(axis=0)
    albedo = _nonempty(climate.get("albedo"))
    albedo_proxy = False
    if albedo is None:
        albedo = _nonempty(climate.get("albedo_annual"))
    if albedo is None:
        # derive simple albedo proxy from water/ice when pipeline doesn't export it directly
        if water is not None and t_annual is not None:
            w = np.asarray(water)
            t = np.asarray(t_annual, dtype=np.float32)
            albedo = np.where(w > 0, np.where(t <= -2.0, 0.6, 0.06), 0.2).astype(np.float32)
            albedo_proxy = True
    moist = climate.get("moisture") or {}
    cloud = _nonempty(moist.get("cloudiness"))
    if cloud is None:
        cloud = _nonempty(climate.get("cloudiness"))
    p_ann = _nonempty(moist.get("p_annual"))
    if p_ann is None:
        p_ann = _nonempty(moist.get("precip_mm_year"))
    if p_ann is None:
        p_month = _nonempty(climate.get("pMonthMm"))
        if p_month is not None:
            p_ann = np.asarray(p_month, dtype=np.float32).sum(axis=0)
    e_ann = _nonempty(moist.get("e_annual"))
    if e_ann is None:
        e_ann = _nonempty(moist.get("evap_mm_year"))
    w_mm = _nonempty(moist.get("w"))
    if w_mm is None:
        w_mm = _nonempty(climate.get("wMm"))
    ocean = climate.get("ocean") or {}
    sst = _nonempty(ocean.get("t_ocean"))
    if sst is None:
        sst = _nonempty(climate.get("sst"))
    sal = _nonempty(ocean.get("salinity"))
    if sal is None:
        sal = _nonempty(ocean.get("salinity_ppt"))
    if sal is None:
        sal = _nonempty(ocean.get("S"))
    if sal is None:
        sal = _nonempty(climate.get("salinity"))
    wind = climate.get("wind") if isinstance(climate.get("wind"), dict) else {}
    wind_u = wind.get("u")
    wind_v = wind.get("v")
    sea_ice = None
    snow_swe = None
    # MVP proxies (explicitly marked as proxy in metadata): derive from annual T.
    if t_annual is not None:
        t = np.asarray(t_annual, dtype=np.float32)
        sea_ice = np.where(np.asarray(water) > 0, np.clip((-2.0 - t) / 10.0, 0.0, 1.0), 0.0).astype(np.float32)
        snow_swe = np.where(np.asarray(water) > 0, 0.0, np.clip((-t) / 20.0, 0.0, 1.0) * 0.05).astype(np.float32)
    soil = None
    if p_ann is not None and e_ann is not None:
        p = np.asarray(p_ann, dtype=np.float32)
        e = np.asarray(e_ann, dtype=np.float32)
        soil = np.clip((p - e) / 2000.0 + 0.25, 0.0, 1.0).astype(np.float32) * 0.2

    state = {
        "schema": SCHEMA,
        "meta": {
            "seed": f"{int(seed):#x}",
            "epoch": epoch,
            "t": 0,
            "dtSeconds": 86400,
            "timeUnit": "day",
            "producer": "planetgen",
            "pipelineVersion": str(climate.get("version")),
        },
        "grid": {
            "nx": int(climate.get("grid", [nx, ny])[0]),
            "ny": int(climate.get("grid", [nx, ny])[1]),
            "originLon": -180.0,
            "originLat": 90.0,
            "cellLonDeg": 360.0 / max(1, int(climate.get("grid", [nx, ny])[0])),
            "cellLatDeg": 180.0 / max(1, int(climate.get("grid", [nx, ny])[1])),
        },
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "grid": [nx1, ny1], "nodeGrid": True, "data": _f32_grid(field)},
                "land_mask": {"kind": "mask", "units": "1", "data": _u8_grid((np.asarray(water) == 0).astype(np.uint8)) if water is not None else []},
                "ocean_mask": {"kind": "mask", "units": "1", "data": _u8_grid(np.asarray(water, dtype=np.uint8)) if water is not None else []},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": _f32_grid(t_annual) if t_annual is not None else []},
                "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": _f32_grid(cloud) if cloud is not None else []},
                "atmosphere.precipitable_water_mm": {"kind": "scalar", "units": "mm", "data": _f32_grid(w_mm) if w_mm is not None else []},
                "atmosphere.wind_u_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_u) if wind_u is not None else [], "proxy": False},
                "atmosphere.wind_v_ms": {"kind": "scalar", "units": "m/s", "data": _f32_grid(wind_v) if wind_v is not None else [], "proxy": False},
                "ocean.sst_c": {"kind": "scalar", "units": "C", "data": _f32_grid(sst) if sst is not None else []},
                "ocean.salinity_psu": {"kind": "scalar", "units": "psu", "data": _f32_grid(sal) if sal is not None else []},
                "cryosphere.sea_ice_fraction": {"kind": "scalar", "units": "1", "data": _f32_grid(sea_ice) if sea_ice is not None else [], "proxy": True},
                "cryosphere.snow_swe_m": {"kind": "scalar", "units": "m", "data": _f32_grid(snow_swe) if snow_swe is not None else [], "proxy": True},
                "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": _f32_grid(soil) if soil is not None else [], "proxy": True},
            },
            "diagnostic": {
                "surface.albedo": {"kind": "scalar", "units": "1", "data": _f32_grid(albedo) if albedo is not None else [], "proxy": bool(albedo_proxy)},
                "atmosphere.precipitation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(p_ann) if p_ann is not None else []},
                "atmosphere.evaporation_mm_year": {"kind": "scalar", "units": "mm/year", "data": _f32_grid(e_ann) if e_ann is not None else []},
            },
        },
        "provenance": {
            "generator": "planetgen",
            "epoch": epoch,
            "paramsSchema": "planet.params/3",
            "source": "t0-state-export",
            "plugins": report.get("pluginSummaries", []),
            "budgets": report.get("budgets", {}),
            "proxy": {
                "soilMoisture": "initialized-from-precip-minus-evap-proxy",
                "seaIce": "initialized-from-sst-threshold",
                "oceanMixedLayer": "fixed-depth-proxy",
                "wind": "geostrophic-from-pressure-proxy",
                "albedo": "derived-water-ice-temp-proxy" if albedo_proxy else "from-climate",
            },
            "units": {
                "temperature": "C",
                "precipitation": "mm/year",
                "evaporation": "mm/year",
                "wind": "m/s",
                "salinity": "psu",
                "elevation": "m",
            },
        },
    }
    # W1-G1V1: аддитивный каркас геополей (Q1) по контрактным ID из T2 §4/§5.
    # Placeholder'ы минимально валидны: cell-сетка [ny][nx], tier, units,
    # proxy/provenance, пустые append-only таблицы event/history.
    for layer_name, fields in build_geology_scaffold(ny=ny, nx=nx, water=water).items():
        state["layers"].setdefault(layer_name, {}).update(fields)
    provenance = state["provenance"]
    provenance["proxy"].update(GEO_PROXY_NOTES)
    provenance["units"].update(GEO_UNIT_NOTES)
    provenance["aliases"] = dict(GEO_ALIASES)
    provenance["externalRefs"] = []  # история плит не импортирована (T2 §4.8)
    provenance["geologicalTime"] = {
        "unit": GEO_TIME_UNITS,
        "dtype": GEO_TIME_DTYPE,
        "zero": GEO_TIME_ZERO,
        "note": "geological epoch seconds; not Ma; independent of meta.dtSeconds",
    }

    if mask is not None:
        state["layers"]["static"]["lake_mask"] = {"kind": "mask", "units": "1", "data": _u8_grid(mask)}
    return state


def _first_present(*values: Any) -> Any:
    """First non-empty candidate, so real CLIMATE-07 keys win over legacy ones."""
    for value in values:
        found = _nonempty(value)
        if found is not None:
            return found
    return None


def build_budget_report(*, climate: dict[str, Any], t: int = 0, dt_seconds: int = 86400) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    # numeric sanity — read the real `climate_full` keys produced by
    # `planetgen.climate.pipeline.run_pipeline`; keep legacy snake_case keys as
    # fallbacks for hand-built / archived states. Without this the finite checks
    # silently validate empty arrays (limit=0) and the budget is vacuously "ok".
    def finite(name: str, arr: Any) -> None:
        a = np.asarray(arr, dtype=float) if arr is not None else np.asarray([], dtype=float)
        ok = bool(np.isfinite(a).all())
        checks.append({"id": f"numeric.finite.{name}", "status": "ok" if ok else "fail", "value": int(np.isfinite(a).sum()), "limit": int(a.size)})

    moisture = climate.get("moisture") if isinstance(climate.get("moisture"), dict) else {}
    surface = climate.get("surface") if isinstance(climate.get("surface"), dict) else {}
    t_annual = _first_present(
        climate.get("temperature_c"), climate.get("temperature_annual"),
        climate.get("t_annual"), climate.get("t_surf"), surface.get("t_sfc"),
    )
    p_ann = _first_present(moisture.get("precip_mm_year"), moisture.get("p_annual"))
    e_ann = _first_present(moisture.get("evap_mm_year"), moisture.get("e_annual"))
    finite("t_annual", t_annual)
    finite("precip", p_ann)
    finite("evap", e_ann)

    albedo = _first_present(climate.get("albedo"), climate.get("albedo_annual"), surface.get("albedo"))
    if albedo is not None:
        a = np.asarray(albedo, dtype=float)
        checks.append({"id": "range.albedo", "status": "ok" if bool(((a >= 0) & (a <= 1)).all()) else "fail", "min": float(np.min(a)), "max": float(np.max(a))})

    # Water balance: real pipeline stores the *relative imbalance* (0 = perfect)
    # under diagnostics.waterBalance.balanceRatio; the legacy/mock convention was
    # a ratio to 1.0 under diagnostics.moisture.balanceRatio. Support both so the
    # real climate_full budget stays "ok" and older states keep their meaning.
    diagnostics = climate.get("diagnostics") if isinstance(climate.get("diagnostics"), dict) else {}
    water_balance = diagnostics.get("waterBalance") if isinstance(diagnostics.get("waterBalance"), dict) else {}
    legacy_moist = diagnostics.get("moisture") if isinstance(diagnostics.get("moisture"), dict) else {}
    if water_balance.get("balanceRatio") is not None:
        bal, target = water_balance.get("balanceRatio"), 0.0
    else:
        bal, target = legacy_moist.get("balanceRatio"), 1.0
    if bal is not None:
        b = float(bal)
        checks.append({"id": "water.global.balance_ratio", "status": "ok" if abs(b - target) <= 0.05 else "warn", "value": b, "target": target, "limitAbs": 0.05})

    status = "ok"
    if any(c["status"] == "fail" for c in checks):
        status = "fail"
    elif any(c["status"] == "warn" for c in checks):
        status = "warn"
    return {"schema": "planet.budget-report/1", "t": t, "dtSeconds": dt_seconds, "status": status, "checks": checks}


def write_t0_state(path: str | Path, state: dict[str, Any]) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(state, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
