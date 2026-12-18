"""Внешние карты: входные документы карт с режимами strict / soft / seed.

Решение владельца [А]: всё, что можно назвать «картой» (высота, тектоника,
рельеф, океан, гидрология, климат, литосферные особенности), задаётся через
параметр. На нашей стороне — только чтение внешнего документа; пишем мы лишь
свои форматы (state/field/plan).

Режимы (одинаковы для всех карт):
    strict  — догенерации нет: карта должна покрывать все клетки, результат = карта;
    soft    — исходная карта не меняется: клетки карты сохраняются, пустые
              (null) клетки догенерируются генератором;
    seed    — карта берётся за основу и может изменяться, но не сильнее
              max_delta (числовая карта: абсолютный предел в единицах поля;
              категориальная: доля клеток 0..1, которые разрешено поменять).

Спецификация на командной строке: ``KIND=PATH[:MODE[:MAX_DELTA]]``.

Формат файла карты (JSON): сетка ``[ny][nx]`` значений; допустимы обёртки
``planet.field/1`` (``data.v`` / ``data``) и ``{"kind":"grid","values":[...]}``.
``null`` означает «значения нет» (см. режимы).
"""
from __future__ import annotations

import hashlib
import json
import math
from dataclasses import dataclass
from pathlib import Path
from typing import Any

MODES = frozenset({"strict", "soft", "seed"})
DEFAULT_MODE = "soft"


class ExternalMapError(ValueError):
    """Ошибка спецификации или данных внешней карты."""


@dataclass(frozen=True)
class MapOverride:
    kind: str
    path: str
    mode: str = DEFAULT_MODE
    max_delta: float | None = None


# Реестр целей: вид карты -> куда она ложится.
#   valueKind: numeric | categorical
#   role:      elevation (ранний вход в расчёт) | state (слой состояния)
#   layer/field: целевое поле planet.state/1 для role=state
MAP_TARGETS: dict[str, dict[str, Any]] = {}


def register_target(kind: str, *, valueKind: str, role: str,
                    layer: str | None = None, field: str | None = None,
                    source: str = "") -> None:
    """Зарегистрировать вид карты. Повторная регистрация того же вида запрещена."""
    if kind in MAP_TARGETS:
        raise ExternalMapError(f"map kind already registered: {kind}")
    if valueKind not in ("numeric", "categorical"):
        raise ExternalMapError(f"bad valueKind {valueKind!r} for {kind}")
    if role not in ("elevation", "state"):
        raise ExternalMapError(f"bad role {role!r} for {kind}")
    if role == "state" and (not layer or not field):
        raise ExternalMapError(f"state map {kind} needs layer and field")
    MAP_TARGETS[kind] = {"valueKind": valueKind, "role": role,
                         "layer": layer, "field": field, "source": source}


