from __future__ import annotations

import json
import logging
import math
from pathlib import Path
from typing import Any

import numpy as np

SCHEMA = "planet.state/1"
_LOG = logging.getLogger(__name__)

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
VECTOR_FEATURE_SCHEMA = "planet.geology/vector-feature/1"

# [Г] Перевод псевдовозраста `Plate.age` (0..1, plates.py) в uint64-секунды
# геооси. 1 Ga = 1e9 лет × 365,25 сут/год × 86400 с/сут = 31_557_600_000_000_000 с.
# Это календарная оценка, НЕ решение владельца: владелец [А] Q3 зафиксировал
# только единицу (s, uint64, 0=no data); сам коэффициент помечен [Г] и должен
# быть записан в provenance (G7). Не путать с meta.dtSeconds (шаг SIM).
AGE_SCALE_S = 31_557_600_000_000_000
SECONDS_PER_YEAR = 31_557_600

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
    "plateId": "plate_id grid from GEN plate labels/nearest seed (plates.py); 0=unassigned; single-plate fallback when plates are not supplied",
    "crustType": "from Plate.crust of the owning plate (oceanic/continental/mixed); water-mask proxy 0/1 when plates are not supplied",
    "crustAge": "uint64 geological seconds = round(Plate.age * AGE_SCALE_S); 0=no data/epoch; NOT Ma and NOT derived from meta.dtSeconds",
    "ageScale": "[Г] AGE_SCALE_S = 31557600000000000 s per unit Plate.age (1 Ga = 1e9 a × 365.25 d × 86400 s); calendar estimate, not an owner decision [А] Q3",
    "provinceType": "proxy from owning plate crust: oceanic -> undifferentiated(0), continental -> craton(1), mixed -> other(3); terrane reserved for G2.1",
    "boundaryType": "GEN _boundary_kind (field.py) convergent|divergent|transform mapped to canon by boundary_type_code() [А] Q6; 0=undefined away from a plate boundary",
    "strainRate": "proxy |relative normal velocity| [mm/yr] converted to m/s and divided by cell width [1/s] at plate boundaries; 0 elsewhere",
    "faultDensity": "proxy 1/cell_width_km [km/km2] on transform/convergent boundary cells; 0 elsewhere; full fault segments reserved for G2.2",
    "basins": "proxy: ocean cells -> ocean basin(1), hydro lake cells -> lake basins(2..N); sediment thickness proxy = lake depth (level-bottom); ids resolve to the lake/plate inputs",
    "heatFlow": "constant 0.09 W/m2 geothermal baseline proxy (energy_volcanic_forcing)",
    "drainage": "from hydro results: lake cells/cells and river chains (priority-flood -> lakes -> directions -> rivers); width/depth/discharge are catchment proxies; routing reserved for G2.5",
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


def _grid_or(value: Any, default: Any) -> Any:
    """Готовая cell-сетка или заглушка; numpy → list (JSON-сериализуемо)."""
    if value is None:
        return default
    if isinstance(value, np.ndarray):
        return value.tolist()
    if isinstance(value, (list, tuple)):
        return list(value)
    return default


