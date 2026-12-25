"""Загрузка/проверка кеша полного климата для export-only режима (MVP).

Export-only путь использует ``climate_full`` из cache.pkl. Если cache.pkl
содержит только preview (ключ ``climate``) без ``climate_full``, экспорт
несовместим — это честная ошибка. В vector pipeline полный climate кладётся
в cache.pkl (cache_pipeline_fields / путь vector_result).
"""

from __future__ import annotations

import json
import pickle
from pathlib import Path
from typing import Any

# Минимальные ключи полного climate dict, необходимые field_export.FieldContext
# и экспортёрам (см. field_export._field_source / FieldContext.__init__).
_REQUIRED_CLIMATE_KEYS = {
    "nx", "ny", "height_m", "is_water", "lat",
    "surface", "moisture", "wind", "wind_month", "ocean", "precip_month",
}
_REQUIRED_SURFACE_KEYS = {"t_sfc", "t_month"}
# T12: месячные осадки лежат на верхнем уровне конвейера (`precip_month`),
# а не внутри `moisture`; поле обязательно для полного климата (см.
# export_field_documents -> precipitation.month.*).
_REQUIRED_MOISTURE_KEYS = {"precip_mm_year", "evap_mm_year", "w", "cloudiness"}
_REQUIRED_TOP_KEYS = {"precip_month"}
_REQUIRED_OCEAN_KEYS = {"u", "v", "t_anomaly"}
_REQUIRED_WIND_KEYS = {"u", "v"}

_CACHE_NAME = "cache.pkl"
_REPORT_NAME = "report.json"


class CacheLoadError(ValueError):
    """Кеш отсутствует или несовместим с export-only."""


def cache_path(cache_dir: Path) -> Path:
    return Path(cache_dir) / _CACHE_NAME


def report_path(cache_dir: Path) -> Path:
    return Path(cache_dir) / _REPORT_NAME


def load_cache(cache_dir: Path) -> dict[str, Any]:
    """Читает cache.pkl из каталога. Честная ошибка при отсутствии/битости."""
    path = cache_path(cache_dir)
    if not path.exists():
        raise CacheLoadError(
            f"cache отсутствует: {path} (export-only требует готовый cache.pkl)")
    try:
        with open(path, "rb") as handle:
            data = pickle.load(handle)
    except Exception as err:
        raise CacheLoadError(f"cache.pkl не читается: {path}: {err}") from err
    if not isinstance(data, dict):
        raise CacheLoadError(f"cache.pkl имеет неожиданный формат: {type(data)!r}")
    return data


def load_report(cache_dir: Path) -> dict[str, Any] | None:
    """Читает report.json если есть (для метаданных/params)."""
    path = report_path(cache_dir)
    if not path.exists():
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception as err:
        raise CacheLoadError(f"report.json не читается: {path}: {err}") from err


def _is_full_climate(climate: Any) -> bool:
    if not isinstance(climate, dict):
        return False
    if not _REQUIRED_CLIMATE_KEYS.issubset(climate.keys()):
        return False
    if not _REQUIRED_TOP_KEYS.issubset(climate.keys()):
        return False
    surface = climate.get("surface")
    moisture = climate.get("moisture")
    ocean = climate.get("ocean")
    wind = climate.get("wind")
    if not isinstance(surface, dict) or not _REQUIRED_SURFACE_KEYS.issubset(surface.keys()):
        return False
    if not isinstance(moisture, dict) or not _REQUIRED_MOISTURE_KEYS.issubset(moisture.keys()):
        return False
    if not isinstance(ocean, dict) or not _REQUIRED_OCEAN_KEYS.issubset(ocean.keys()):
        return False
    if not isinstance(wind, dict) or not _REQUIRED_WIND_KEYS.issubset(wind.keys()):
        return False
    # preview cache имеет cacheGrid/tMonth/pMonthMm, но не surface/moisture/wind dicts
    return True


