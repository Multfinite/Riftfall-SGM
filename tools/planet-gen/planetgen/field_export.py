"""Экспорт скалярных и векторных климатических полей в формат `planet.field/1`.

Источник формата — `docs/field-export-format.md` (id `tools.planet_gen.spec.field-export`):
схема `planet.field/1`, реестр полей §3, CLI §4, покрытие/зажим §5, проверки F1–F6.

Реестр полей живёт в спецификации, а не в коде: этот модуль только потребляет
поля конвейера и сериализует их в документ. Значения берутся из выхода
vector climate CLI projection (`vector_regions.vector_cli`) after V4c-b1; legacy reference orchestration removed. Climate
сам не изменяется — экспорт работает поверх его результата.

Документ:

```json
{
  "schema": "planet.field/1",
  "fieldId": "wind.annual",
  "kind": "vector",
  "grid": {"nx": 720, "ny": 360, "spacingDeg": 0.5, "originLon": -180.0,
           "originLat": 90.0, "coverage": "sphere"},
  "units": "m/s",
  "dtype": "float32",
  "precision": "repr",
  "provenance": {"seed": "0x5eed", "rng": "pcg32", "climateVersion": 1,
                 "producer": "planetgen.cli", "inputsDigest": "sha256:…",
                 "epoch": "0x5eed@c1"},
  "data": {"u": [[…ny…], …], "v": [[…], …]}
}
```

Скаляр — `data: {"v": [[…], …]}`; вектор — компоненты `u`/`v` (u — восток,
v — север; скорость = hypot(u, v)).

Правила сериализации (см. §2 спецификации):

1. `data` — строго `[ny][nx]`; значения — числа JSON с `repr()`-точностью
   (IEEE-754 round-trip), без `null` и без округления при печати;
2. порядок обхода фиксирован: строка сверху вниз (+90 → −90), столбец слева
   направо (−180 → +180);
3. JSON-ключи печатаются в фиксированном порядке (словарь строится в порядке
   спецификации, `sort_keys` не используется);
4. `.yaml` — та же структура без якорей и алиасов (`yaml.safe_dump`,
   `sort_keys=False`); без PyYAML — честная ошибка, не тихий откат к JSON.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path

import numpy as np

from .climate import CLIMATE_VERSION
PIPELINE_VERSION = CLIMATE_VERSION  # V4c-b1: reference orchestration removed; keep epoch stable
from .overlays import _sha256_file

FIELD_SCHEMA = "planet.field/1"
DEFAULT_FIELD_FORMAT = "json"
FIELD_DIRECTORY = "fields"
PRODUCER = "planetgen.cli"
SCALAR_VALUE_KEY = "v"
VECTOR_U_KEY = "u"
VECTOR_V_KEY = "v"
DTYPE = "float32"
PRECISION = "repr"


# ── реестр полей (спецификация §3: источник реестра — документ, не код) ─────

def _month_entries(prefix: str, kind: str, units: str, source: str) -> list[dict]:
    return [
        {"fieldId": f"{prefix}.{month}", "kind": kind, "units": units,
         "source": source, "scope": "months", "month": month}
        for month in range(1, 13)
    ]


FIELD_REGISTRY: list[dict] = [
    {"fieldId": "relief.height", "kind": "scalar", "units": "m",
     "source": "SOURCE", "scope": "always"},
    {"fieldId": "water.mask", "kind": "scalar", "units": "1",
     "source": "SOURCE", "scope": "always"},
    {"fieldId": "insolation.annual", "kind": "scalar", "units": "W/m2",
     "source": "INSOLATION", "scope": "always"},
    *_month_entries("insolation.month", "scalar", "W/m2", "INSOLATION"),
    {"fieldId": "temperature.ebm_annual", "kind": "scalar", "units": "degC",
     "source": "ENERGY_BALANCE", "scope": "always"},
    {"fieldId": "temperature.annual", "kind": "scalar", "units": "degC",
     "source": "ENERGY_BALANCE->SURFACE_CORRECTIONS", "scope": "always"},
    *_month_entries("temperature.month", "scalar", "degC", "SURFACE_CORRECTIONS"),
    {"fieldId": "albedo.annual", "kind": "scalar", "units": "1",
     "source": "ALBEDO", "scope": "always"},
    {"fieldId": "precipitation.annual", "kind": "scalar", "units": "mm/year",
     "source": "MOISTURE", "scope": "always"},
    *_month_entries("precipitation.month", "scalar", "mm", "MOISTURE"),
    {"fieldId": "precipitation.ls_annual", "kind": "scalar", "units": "mm/year",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "precipitation.conv_annual", "kind": "scalar", "units": "mm/year",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "precipitation.oro_annual", "kind": "scalar", "units": "mm/year",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "evaporation.annual", "kind": "scalar", "units": "mm/year",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "moisture.W.annual", "kind": "scalar", "units": "mm",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "moisture.rh_annual", "kind": "scalar", "units": "1",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "moisture.qsat_annual", "kind": "scalar", "units": "kg/kg",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "moisture.wsat_annual", "kind": "scalar", "units": "mm",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "moisture.es_annual", "kind": "scalar", "units": "Pa",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "cloudiness.annual", "kind": "scalar", "units": "1",
     "source": "MOISTURE", "scope": "always"},
    {"fieldId": "wind.annual", "kind": "vector", "units": "m/s",
     "source": "WIND", "scope": "always"},
    *_month_entries("wind.month", "vector", "m/s", "WIND"),
    {"fieldId": "wind.psi_annual", "kind": "scalar", "units": "m2/s",
     "source": "WIND", "scope": "always"},
    {"fieldId": "wind.geopotential_annual", "kind": "scalar", "units": "m",
     "source": "WIND", "scope": "always"},
    {"fieldId": "wind.tAnomaly_annual", "kind": "scalar", "units": "degC",
     "source": "WIND", "scope": "always"},
    {"fieldId": "wind.kind", "kind": "scalar", "units": "code",
     "source": "WIND", "scope": "always"},
    {"fieldId": "currents.annual", "kind": "vector", "units": "m/s",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.windDriven.annual", "kind": "vector", "units": "m/s",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.thermohaline.annual", "kind": "vector", "units": "m/s",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.psi_annual", "kind": "scalar", "units": "m2/s",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.zetaTau_annual", "kind": "scalar", "units": "1/s",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.tOcean_annual", "kind": "scalar", "units": "degC",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.tAnomaly", "kind": "scalar", "units": "degC",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.salinity_annual", "kind": "scalar", "units": "ppt",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "currents.kind", "kind": "scalar", "units": "code",
     "source": "OCEAN", "scope": "always"},
    {"fieldId": "ice.sea_ice_fraction", "kind": "scalar", "units": "1",
     "source": "ICE", "scope": "always"},
    {"fieldId": "ice.thickness_m", "kind": "scalar", "units": "m",
     "source": "ICE", "scope": "always"},
    {"fieldId": "ice.bridge_mask", "kind": "scalar", "units": "code",
     "source": "ICE", "scope": "always"},
    *_month_entries("ice.sea_ice_fraction.month", "scalar", "1", "ICE"),
    *_month_entries("ice.thickness_m.month", "scalar", "m", "ICE"),
    *_month_entries("ice.bridge_mask.month", "scalar", "code", "ICE"),
    {"fieldId": "ice.flow_mask", "kind": "scalar", "units": "code",
     "source": "ICE", "scope": "always"},
    *_month_entries("ice.flow_mask.month", "scalar", "code", "ICE"),
    {"fieldId": "classify.biome_id", "kind": "scalar", "units": "code",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.koppen", "kind": "scalar", "units": "code",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "biome.id", "kind": "scalar", "units": "code",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.aridity", "kind": "scalar", "units": "index",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.pth_mm_year", "kind": "scalar", "units": "mm/year",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.mat_annual", "kind": "scalar", "units": "degC",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.tmax_annual", "kind": "scalar", "units": "degC",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.tmin_annual", "kind": "scalar", "units": "degC",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "classify.pann_mm_year", "kind": "scalar", "units": "mm/year",
     "source": "CLASSIFY", "scope": "always"},
    {"fieldId": "surface.seasonality_a_annual", "kind": "scalar", "units": "K",
     "source": "SURFACE_CORRECTIONS", "scope": "always"},
    {"fieldId": "surface.continentality_fc", "kind": "scalar", "units": "1",
     "source": "SURFACE_CORRECTIONS", "scope": "always"},
    {"fieldId": "surface.distance_to_coast_km", "kind": "scalar", "units": "km",
     "source": "SURFACE_CORRECTIONS", "scope": "always"},
    {"fieldId": "spin.velocity", "kind": "vector", "units": "m/s",
     "source": "VELOCITY", "scope": "always"},
    # ── W1-G1V1 / [А] Q9: гео- и водные срезы planet.field/1 ────────────────
    # Источник значений — карточки planet.state/1 (stateLayer/stateField).
    # `scope: "always"` — по T2 §8.1; остальные — `--export-fields all`.
    {"fieldId": "geo.plate_id", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.plate_id", "scope": "always",
     "stateLayer": "static", "stateField": "lithosphere.plate_id", "proxy": True},
    {"fieldId": "geo.seismic_potential", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.seismic_potential", "scope": "always",
     "stateLayer": "diagnostic", "stateField": "lithosphere.seismic_potential", "proxy": True},
    {"fieldId": "geo.boundary_type", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.boundary_type", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "lithosphere.boundary_type", "proxy": True},
    {"fieldId": "geo.crust_type", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.crust_type", "scope": "all",
     "stateLayer": "static", "stateField": "lithosphere.crust_type", "proxy": True},
    {"fieldId": "geo.crust_age_s", "kind": "scalar", "units": "s",
     "source": "STATE:lithosphere.crust_age_s", "scope": "all",
     "stateLayer": "static", "stateField": "lithosphere.crust_age_s", "proxy": True,
     "precisionNote": "canonical uint64 seconds live in planet.state/1; slice is a float32 view"},
    {"fieldId": "geo.province_type", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.province_type", "scope": "all",
     "stateLayer": "static", "stateField": "lithosphere.province_type", "proxy": True},
    {"fieldId": "geo.strain_rate", "kind": "scalar", "units": "1/s",
     "source": "STATE:lithosphere.strain_rate", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "lithosphere.strain_rate", "proxy": True},
    {"fieldId": "geo.fault_density", "kind": "scalar", "units": "km/km2",
     "source": "STATE:lithosphere.fault_density", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "lithosphere.fault_density", "proxy": True},
    {"fieldId": "geo.basin_id", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.basin_id", "scope": "all",
     "stateLayer": "static", "stateField": "lithosphere.basin_id", "proxy": True},
    {"fieldId": "geo.basin_type", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.basin_type", "scope": "all",
     "stateLayer": "static", "stateField": "lithosphere.basin_type", "proxy": True},
    {"fieldId": "geo.sediment_thickness_m", "kind": "scalar", "units": "m",
     "source": "STATE:lithosphere.sediment_thickness_m", "scope": "all",
     "stateLayer": "initial", "stateField": "lithosphere.sediment_thickness_m", "proxy": True},
    {"fieldId": "geo.heat_flow", "kind": "scalar", "units": "W/m2",
     "source": "STATE:energy.heat_flow_wm2", "scope": "all",
     "stateLayer": "initial", "stateField": "energy.heat_flow_wm2", "proxy": True},
    {"fieldId": "geo.lithology_class", "kind": "scalar", "units": "code",
     "source": "STATE:lithosphere.lithology_class", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "lithosphere.lithology_class", "proxy": True},
    {"fieldId": "geo.ore_class", "kind": "scalar", "units": "code",
     "source": "STATE:resources.ore_class", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "resources.ore_class", "proxy": True},
    {"fieldId": "geo.ore_potential", "kind": "scalar", "units": "1",
     "source": "STATE:resources.ore_potential", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "resources.ore_potential", "proxy": True},
    {"fieldId": "water.river_mask", "kind": "scalar", "units": "code",
     "source": "STATE:hydrosphere.river_mask", "scope": "all",
     "stateLayer": "static", "stateField": "hydrosphere.river_mask", "proxy": True},
    {"fieldId": "water.lake_id", "kind": "scalar", "units": "code",
     "source": "STATE:hydrosphere.lake_id", "scope": "all",
     "stateLayer": "static", "stateField": "hydrosphere.lake_id", "proxy": True},
    {"fieldId": "water.river_discharge_m3s", "kind": "scalar", "units": "m3/s",
     "source": "STATE:hydrosphere.river_discharge_m3s", "scope": "all",
     "stateLayer": "initial", "stateField": "hydrosphere.river_discharge_m3s", "proxy": True},
    {"fieldId": "water.flow_direction_d4", "kind": "scalar", "units": "index",
     "source": "STATE:hydrosphere.flow_direction_d4", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "hydrosphere.flow_direction_d4", "proxy": True},
    {"fieldId": "water.river_discharge_m3s_grid", "kind": "scalar", "units": "m3/s",
     "source": "STATE:hydrosphere.river_discharge_m3s_grid", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "hydrosphere.river_discharge_m3s_grid", "proxy": True},
    {"fieldId": "water.drainage_flow_accum_m3_day", "kind": "scalar", "units": "m3/day",
     "source": "STATE:hydrosphere.drainage_flow_accum_m3_day_grid", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "hydrosphere.drainage_flow_accum_m3_day_grid", "proxy": True},
    {"fieldId": "geo.resource_potential", "kind": "scalar", "units": "1",
     "source": "STATE:resources.resource_potential_grid", "scope": "all",
     "stateLayer": "diagnostic", "stateField": "resources.resource_potential_grid", "proxy": True},
]

# [А] Q9/Q5: обратная совместимость — старые state/записи-алиасы резолвятся
# в канонический fieldId реестра. В select_field_ids алиасы не попадают.
FIELD_ALIASES = {
    "lithosphere.plate_id": "geo.plate_id",
    "lithosphere.crust_type": "geo.crust_type",
    "lithosphere.crust_age_s": "geo.crust_age_s",
    "lithosphere.province_type": "geo.province_type",
    "lithosphere.boundary_type": "geo.boundary_type",
    "lithosphere.strain_rate": "geo.strain_rate",
    "lithosphere.fault_density": "geo.fault_density",
    "lithosphere.basin_id": "geo.basin_id",
    "lithosphere.basin_type": "geo.basin_type",
    "lithosphere.sediment_thickness_m": "geo.sediment_thickness_m",
    "lithosphere.seismic_potential": "geo.seismic_potential",
    "lithosphere.lithology_class": "geo.lithology_class",
    "lithosphere.ore_class": "geo.ore_class",
    "lithosphere.ore_potential": "geo.ore_potential",
    "ore.enrichment_proxy": "geo.ore_potential",
    "energy.heat_flow_wm2": "geo.heat_flow",
    "hydrosphere.river_mask": "water.river_mask",
    "hydrosphere.lake_id": "water.lake_id",
    "hydrology.river_discharge_m3s": "water.river_discharge_m3s",
    "hydrosphere.flow_direction_d4": "water.flow_direction_d4",
    "hydrosphere.river_discharge_m3s_grid": "water.river_discharge_m3s_grid",
    "hydrosphere.drainage_flow_accum_m3_day_grid": "water.drainage_flow_accum_m3_day",
    "resources.resource_potential_grid": "geo.resource_potential",
}

GEO_FIELD_IDS = frozenset(
    entry["fieldId"] for entry in FIELD_REGISTRY if "stateField" in entry
)


def canonical_field_id(field_id: str) -> str:
    """Канонический fieldId по реестру; алиас Q5/Q9 резолвится, неизвестный — остаётся."""
    return FIELD_ALIASES.get(field_id, field_id)


def registry_entry(field_id: str) -> dict:
    """Запись реестра §3; неизвестный fieldId — ошибка (F4), не тихий пропуск."""
    canonical = canonical_field_id(field_id)
    for entry in FIELD_REGISTRY:
        if entry["fieldId"] == canonical:
            return entry
    raise ValueError(f"unknown fieldId: {field_id!r}; зарегистрированы: "
                     f"{', '.join(e['fieldId'] for e in FIELD_REGISTRY)}")


def select_field_ids(selection: str) -> list[str]:
    """`annual` — годовые поля реестра; `all`/`full` — все поля (включая месячные и диагностические); `none` — []."""
    sel = (selection or "").strip().lower()
    if sel == "none":
        return []
    if sel == "annual":
        return [e["fieldId"] for e in FIELD_REGISTRY if e.get("scope") == "always"]
    if sel in ("all", "full"):
        return [e["fieldId"] for e in FIELD_REGISTRY]
    raise ValueError(f"export-fields: ожидается annual|all|full|none, получено {selection!r}")


# ── контекст экспорта ───────────────────────────────────────────────────────


class FieldContext:
    """Входные данные экспорта поля из прогона конвейера."""

    def __init__(self, climate: dict, params, field, seed: int,
                 rng_algorithm: str = "pcg32", state: dict | None = None):
        self.climate = climate
        self.params = params
        self.field = field
        self.seed = int(seed)
        self.rng_algorithm = rng_algorithm
        # W1-G1V1: опциональный planet.state/1 — источник geo/water срезов.
        # Без state (старые вызовы/partial-контекст) используется нулевая
        # cell-заглушка, что явно отмечено proxy в provenance документа.
        self.state = state
        self.nx, self.ny = int(climate["nx"]), int(climate["ny"])
        self.height_m = climate["height_m"]
        self.water = climate["is_water"]
        self.lat = climate["lat"]
        self.seed_text = f"{self.seed:#x}"
        self.epoch = f"{self.seed:#x}@c{PIPELINE_VERSION}"
        self.coverage = ("sphere" if float(params.vector_lat_clamp_deg) >= 90.0
                         else "clamped")
        payload = json.dumps(
            {"seed": int(seed), "rng": rng_algorithm, "climateVersion": CLIMATE_VERSION,
             "grid": [self.nx, self.ny]},
            sort_keys=True, separators=(",", ":"), ensure_ascii=False,
        )
        self.inputs_digest = "sha256:" + hashlib.sha256(
            payload.encode("utf-8")).hexdigest()

    def _month_index(self, field_id: str) -> int:
        month = int(str(field_id).rsplit(".", 1)[1])
        if not 1 <= month <= 12:
            raise ValueError(f"month: номер месяца должен быть в 1..12, есть {month}")
        return month - 1


# ── источники значений ──────────────────────────────────────────────────────


def _effective_albedo(ctx: FieldContext) -> np.ndarray:
    """Эффективный альбедо по стадии ALBEDO из финального состояния конвейера.

    Применяется та же цепочка стадии (α_sfc → сглаживание 3×3 → α_eff с
    облачностью), что и конвейер: поля передаются явно, пересчётов конвейера
    не повторяется.
    """
    from .climate import albedo as _albedo

    climate = ctx.climate or {}
    temperature = np.asarray(climate.get("temperature_c"), dtype=float)
    # prefer defaults (pipeline stores constants in diagnostics only); keep deterministic
    land_albedo = float(_albedo.ALBEDO_LAND_DEFAULT)
    cloudiness = np.asarray(climate["moisture"]["cloudiness"], dtype=float)
    water = np.asarray(climate.get("is_water"), dtype=bool) if climate.get("is_water") is not None else np.asarray(ctx.water, dtype=bool)
    alpha_sfc = _albedo.surface_albedo(temperature, water, land_albedo)
    alpha = _albedo.smooth3x3(alpha_sfc)
    return _albedo.effective_albedo(alpha, cloudiness)


def _spin_velocity_pair(ctx: FieldContext) -> tuple[np.ndarray, np.ndarray]:
    """Течения жёсткого вращения v = ω×r на центрах ячеек сетки (ny, nx)."""
    from .velocity import velocity_at

    spin = {
        "periodSeconds": float(ctx.params.rotation_period_seconds),
        "axisTiltDeg": float(ctx.params.rotation_axis_tilt_deg),
        "axisAzimuthDeg": float(ctx.params.rotation_axis_azimuth_deg),
        "retrograde": bool(ctx.params.rotation_retrograde),
    }
    radius_km = float(ctx.params.planet_radius_km)
    ny, nx = ctx.ny, ctx.nx
    u = np.zeros((ny, nx), dtype=float)
    v = np.zeros((ny, nx), dtype=float)
    for j in range(ny):
        lat = 90.0 - 180.0 * (j + 0.5) / ny
        for i in range(nx):
            lon = -180.0 + 360.0 * (i + 0.5) / nx
            uu, vv, _speed = velocity_at(lon, lat, spin, radius_km)
            u[j, i] = uu
            v[j, i] = vv
    return u, v


def _state_grid(ctx: FieldContext, field_id: str) -> np.ndarray:
    """Значения геосреза из planet.state/1; без state — нулевая cell-заглушка.

    Форма state-поля обязана совпадать с сеткой (ny, nx); расхождение — честная
    ошибка (G14), а не тихий silent-resize.
    """
    entry = registry_entry(field_id)
    if ctx.state:
        layer = str(entry.get("stateLayer", "static"))
        state_field = str(entry.get("stateField", ""))
        obj = (ctx.state.get("layers", {}).get(layer, {}) or {}).get(state_field)
        if isinstance(obj, dict) and obj.get("data") is not None:
            array = np.asarray(obj["data"], dtype=float)
            if array.shape != (ctx.ny, ctx.nx):
                raise ValueError(
                    f"field_export: {state_field} в state имеет форму {array.shape}, "
                    f"ожидалась ({ctx.ny}, {ctx.nx})")
            return array
    return np.zeros((ctx.ny, ctx.nx), dtype=float)


def _field_source(ctx: FieldContext, field_id: str) -> tuple[str, object]:
    """Возвращает (kind, значения): скаляр — ndarray (ny, nx), вектор — (u, v)."""
    climate = ctx.climate or {}
    if field_id in GEO_FIELD_IDS:
        return "scalar", _state_grid(ctx, field_id)
    if field_id == "relief.height":
        return "scalar", np.asarray(ctx.height_m, dtype=float)
    if field_id == "water.mask":
        return "scalar", np.asarray(climate.get("is_water"), dtype=float)
    if field_id == "insolation.annual":
        return "scalar", np.asarray(climate["insolation"]["annual"], dtype=float)
    if field_id.startswith("insolation.month."):
        return "scalar", np.asarray(climate["insolation"]["monthly"][ctx._month_index(field_id)], dtype=float)
    if field_id == "temperature.ebm_annual":
        return "scalar", np.asarray(climate["temperature_c"], dtype=float)
    if field_id == "temperature.annual":
        return "scalar", np.asarray(climate["surface"]["t_sfc"], dtype=float)
    if field_id.startswith("temperature.month."):
        return "scalar", np.asarray(climate["surface"]["t_month"][ctx._month_index(field_id)], dtype=float)
    if field_id == "albedo.annual":
        return "scalar", _effective_albedo(ctx)
    if field_id == "precipitation.annual":
        return "scalar", np.asarray(climate["moisture"]["precip_mm_year"], dtype=float)
    if field_id.startswith("precipitation.month."):
        return "scalar", np.asarray(climate["precip_month"][ctx._month_index(field_id)], dtype=float)
    if field_id == "precipitation.ls_annual":
        src = climate.get("moisture", {})
        if "p_ls_mm_year" not in src:
            raise ValueError("field_export: precipitation.ls_annual unavailable for this climate source")
        return "scalar", np.asarray(src["p_ls_mm_year"], dtype=float)
    if field_id == "precipitation.conv_annual":
        src = climate.get("moisture", {})
        if "p_conv_mm_year" not in src:
            raise ValueError("field_export: precipitation.conv_annual unavailable for this climate source")
        return "scalar", np.asarray(src["p_conv_mm_year"], dtype=float)
    if field_id == "precipitation.oro_annual":
        src = climate.get("moisture", {})
        if "p_oro_mm_year" not in src:
            raise ValueError("field_export: precipitation.oro_annual unavailable for this climate source")
        return "scalar", np.asarray(src["p_oro_mm_year"], dtype=float)
    if field_id == "evaporation.annual":
        src = climate.get("moisture", {})
        if "evap_mm_year" not in src:
            raise ValueError("field_export: evaporation.annual unavailable for this climate source")
        return "scalar", np.asarray(src["evap_mm_year"], dtype=float)
    if field_id == "moisture.W.annual":
        src = climate.get("moisture", {})
        if "w" not in src:
            raise ValueError("field_export: moisture.W.annual unavailable for this climate source")
        return "scalar", np.asarray(src["w"], dtype=float)
    if field_id == "moisture.rh_annual":
        src = climate.get("moisture", {})
        if "rh" not in src:
            raise ValueError("field_export: moisture.rh_annual unavailable for this climate source")
        return "scalar", np.asarray(src["rh"], dtype=float)
    if field_id == "moisture.qsat_annual":
        src = climate.get("moisture", {})
        if "q_sat" not in src:
            raise ValueError("field_export: moisture.qsat_annual unavailable for this climate source")
        return "scalar", np.asarray(src["q_sat"], dtype=float)
    if field_id == "moisture.wsat_annual":
        src = climate.get("moisture", {})
        if "w_sat" not in src:
            raise ValueError("field_export: moisture.wsat_annual unavailable for this climate source")
        return "scalar", np.asarray(src["w_sat"], dtype=float)
    if field_id == "moisture.es_annual":
        src = climate.get("moisture", {})
        if "e_s" not in src:
            raise ValueError("field_export: moisture.es_annual unavailable for this climate source")
        return "scalar", np.asarray(src["e_s"], dtype=float)
    if field_id == "cloudiness.annual":
        src = climate.get("moisture", {})
        if "cloudiness" not in src:
            raise ValueError("field_export: cloudiness.annual unavailable for this climate source")
        return "scalar", np.asarray(src["cloudiness"], dtype=float)
    if field_id == "wind.annual":
        return "vector", (np.asarray(climate["wind"]["u"], dtype=float),
                          np.asarray(climate["wind"]["v"], dtype=float))
    if field_id.startswith("wind.month."):
        idx = ctx._month_index(field_id)
        return "vector", (np.asarray(climate["wind_month"][0][idx], dtype=float),
                          np.asarray(climate["wind_month"][1][idx], dtype=float))
    if field_id == "wind.psi_annual":
        # Grid-режим: `psi` — нативный ключ выхода WIND. Для mesh-источника
        # R-1: psi не вычисляется и не алиасится phi (нативный потенциал —
        # `phi`), поэтому поле помечается unavailable и сюда не доходит;
        # прямое обращение оставлено только для grid/совместимого выхода.
        wind = climate["wind"]
        if "psi" not in wind:
            raise ValueError(
                "field_export: wind.psi_annual отсутствует в выходе WIND")
        return "scalar", np.asarray(wind["psi"], dtype=float)
    if field_id == "wind.geopotential_annual":
        return "scalar", np.asarray(climate["wind"]["geopotential_m"], dtype=float)
    if field_id == "wind.tAnomaly_annual":
        return "scalar", np.asarray(climate["wind"]["t_anomaly"], dtype=float)
    if field_id == "wind.kind":
        return "scalar", np.asarray(climate["wind"]["wind_kind"], dtype=float)
    if field_id == "currents.annual":
        return "vector", (np.asarray(climate["ocean"]["u"], dtype=float),
                          np.asarray(climate["ocean"]["v"], dtype=float))
    if field_id == "currents.windDriven.annual":
        return "vector", (np.asarray(climate["ocean"]["u_wind"], dtype=float),
                          np.asarray(climate["ocean"]["v_wind"], dtype=float))
    if field_id == "currents.thermohaline.annual":
        return "vector", (np.asarray(climate["ocean"]["u_th"], dtype=float),
                          np.asarray(climate["ocean"]["v_th"], dtype=float))
    if field_id == "currents.psi_annual":
        # Grid-режим: `psi` — нативный ключ выхода OCEAN. Для mesh-источника
        # R-1: psi не вычисляется и не алиасится phi (нативный потенциал —
        # `phi`), поэтому поле помечается unavailable и сюда не доходит;
        # прямое обращение оставлено только для grid/совместимого выхода.
        ocean = climate["ocean"]
        if "psi" not in ocean:
            raise ValueError(
                "field_export: currents.psi_annual отсутствует в выходе OCEAN")
        return "scalar", np.asarray(ocean["psi"], dtype=float)
    if field_id == "currents.zetaTau_annual":
        # R-1: на mesh `zeta_tau` не вычисляется и не подменяется; mesh-источник
        # помечает поле unavailable и экспорт пропускает его до этого места.
        # Прямое обращение остаётся для grid/совместимого выхода (ошибка, если
        # источник действительно не заявил поле).
        source = climate.get("ocean") or {}
        if "zeta_tau" not in source:
            raise ValueError(
                "field_export: currents.zetaTau_annual недоступен для "
                "источника mesh (zeta_tau не вычисляется на полигональном "
                "меше; см. diagnostics.compat.unsupported)")
        return "scalar", np.asarray(source["zeta_tau"], dtype=float)
    if field_id == "currents.tOcean_annual":
        return "scalar", np.asarray(climate["ocean"]["t_ocean"], dtype=float)
    if field_id == "currents.tAnomaly":
        return "scalar", np.asarray(climate["ocean"]["t_anomaly"], dtype=float)
    if field_id == "currents.salinity_annual":
        return "scalar", np.asarray(climate["ocean"]["salinity_ppt"], dtype=float)
    if field_id == "currents.kind":
        return "scalar", np.asarray(climate["ocean"]["current_kind"], dtype=float)
    # ── ICE ─────────────────────────────────────────────────────────────────
    if field_id == "ice.sea_ice_fraction":
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        if not ice or ice.get("ice_fraction_annual") is None:
            raise ValueError("field_export: ice.sea_ice_fraction annual недоступен "
                             "(climate['ice'] отсутствует или ice_fraction_annual is None)")
        return "scalar", np.asarray(ice["ice_fraction_annual"], dtype=float)
    if field_id == "ice.thickness_m":
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        if not ice or ice.get("ice_thickness_annual") is None:
            raise ValueError("field_export: ice.thickness_m annual недоступен "
                             "(climate['ice'] отсутствует или ice_thickness_annual is None)")
        return "scalar", np.asarray(ice["ice_thickness_annual"], dtype=float)
    if field_id == "ice.bridge_mask":
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        if not ice or ice.get("ice_bridge_mask_annual") is None:
            raise ValueError("field_export: ice.bridge_mask annual недоступен "
                             "(climate['ice'] отсутствует или ice_bridge_mask_annual is None)")
        return "scalar", np.asarray(ice["ice_bridge_mask_annual"])
    if field_id == "ice.flow_mask":
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        if not ice or ice.get("flow_mask_annual") is None:
            raise ValueError("field_export: ice.flow_mask annual недоступен "
                             "(climate['ice'] отсутствует или flow_mask_annual is None)")
        return "scalar", np.asarray(ice["flow_mask_annual"])
    if field_id.startswith("ice.sea_ice_fraction.month."):
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        arr = ice.get("ice_fraction") if ice else None
        if arr is None:
            raise ValueError("field_export: ice.sea_ice_fraction monthly недоступен "
                             "(climate['ice'] отсутствует или ice_fraction is None)")
        return "scalar", np.asarray(arr[ctx._month_index(field_id)])
    if field_id.startswith("ice.thickness_m.month."):
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        arr = ice.get("ice_thickness_m") if ice else None
        if arr is None:
            raise ValueError("field_export: ice.thickness_m monthly недоступен "
                             "(climate['ice'] отсутствует или ice_thickness_m is None)")
        return "scalar", np.asarray(arr[ctx._month_index(field_id)])
    if field_id.startswith("ice.bridge_mask.month."):
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        arr = ice.get("ice_bridge_mask") if ice else None
        if arr is None:
            raise ValueError("field_export: ice.bridge_mask monthly недоступен "
                             "(climate['ice'] отсутствует или ice_bridge_mask is None)")
        return "scalar", np.asarray(arr[ctx._month_index(field_id)])
    if field_id.startswith("ice.flow_mask.month."):
        ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
        arr = ice.get("flow_mask_month") if ice else None
        if arr is None:
            raise ValueError("field_export: ice.flow_mask monthly недоступен "
                             "(climate['ice'] отсутствует или flow_mask_month is None)")
        return "scalar", np.asarray(arr[ctx._month_index(field_id)])
    if field_id == "classify.biome_id":
        return "scalar", np.asarray(climate["classify"]["biome_id"], dtype=float)
    if field_id == "classify.koppen":
        return "scalar", np.asarray(climate["classify"]["koppen"], dtype=float)
    if field_id == "biome.id":
        return "scalar", np.asarray(climate["classify"]["biome_id"], dtype=float)
    if field_id == "classify.aridity":
        return "scalar", np.asarray(climate["classify"]["aridity"], dtype=float)
    if field_id == "classify.pth_mm_year":
        return "scalar", np.asarray(climate["classify"]["p_th"], dtype=float)
    if field_id == "classify.mat_annual":
        return "scalar", np.asarray(climate["classify"]["mat"], dtype=float)
    if field_id == "classify.tmax_annual":
        return "scalar", np.asarray(climate["classify"]["t_max"], dtype=float)
    if field_id == "classify.tmin_annual":
        return "scalar", np.asarray(climate["classify"]["t_min"], dtype=float)
    if field_id == "classify.pann_mm_year":
        return "scalar", np.asarray(climate["classify"]["p_ann"], dtype=float)
    if field_id == "surface.seasonality_a_annual":
        return "scalar", np.asarray(climate["surface"]["a_season"], dtype=float)
    if field_id == "surface.continentality_fc":
        return "scalar", np.asarray(climate["surface"]["f_c"], dtype=float)
    if field_id == "surface.distance_to_coast_km":
        return "scalar", np.asarray(climate["surface"]["d_coast_km"], dtype=float)
    if field_id == "spin.velocity":
        return "vector", _spin_velocity_pair(ctx)
    entry = registry_entry(field_id)
    raise ValueError(f"field_export: источник не реализован для {field_id!r}")


# ── документ ────────────────────────────────────────────────────────────────


class _FieldShapeError(ValueError):
    """Shape mismatch between source field and export grid."""


def _to_grid(values: object, ny: int, nx: int) -> list[list[float]]:
    """ndarray (ny, nx) → список [ny][nx] чисел float32 (repr-точность, без null).

    Допускает zonal (ny,) -> broadcast по долготе, и scalar -> full grid.
    """
    array = np.asarray(values, dtype=float)
    if array.ndim == 0:
        array = np.full((ny, nx), float(array), dtype=float)
    elif array.shape == (ny,):
        array = np.broadcast_to(array[:, None], (ny, nx)).copy()
    elif array.shape == (nx,):
        array = np.broadcast_to(array[None, :], (ny, nx)).copy()
    if array.shape != (ny, nx):
        raise _FieldShapeError(
            f"field_export: форма источника {array.shape} не совпадает с сеткой "
            f"({ny}, {nx}) для экспорта")
    if not np.all(np.isfinite(array)):
        raise ValueError("field_export: источник содержит NaN/inf")
    casted = array.astype(np.float32)
    rows: list[list[float]] = []
    for j in range(ny):
        row: list[float] = []
        for i in range(nx):
            row.append(float(casted[j, i]))
        rows.append(row)
    return rows


def build_field_document(ctx: FieldContext, field_id: str) -> dict:
    """Build a planet.field/1 document for one field id."""
    entry = registry_entry(field_id)
    ny, nx = ctx.ny, ctx.nx
    if _is_unavailable(ctx, field_id):
        data = {SCALAR_VALUE_KEY: None} if entry["kind"] == "scalar" else {VECTOR_U_KEY: None, VECTOR_V_KEY: None}
        return {
            "schema": FIELD_SCHEMA,
            "fieldId": field_id,
            "kind": entry["kind"],
            "units": entry["units"],
            "grid": {"nx": nx, "ny": ny},
            "dtype": DTYPE,
            "precision": PRECISION,
            "data": data,
            "provenance": {
                "seed": ctx.seed_text,
                "rng": ctx.rng_algorithm,
                "climateVersion": CLIMATE_VERSION,
                "producer": PRODUCER,
                "inputsDigest": ctx.inputs_digest,
                "epoch": ctx.epoch,
                "unavailable": True,
                "reason": "not produced by current climate source",
            },
        }
    try:
        kind, values = _field_source(ctx, field_id)
    except (KeyError, ValueError) as e:
        # V4c-b1: vector projection may omit some legacy fields; mark unavailable.
        msg = str(e)
        if "unavailable" in msg.lower() or "отсутствует" in msg.lower() or isinstance(e, KeyError):
            data = {SCALAR_VALUE_KEY: None} if entry["kind"] == "scalar" else {VECTOR_U_KEY: None, VECTOR_V_KEY: None}
            return {
                "schema": FIELD_SCHEMA,
                "fieldId": field_id,
                "kind": entry["kind"],
                "units": entry["units"],
                "grid": {"nx": nx, "ny": ny},
                "dtype": DTYPE,
                "precision": PRECISION,
                "data": data,
                "provenance": {
                    "seed": ctx.seed_text,
                    "rng": ctx.rng_algorithm,
                    "climateVersion": CLIMATE_VERSION,
                    "producer": PRODUCER,
                    "inputsDigest": ctx.inputs_digest,
                    "epoch": ctx.epoch,
                    "unavailable": True,
                    "reason": f"not produced by current climate source: {e}",
                },
            }
        raise
    ny, nx = ctx.ny, ctx.nx
    if kind != entry["kind"]:
        raise ValueError(f"field_export: kind {kind!r} источника не совпадает с реестром "
                         f"для {field_id!r} (ожидался {entry['kind']!r})")
    try:
        if kind == "scalar":
            data = {SCALAR_VALUE_KEY: _to_grid(values, ny, nx)}
        else:
            u, v = values
            data = {VECTOR_U_KEY: _to_grid(u, ny, nx), VECTOR_V_KEY: _to_grid(v, ny, nx)}
    except _FieldShapeError:
        # Shape mismatch is a real contract bug, not "unavailable" data.
        raise
    except ValueError as e:
        # V4c-b1: vector projection can yield NaN/inf for some legacy fields; mark unavailable.
        data = {SCALAR_VALUE_KEY: None} if entry["kind"] == "scalar" else {VECTOR_U_KEY: None, VECTOR_V_KEY: None}
        return {
            "schema": FIELD_SCHEMA,
            "fieldId": field_id,
            "kind": entry["kind"],
            "units": entry["units"],
            "grid": {"nx": nx, "ny": ny},
            "dtype": DTYPE,
            "precision": PRECISION,
            "data": data,
            "provenance": {
                "seed": ctx.seed_text,
                "rng": ctx.rng_algorithm,
                "climateVersion": CLIMATE_VERSION,
                "producer": PRODUCER,
                "inputsDigest": ctx.inputs_digest,
                "epoch": ctx.epoch,
                "unavailable": True,
                "reason": f"not produced by current climate source: {e}",
            },
        }
    provenance = {
        "seed": ctx.seed_text,
        "rng": ctx.rng_algorithm,
        "climateVersion": CLIMATE_VERSION,
        "producer": PRODUCER,
        "inputsDigest": ctx.inputs_digest,
        "epoch": ctx.epoch,
    }
    if field_id in GEO_FIELD_IDS:
        # [А] Q9/Q5/Q3: связываем срез с каноническим полем state и его прокси.
        provenance["stateField"] = entry["stateField"]
        provenance["stateLayer"] = entry["stateLayer"]
        provenance["proxy"] = bool(entry.get("proxy", True))
        if entry.get("precisionNote"):
            provenance["precisionNote"] = entry["precisionNote"]
    return {
        "schema": FIELD_SCHEMA,
        "fieldId": field_id,
        "kind": kind,
        "grid": {
            "nx": nx,
            "ny": ny,
            "spacingDeg": 360.0 / nx,
            "originLon": -180.0,
            "originLat": 90.0,
            "coverage": ctx.coverage,
        },
        "units": entry["units"],
        "dtype": DTYPE,
        "precision": PRECISION,
        "provenance": provenance,
        "data": data,
    }


# ── сериализация ───────────────────────────────────────────────────────────


def field_json_text(doc: dict) -> str:
    """JSON с фиксированным порядком ключей и repr()-точностью чисел."""
    return json.dumps(doc, ensure_ascii=False, separators=(",", ":")) + "\n"


def field_yaml_text(doc: dict) -> str:
    """YAML: та же структура, без якорей/алиасов; без PyYAML — честная ошибка."""
    try:
        import yaml
    except ImportError as error:  # pragma: no cover - зависит от среды
        raise RuntimeError(
            "field_export: для --field-format yaml требуется PyYAML; "
            "pip install pyyaml"
        ) from error
    return yaml.safe_dump(doc, sort_keys=False, allow_unicode=True,
                          default_flow_style=False)


def serialize_field(doc: dict, fmt: str) -> str:
    fmt = (fmt or DEFAULT_FIELD_FORMAT).strip().lower()
    if fmt == "json":
        return field_json_text(doc)
    if fmt == "yaml":
        return field_yaml_text(doc)
    raise ValueError(f"field_export: ожидается json|yaml, получено {fmt!r}")


def field_filename(field_id: str, epoch: str, fmt: str) -> str:
    return f"{field_id}@{epoch}{'.yaml' if fmt == 'yaml' else '.json'}"


def write_field_document(target: Path, doc: dict, fmt: str) -> dict:
    """Пишет файл поля; возвращает запись блока `report.fields`."""
    text = serialize_field(doc, fmt)
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding="utf-8", newline="\n")
    return {
        "fieldId": doc["fieldId"],
        "file": f"maps/{FIELD_DIRECTORY}/{target.name}",
        "bytes": len(text.encode("utf-8")),
        "sha256": _sha256_file(target),
    }


# ── набор полей и блок отчёта ─────────────────────────────────────────────────


def export_field_documents(ctx: FieldContext, selection: str) -> list[tuple[str, dict]]:
    """Документы выбранных полей (fieldId, doc) в порядке реестра.

    Недоступные для текущего источника поля (``_is_unavailable``) пропускаются
    до построения документа, чтобы экспорт не записывал placeholder-файлы.
    """
    documents: list[tuple[str, dict]] = []
    for field_id in select_field_ids(selection):
        if _is_unavailable(ctx, field_id):
            continue
        try:
            documents.append((field_id, build_field_document(ctx, field_id)))
        except ValueError:
            # T12: защитный fallback — если источник сообщил unavailable через
            # исключение, не роняем экспорт остальных полей.
            if _is_unavailable(ctx, field_id):
                continue
            raise
    return documents


def unavailable_fields(ctx: FieldContext, selection: str) -> list[str]:
    """Поля выбора, которые источник не может дать (T12, `_is_unavailable`)."""
    out = []
    for field_id in select_field_ids(selection):
        try:
            if _is_unavailable(ctx, field_id):
                out.append(field_id)
        except Exception:  # noqa: BLE001 - защита от нестандартного контекста
            continue
    return out


def _field_is_ready(ctx: FieldContext, field_id: str) -> bool:
    """Проверяет, есть ли в контексте данные для поля (для eager-экспорта)."""
    if field_id in GEO_FIELD_IDS:
        # W2-GEN: geo/water-срезы строятся из t0_state; до его появления
        # (export-on-ready на стадии source/climate) откладываем их в финальный
        # экспорт, чтобы не записать нулевые заглушки вместо реальных полей.
        return ctx.state is not None
    c = ctx.climate or {}
    if field_id == "relief.height":
        return ctx.height_m is not None
    if field_id == "water.mask":
        return c.get("is_water") is not None
    if field_id == "spin.velocity":
        return ctx.params is not None
    if field_id in ("insolation.annual",):
        return isinstance(c.get("insolation"), dict) and c["insolation"].get("annual") is not None
    if field_id.startswith("insolation.month."):
        return isinstance(c.get("insolation"), dict) and c["insolation"].get("monthly") is not None
    if field_id == "temperature.ebm_annual":
        return c.get("temperature_c") is not None
    if field_id == "temperature.annual":
        return isinstance(c.get("surface"), dict) and c["surface"].get("t_sfc") is not None
    if field_id.startswith("temperature.month."):
        return c.get("surface", {}).get("t_month") is not None
    if field_id == "albedo.annual":
        # вычисляется из temperature_c + moisture.cloudiness
        return c.get("temperature_c") is not None and isinstance(c.get("moisture"), dict) and c["moisture"].get("cloudiness") is not None
    if field_id == "precipitation.annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("precip_mm_year") is not None
    if field_id.startswith("precipitation.month."):
        return c.get("precip_month") is not None
    if field_id in ("precipitation.ls_annual", "precipitation.conv_annual", "precipitation.oro_annual"):
        key = {"precipitation.ls_annual": "p_ls_mm_year", "precipitation.conv_annual": "p_conv_mm_year", "precipitation.oro_annual": "p_oro_mm_year"}[field_id]
        return isinstance(c.get("moisture"), dict) and c["moisture"].get(key) is not None
    if field_id == "evaporation.annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("evap_mm_year") is not None
    if field_id == "moisture.W.annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("w") is not None
    if field_id == "moisture.rh_annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("rh") is not None
    if field_id == "moisture.qsat_annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("q_sat") is not None
    if field_id == "moisture.wsat_annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("w_sat") is not None
    if field_id == "moisture.es_annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("e_s") is not None
    if field_id == "cloudiness.annual":
        return isinstance(c.get("moisture"), dict) and c["moisture"].get("cloudiness") is not None
    if field_id == "wind.annual":
        return isinstance(c.get("wind"), dict) and c["wind"].get("u") is not None
    if field_id.startswith("wind.month."):
        return c.get("wind_month") is not None
    if field_id == "wind.psi_annual":
        return isinstance(c.get("wind"), dict) and c["wind"].get("psi") is not None
    if field_id == "wind.geopotential_annual":
        return isinstance(c.get("wind"), dict) and c["wind"].get("geopotential_m") is not None
    if field_id == "wind.tAnomaly_annual":
        return isinstance(c.get("wind"), dict) and c["wind"].get("t_anomaly") is not None
    if field_id == "wind.kind":
        return isinstance(c.get("wind"), dict) and c["wind"].get("wind_kind") is not None
    if field_id == "currents.annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("u") is not None
    if field_id == "currents.windDriven.annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("u_wind") is not None
    if field_id == "currents.thermohaline.annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("u_th") is not None
    if field_id == "currents.psi_annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("psi") is not None
    if field_id == "currents.zetaTau_annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("zeta_tau") is not None
    if field_id == "currents.tOcean_annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("t_ocean") is not None
    if field_id == "currents.tAnomaly":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("t_anomaly") is not None
    if field_id == "currents.salinity_annual":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("salinity_ppt") is not None
    if field_id == "currents.kind":
        return isinstance(c.get("ocean"), dict) and c["ocean"].get("current_kind") is not None
    if field_id == "classify.biome_id":
        return isinstance(c.get("classify"), dict) and c["classify"].get("biome_id") is not None
    if field_id == "classify.koppen":
        return isinstance(c.get("classify"), dict) and c["classify"].get("koppen") is not None
    if field_id == "biome.id":
        return isinstance(c.get("classify"), dict) and c["classify"].get("biome_id") is not None
    if field_id == "classify.aridity":
        return isinstance(c.get("classify"), dict) and c["classify"].get("aridity") is not None
    if field_id == "classify.pth_mm_year":
        return isinstance(c.get("classify"), dict) and c["classify"].get("p_th") is not None
    if field_id == "classify.mat_annual":
        return isinstance(c.get("classify"), dict) and c["classify"].get("mat") is not None
    if field_id == "classify.tmax_annual":
        return isinstance(c.get("classify"), dict) and c["classify"].get("t_max") is not None
    if field_id == "classify.tmin_annual":
        return isinstance(c.get("classify"), dict) and c["classify"].get("t_min") is not None
    if field_id == "classify.pann_mm_year":
        return isinstance(c.get("classify"), dict) and c["classify"].get("p_ann") is not None
    if field_id == "surface.seasonality_a_annual":
        return isinstance(c.get("surface"), dict) and c["surface"].get("a_season") is not None
    if field_id == "surface.continentality_fc":
        return isinstance(c.get("surface"), dict) and c["surface"].get("f_c") is not None
    if field_id == "surface.distance_to_coast_km":
        return isinstance(c.get("surface"), dict) and c["surface"].get("d_coast_km") is not None
    ice = c.get("ice") if isinstance(c.get("ice"), dict) else None
    if field_id == "ice.sea_ice_fraction":
        return ice is not None and ice.get("ice_fraction_annual") is not None
    if field_id == "ice.thickness_m":
        return ice is not None and ice.get("ice_thickness_annual") is not None
    if field_id == "ice.bridge_mask":
        return ice is not None and ice.get("ice_bridge_mask_annual") is not None
    if field_id == "ice.flow_mask":
        return ice is not None and ice.get("flow_mask_annual") is not None
    if field_id.startswith("ice.sea_ice_fraction.month."):
        return ice is not None and ice.get("ice_fraction") is not None
    if field_id.startswith("ice.thickness_m.month."):
        return ice is not None and ice.get("ice_thickness_m") is not None
    if field_id.startswith("ice.bridge_mask.month."):
        return ice is not None and ice.get("ice_bridge_mask") is not None
    if field_id.startswith("ice.flow_mask.month."):
        return ice is not None and ice.get("flow_mask_month") is not None
    return False


def _is_mesh_source(ctx: FieldContext) -> bool:
    """Источник климата — полигональный меш (а не регулярная сетка)."""
    c = ctx.climate or {}
    if c.get("mesh_mode") == "polygon":
        return True
    g = c.get("grid")
    return isinstance(g, dict) and g.get("mode") == "mesh"


def _is_unavailable(ctx: FieldContext, field_id: str) -> bool:
    """Field honestly unavailable for the current climate source.

    R-1/F01: mesh psi/zetaTau not computed (phi-only). V4c-b1: vector CLI
    projection may omit moisture decomposition fields; mark them unavailable
    instead of fabricating zeros. Ice fields are unavailable when the climate
    source has no ice block or the specific value is None (no fabrication).
    """
    climate = ctx.climate or {}
    # ICE: annual/monthly fields depend on climate["ice"] payload.
    ice = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
    if field_id == "ice.sea_ice_fraction":
        return ice is None or ice.get("ice_fraction_annual") is None
    if field_id == "ice.thickness_m":
        return ice is None or ice.get("ice_thickness_annual") is None
    if field_id == "ice.bridge_mask":
        return ice is None or ice.get("ice_bridge_mask_annual") is None
    if field_id == "ice.flow_mask":
        return ice is None or ice.get("flow_mask_annual") is None
    if field_id.startswith("ice.sea_ice_fraction.month."):
        return ice is None or ice.get("ice_fraction") is None
    if field_id.startswith("ice.thickness_m.month."):
        return ice is None or ice.get("ice_thickness_m") is None
    if field_id.startswith("ice.bridge_mask.month."):
        return ice is None or ice.get("ice_bridge_mask") is None
    if field_id.startswith("ice.flow_mask.month."):
        return ice is None or ice.get("flow_mask_month") is None

    moist = climate.get("moisture") or {}
    # vector projection may omit some moisture decomposition/diagnostic fields
    moisture_keys = {
        "precipitation.ls_annual": "p_ls_mm_year",
        "precipitation.conv_annual": "p_conv_mm_year",
        "precipitation.oro_annual": "p_oro_mm_year",
        "moisture.rh_annual": "rh",
        "moisture.qsat_annual": "q_sat",
        "moisture.wsat_annual": "w_sat",
        "moisture.es_annual": "e_s",
        "evaporation.annual": "evap_mm_year",
        "cloudiness.annual": "cloudiness",
        "moisture.W.annual": "w",
    }
    if field_id in moisture_keys:
        return moisture_keys[field_id] not in moist
    wind = climate.get("wind") or {}
    if field_id == "wind.geopotential_annual":
        return "geopotential_m" not in wind
    if field_id == "wind.tAnomaly_annual":
        return "t_anomaly" not in wind
    if field_id == "wind.kind_annual":
        return "wind_kind" not in wind
    if field_id not in (
        "wind.psi_annual", "currents.psi_annual", "currents.zetaTau_annual",
    ):
        return False
    if field_id == "wind.psi_annual":
        return "psi" not in wind
    ocean = climate.get("ocean") or {}
    if field_id == "currents.psi_annual":
        return "psi" not in ocean
    # zetaTau отсутствует на mesh/векторной проекции без этого поля
    return "zeta_tau" not in ocean


def _is_partial(ctx: FieldContext) -> bool:
    """Контекст с неполным набором стадий (export-on-ready по ходу конвейера)."""
    c = ctx.climate or {}
    return not (isinstance(c.get("classify"), dict)
                and isinstance(c.get("ocean"), dict)
                and isinstance(c.get("wind"), dict))


def export_ready_fields(ctx: FieldContext, selection: str, *, maps_dir: Path, fmt: str,
                        already_written: set[str] | None = None,
                        skipped: list[str] | None = None) -> list[dict]:
    """Экспортирует только те выбранные поля, чьи данные уже готовы.
    Возвращает записи report.fields для вновь записанных полей.
    """
    written: list[dict] = []
    seen = already_written if already_written is not None else set()
    for field_id in select_field_ids(selection):
        if field_id in seen:
            continue
        if not _field_is_ready(ctx, field_id):
            if skipped is not None and _is_unavailable(ctx, field_id):
                skipped.append(field_id)
            continue
        try:
            doc = build_field_document(ctx, field_id)
        except ValueError:
            # данных не хватает: в partial-контексте — пропускаем до финала;
            # на финальном контексте недоступное поле учитывает вызывающий.
            if skipped is not None and not _is_partial(ctx):
                skipped.append(field_id)
            continue
        except Exception:
            # данных может не хватать в partial-контексте; пропускаем до финала
            continue
        filename = field_filename(field_id, ctx.epoch, fmt)
        entry = write_field_document(Path(maps_dir) / FIELD_DIRECTORY / filename, doc, fmt)
        written.append(entry)
        seen.add(field_id)
    return written


def build_fields_block(written: list[dict]) -> list[dict]:
    """Блок `report.fields`: список `{fieldId, file, bytes, sha256}`."""
    return [dict(entry) for entry in written]