def _register_builtin_targets() -> None:
    register_target("elevation", valueKind="numeric", role="elevation",
                    source="static.elevation_m")
    entries = {
        # state-поля планеты (читаются из planet.state/1)
        "ocean_mask": ("categorical", "static", "ocean_mask"),
        "land_mask": ("categorical", "static", "land_mask"),
        "plate_id": ("categorical", "static", "lithosphere.plate_id"),
        "crust_type": ("categorical", "static", "lithosphere.crust_type"),
        "crust_age_s": ("numeric", "static", "lithosphere.crust_age_s"),
        "province_type": ("categorical", "static", "lithosphere.province_type"),
        "basin_id": ("categorical", "static", "lithosphere.basin_id"),
        "basin_type": ("categorical", "static", "lithosphere.basin_type"),
        "fault_id": ("categorical", "static", "lithosphere.fault_id"),
        "fault_type": ("categorical", "static", "lithosphere.fault_type"),
        "river_mask": ("categorical", "static", "hydrosphere.river_mask"),
        "lake_id": ("categorical", "static", "hydrosphere.lake_id"),
        "sediment_thickness_m": ("numeric", "initial", "lithosphere.sediment_thickness_m"),
        "heat_flow_wm2": ("numeric", "initial", "energy.heat_flow_wm2"),
        "river_discharge_m3s": ("numeric", "initial", "hydrosphere.river_discharge_m3s"),
        "surface_temp_c": ("numeric", "initial", "atmosphere.surface_temp_c"),
        "cloud_fraction": ("numeric", "initial", "atmosphere.cloud_fraction"),
        "precipitable_water_mm": ("numeric", "initial", "atmosphere.precipitable_water_mm"),
        "wind_u_ms": ("numeric", "initial", "atmosphere.wind_u_ms"),
        "wind_v_ms": ("numeric", "initial", "atmosphere.wind_v_ms"),
        "sst_c": ("numeric", "initial", "ocean.sst_c"),
        "salinity_psu": ("numeric", "initial", "ocean.salinity_psu"),
        "sea_ice_fraction": ("numeric", "initial", "cryosphere.sea_ice_fraction"),
        "snow_swe_m": ("numeric", "initial", "cryosphere.snow_swe_m"),
        "soil_moisture_m": ("numeric", "initial", "hydrology.soil_moisture_m"),
        "albedo": ("numeric", "diagnostic", "surface.albedo"),
        "precipitation_mm_year": ("numeric", "diagnostic", "atmosphere.precipitation_mm_year"),
        "evaporation_mm_year": ("numeric", "diagnostic", "atmosphere.evaporation_mm_year"),
        "koppen": ("categorical", "diagnostic", "climate.koppen"),
        "biome_id": ("categorical", "diagnostic", "climate.biome_id"),
        "boundary_type": ("categorical", "diagnostic", "lithosphere.boundary_type"),
        "strain_rate": ("numeric", "diagnostic", "lithosphere.strain_rate"),
        "fault_density": ("numeric", "diagnostic", "lithosphere.fault_density"),
        "seismic_potential": ("numeric", "diagnostic", "lithosphere.seismic_potential"),
        "ore_class": ("categorical", "diagnostic", "resources.ore_class"),
        "ore_potential": ("numeric", "diagnostic", "resources.ore_potential"),
        "resource_kind": ("categorical", "diagnostic", "resources.resource_kind"),
        "deposit_class": ("categorical", "diagnostic", "resources.deposit_class"),
        "confidence": ("numeric", "diagnostic", "resources.confidence"),
    }
    for kind, (vk, layer, field) in entries.items():
        register_target(kind, valueKind=vk, role="state", layer=layer, field=field)


_register_builtin_targets()


def parse_map_spec(spec: str) -> MapOverride:
    """``KIND=PATH[:MODE[:MAX_DELTA]]`` -> MapOverride с проверкой."""
    if "=" not in spec:
        raise ExternalMapError(f"expected KIND=PATH[:MODE[:MAX_DELTA]], got {spec!r}")
    kind, rest = spec.split("=", 1)
    kind = kind.strip()
    if not kind:
        raise ExternalMapError("map kind is empty")
    # Windows-пути содержат ':', поэтому режим ищем с конца: суффикс
    # `:strict|:soft|:seed[:число]` отделяется только если он распознан.
    mode = DEFAULT_MODE
    max_delta: float | None = None
    path = rest.strip()
    parts = path.rsplit(":", 2)
    if len(parts) >= 2 and parts[-1] in MODES:
        path, mode = ":".join(parts[:-1]), parts[-1]
    elif len(parts) == 3 and parts[-2] in MODES:
        try:
            max_delta = float(parts[-1])
        except ValueError as exc:
            raise ExternalMapError(f"max_delta must be a number: {parts[-1]!r}") from exc
        path, mode = ":".join(parts[:-2]), parts[-2]
    if not path:
        raise ExternalMapError("map path is empty")
    # В Windows-пути после диска двоеточий быть не может: оставшийся хвост — это
    # нераспознанный режим, а не часть имени файла.
    tail = path[2:] if len(path) > 1 and path[1] == ":" else path
    if ":" in tail:
        raise ExternalMapError(f"unrecognized map suffix in {spec!r} (mode must be strict|soft|seed)")
    if max_delta is not None and not math.isfinite(max_delta):
        raise ExternalMapError("max_delta must be finite")
    return MapOverride(kind=kind, path=path, mode=mode, max_delta=max_delta)