def extract_full_climate(cache: dict[str, Any], source: Path) -> dict[str, Any]:
    """Возвращает полный climate dict или честную ошибку несовместимости."""
    # Новый формат: полный климат в climate_full.
    full = cache.get("climate_full")
    if full is not None:
        if not _is_full_climate(full):
            raise CacheLoadError(
                f"cache несовместим: climate_full присутствует, но неполон "
                f"(source={source})")
        return full
    # Допуск: если кто-то положил полный климат в ключ climate.
    climate = cache.get("climate")
    if _is_full_climate(climate):
        return climate
    # Старый preview-only cache.
    if isinstance(climate, dict) and "cacheGrid" in climate:
        raise CacheLoadError(
            "cache несовместим с --export-only: cache.pkl содержит только "
            "preview-climate (cacheGrid), без полных полей surface/moisture/wind/ocean. "
            "Пересчитайте прогон новой версией planetgen, чтобы сохранить climate_full.")
    raise CacheLoadError(
        f"cache несовместим с --export-only: полный climate отсутствует (source={source})")


def resolve_params(cache: dict[str, Any], report: dict[str, Any] | None):
    """Восстанавливает PlanetParams из cache/report."""
    from .params import PlanetParams

    params_dict = cache.get("params")
    if params_dict is None and isinstance(report, dict):
        params_dict = report.get("params")
    if not isinstance(params_dict, dict):
        raise CacheLoadError(
            "cache несовместим с --export-only: отсутствуют params (нет cache['params'] и report['params'])")
    params = PlanetParams()
    for name, value in params_dict.items():
        # apply only known fields; ignore unknown for forward compat.
        # `to_dict()` содержит производный ключ `viewer` (dict) — это метод
        # `PlanetParams.viewer()`, его нельзя перезаписать значением (иначе
        # params.to_dict() падает с TypeError). Пропускаем методы/производные.
        if not hasattr(params, name):
            continue
        if callable(getattr(params, name)):
            continue
        try:
            setattr(params, name, value)
        except Exception:
            # fallback through set_field for validated/coerced fields
            try:
                params.set_field(name, repr(value) if not isinstance(value, str) else value)
            except Exception as err:
                raise CacheLoadError(
                    f"cache несовместим: не удалось применить параметр {name}={value!r}: {err}"
                ) from err
    params.validate()
    return params


def extract_field(cache: dict[str, Any], source: Path):
    field = cache.get("field")
    if field is None:
        raise CacheLoadError(f"cache несовместим: нет height field (source={source})")
    return field


def extract_seed(cache: dict[str, Any], report: dict[str, Any] | None, source: Path) -> int:
    # prefer report seed (hex string) then cache climate seed
    if isinstance(report, dict) and report.get("seed") is not None:
        raw = report["seed"]
        if isinstance(raw, str):
            raw = raw.strip().lower()
            if raw.startswith("0x"):
                return int(raw, 16)
            return int(raw, 16) if any(c in "abcdef" for c in raw) else int(raw)
        return int(raw)
    climate = cache.get("climate")
    if isinstance(climate, dict) and climate.get("seed") is not None:
        return int(climate["seed"])
    full = cache.get("climate_full")
    if isinstance(full, dict) and full.get("seed") is not None:
        return int(full["seed"])
    raise CacheLoadError(f"cache несовместим: не удалось определить seed (source={source})")


def extract_rng(cache: dict[str, Any], report: dict[str, Any] | None) -> str:
    if isinstance(report, dict) and report.get("rng"):
        return str(report["rng"])
    climate = cache.get("climate")
    if isinstance(climate, dict) and climate.get("rng"):
        return str(climate["rng"])
    return "pcg32"


def load_export_source(source_dir: Path) -> dict[str, Any]:
    """Загружает и валидирует источник для export-only.

    Возвращает dict с ключами: climate, field, params, seed, rng_algorithm,
    cache, report, source_dir.
    """
    source_dir = Path(source_dir)
    cache = load_cache(source_dir)
    report = load_report(source_dir)
    climate = extract_full_climate(cache, source_dir)
    field = extract_field(cache, source_dir)
    params = resolve_params(cache, report)
    seed = extract_seed(cache, report, source_dir)
    rng = extract_rng(cache, report)
    return {
        "climate": climate,
        "field": field,
        "params": params,
        "seed": seed,
        "rng_algorithm": rng,
        "cache": cache,
        "report": report,
        "source_dir": source_dir,
    }
