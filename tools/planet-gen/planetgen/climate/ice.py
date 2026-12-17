"""Детерминированная модель морского льда и масок барьера (sea-ice/1).

Чистые функции: numpy/stdlib, без скрытых констант в расчётном пути.
Пороговые значения и скорости берутся из SeaIceConfig (дефолты только там).
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Any

import numpy as np

SEA_ICE_DEFAULT_FREEZE_C = -1.9
SEA_ICE_DEFAULT_GROWTH_M_PER_DAY_K = 0.003
SEA_ICE_DEFAULT_MELT_M_PER_DAY_K = 0.010
SEA_ICE_DEFAULT_MAX_THICKNESS_M = 3.0
SEA_ICE_DEFAULT_FULL_FRACTION_THICKNESS_M = 0.5
SEA_ICE_DEFAULT_BRIDGE_FRACTION_THRESHOLD = 0.9
SEA_ICE_DEFAULT_BRIDGE_THICKNESS_THRESHOLD_M = 0.5
SEA_ICE_MONTH_DAYS_DEFAULT = 365.25 / 12.0


def _is_finite_number(value: Any) -> bool:
    return isinstance(value, (int, float, np.floating, np.integer)) and math.isfinite(
        float(value)
    )


@dataclass
class SeaIceConfig:
    """Параметры модели морского льда. Все дефолты — только здесь."""

    enabled: bool = True
    freeze_temp_c: float = SEA_ICE_DEFAULT_FREEZE_C
    growth_m_per_day_k: float = SEA_ICE_DEFAULT_GROWTH_M_PER_DAY_K
    melt_m_per_day_k: float = SEA_ICE_DEFAULT_MELT_M_PER_DAY_K
    max_thickness_m: float = SEA_ICE_DEFAULT_MAX_THICKNESS_M
    full_fraction_thickness_m: float = SEA_ICE_DEFAULT_FULL_FRACTION_THICKNESS_M
    bridge_enabled: bool = True
    bridge_fraction_threshold: float = SEA_ICE_DEFAULT_BRIDGE_FRACTION_THRESHOLD
    bridge_thickness_threshold_m: float = SEA_ICE_DEFAULT_BRIDGE_THICKNESS_THRESHOLD_M

    def __post_init__(self) -> None:
        self.validate()

    def validate(self) -> None:
        for name in (
            "freeze_temp_c",
            "growth_m_per_day_k",
            "melt_m_per_day_k",
            "max_thickness_m",
            "full_fraction_thickness_m",
            "bridge_fraction_threshold",
            "bridge_thickness_threshold_m",
        ):
            value = getattr(self, name)
            if not _is_finite_number(value):
                raise ValueError(f"{name} должен быть конечным числом, получено {value!r}")
        if not isinstance(self.enabled, bool) or not isinstance(self.bridge_enabled, bool):
            raise ValueError("enabled/bridge_enabled должны быть bool")
        if float(self.freeze_temp_c) >= 0.0:
            raise ValueError(f"freeze_temp_c должен быть < 0, получено {self.freeze_temp_c!r}")
        if float(self.growth_m_per_day_k) <= 0.0:
            raise ValueError(
                f"growth_m_per_day_k должен быть > 0, получено {self.growth_m_per_day_k!r}"
            )
        if float(self.melt_m_per_day_k) < 0.0:
            raise ValueError(
                f"melt_m_per_day_k должен быть >= 0, получено {self.melt_m_per_day_k!r}"
            )
        if float(self.max_thickness_m) <= 0.0:
            raise ValueError(f"max_thickness_m должен быть > 0, получено {self.max_thickness_m!r}")
        if float(self.full_fraction_thickness_m) <= 0.0:
            raise ValueError(
                "full_fraction_thickness_m должен быть > 0, "
                f"получено {self.full_fraction_thickness_m!r}"
            )
        if not (0.0 <= float(self.bridge_fraction_threshold) <= 1.0):
            raise ValueError(
                "bridge_fraction_threshold должен быть в [0, 1], "
                f"получено {self.bridge_fraction_threshold!r}"
            )
        if float(self.bridge_thickness_threshold_m) <= 0.0:
            raise ValueError(
                "bridge_thickness_threshold_m должен быть > 0, "
                f"получено {self.bridge_thickness_threshold_m!r}"
            )

    @classmethod
    def from_params(cls, params: Any) -> "SeaIceConfig":
        """Читает параметры из объекта params; отсутствующий атрибут -> ValueError."""
        fields = {
            "enabled": "sea_ice_enabled",
            "freeze_temp_c": "sea_ice_freeze_temp_c",
            "growth_m_per_day_k": "sea_ice_growth_m_per_day_k",
            "melt_m_per_day_k": "sea_ice_melt_m_per_day_k",
            "max_thickness_m": "sea_ice_max_thickness_m",
            "full_fraction_thickness_m": "sea_ice_full_fraction_thickness_m",
            "bridge_enabled": "ice_bridge_enabled",
            "bridge_fraction_threshold": "ice_bridge_fraction_threshold",
            "bridge_thickness_threshold_m": "ice_bridge_thickness_threshold_m",
        }
        kwargs: dict[str, Any] = {}
        for cfg_name, param_name in fields.items():
            if not hasattr(params, param_name):
                raise ValueError(f"params.{param_name} отсутствует")
            kwargs[cfg_name] = getattr(params, param_name)
        return cls(**kwargs)


def _validate_month_days(month_days: Any) -> float:
    if not _is_finite_number(month_days):
        raise ValueError(f"month_days должен быть конечным числом, получено {month_days!r}")
    value = float(month_days)
    if value <= 0.0:
        raise ValueError(f"month_days должен быть > 0, получено {month_days!r}")
    return value


def _validate_inputs(t_month: Any, is_water: Any) -> tuple[np.ndarray, np.ndarray]:
    t = np.asarray(t_month)
    w = np.asarray(is_water)
    if t.ndim < 2:
        raise ValueError(f"t_month должен иметь ndim>=2, получено shape={t.shape}")
    if t.shape[0] != 12:
        raise ValueError(f"t_month.shape[0] должен быть 12, получено {t.shape[0]}")
    if w.shape != t.shape[1:]:
        raise ValueError(
            f"is_water.shape {w.shape} не совпадает с t_month.shape[1:] {t.shape[1:]}"
        )
    if w.dtype != np.dtype(bool):
        # Accept bool-like only when it is actually boolean mask.
        if not (np.issubdtype(w.dtype, np.bool_) or w.dtype == object):
            # allow uint8/bool masks but require boolean semantics; easiest: require bool kind
            pass
        if w.dtype.kind != "b":
            raise ValueError(f"is_water должен быть булевой маской, получено dtype={w.dtype}")
    if not np.all(np.isfinite(t.astype(float, copy=False))):
        raise ValueError("t_month содержит NaN/inf")
    # is_water boolean has no NaN/inf; but object arrays might. Guard anyway.
    if w.dtype == object:
        raise ValueError("is_water должен быть булевой маской, получено dtype=object")
    return np.array(t, dtype=np.float64, copy=True), np.array(w, dtype=bool, copy=True)


def ice_bridge_mask(
    ice_fraction: np.ndarray,
    thickness_m: np.ndarray,
    is_water: np.ndarray,
    cfg: SeaIceConfig,
) -> np.ndarray:
    """Маска fast-ice/ледового барьера по порогам (без анализа связности)."""
    if not isinstance(cfg, SeaIceConfig):
        raise ValueError("cfg должен быть SeaIceConfig")
    cfg.validate()
    fraction = np.asarray(ice_fraction, dtype=np.float64)
    thickness = np.asarray(thickness_m, dtype=np.float64)
    water = np.asarray(is_water, dtype=bool)
    if fraction.shape != water.shape or thickness.shape != water.shape:
        raise ValueError(
            "ice_fraction/thickness_m/is_water формы должны совпадать, получено "
            f"{fraction.shape}, {thickness.shape}, {water.shape}"
        )
    if water.dtype.kind != "b":
        raise ValueError(f"is_water должен быть булевой маской, получено dtype={water.dtype}")
    if not np.all(np.isfinite(fraction)) or not np.all(np.isfinite(thickness)):
        raise ValueError("ice_fraction/thickness_m содержат NaN/inf")
    if not cfg.enabled:
        return np.zeros(water.shape, dtype=np.uint8)
    mask = (
        water
        & (fraction >= float(cfg.bridge_fraction_threshold))
        & (thickness >= float(cfg.bridge_thickness_threshold_m))
        & bool(cfg.bridge_enabled)
    )
    return mask.astype(np.uint8)


def sea_ice_fields(
    t_month: np.ndarray,
    is_water: np.ndarray,
    cfg: SeaIceConfig,
    month_days: float = SEA_ICE_MONTH_DAYS_DEFAULT,
) -> dict[str, np.ndarray]:
    """Считает месячные/годовые поля морского льда и маски барьера.

    Возвращает dict с ключами:
    ice_fraction, ice_thickness_m, fast_ice_mask, ice_bridge_mask,
    flow_mask_month, ice_fraction_annual, ice_thickness_annual,
    ice_bridge_mask_annual, flow_mask_annual.
    """
    if not isinstance(cfg, SeaIceConfig):
        raise ValueError("cfg должен быть SeaIceConfig")
    cfg.validate()
    dt_days = _validate_month_days(month_days)
    t, water = _validate_inputs(t_month, is_water)

    months = t.shape[0]
    spatial_shape = t.shape[1:]
    ice_fraction = np.zeros((months,) + spatial_shape, dtype=np.float64)
    ice_thickness = np.zeros((months,) + spatial_shape, dtype=np.float64)
    fast_ice = np.zeros((months,) + spatial_shape, dtype=np.uint8)
    bridge = np.zeros((months,) + spatial_shape, dtype=np.uint8)
    flow_month = np.zeros((months,) + spatial_shape, dtype=np.uint8)

    if not cfg.enabled:
        flow_month[:] = water.astype(np.uint8)[None, ...]
        ice_fraction_annual = np.zeros(spatial_shape, dtype=np.float64)
        ice_thickness_annual = np.zeros(spatial_shape, dtype=np.float64)
        ice_bridge_mask_annual = np.zeros(spatial_shape, dtype=np.uint8)
        flow_mask_annual = water.astype(np.uint8)
        return {
            "ice_fraction": ice_fraction,
            "ice_thickness_m": ice_thickness,
            "fast_ice_mask": fast_ice,
            "ice_bridge_mask": bridge,
            "flow_mask_month": flow_month,
            "ice_fraction_annual": ice_fraction_annual,
            "ice_thickness_annual": ice_thickness_annual,
            "ice_bridge_mask_annual": ice_bridge_mask_annual,
            "flow_mask_annual": flow_mask_annual,
        }

    h = np.zeros(spatial_shape, dtype=np.float64)
    active = water
    freeze = float(cfg.freeze_temp_c)
    growth = float(cfg.growth_m_per_day_k)
    melt = float(cfg.melt_m_per_day_k)
    max_h = float(cfg.max_thickness_m)
    full_h = float(cfg.full_fraction_thickness_m)

    for m in range(months):
        d_t = t[m] - freeze
        delta = growth * np.maximum(0.0, -d_t) - melt * np.maximum(0.0, d_t)
        h = np.clip(h + active * delta * dt_days, 0.0, max_h)
        h = np.where(active, h, 0.0)
        fraction = np.where(active, np.clip(h / full_h, 0.0, 1.0), 0.0)
        ice_thickness[m] = h
        ice_fraction[m] = fraction
        bridge_m = ice_bridge_mask(fraction, h, active, cfg)
        bridge[m] = bridge_m
        fast_ice[m] = bridge_m
        flow_month[m] = (active & (bridge_m == 0)).astype(np.uint8)

    ice_fraction_annual = np.mean(ice_fraction, axis=0, dtype=np.float64)
    ice_thickness_annual = np.mean(ice_thickness, axis=0, dtype=np.float64)
    ice_bridge_mask_annual = np.zeros(spatial_shape, dtype=np.uint8)
    if cfg.bridge_enabled:
        ice_bridge_mask_annual = (
            active
            & (ice_fraction_annual >= float(cfg.bridge_fraction_threshold))
            & (ice_thickness_annual >= float(cfg.bridge_thickness_threshold_m))
        ).astype(np.uint8)
    flow_mask_annual = (active & (ice_bridge_mask_annual == 0)).astype(np.uint8)

    return {
        "ice_fraction": ice_fraction,
        "ice_thickness_m": ice_thickness,
        "fast_ice_mask": fast_ice,
        "ice_bridge_mask": bridge,
        "flow_mask_month": flow_month,
        "ice_fraction_annual": ice_fraction_annual,
        "ice_thickness_annual": ice_thickness_annual,
        "ice_bridge_mask_annual": ice_bridge_mask_annual,
        "flow_mask_annual": flow_mask_annual,
    }