def load_grid(path: str | Path) -> list[list[Any]]:
    """Прочитать карту: сетка [ny][nx], null = значения нет."""
    p = Path(path)
    try:
        doc = json.loads(p.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise ExternalMapError(f"cannot read map {p}: {exc}") from exc
    return grid_of(doc, source=str(p))


def grid_of(doc: Any, *, source: str = "<map>") -> list[list[Any]]:
    if isinstance(doc, list):
        rows = doc
    elif isinstance(doc, dict):
        data = doc.get("data", doc)
        if isinstance(data, dict):
            rows = data.get("v", data.get("values"))
        elif isinstance(data, list):
            rows = data
        else:
            rows = doc.get("values")
    else:
        rows = None
    if (not isinstance(rows, list) or not rows or not isinstance(rows[0], list)
            or len({len(r) for r in rows}) != 1):
        raise ExternalMapError(f"{source}: expected a rectangular [ny][nx] grid")
    return rows


def _is_missing(v: Any) -> bool:
    return v is None or (isinstance(v, float) and not math.isfinite(v))


def _canon(v: Any) -> Any:
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, float) and v.is_integer():
        return int(v)
    return v


def merge_numeric(base: list[list[float]], override: list[list[Any]], mode: str,
                  max_delta: float | None) -> tuple[list[list[float]], dict]:
    """Слияние числовой карты; возвращает сетку и статистику."""
    _check_shape(base, override, mode)
    out, changed, filled, kept = [], 0, 0, 0
    for j, (brow, orow) in enumerate(zip(base, override)):
        row = []
        for i, (b, o) in enumerate(zip(brow, orow)):
            if _is_missing(o):
                if mode == "strict":
                    raise ExternalMapError(f"strict: missing value at [{j}][{i}]")
                row.append(float(b))
                continue
            ov = float(o)
            if mode == "strict":
                row.append(ov)
            elif mode == "soft":
                row.append(ov)
                kept += 1
            else:  # seed: карта — основа, генератор может менять в пределах max_delta
                if max_delta is None:
                    row.append(float(b))
                else:
                    row.append(min(max(float(b), ov - max_delta), ov + max_delta))
                if abs(row[-1] - ov) > 1e-12:
                    changed += 1
                if abs(row[-1] - float(b)) > 1e-12:
                    filled += 1
        out.append(row)
    return out, {"mode": mode, "cellsChangedFromMap": changed, "cellsKeptFromMap": kept}


def merge_categorical(base: list[list[Any]], override: list[list[Any]], mode: str,
                      max_delta: float | None) -> tuple[list[list[Any]], dict]:
    """Слияние категориальной карты.

    seed: разрешено изменить не более ``max_delta`` доли клеток (по умолчанию 1.0);
    лишние изменения откатываются к карте детерминированно (по индексу клетки).
    """
    _check_shape(base, override, mode)
    total = sum(len(r) for r in override)
    limit = total if max_delta is None else int(math.floor(max(0.0, min(1.0, max_delta)) * total))
    diffs = []
    out = []
    for j, (brow, orow) in enumerate(zip(base, override)):
        row = []
        for i, (b, o) in enumerate(zip(brow, orow)):
            if _is_missing(o):
                if mode == "strict":
                    raise ExternalMapError(f"strict: missing value at [{j}][{i}]")
                row.append(b)
                continue
            if mode in ("strict", "soft"):
                row.append(_canon(o))
                continue
            if _canon(b) != _canon(o):
                diffs.append((j, i))
            row.append(b)
        out.append(row)
    stats = {"mode": mode, "diffCells": len(diffs), "diffLimit": limit}
    if mode == "seed":
        allowed = set(diffs[:limit])
        for j, i in diffs[limit:]:
            out[j][i] = _canon(override[j][i])
        stats["diffCellsKept"] = len(allowed)
    return out, stats


def _check_shape(base: list[list[Any]], override: list[list[Any]], mode: str) -> None:
    if len(base) != len(override) or any(len(b) != len(o) for b, o in zip(base, override)):
        raise ExternalMapError(
            f"shape mismatch ({mode}): base {len(base)}x{len(base[0]) if base else 0} "
            f"vs map {len(override)}x{len(override[0]) if override else 0}")


def _sha256(path: str | Path) -> str:
    digest = hashlib.sha256()
    with Path(path).open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            digest.update(chunk)
    return "sha256:" + digest.hexdigest()