def _resample_labels(labels: Any, ny: int, nx: int) -> np.ndarray | None:
    """Ближайшая выборка карты меток плит в cell-сетку (ny, nx).

    `extras["labels"]` из `field.build_field` задана на `fine_grid`, который
    может отличаться от сетки state; resize менял бы геометрию границ, поэтому
    берём ближайшую ячейку по индексу (детерминированно, без интерполяции).
    """
    if labels is None:
        return None
    arr = np.asarray(labels)
    if arr.ndim != 2 or arr.size == 0:
        return None
    ly, lx = arr.shape
    rows = np.minimum((np.arange(ny) * ly // ny).astype(int), ly - 1)
    cols = np.minimum((np.arange(nx) * lx // nx).astype(int), lx - 1)
    return np.asarray(arr[np.ix_(rows, cols)], dtype=np.int64)



def _nearest_plate_index(plates: list, ny: int, nx: int) -> np.ndarray:
    """Индекс ближайшей плиты по `dot + weight` (векторная формула argmax).

    Векторизовано по строкам: для реальной сетки 720×360 и ~100 плит это
    ~26 млн операций в C вместо чистого Python-цикла по всем парам.
    """
    from .field import _unit  # ╨╗╨╛╨║╨░╨╗╤М╨╜╤Л╨╣ ╨╕╨╝╨┐╨╛╤А╤В: state_export ╨╜╨╡ ╨╕╨╝╨┐╨╛╤А╤В╨╕╤А╤Г╨╡╤В field ╨╜╨░╨▓╨╡╤А╤Е

    seeds = np.asarray([_unit(90.0 - p.seed_point[1], p.seed_point[0] - 180.0)
                        for p in plates], dtype=float)
    weights = np.asarray([float(getattr(p, "weight", 0.0) or 0.0)
                          for p in plates], dtype=float)
    vecs = _unit_vectors(ny, nx)
    out = np.zeros((ny, nx), dtype=np.int64)
    for j in range(ny):
        out[j] = np.argmax(vecs[j] @ seeds.T + weights, axis=1)
    return out



def _unit_vectors(ny: int, nx: int) -> np.ndarray:
    """Единые векторы центров cell-ячеек в базисе plates/field (Z-вверх)."""
    lat = np.radians(90.0 - 180.0 * (np.arange(ny) + 0.5) / ny)
    lon = np.radians(-180.0 + 360.0 * (np.arange(nx) + 0.5) / nx)
    return np.stack([
        np.cos(lat)[:, None] * np.cos(lon)[None, :],
        np.cos(lat)[:, None] * np.sin(lon)[None, :],
        np.sin(lat)[:, None] * np.ones((1, nx)),
    ], axis=-1)


def _plate_geo_inputs(*, plates: Any, labels: Any,
                      ny: int, nx: int, params: Any) -> dict[str, Any]:
    """Реальные плиточные/тектонические прокси из plates.py + field.py [И].

    Возвращает только те ключи, которые удалось вычислить; остальное остаётся
    каркасной заглушкой `build_geology_scaffold`. Границы считаются по тем же
    `_boundary_kind`/`PlateMotion`, что и рельеф, поэтому типы согласованы с
    гененрируемым полем высот.
    """
    result: dict[str, Any] = {}
    plate_list = [p for p in (plates or []) if p is not None]
    index: np.ndarray | None = None
    if labels is not None:
        candidate = _resample_labels(labels, ny, nx)
        if candidate is not None and (not plate_list or int(candidate.max()) < len(plate_list)):
            index = np.clip(candidate, 0, max(0, len(plate_list) - 1)) if plate_list else candidate
    if index is None and plate_list:
        index = _nearest_plate_index(plate_list, ny, nx)
    if index is None:
        return result

    index = np.clip(index, 0, 255).astype(np.int64)
    result["plate_id"] = (index + 1).astype(np.uint8)
    if not plate_list:
        return result

    crusts = [str(getattr(p, "crust", "mixed")).lower() for p in plate_list]
    crust_code = {"oceanic": 0, "continental": 1, "mixed": 2}
    by_plate = np.asarray([crust_code.get(c, 2) for c in crusts], dtype=np.uint8)
    result["crust_type"] = by_plate[index]
    # [А] Q3 + [Г] AGE_SCALE_S: псевдовозраст → uint64-секунды геооси.
    ages = np.asarray([max(0.0, float(getattr(p, "age", 0.0) or 0.0))
                       for p in plate_list], dtype=float)
    result["crust_age_s"] = np.rint(ages[index] * float(AGE_SCALE_S)).astype(np.uint64)
    # Простой детерминированный прокси провинции по коре владеющей плиты.
    province = np.asarray(
        [0 if c == "oceanic" else 1 if c == "continental" else 3 for c in crusts],
        dtype=np.uint8)
    result["province_type"] = province[index]

    plates_table = []
    for p in plate_list[:255]:
        pid = int(getattr(p, "plate_id", 0) or 0)
        age_s = int(round(max(0.0, float(getattr(p, "age", 0.0) or 0.0)) * float(AGE_SCALE_S)))
        plates_table.append({
            "recordId": f"plate:{pid}", "recordSchema": GEO_RECORD_SCHEMA,
            "type": "plate", "plateId": pid,
            "crust": getattr(p, "crust", "mixed"),
            "poleLat": round(float(getattr(p, "pole_lat", 0.0)), 3),
            "poleLon": round(float(getattr(p, "pole_lon", 0.0)), 3),
            "omegaDegMy": round(float(getattr(p, "omega_deg_my", 0.0)), 3),
            "crustAgeS": age_s, "ageUnit": GEO_TIME_UNITS,
            "proxy": True, "source": "generated", "producer": "lithosphere.plates@0.1.0",
        })
    if plates_table:
        result["plates_table"] = plates_table

    # V1 (vector-first): сохраняем уже вычисленные векторные контуры плит,
    # раньше они жили только в памяти Plate.outline и выбрасывались.
    outline_pairs = []
    for plate_idx, p in enumerate(plate_list):
        outline = getattr(p, "outline", None)
        if outline:
            pid = int(getattr(p, "plate_id", plate_idx + 1) or plate_idx + 1)
            crust = str(getattr(p, "crust", "") or "").lower()
            outline_pairs.append((pid, crust, [list(piece) for piece in outline]))
    if outline_pairs:
        result["plate_outlines"] = outline_pairs

    # B3/C3: ny×nx raster classification removed. Canonical boundary/fault info
    # comes from vector typed lines (typed_boundary_geoms) and vector features.
    # faults_table is built from vector features, not raster classification.
    faults_table = []
    # Motion vectors for typed_boundary (restored after B3/C3 removed raster loop).
    try:
        from .field import PlateMotion, _unit, motion_components
        radius_m = float(getattr(params, "planet_radius_km", 9556.5) or 9556.5) * 1000.0
        motions = [PlateMotion(pl, radius_m) for pl in plate_list]
        seeds = [np.asarray(_unit(90.0 - pl.seed_point[1], pl.seed_point[0] - 180.0), dtype=float)
                 for pl in plate_list]
    except Exception as _e:
        motions = []
        seeds = []

    # V2/V4 vector-first: гладкие типизированные границы на полном разрешении
    # карты меток плит (fine_grid), а не ступенчатые центрлайны с сетки 64×32.
    def classify_boundary(p: int, q: int, lon: float, lat: float) -> str | None:
        """Boundary type directly from relative Euler plate motion at a point."""
        try:
            r = _unit(lat, lon)
            normal_speed, strike_speed = motion_components(
                motions[p], motions[q], r, seeds[p], seeds[q])
            if normal_speed > 5.0:
                kind, approach = "convergent", normal_speed
            elif normal_speed < -5.0:
                kind, approach = "divergent", normal_speed
            else:
                kind, approach = "transform", normal_speed
            has_slip = strike_speed >= 5.0
            code = boundary_type_code(kind, crusts[p], crusts[q], has_slip=has_slip)
        except Exception:
            return None
        ch = str(crusts[p]).lower()
        co = str(crusts[q]).lower()
        if code == 1 or kind == "divergent":
            return "MidOceanRidge" if (ch == "oceanic" and co == "oceanic") else "ContinentalRift"
        if kind == "transform" or code in (5, 7):
            # сдвиговая граница: активное Эйлерово скольжение — трансформ-фаулт,
            # без смещения — зона трещин (fracture zone). Векторные фаултовые дуги.
            return "Transform" if (has_slip and code != 7) else "FractureZone"
        if code == 3:
            return "SubductionZone"
        if code == 4:
            return "Suture"
        return None

    typed_geoms: dict = {}
    try:
        if motions and plate_list:
            from . import vector_features as _vf
            outlines: dict[int, list] = {}
            for _pi, _p in enumerate(plate_list):
                rings = []
                for _piece in (getattr(_p, "outline", None) or []):
                    ring = [_vf.map_xy_to_lonlat(float(x), float(y)) for x, y in _piece]
                    if len(ring) >= 3:
                        rings.append(ring)
                if rings:
                    outlines[_pi] = rings
            if outlines:
                typed_geoms = _vf.derive_boundaries_from_outlines(
                    outlines, classify_boundary)
                # Изохроны - векторно: параллельные кривые от дуг срединных
                # хребтов (шаг 3 градуса), а не кромки растровых полос возраста.
                ridge_parts = []
                for lito, entry in typed_geoms.items():
                    if str(lito) != "MidOceanRidge":
                        continue
                    geom = entry.get("geometry") if isinstance(entry, dict) and "geometry" in entry else entry
                    ridge_parts.extend(_offset_arc_lines(geom, (3.0, 6.0, 9.0, 12.0)))
                if ridge_parts:
                    typed_geoms["Isochron"] = {"type": "MultiLineString",
                                               "coordinates": ridge_parts}
    except Exception as _e:  # pragma: no cover - трассировка не должна валить генерацию
        typed_geoms = {}
    result["typed_boundary_geoms"] = typed_geoms

    # B3/C3: сетки границ/фаултов больше не источник - они выводятся
    # ОДНОНАПРАВЛЕННО из векторных дуг (typed_boundary_geoms) как явный
    # регенерируемый кэш с provenance. Растр не порождает вектор.
    arc_grid = _rasterize_typed_arcs(typed_geoms, ny, nx)
    if arc_grid is None:
        arc_grid = np.zeros((ny, nx), dtype=np.uint8)
    _SPEED_MM_YR = {
        BOUNDARY_TYPE_NAMES.index("divergent"): 20.0,
        BOUNDARY_TYPE_NAMES.index("convergent"): 50.0,
        BOUNDARY_TYPE_NAMES.index("subduction"): 70.0,
        BOUNDARY_TYPE_NAMES.index("collision"): 45.0,
        BOUNDARY_TYPE_NAMES.index("transform"): 30.0,
        BOUNDARY_TYPE_NAMES.index("passive"): 5.0,
        BOUNDARY_TYPE_NAMES.index("fracture_zone"): 10.0,
        BOUNDARY_TYPE_NAMES.index("accretionary"): 25.0,
        BOUNDARY_TYPE_NAMES.index("other"): 10.0,
    }
    _FAULT_OF = {
        BOUNDARY_TYPE_NAMES.index("transform"): FAULT_TYPE_NAMES.index("strike_slip"),
        BOUNDARY_TYPE_NAMES.index("fracture_zone"): FAULT_TYPE_NAMES.index("transform_fault"),
        BOUNDARY_TYPE_NAMES.index("subduction"): FAULT_TYPE_NAMES.index("thrust"),
        BOUNDARY_TYPE_NAMES.index("convergent"): FAULT_TYPE_NAMES.index("thrust"),
        BOUNDARY_TYPE_NAMES.index("collision"): FAULT_TYPE_NAMES.index("reverse"),
        BOUNDARY_TYPE_NAMES.index("divergent"): FAULT_TYPE_NAMES.index("normal"),
    }
    radius_m = float(getattr(params, "planet_radius_km", 9556.5) or 9556.5) * 1000.0
    cell_width_m = math.pi * radius_m / max(1, ny)
    cell_width_km = max(1e-6, cell_width_m / 1000.0)
    boundary_type_grid = arc_grid
    strain_rate = np.zeros((ny, nx), dtype=np.float32)
    fault_density = np.zeros((ny, nx), dtype=np.float32)
    fault_type = np.zeros((ny, nx), dtype=np.uint8)
    slip_rate = np.zeros((ny, nx), dtype=np.float32)
    for code, speed in _SPEED_MM_YR.items():
        m = arc_grid == code
        if not m.any():
            continue
        strain_rate[m] = speed * 1e-3 / SECONDS_PER_YEAR / cell_width_m
        fault_density[m] = 1.0 / cell_width_km
        slip_rate[m] = speed
        fault_type[m] = _FAULT_OF.get(code, FAULT_TYPE_NAMES.index("other"))
    fault_id_grid = arc_grid
    faults_table = []
    for code in sorted({int(v) for v in arc_grid.flat if v > 0}):
        same = slip_rate[fault_id_grid == code]
        faults_table.append({
            "recordId": f"fault:{code}", "recordSchema": GEO_RECORD_SCHEMA,
            "type": "fault", "faultId": code,
            "faultType": FAULT_TYPE_NAMES[int(fault_type[fault_id_grid == code][0])],
            "boundaryId": 0,
            "slipRateMmYr": round(float(same[np.argmax(np.abs(same))]), 3) if same.size else 0.0,
            "derivedFrom": "lithosphere.vector_features",
            "proxy": True, "source": "derived", "producer": "lithosphere.faults@0.2.0",
        })

    result.update({
        "faults_table": faults_table,
        "boundary_type": boundary_type_grid,
        "strain_rate": strain_rate,
        "fault_density": fault_density,
        "fault_id": fault_id_grid,
        "fault_type": fault_type,
        "fault_slip_rate": slip_rate,
    })
    return result


def _hydro_geo_inputs(*, lakes: Any, rivers: Any, mask: Any,
                      ny: int, nx: int, params: Any) -> dict[str, Any]:
    """Настоящие озёра/реки из hydro.py: mask → lake_id → river_network [И].

    Порядок расчёта в GEN сохраняется (priority-flood → озёра → направления →
    реки); здесь только растеризация готовых результатов в cell-сетку state.
    """
    result: dict[str, Any] = {}
    lake_list = [lake for lake in (lakes or []) if isinstance(lake, dict)]
    river_list = [chain for chain in (rivers or []) if chain]
    if not lake_list and not river_list and mask is None:
        return result
    radius_km = float(getattr(params, "planet_radius_km", 9556.5) or 9556.5)
    cell_area_km2 = 4.0 * math.pi * radius_km ** 2 / max(1, ny * nx)
    min_width = float(getattr(params, "river_min_width_m", 2.0) or 2.0)
    width_coeff = float(getattr(params, "river_width_coeff", 2.0) or 2.0)
    depth_coeff = float(getattr(params, "river_depth_coeff", 0.05) or 0.05)
    depth_exp = float(getattr(params, "river_depth_exponent", 1.0) or 1.0)

    basin_id = np.zeros((ny, nx), dtype=np.uint8)
    basin_type = np.zeros((ny, nx), dtype=np.uint8)
    sediment = np.zeros((ny, nx), dtype=np.float32)
    lake_id = np.zeros((ny, nx), dtype=np.uint8)
    lake_level = np.zeros((ny, nx), dtype=np.float32)
    river_mask = np.zeros((ny, nx), dtype=np.uint8)
    river_width = np.zeros((ny, nx), dtype=np.float32)
    river_depth = np.zeros((ny, nx), dtype=np.float32)
    discharge = np.zeros((ny, nx), dtype=np.float32)

    for number, lake in enumerate(lake_list[:253]):
        bid = number + 2  # 1 зарезервирован за океаническим бассейном
        lid = number + 1
        level = max(0.0, float(lake.get("level", 0.0) or 0.0))
        bottom = float(lake.get("bottom", 0.0) or 0.0)
        depth = max(0.0, level - bottom) if level >= bottom else 0.0
        for ci, cj in lake.get("cells", []):
            ci, cj = int(ci), int(cj)
            if 0 <= ci < nx and 0 <= cj < ny:
                basin_id[cj, ci] = bid
                basin_type[cj, ci] = BASIN_TYPE_NAMES.index("lake")
                sediment[cj, ci] = depth
                lake_id[cj, ci] = lid
                lake_level[cj, ci] = level

    if mask is not None and not lake_list:
        m = np.asarray(mask)
        if m.shape == (ny, nx):
            lake_id = np.where(m > 0, 1, 0).astype(np.uint8)
            basin_id = np.where(m > 0, 2, 0).astype(np.uint8)
            basin_type = np.where(m > 0, BASIN_TYPE_NAMES.index("lake"), 0).astype(np.uint8)

    river_network: list[dict] = []
    for number, chain in enumerate(river_list[:255]):
        nodes = [(int(ci), int(cj)) for ci, cj in chain]
        nodes = [(ci, cj) for ci, cj in nodes if 0 <= ci < nx and 0 <= cj < ny]
        if len(nodes) < 2:
            continue
        for ci, cj in nodes:
            river_mask[cj, ci] = 1
        catchment = len(nodes) * cell_area_km2  # [Г] proxy: длина × площадь клетки
        width = max(min_width, width_coeff * math.sqrt(max(catchment, 1.0)))
        depth = depth_coeff * width ** depth_exp
        flow = width * depth * 1.0  # [Г] proxy: 1 м/с характерная скорость
        for ci, cj in nodes:
            river_width[cj, ci] = width
            river_depth[cj, ci] = depth
            discharge[cj, ci] = flow
        ei, ej = nodes[-1]
        if lake_id[ej, ei] > 0:
            outlet = {"type": "lake", "id": int(lake_id[ej, ei])}
        else:
            outlet = {"type": "inland", "id": 0}
        # Векторная геометрия реки: LineString в lon/lat по центрам клеток.
        coords = [[round((ci + 0.5) * 360.0 / nx - 180.0, 6),
                   round(90.0 - (cj + 0.5) * 180.0 / ny, 6)] for ci, cj in nodes]
        river_network.append({
            "recordId": f"river:{number + 1}", "recordSchema": GEO_RECORD_SCHEMA,
            "type": "river", "nodes": [[ci, cj] for ci, cj in nodes],
            "geometry": {"type": "LineString", "coordinates": coords},
            "nodeWidthsM": [round(width, 3)] * len(nodes),
            "nodeDepthsM": [round(depth, 3)] * len(nodes),
            "catchmentAreaKm2": round(catchment, 3),
            "widthM": round(width, 3), "depthM": round(depth, 3),
            "outlet": outlet, "proxy": True, "source": "generated",
            "producer": "hydrosphere.rivers@0.1.0",
        })

    # Векторные полигоны озёр из клеток (изолинии по маске озера, сглаженные).
    from . import isobands as _isob
    lake_records: list[dict] = []
    for number, lake in enumerate(lake_list[:253]):
        lake_cells = {(int(ci), int(cj)) for ci, cj in (lake.get("cells") or [])
                      if 0 <= int(ci) < nx and 0 <= int(cj) < ny}
        if not lake_cells:
            continue
        lake_mask = [[1.0 if (min(i, nx - 1), min(j, ny - 1)) in lake_cells else 0.0
                      for i in range(nx + 1)] for j in range(ny + 1)]
        bands = _isob.build_bands(lake_mask, nx, ny, [0.5, 1.5], 360.0, 180.0,
                                  tolerance_deg=0.1, blur_passes=1)
        polys = bands[0][2] if bands else []
        for poly in polys:
            for ring in poly[:1]:
                if len(ring) < 4:
                    continue
                level = max(0.0, float(lake.get("level", 0.0) or 0.0))
                bottom = float(lake.get("bottom", 0.0) or 0.0)
                lake_records.append({
                    "recordId": f"lake:{number + 1}", "recordSchema": VECTOR_FEATURE_SCHEMA,
                    "type": "lithosphere_feature", "featureType": "Polygon",
                    "geometry": {"type": "Polygon", "coordinates": [ring]},
                    "properties": {
                        "litoform": "Lake", "lakeId": number + 1,
                        "levelM": round(level, 3),
                        "depthM": round(max(0.0, level - bottom), 3),
                        "areaCells": len(lake_cells),
                    },
                    "source": "generated", "producer": "hydrosphere.lakes@0.1.0",
                })

    result.update({
        "basin_id": basin_id, "basin_type": basin_type,
        "sediment_thickness_m": sediment,
        "lake_id": lake_id, "lake_level_m": lake_level,
        "river_mask": river_mask, "river_width_m": river_width,
        "river_depth_m": river_depth, "river_discharge_m3s": discharge,
        "river_network": river_network,
        "lakes_table": lake_records,
    })
    return result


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


# --- литосферные особенности (litoform): маски из геовходов GEN -----------------

def _mix2(x, y, salt: int = 0):
    """Детерминированный целочисленный хэш координат (векторно, numpy)."""
    x = np.asarray(x, dtype=np.int64)
    y = np.asarray(y, dtype=np.int64)
    h = (x * np.int64(0x9E3779B1)) ^ (y * np.int64(0x85EBCA77)) ^ np.int64(salt * 0xC2B2AE3D)
    h = h & np.int64(0xFFFFFFFF)
    h = h ^ (h >> np.int64(15))
    h = (h * np.int64(0x2545F491)) & np.int64(0xFFFFFFFF)
    h = h ^ (h >> np.int64(13))
    return h


def _shift2(a, dj: int, di: int):
    """Сдвиг сетки с замыканием по долготе и зажимом по широте."""
    out = np.roll(a, di, axis=1)
    if dj == 1:
        out = np.vstack([out[1:], out[-1:]])
    elif dj == -1:
        out = np.vstack([out[:1], out[:-1]])
    return out


def _neighbour_any(mask):
    out = np.zeros_like(mask, dtype=bool)
    for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        out |= _shift2(mask, dj, di)
    return out


def _unit_ll(lat: float, lon: float):
    la, lo = math.radians(lat), math.radians(lon)
    return (math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la))


def _rotate_unit(v, axis, angle: float):
    ax, ay, az = axis
    cross = (ay * v[2] - az * v[1], az * v[0] - ax * v[2], ax * v[1] - ay * v[0])
    dot = ax * v[0] + ay * v[1] + az * v[2]
    c, sn = math.cos(angle), math.sin(angle)
    return (v[0] * c + cross[0] * sn + ax * dot * (1 - c),
            v[1] * c + cross[1] * sn + ay * dot * (1 - c),
            v[2] * c + cross[2] * sn + az * dot * (1 - c))


def _cell_of_unit(v, ny: int, nx: int):
    lat = math.degrees(math.asin(max(-1.0, min(1.0, v[2]))))
    lon = math.degrees(math.atan2(v[1], v[0]))
    j = min(ny - 1, max(0, int((90.0 - lat) / 180.0 * ny)))
    i = min(nx - 1, max(0, int(((lon + 180.0) % 360.0) / 360.0 * nx)))
    return j, i


def _relative_motion_cells(ny: int, nx: int, plate, crust, poles):
    """Классификация границ по относительному движению соседних плит (numpy).

    Скорость точки плиты ``v = ω × r`` (ω из полюсов), у пары соседей
    ``v_rel = v_a − v_b``; нормаль — направление a→b в касательной плоскости.
    Возвращает маски клеток: convergent, divergent, transform.
    """
    if plate is None or not poles:
        z = np.zeros((ny, nx), dtype=bool)
        return {"convergent": z, "divergent": z.copy(), "transform": z.copy()}
    jj, ii = np.mgrid[0:ny, 0:nx]
    lat = np.radians(90.0 - 180.0 * (jj + 0.5) / ny)
    lon = np.radians(-180.0 + 360.0 * (ii + 0.5) / nx)
    r = np.stack([np.cos(lat) * np.cos(lon), np.cos(lat) * np.sin(lon), np.sin(lat)])

    pole_lat = np.zeros((ny, nx)); pole_lon = np.zeros((ny, nx)); omega = np.zeros((ny, nx))
    for pid, (plat, plon, w) in poles.items():
        m = plate == pid
        pole_lat[m] = plat; pole_lon[m] = plon; omega[m] = np.radians(w)
    plat = np.radians(pole_lat); plon = np.radians(pole_lon)
    axis = np.stack([np.cos(plat) * np.cos(plon), np.cos(plat) * np.sin(plon), np.sin(plat)])
    v = omega[None, :, :] * np.cross(axis, r, axisa=0, axisb=0, axisc=0)

    conv = np.zeros((ny, nx), dtype=bool)
    div = np.zeros((ny, nx), dtype=bool)
    trans = np.zeros((ny, nx), dtype=bool)
    for dj, di in ((0, 1), (1, 0)):
        rn = _shift2(r[0], dj, di), _shift2(r[1], dj, di), _shift2(r[2], dj, di)
        pn = _shift2(plate, dj, di)
        diff = plate != pn
        if not diff.any():
            continue
        vn = (_shift2(v[0], dj, di), _shift2(v[1], dj, di), _shift2(v[2], dj, di))
        rel = [v[k] - vn[k] for k in range(3)]
        d = [rn[k] - r[k] for k in range(3)]
        radial = d[0] * r[0] + d[1] * r[1] + d[2] * r[2]
        nvec = [d[k] - radial * r[k] for k in range(3)]
        nnorm = np.sqrt(sum(c * c for c in nvec)) + 1e-12
        nvec = [c / nnorm for c in nvec]
        normal = rel[0] * nvec[0] + rel[1] * nvec[1] + rel[2] * nvec[2]
        total = np.sqrt(sum(c * c for c in rel)) + 1e-12
        tangential = np.sqrt(np.maximum(0.0, total * total - normal * normal))
        c_mask = diff & (np.abs(normal) >= 0.5 * total) & (normal > 0)
        d_mask = diff & (np.abs(normal) >= 0.5 * total) & (normal < 0)
        t_mask = diff & (np.abs(normal) < 0.5 * total)
        for k, (mask, acc) in enumerate(((c_mask, conv), (d_mask, div), (t_mask, trans))):
            acc |= mask
            acc |= _shift2(mask, -dj, -di) if (dj or di) else mask
    return {"convergent": conv, "divergent": div, "transform": trans}


def _offset_arc_lines(geom, offsets_deg):
    """Параллельные кривые (изохроны) от дуги хребта на сфере.

    Для каждой вершины дуги берётся касательная, нормаль в касательной
    плоскости и смещение на угол ``delta``: r' = normalize(cos(d)*r + sin(d)*n).
    Возвращает список линий lon/lat для всех смещений (в обе стороны).
    """
    import math as _m

    if not isinstance(geom, dict):
        return []
    gtype = geom.get("type")
    coords = geom.get("coordinates") or []
    lines = [coords] if gtype == "LineString" else (coords if gtype == "MultiLineString" else [])
    out = []
    for line in lines:
        pts = [(float(pt[0]), float(pt[1])) for pt in line
               if isinstance(pt, (list, tuple)) and len(pt) >= 2]
        if len(pts) < 2:
            continue
        units = []
        for lon, lat in pts:
            lo, la = _m.radians(lon), _m.radians(lat)
            units.append((_m.cos(la) * _m.cos(lo), _m.cos(la) * _m.sin(lo), _m.sin(la)))
        # Нормали считаем ДО смещений, по чистым векторам вершин.
        normals = []
        for k in range(len(units)):
            a = units[max(0, k - 1)]
            b = units[min(len(units) - 1, k + 1)]
            tang = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
            r = units[k]
            n = (r[1] * tang[2] - r[2] * tang[1],
                 r[2] * tang[0] - r[0] * tang[2],
                 r[0] * tang[1] - r[1] * tang[0])
            nn = _m.sqrt(n[0] ** 2 + n[1] ** 2 + n[2] ** 2)
            normals.append((n[0] / nn, n[1] / nn, n[2] / nn) if nn > 1e-12 else None)
        for delta in offsets_deg:
            for sign in (1.0, -1.0):
                dd = _m.radians(delta) * sign
                line_out = []
                for r, n in zip(units, normals):
                    if n is None:
                        continue
                    rr = (_m.cos(dd) * r[0] + _m.sin(dd) * n[0],
                          _m.cos(dd) * r[1] + _m.sin(dd) * n[1],
                          _m.cos(dd) * r[2] + _m.sin(dd) * n[2])
                    norm = _m.sqrt(rr[0] ** 2 + rr[1] ** 2 + rr[2] ** 2) or 1.0
                    rr = (rr[0] / norm, rr[1] / norm, rr[2] / norm)
                    lon = _m.degrees(_m.atan2(rr[1], rr[0]))
                    lat = _m.degrees(_m.asin(max(-1.0, min(1.0, rr[2]))))
                    line_out.append([round(lon, 4), round(lat, 4)])
                if len(line_out) >= 2:
                    out.append(line_out)
    return out
def _rasterize_typed_arcs(typed_geoms, ny: int, nx: int):
    """Однонаправленный кэш: типизированные векторные дуги -> сетка кодов границ.

    Используется ТОЛЬКО для вывода внутриплитных масок (slab_edge, island_arc,
    ophiolite, ridge/rift/fracture/suture/subduction линии и т.п.). Сетка не
    экспортируется в state и не является источником: каноничны векторные дуги
    (``typed_boundary_geoms``), кэш регенерируем. Код в клетке — максимальный
    из прошедших дуг (как раньше делала растровая классификация).
    """
    if not typed_geoms:
        return None
    code_of = {
        "MidOceanRidge": "divergent", "ContinentalRift": "divergent",
        "SubductionZone": "subduction", "IslandArc": "convergent",
        "Suture": "collision", "OrogenicBelt": "collision",
        "Transform": "transform", "FractureZone": "fracture_zone",
        "PassiveContinentalBoundary": "passive",
        "TerraneBoundary": "accretionary", "AseismicRidge": "other",
    }
    names = list(BOUNDARY_TYPE_NAMES)
    grid = np.zeros((ny, nx), dtype=np.uint8)

    def walk(a, b, code):
        x0 = (a[0] + 180.0) / 360.0 * nx
        y0 = (90.0 - a[1]) / 180.0 * ny
        x1 = (b[0] + 180.0) / 360.0 * nx
        y1 = (90.0 - b[1]) / 180.0 * ny
        dx = x1 - x0
        if abs(dx) > nx / 2.0:
            dx = dx - nx if dx > 0 else dx + nx
        dy = y1 - y0
        steps = max(1, int(round(max(abs(dx), abs(dy)) * 2)))
        for k in range(steps + 1):
            t = k / steps
            i = int((x0 + dx * t) % nx)
            j = max(0, min(ny - 1, int(y0 + dy * t)))
            if code > grid[j, i]:
                grid[j, i] = code

    for lito, entry in typed_geoms.items():
        kind = code_of.get(str(lito))
        if not kind or kind not in names:
            continue
        code = names.index(kind)
        geom = None
        if isinstance(entry, dict):
            # typed_geoms хранит геометрию напрямую ({type, coordinates}) либо
            # обёрнутой в record с ключом geometry.
            geom = entry.get("geometry") if "geometry" in entry else entry
        if not isinstance(geom, dict) or "coordinates" not in geom:
            continue
        gtype = geom.get("type")
        coords = geom.get("coordinates") or []
        lines = [coords] if gtype == "LineString" else (coords if gtype == "MultiLineString" else [])
        for line in lines:
            pts = [(float(pt[0]), float(pt[1])) for pt in line
                   if isinstance(pt, (list, tuple)) and len(pt) >= 2]
            for a, b in zip(pts, pts[1:]):
                walk(a, b, code)
    return grid


def _lithosphere_features(ny: int, nx: int, real: dict, water: Any = None) -> dict:
    """Маски литосферных особенностей (litoform) из геовходов GEN.

    Все маски — cell `[ny][nx]`, uint8, 0 = нет особенности. Источники:
    plate_id/crust_type/province_type/boundary_type и таблица плит (полюса
    Эйлера для хот-спот треков). Отсутствующие входы дают пустую маску, а не
    ошибку: набор особенностей аддитивен к прежнему каркасу.
    """
    def arr(key):
        value = real.get(key)
        if value is None:
            return None
        a = np.asarray(value)
        return a if a.shape == (ny, nx) else None

    plate = arr("plate_id")
    crust = arr("crust_type")
    prov = arr("province_type")
    bound = arr("boundary_type")
    if bound is None or not bound.any():
        # Vector-native: коды границ выводятся из типизированных дуг
        # (однонаправленный кэш только для масок; дуги каноничны).
        derived = _rasterize_typed_arcs(real.get("typed_boundary_geoms"), ny, nx)
        bound = derived if derived is not None else np.zeros((ny, nx), dtype=np.uint8)
    if crust is None:
        crust = np.full((ny, nx), 1, dtype=np.uint8)
    water_a = None
    if water is not None:
        w = np.asarray(water)
        if w.shape == (ny, nx):
            water_a = w
    poles: dict[int, tuple[float, float, float]] = {}
    for rec in real.get("plates_table") or []:
        try:
            poles[int(rec["plateId"])] = (float(rec.get("poleLat", 0.0)),
                                         float(rec.get("poleLon", 0.0)),
                                         float(rec.get("omegaDegMy", 0.0)))
        except (KeyError, TypeError, ValueError):
            continue

    zeros = np.zeros((ny, nx), dtype=np.uint8)
    jj, ii = np.mgrid[0:ny, 0:nx]
    continental = crust == CRUST_TYPE_NAMES.index("continental")
    oceanic = crust == CRUST_TYPE_NAMES.index("oceanic")
    subduction = bound == BOUNDARY_TYPE_NAMES.index("subduction")
    collision = bound == BOUNDARY_TYPE_NAMES.index("collision")
    divergent = bound == BOUNDARY_TYPE_NAMES.index("divergent")
    convergent = np.isin(bound, (BOUNDARY_TYPE_NAMES.index("convergent"),
                                 BOUNDARY_TYPE_NAMES.index("subduction"),
                                 BOUNDARY_TYPE_NAMES.index("collision")))
    out: dict[str, np.ndarray] = {}

    # контур зоны субдукции и дуга на перекрывающем краю
    out["slab_edge"] = (subduction & _neighbour_any(~subduction)).astype(np.uint8)
    out["island_arc_id"] = ((~subduction) & continental & _neighbour_any(subduction)).astype(np.uint8)
    # офсет океанической коры у коллизии (обдукция как прокси)
    out["ophiolite_id"] = (oceanic & _neighbour_any(collision)).astype(np.uint8)
    # подводная продолженная континентальная кора (шельф)
    # шельф: континентальная кора под водой; дилатируем на 2 клетки в океан,
    # чтобы полка выглядела как настоящая (не тонкая линия у берега).
    shelf = (continental & (water_a > 0)) if water_a is not None else np.zeros((ny, nx), dtype=bool)
    for _ in range(2):
        dil = np.zeros((ny, nx), dtype=bool)
        for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            shifted = np.roll(shelf, di, axis=1)
            if dj == 1:
                shifted = np.vstack([shifted[1:], shifted[-1:]])
            elif dj == -1:
                shifted = np.vstack([shifted[:1], shifted[:-1]])
            dil |= shifted
        shelf = shelf | (dil & (water_a > 0) if water_a is not None else dil)
    out["extended_continental_crust"] = shelf.astype(np.uint8)
    # асейсмический хребет = дивергентная граница
    out["aseismic_ridge"] = divergent.astype(np.uint8)
    # типизированные линейные границы (vector-first V2): из них строятся
    # векторные LineString/ленты для панелей хребта, рифта, разлома, шва, субдукции.
    fracture = bound == BOUNDARY_TYPE_NAMES.index("fracture_zone")
    out["mid_ocean_ridge"] = (divergent & oceanic).astype(np.uint8)
    out["continental_rift"] = (divergent & continental).astype(np.uint8)
    out["fracture_zone_line"] = fracture.astype(np.uint8)
    out["suture_line"] = collision.astype(np.uint8)
    out["subduction_line"] = subduction.astype(np.uint8)
    # террейны: провинция terrane, островные дуги и кора у коллизии (аккреция)
    terrane = (prov == PROVINCE_TYPE_NAMES.index("terrane")) if prov is not None \
        else np.zeros((ny, nx), dtype=bool)
    # Кратон - стабильная внутренность континентальной плиты: континентальная
    # кора, удалённая от любых границ (2 клетки). Раньше «кратон» совпадал с
    # «вся континентальная кора» (province_type=1 по типу коры) и заливал
    # полкарты одним полигоном.
    near_boundary = bound > 0
    for _ in range(2):
        near_boundary = near_boundary | _neighbour_any(near_boundary)
    out["craton_province_id"] = (continental & ~near_boundary).astype(np.uint8)
    terrane = terrane | (out["island_arc_id"] > 0) | (continental & _neighbour_any(collision))
    out["terrane_id"] = terrane.astype(np.uint8)
    out["terrane_boundary"] = (terrane & _neighbour_any(~terrane)).astype(np.uint8)
    # переходная кора: континентальная клетка у океанической (окраина континента)
    out["transitional_crust"] = (continental & _neighbour_any(oceanic)).astype(np.uint8)
    # Разломы - из производной сетки кодов границ (векторных дуг).
    out["fault_mask"] = bound.astype(np.uint8)
    # Берег - клетки на стыке воды и суши.
    if water_a is not None:
        is_water = water_a > 0
        out["coastline"] = (is_water & _neighbour_any(~is_water)).astype(np.uint8)
    else:
        out["coastline"] = zeros
    # Изохроны - кромки полос возраста коры (перепад возраста с соседом).
    age_s = arr("crust_age_s")
    if age_s is not None and age_s.size:
        age_f = age_s.astype(float)
        edge = np.zeros((ny, nx), dtype=bool)
        for dj, di in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            shifted = np.roll(age_f, di, axis=1)
            if dj == 1:
                shifted = np.vstack([shifted[1:], shifted[-1:]])
            elif dj == -1:
                shifted = np.vstack([shifted[:1], shifted[:-1]])
            edge |= np.abs(age_f - shifted) > 0.0
        out["isochron"] = edge.astype(np.uint8)
    else:
        out["isochron"] = zeros

    # классификация границ по относительному движению плит (полюса из таблицы)
    rel = _relative_motion_cells(ny, nx, plate, crust, poles)
    out["transform_boundary"] = rel["transform"].astype(np.uint8)
    out["orogenic_belt"] = (rel["convergent"] & continental & _neighbour_any(continental)).astype(np.uint8)
    # пассивная окраина: континент у океана без активного сближения
    out["passive_margin"] = (continental & _neighbour_any(oceanic) & ~rel["convergent"]).astype(np.uint8)

    # вулканы: детерминированная выборка на конвергентных границах
    roll = np.abs(_mix2(ii, jj, 7)) % 100
    # Изолированные вулканы: кандидат (roll < 25) остаётся, только если он
    # локальный минимум roll среди соседей - иначе граница превращалась в
    # сплошную линию точек.
    volc_cand = convergent & (roll < 25)
    neigh_min = np.full((ny, nx), 255.0)
    for dj in (-1, 0, 1):
        for di in (-1, 0, 1):
            if dj == 0 and di == 0:
                continue
            shifted = np.roll(roll, di, axis=1)
            if dj == 1:
                shifted = np.vstack([shifted[1:], shifted[-1:]])
            elif dj == -1:
                shifted = np.vstack([shifted[:1], shifted[:-1]])
            neigh_min = np.minimum(neigh_min, shifted)
    volc = volc_cand & (roll <= neigh_min)
    volcano_id = np.zeros((ny, nx), dtype=np.uint8)
    volcano_id[volc] = (np.arange(1, int(volc.sum()) + 1) % 255 + 1).astype(np.uint8)
    out["volcano_id"] = volcano_id
    # плутоны: соседи вулканов в континентальной коре
    pluton = _neighbour_any(volc) & continental
    pluton_id = np.zeros((ny, nx), dtype=np.uint8)
    pluton_id[pluton] = 1
    out["pluton_id"] = pluton_id

    # крупная магматическая провинция: плотное пятно вулканизма
    lip = zeros.copy()
    volc_count = int(volc.sum())
    if volc_count >= 4:
        density = np.zeros((ny, nx), dtype=np.int32)
        for dj in range(-2, 3):
            for di in range(-2, 3):
                density = density + _shift2(volc.astype(np.int32), dj, di)
        cj, ci = np.unravel_index(int(np.argmax(density)), density.shape)
        for dj in range(-3, 4):
            for di in range(-3, 4):
                if dj * dj + di * di <= 9:
                    j2 = cj + dj
                    if 0 <= j2 < ny:
                        lip[j2, (ci + di) % nx] = 1
    out["large_igneous_province_id"] = lip

    # хот-споты: K точек по хэшу + трек назад по движению плиты
    hotspot = zeros.copy()
    trail = zeros.copy()
    seamount = zeros.copy()
    k_count = 3
    terrane_age_my = 10.0
    for k in range(k_count):
        flat = int(np.abs(_mix2(k, 17, 99)) % (ny * nx))
        j, i = divmod(flat, nx)
        hotspot[j, i] = (k + 1) % 255
        pos_u = _unit_ll(90.0 - 180.0 * (j + 0.5) / ny, -180.0 + 360.0 * (i + 0.5) / nx)
        for _step in range(6):
            cj, ci = _cell_of_unit(pos_u, ny, nx)
            pid = int(plate[cj, ci]) if plate is not None else 1
            pole = poles.get(pid)
            if pole is None or abs(pole[2]) < 1e-9:
                break
            axis = _unit_ll(pole[0], pole[1])
            # трек остаётся позади плиты: вращаем назад
            pos_u = _rotate_unit(pos_u, axis, -math.radians(pole[2] * terrane_age_my))
            tj, ti = _cell_of_unit(pos_u, ny, nx)
            trail[tj, ti] = (k + 1) % 255
            if water_a is not None and water_a[tj, ti] > 0:
                seamount[tj, ti] = (k + 1) % 255
    out["hot_spot_id"] = hotspot
    out["hot_spot_trail_id"] = trail
    out["seamount_id"] = seamount
    return {f"lithosphere.{name}": _geo_field(
        kind="mask", units="code", data=grid.tolist(), tier="should",
        producer="lithosphere.features@0.1.0", legend={"0": "none"})
        for name, grid in out.items()}


def build_geology_scaffold(*, ny: int, nx: int, water: Any = None,
                           real: dict[str, Any] | None = None) -> dict[str, dict[str, dict]]:
    """Геополя `t=0`: реальные входы GEN, где они есть, иначе валидный каркас [Г].

    Все растровые поля — cell `[ny][nx]`; таблицы пустые или содержат по одному
    placeholder-объекту, чтобы ссылки `*Id` разрешались (G5). `real` — результат
    `_plate_geo_inputs`/`_hydro_geo_inputs`; отсутствующие ключи оставляют
    прежние заглушки, поэтому старые вызовы и тесты не ломаются.
    Контрактные ID/слои — geology-data-contract.md §4/§5.
    """
    real = real or {}
    def g(key: str, default: Any) -> Any:
        return _grid_or(real.get(key), default)

    crust = np.full((ny, nx), 1, dtype=np.uint8)  # 1 = continental (default)
    if water is not None:
        w = np.asarray(water)
        if w.shape == (ny, nx):
            crust = np.where(w > 0, 0, 1).astype(np.uint8)  # 0 = oceanic
    u8_zero = _geo_grid(ny, nx, 0, np.uint8)
    u64_zero = _geo_grid(ny, nx, GEO_TIME_ZERO, np.uint64)
    f32_zero = _geo_grid(ny, nx, 0.0, np.float32)
    heat = _geo_grid(ny, nx, 0.09, np.float32)  # базовый geothermal proxy

    plates_table = real.get("plates_table")
    plate_legend = ({"0": "unassigned"}
                    | {str(r["plateId"]): str(r.get("crust", "unknown"))
                       for r in plates_table}) if plates_table else {
        "0": "unassigned", "1": "single global plate (placeholder)"}
    faults_table = real.get("faults_table", [])
    if not plates_table:
        plates_table = [{
            "recordId": "plate:1", "recordSchema": GEO_RECORD_SCHEMA, "type": "plate",
            "plateId": 1, "crust": "continental",
            "poleLat": 0.0, "poleLon": 0.0, "omegaDegMy": 0.0,
            "crustAgeS": GEO_TIME_ZERO, "ageUnit": GEO_TIME_UNITS,
            "proxy": True, "source": "generated", "producer": "lithosphere.plates@0.1.0",
        }]
    river_network = real.get("river_network", [])
    lakes_table = real.get("lakes_table", [])
    features = _lithosphere_features(ny, nx, real, water)

    # V1/V3/C2a (vector-first + offline ETL): векторные представления для хранения
    # в state и прямого рендера просмотрщиком. Контуры плит — outline_records.
    # Внутриплитные источники (13 типов B4/B4b) строятся через сохраняемую offline
    # ETL-векторизацию intraplate_sources с provenance etl:mask-vectorize@1.0.0,
    # а не инлайн mask_grid_to_points/geometry proxy в record-builder. Межплитные
    # motion-дуги (ridge/rift/subduction/suture/transform/fracture) и typed_geoms
    # остаются на Эйлеровом пути vector_records_from_features /
    # derive_boundaries_from_outlines и через intraplate ETL НЕ проходят. Сбой
    # векторизации не ломает растровый генератор, НО логируется с контекстом
    # источника (не молча проглатывается: иначе state выглядит зелёным без
    # векторных записей).
    outline_records: list = []
    feature_records: list = []
    try:
        from . import vector_features as _vf
        from . import intraplate_sources as _etl  # one-way: etl -> vf (без цикла)

        outline_records = _vf.outline_records(real.get("plate_outlines"))
        typed_overrides = real.get("typed_boundary_geoms") or {}

        # Basin — отдельный hydro-вход: basin_id не входит в _lithosphere_features.
        # Бинаризуем id-сетку в маску 0/1 (как прежний инлайн-путь), чтобы ETL
        # контурировал заливку бассейна, а не интерполировал коды бассейнов. Если
        # бассейнов нет (плейсхолдер u8_zero) — передаём None: ETL честно отметит
        # basin в notSupplied и не создаст запись (старый guard тоже молча пропускал).
        basin_grid_in = None
        try:
            basin_raw = g("basin_id", u8_zero)
            basin_arr = np.asarray(basin_raw)
            if basin_arr.size and (basin_arr > 0).any():
                basin_grid_in = (basin_arr > 0).astype(np.uint8).tolist()
        except (TypeError, ValueError):
            _LOG.warning(
                "build_geology_scaffold: basin_id grid normalization failed "
                "(ny=%d, nx=%d); skipping basin ETL input",
                ny, nx, exc_info=True)
            basin_grid_in = None

        # C2a: offline ETL внутриплитных масок -> сохраняемые vector records.
        # ETL — приоритетный источник для 12 lithosphere-полей + basin; тонкие
        # не-конвертируемые фринжи ETL честно пропускает (report.skipped), без
        # фейковых полигонов. Диагностика report (skipped/notSupplied/remainder)
        # в state не персистится — контракт state и таблиц не меняем; остатки
        # передаются лиду в отчёте субагента.
        etl_report = _etl.run_intraplate_etl(
            features, ny, nx, basin_grid=basin_grid_in)
        etl_records: list = list(etl_report.get("records") or [])

        # Generic нижний слой: motion-дуги по typed_geoms (line — только override,
        # без растрового отката) и вне-B4 полигональные proxy (hot_spot_trail,
        # aseismic_ridge, terrane_boundary, transform_boundary, orogenic_belt).
        # ETL-поля исключаем на уровне выбора (exclude_field_ids), чтобы не было
        # двойных записей по тем же fieldId/recordId (общий feat:<short>).
        # vector_features остаётся нижним слоем и НЕ импортирует intraplate_sources.
        etl_owned_field_ids = set(_etl.INTRAPLATE_FIELD_IDS)
        proxy_records = _vf.vector_records_from_features(
            features, ny, nx, overrides=typed_overrides,
            exclude_field_ids=etl_owned_field_ids)

        # Финальный защитный дедуп: ETL-записи приоритетны; proxy не должен
        # повторять тот же fieldId / litoform / recordId. exclude уже убирает
        # реестр ETL (12 feature + basin), но фильтруем и по фактически выданным
        # ETL-записям — защита от дрейфа реестра/имён. Motion-дуги (Transform,
        # ridge/rift/subduction/suture/fracture) сюда не попадают: их нет в
        # ETL-записях и в INTRAPLATE_FIELD_IDS, поэтому typed/proxy записи
        # межплитных границ сохраняются без изменений.
        seen_fields: set = set()
        seen_lito: set = set()
        seen_rids: set = set()
        for rec in etl_records:
            props = rec.get("properties") or {}
            if props.get("fieldId"):
                seen_fields.add(props["fieldId"])
            if props.get("litoform"):
                seen_lito.add(props["litoform"])
            if rec.get("recordId"):
                seen_rids.add(rec["recordId"])

        def _duplicates_etl(rec: dict) -> bool:
            props = rec.get("properties") or {}
            fid = props.get("fieldId")
            lito = props.get("litoform")
            rid = rec.get("recordId")
            if fid and (fid in etl_owned_field_ids or fid in seen_fields):
                return True
            if lito and lito in seen_lito:
                return True
            if rid and rid in seen_rids:
                return True
            return False

        proxy_kept = [r for r in proxy_records if not _duplicates_etl(r)]
        feature_records = etl_records + proxy_kept
    except Exception:  # защитный контур: векторный слой не роняет растровый генератор
        _LOG.error(
            "build_geology_scaffold: vector/ETL layer failed "
            "(ny=%d, nx=%d); state continues with empty vector records",
            ny, nx, exc_info=True)
        outline_records, feature_records = [], []

    return {
        "static": {
            "lithosphere.plate_id": _geo_field(
                kind="mask", units="code", data=g("plate_id", _geo_grid(ny, nx, 1, np.uint8)),
                tier="must", producer="lithosphere.plates@0.1.0",
                legend=plate_legend),
            "lithosphere.crust_type": _geo_field(
                kind="mask", units="code", data=g("crust_type", crust.tolist()), tier="must",
                producer="lithosphere.plates@0.1.0",
                legend=_geo_legend(CRUST_TYPE_NAMES)),
            "lithosphere.crust_age_s": _geo_field(
                kind="scalar", units=GEO_TIME_UNITS, data=g("crust_age_s", u64_zero), tier="must",
                producer="lithosphere.plates@0.1.0", dtype=GEO_TIME_DTYPE,
                zero=GEO_TIME_ZERO,
                note="uint64 geological epoch seconds; round(Plate.age*AGE_SCALE_S); 0=no data; NOT Ma; NOT dtSeconds"),
            "lithosphere.province_type": _geo_field(
                kind="mask", units="code", data=g("province_type", u8_zero), tier="should",
                producer="lithosphere.plates@0.1.0",
                legend=_geo_legend(PROVINCE_TYPE_NAMES)),
            "lithosphere.plates": _geo_field(
                kind="table", units="1", data=plates_table, tier="must",
                producer="lithosphere.plates@0.1.0", recordSchema=GEO_RECORD_SCHEMA,
                appendOnly=False),
            "lithosphere.basin_id": _geo_field(
                kind="mask", units="code", data=g("basin_id", u8_zero), tier="must",
                producer="lithosphere.basins@0.1.0", legend={"0": "no basin"}),
            "lithosphere.basin_type": _geo_field(
                kind="mask", units="code", data=g("basin_type", u8_zero), tier="must",
                producer="lithosphere.basins@0.1.0",
                legend=_geo_legend(BASIN_TYPE_NAMES)),
            "lithosphere.fault_id": _geo_field(
                kind="mask", units="code", data=g("fault_id", u8_zero), tier="must",
                producer="lithosphere.faults@0.2.0", legend={"0": "no fault"},
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
            "lithosphere.fault_type": _geo_field(
                kind="mask", units="code", data=g("fault_type", u8_zero), tier="must",
                producer="lithosphere.faults@0.2.0",
                legend=_geo_legend(FAULT_TYPE_NAMES),
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
            "hydrosphere.river_mask": _geo_field(
                kind="mask", units="code", data=g("river_mask", u8_zero), tier="must",
                producer="hydrosphere.rivers@0.2.0", legend={"0": "no river", "1": "river"},
                cache="derived-regenerable", derivedFrom="hydrosphere.river_network"),
            "hydrosphere.river_width_m": _geo_field(
                kind="scalar", units="m", data=g("river_width_m", f32_zero), tier="must",
                producer="hydrosphere.rivers@0.2.0",
                cache="derived-regenerable", derivedFrom="hydrosphere.river_network"),
            "hydrosphere.lake_id": _geo_field(
                kind="mask", units="code", data=g("lake_id", u8_zero), tier="must",
                producer="hydrosphere.lakes@0.2.0", legend={"0": "no lake"},
                cache="derived-regenerable", derivedFrom="hydrosphere.lakes"),
            "hydrosphere.lakes": _geo_field(
                kind="table", units="1", data=lakes_table, tier="must", proxy=False,
                producer="hydrosphere.lakes@0.1.0",
                recordSchema=VECTOR_FEATURE_SCHEMA, appendOnly=False),
            "hydrosphere.river_network": _geo_field(
                kind="table", units="1", data=river_network, tier="must", proxy=False,
                producer="hydrosphere.rivers@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=False),
            "lithosphere.boundaries": _geo_field(
                kind="table", units="1", data=[], tier="must", proxy=False,
                producer="lithosphere.boundaries@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=False),
            "lithosphere.faults": _geo_field(
                kind="table", units="1", data=faults_table, tier="must", proxy=False,
                producer="lithosphere.faults@0.1.0",
                recordSchema=GEO_RECORD_SCHEMA, appendOnly=False),
            **features,
            "lithosphere.plate_outlines": _geo_field(
                kind="table", units="1", data=outline_records, tier="should", proxy=True,
                producer="lithosphere.plates@0.2.0",
                recordSchema="planet.geology/vector-feature/1", appendOnly=False),
            "lithosphere.vector_features": _geo_field(
                kind="table", units="1", data=feature_records, tier="should", proxy=True,
                producer="lithosphere.features@0.2.0",
                recordSchema="planet.geology/vector-feature/1", appendOnly=False),
        },
        "initial": {
            "lithosphere.sediment_thickness_m": _geo_field(
                kind="scalar", units="m", data=g("sediment_thickness_m", f32_zero), tier="must",
                producer="lithosphere.basins@0.1.0"),
            "lithosphere.basin_subsidence_rate_mm_yr": _geo_field(
                kind="scalar", units="mm/year", data=f32_zero, tier="must",
                producer="lithosphere.basins@0.1.0"),
            "lithosphere.fault_slip_rate_mm_yr": _geo_field(
                kind="scalar", units="mm/year", data=g("fault_slip_rate", f32_zero), tier="must",
                producer="lithosphere.faults@0.2.0",
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
            "energy.heat_flow_wm2": _geo_field(
                kind="scalar", units="W/m2", data=heat, tier="must",
                producer="energy.heat_flow@0.1.0"),
            "hydrosphere.lake_level_m": _geo_field(
                kind="scalar", units="m", data=g("lake_level_m", f32_zero), tier="must",
                producer="hydrosphere.lakes@0.2.0", proxy=False,
                cache="derived-regenerable", derivedFrom="hydrosphere.lakes"),
            "hydrosphere.river_discharge_m3s": _geo_field(
                kind="scalar", units="m3/s", data=g("river_discharge_m3s", f32_zero), tier="should",
                producer="hydrosphere.rivers@0.2.0",
                cache="derived-regenerable", derivedFrom="hydrosphere.river_network"),
            "hydrosphere.river_depth_m": _geo_field(
                kind="scalar", units="m", data=g("river_depth_m", f32_zero), tier="should",
                producer="hydrosphere.rivers@0.2.0",
                cache="derived-regenerable", derivedFrom="hydrosphere.river_network"),
        },
        "diagnostic": {
            "lithosphere.boundary_type": _geo_field(
                kind="mask", units="code", data=g("boundary_type", u8_zero), tier="must",
                producer="lithosphere.boundaries@0.2.0",
                legend=_geo_legend(BOUNDARY_TYPE_NAMES),
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
            "lithosphere.strain_rate": _geo_field(
                kind="scalar", units="1/s", data=g("strain_rate", f32_zero), tier="must",
                producer="lithosphere.boundaries@0.2.0",
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
            "lithosphere.fault_density": _geo_field(
                kind="scalar", units="km/km2", data=g("fault_density", f32_zero), tier="must",
                producer="lithosphere.faults@0.2.0",
                cache="derived-regenerable", derivedFrom="lithosphere.vector_features"),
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
            # Канонический контейнер ссылки на историю плит (G1V1/G8): только field+record contract,
            # без grid-scaffold ключей (layout/proxy/interpolation) и без import-summary на поле.
            "lithosphere.plate_history_ref": {
                "kind": "table",
                "units": "1",
                "source": "imported",
                "appendOnly": True,
                "recordSchema": GEO_RECORD_SCHEMA,
                "tier": "must",
                "data": [],
            },
        },
    }


def _arr2(a: Any) -> list:
    if isinstance(a, np.ndarray):
        return a.tolist()
    if isinstance(a, list):
        return a
    return list(a)


def _f32_grid(field2d: Any) -> list[list[float]]:
    return _f32_grid_2d(field2d)


def _classify_field(climate: dict, key: str):
    """Поле CLASSIFY (koppen/biome_id) из конвейера климата или None."""
    cls = climate.get("classify") if isinstance(climate, dict) else None
    if not isinstance(cls, dict):
        return None
    value = cls.get(key)
    return np.asarray(value) if value is not None else None


def _koppen_legend(climate: dict) -> dict:
    """Легенда кодов Кёппена: код -> строка (Af, Cfb, ...)."""
    field = _classify_field(climate, "koppen")
    if field is None:
        return {}
    from .climate.classify import koppen_str
    codes = sorted({int(c) for c in np.unique(field)})
    return {str(code): koppen_str(code) for code in codes}


def _u8_grid(field2d: Any) -> list[list[int]]:
    arr = np.asarray(field2d)
    if arr.ndim != 2:
        raise ValueError(
            f"state_export: маска должна быть 2D, получено {arr.shape}")
    return [[int(x) for x in row] for row in arr]


def _nonempty(v: Any) -> Any:
    if v is None:
        return None
    if isinstance(v, np.ndarray):
        return v if v.size > 0 else None
    if isinstance(v, list):
        return v if len(v) > 0 else None
    return v


def _f32_grid_2d(value: Any) -> list[list[float]]:
    """2D-массив (ndarray или список строк) → [[float32]] для срезов state.

    NaN/inf в срезе — ValueError (как в field_export `_to_grid`): срез с
    нечисловыми значениями не пишется в state молча.
    """
    arr = np.asarray(value, dtype=float)
    if arr.ndim != 2:
        raise ValueError(
            f"state_export: срез должен быть 2D, получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError("state_export: срез содержит NaN/inf")
    return [[float(x) for x in row] for row in arr.astype(np.float32)]


def build_t0_state(*, seed: int, epoch: str, params: Any, field: list[list[float]],
                   climate: dict[str, Any], report: dict[str, Any],
                   mask: list[list[int]] | None = None,
                   plates: Any = None, lakes: Any = None, rivers: Any = None,
                   labels: Any = None) -> dict[str, Any]:
    """Build minimal planet.state/1 snapshot (t=0) from generation outputs.

    Stores compact but explicit initial/diagnostic layers needed by SIM-0 bootstrap.
    Heavy layers can also be exported as planet.field/1; this state focuses on
    simulation-relevant initial conditions.

    W2-GEN: `plates`/`labels` (plates.py + field.py geo-карта) и `lakes`/`rivers`/
    `mask` (hydro.py) — опциональные реальные входы GEN. Без них сохраняются
    прежние валидные заглушки, поэтому старые вызовы остаются совместимыми.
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

    def _ice_grid(value: Any, *, dtype: Any, name: str) -> np.ndarray:
        arr = np.asarray(value)
        if arr.ndim == 1:
            # Mesh/flat form (N,): accept as-is; reshape to (ny,nx) when it matches the grid.
            if ny > 0 and nx > 0 and arr.size == ny * nx:
                arr = arr.reshape(ny, nx)
            else:
                arr = arr.astype(dtype)
                if not np.all(np.isfinite(arr.astype(float))):
                    raise ValueError(f"state_export: {name} содержит NaN/inf")
                return arr
        if arr.ndim != 2:
            raise ValueError(f"state_export: {name} должна быть 2D или 1D, получено {arr.shape}")
        if ny > 0 and nx > 0 and arr.shape != (ny, nx):
            raise ValueError(f"state_export: {name} имеет форму {arr.shape}, ожидается ({ny}, {nx}) или ({ny * nx},)")
        arr = arr.astype(dtype)
        if not np.all(np.isfinite(arr.astype(float))):
            raise ValueError(f"state_export: {name} содержит NaN/inf")
        return arr

    def _ice_data(arr: np.ndarray) -> list:
        if arr.ndim == 1:
            if np.issubdtype(arr.dtype, np.integer):
                return [int(x) for x in arr]
            return [float(x) for x in arr.astype(np.float32)]
        if np.issubdtype(arr.dtype, np.integer):
            return _u8_grid(arr)
        return _f32_grid(arr)

    sea_ice = None
    sea_ice_proxy = True
    ice_bridge_mask = None
    flow_mask = None
    ice_source = climate.get("ice") if isinstance(climate.get("ice"), dict) else None
    if ice_source is not None and _nonempty(ice_source.get("ice_fraction_annual")) is not None:
        ice_frac = _ice_grid(ice_source.get("ice_fraction_annual"), dtype=np.float32, name="ice.ice_fraction_annual")
        ice_frac = np.clip(ice_frac.astype(np.float32), 0.0, 1.0)
        sea_ice = ice_frac
        sea_ice_proxy = False
        if _nonempty(ice_source.get("ice_bridge_mask_annual")) is not None:
            ice_bridge = _ice_grid(ice_source.get("ice_bridge_mask_annual"), dtype=np.uint8, name="ice.ice_bridge_mask_annual")
            ice_bridge_mask = (np.asarray(ice_bridge) > 0).astype(np.uint8)
        if _nonempty(ice_source.get("flow_mask_annual")) is not None:
            flow = _ice_grid(ice_source.get("flow_mask_annual"), dtype=np.uint8, name="ice.flow_mask_annual")
            flow_mask = (np.asarray(flow) > 0).astype(np.uint8)

    snow_swe = None
    # MVP proxies (explicitly marked as proxy in metadata): derive from annual T.
    if t_annual is not None:
        t = np.asarray(t_annual, dtype=np.float32)
        if sea_ice is None:
            sea_ice = np.where(np.asarray(water) > 0, np.clip((-2.0 - t) / 10.0, 0.0, 1.0), 0.0).astype(np.float32)
            sea_ice_proxy = True
        snow_swe = np.where(np.asarray(water) > 0, 0.0, np.clip((-t) / 20.0, 0.0, 1.0) * 0.05).astype(np.float32)
    soil = None
    if p_ann is not None and e_ann is not None:
        p = np.asarray(p_ann, dtype=np.float32)
        e = np.asarray(e_ann, dtype=np.float32)
        soil = np.clip((p - e) / 2000.0 + 0.25, 0.0, 1.0).astype(np.float32) * 0.2

    mesh_info = None
    if climate.get("mesh_mode") == "polygon":
        # T12: источник — полигональный меш (скомпилированные срезы
        # mesh_map_report; срезы остаются на сетке nx×ny, nearest-center).
        _md = (climate.get("diagnostics") or {}).get("mesh") or {}
        mesh_info = {"mode": "polygon",
                     "schema": _md.get("schema", "planet.climate-mesh/1"),
                     "nCells": int(_md.get("nCells", 0)),
                     "nEdges": int(_md.get("nEdges", 0)),
                     "freq": _md.get("freq"),
                     "refineLevels": _md.get("refineLevels"),
                     "projection": "nearest-center"}
    elif isinstance(climate.get("mesh"), dict):
        mesh_info = dict(climate["mesh"])
    grid_block = {
        "nx": int(climate.get("grid", [nx, ny])[0]),
        "ny": int(climate.get("grid", [nx, ny])[1]),
        "originLon": -180.0,
        "originLat": 90.0,
        "cellLonDeg": 360.0 / max(1, int(climate.get("grid", [nx, ny])[0])),
        "cellLatDeg": 180.0 / max(1, int(climate.get("grid", [nx, ny])[1])),
    }
    if mesh_info is not None:
        # T12: срезы planet.state/1 и planet.field/1 остаются на регулярной
        # сетке (nx×ny, nearest-center проекция полей Mesh), а источник —
        # полигональный меш; ссылка на источник фиксируется в state.grid.mesh.
        grid_block["mesh"] = mesh_info
    meta = {
            "seed": f"{int(seed):#x}",
            "epoch": epoch,
            "t": 0,
            "dtSeconds": 86400,
            "timeUnit": "day",
            "producer": "planetgen",
            "pipelineVersion": str(climate.get("version")),
        }
    # V06/m6: экспортируем orbit-диагностику в meta, если pipeline её вычислил.
    # Контракт planet.orbit/1 использует camelCase-ключи; старые payload могли
    # содержать snake_case (period_days/obliquity_deg/perihelion_longitude_deg/
    # s0_wm2) — читаем их как fallback. Отсутствующие ключи не подставляем нулями.
    orbit = climate.get("orbit") if isinstance(climate, dict) else None
    if isinstance(orbit, dict):
        orbit_meta = {"schema": "planet.orbit/1"}
        # camelCase-ключи контракта planet.orbit/1.
        camel_keys = ("eccentricity", "obliquityDeg", "perihelionLongitudeDeg",
                      "periodDays", "solarConstantWm2", "months",
                      "monthBoundariesDays", "monthWeights", "timeWeighted")
        # fallback: прежние snake_case -> camelCase.
        snake_fallback = {
            "obliquityDeg": "obliquity_deg",
            "perihelionLongitudeDeg": "perihelion_longitude_deg",
            "periodDays": "period_days",
            "solarConstantWm2": "s0_wm2",
        }
        for key in camel_keys:
            if key in orbit:
                raw = orbit.get(key)
            elif key in snake_fallback and snake_fallback[key] in orbit:
                raw = orbit.get(snake_fallback[key])
            else:
                continue
            if key in ("monthBoundariesDays", "monthWeights"):
                if raw is None:
                    continue
                orbit_meta[key] = [float(x) for x in (list(raw) if not isinstance(raw, (str, bytes)) else [raw])]
            elif key == "months":
                if raw is None:
                    continue
                orbit_meta[key] = int(raw)
            elif key == "timeWeighted":
                if raw is None:
                    continue
                orbit_meta[key] = bool(raw)
            else:
                if raw is None:
                    continue
                orbit_meta[key] = float(raw)
        meta["orbit"] = orbit_meta
    state = {
        "schema": SCHEMA,
        "meta": meta,
        "grid": grid_block,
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
                "cryosphere.sea_ice_fraction": {"kind": "scalar", "units": "1", "data": _ice_data(sea_ice) if sea_ice is not None else [], "proxy": bool(sea_ice_proxy)},
                **({
                    "cryosphere.ice_bridge_mask": {"kind": "mask", "units": "1", "data": _ice_data(ice_bridge_mask), "proxy": False, "source": "generated"}
                } if ice_bridge_mask is not None else {}),
                **({
                    "cryosphere.flow_mask": {"kind": "mask", "units": "1", "data": _ice_data(flow_mask), "proxy": False, "source": "generated"}
                } if flow_mask is not None else {}),
                "cryosphere.snow_swe_m": {"kind": "scalar", "units": "m", "data": _f32_grid(snow_swe) if snow_swe is not None else [], "proxy": True},
                "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": _f32_grid(soil) if soil is not None else [], "proxy": True},
            },
            "diagnostic": {
                # Кёппен и биом из стадии CLASSIFY конвейера климата (§7.8): карта климата
                # планеты, на которую опираются L2-планы и генератор мира.
                "climate.koppen": {
                    "kind": "mask", "units": "code", "source": "generated",
                    "data": _u8_grid(_classify_field(climate, "koppen")) if _classify_field(climate, "koppen") is not None else [],
                    "legend": _koppen_legend(climate),
                    "proxy": False,
                },
                "climate.biome_id": {
                    "kind": "mask", "units": "code", "source": "generated",
                    "data": _u8_grid(_classify_field(climate, "biome_id")) if _classify_field(climate, "biome_id") is not None else [],
                    "proxy": False,
                },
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
    # W1-G1V1/W2-GEN: аддитивные геополя (Q1) по контрактным ID из T2 §4/§5.
    # Реальные прокси из plates/field/hydro, где входы есть; иначе валидные
    # заглушки. cell-сетка [ny][nx], tier, units, proxy/provenance,
    # пустые append-only таблицы event/history.
    real_geo = _plate_geo_inputs(plates=plates, labels=labels,
                                 ny=ny, nx=nx, params=params)
    real_geo.update(_hydro_geo_inputs(lakes=lakes, rivers=rivers, mask=mask,
                                      ny=ny, nx=nx, params=params))
    for layer_name, fields in build_geology_scaffold(
            ny=ny, nx=nx, water=water, real=real_geo).items():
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
        "ageScaleSeconds": AGE_SCALE_S,
        "note": ("geological epoch seconds; not Ma; independent of meta.dtSeconds; "
                 "crust_age_s = round(Plate.age * AGE_SCALE_S), AGE_SCALE_S=[Г] 1 Ga in s"),
    }
    # [А] Q3/Q6/Q7/G7: явная пометка, откуда пришли реальные поля, а не заглушки.
    provenance["geoInputs"] = {
        "plates": bool(plates) or bool(labels is not None),
        "plateLabels": labels is not None,
        "lakes": bool(lakes),
        "rivers": bool(rivers),
        "lakeMask": mask is not None,
        "boundaries": "field.PlateMotion/_boundary_kind via plate seeds",
        "ageScale": "AGE_SCALE_S=[Г]; 1 Ga = 31557600000000000 s",
        "resources": "extensible scaffold; enum contains other/unknown [А] Q5",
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
    # Потоковая запись: состояние на 1440×720 весит >1,5 ГБ, и один вызов
    # write() с целой строкой по UNC-пути падает с OSError [Errno 22].
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(state, fh, ensure_ascii=False, indent=2)
        fh.write("\n")