def _ref_id(kind: str, path: str, mode: str) -> str:
    raw = f"{kind}|{path}|{mode}".encode("utf-8")
    return "emr-" + hashlib.blake2b(raw, digest_size=6).hexdigest()


def apply_elevation(field: list[list[float]], overrides: list[MapOverride]) -> tuple[list[list[float]], list[dict]]:
    """Ранний вход: применить карты высот к узловой сетке поля."""
    reports = []
    for ov in overrides:
        target = MAP_TARGETS.get(ov.kind)
        if target is None:
            raise ExternalMapError(f"unknown map kind: {ov.kind}")
        if target["role"] != "elevation":
            continue
        grid = load_grid(ov.path)
        base = field
        # Поле рельефа — узловая сетка [ny+1][nx+1]; клеточная карта [ny][nx]
        # раскрывается на углы клеток (ближайшее значение), иначе форма не сойдётся.
        if (len(grid) + 1, len(grid[0]) + 1) == (len(base), len(base[0])):
            ny_c, nx_c = len(grid), len(grid[0])
            grid = [[grid[min(j, ny_c - 1)][min(i, nx_c - 1)] for i in range(nx_c + 1)]
                    for j in range(ny_c + 1)]
        merged, stats = merge_numeric(
            [[float(v) for v in row] for row in base], grid, ov.mode, ov.max_delta)
        field = merged
        reports.append({"kind": ov.kind, "mode": ov.mode, "status": "applied",
                        "sourcePath": ov.path, "sha256": _sha256(ov.path),
                        "refId": _ref_id(ov.kind, ov.path, ov.mode), **stats})
    return field, reports


def apply_state_overrides(state: dict, overrides: list[MapOverride]) -> list[dict]:
    """Поздний вход: применить внешние карты из файлов к слоям planet.state/1."""
    reports = []
    for ov in overrides:
        try:
            grid = load_grid(ov.path)
        except ExternalMapError as exc:
            ref = _base_ref(ov)
            ref.update({"status": "degraded", "reason": str(exc)})
            state.setdefault("provenance", {}).setdefault("externalRefs", []).append(ref)
            reports.append(ref)
            continue
        reports.append(apply_state_grid(state, ov, grid))
    return reports


def _base_ref(ov: MapOverride) -> dict:
    return {
        "refId": _ref_id(ov.kind, ov.path, ov.mode), "kind": "external-map",
        "mapKind": ov.kind, "mode": ov.mode, "maxDelta": ov.max_delta,
        "sourcePath": ov.path, "status": "skipped", "reason": None,
    }


def apply_state_grid(state: dict, ov: MapOverride, grid: list[list[Any]]) -> dict:
    """Применить уже прочитанную карту к целевому слою state (одна запись provenance).

    Общая точка для файловых карт и для масок, посчитанных в памяти (GPlates).
    """
    target = MAP_TARGETS.get(ov.kind)
    ref = _base_ref(ov)
    try:
        if target is None:
            raise ExternalMapError(f"unknown map kind: {ov.kind}")
        if target["role"] != "state":
            ref["status"] = "skipped"
            ref["reason"] = "not a state map (applied elsewhere or unknown role)"
            return ref
        obj = (state.get("layers", {}).get(target["layer"], {}) or {}).get(target["field"])
        if not isinstance(obj, dict) or not isinstance(obj.get("data"), list) \
                or not obj["data"] or not isinstance(obj["data"][0], list):
            ref["status"] = "skipped"
            ref["reason"] = "target field is absent or not a 2D grid"
            return ref
        base = obj["data"]
        if target["valueKind"] == "numeric":
            merged, stats = merge_numeric(
                [[float(v) for v in row] for row in base], grid, ov.mode, ov.max_delta)
        else:
            merged, stats = merge_categorical(base, grid, ov.mode, ov.max_delta)
        obj["data"] = merged
        obj["external"] = True
        ref.update(stats)
        if ov.path and Path(ov.path).is_file():
            ref["sha256"] = _sha256(ov.path)
        ref["status"] = "applied"
    except Exception as exc:  # noqa: BLE001 - фиксируем причину, не теряем остальные карты
        ref["status"] = "degraded"
        ref["reason"] = str(exc)
    finally:
        state.setdefault("provenance", {}).setdefault("externalRefs", []).append(ref)
    return ref
