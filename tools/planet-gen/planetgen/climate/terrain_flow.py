from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum
from typing import Any, Protocol

import numpy as np


class LandformClass(IntEnum):
    """Коды категориального поля `landform_class` (LF-0 design §4.2).

    Значения утверждены владельцем (Q-LF1, 2026-12-18) и совпадают с
    `planetgen.landforms.schema.LandformClass` (W-LF2). Terrain-flow держит
    собственную копию кодов, чтобы волна W-LF3 не зависела от параллельной
    W-LF2; унификация — при интеграции волн. Коды расширяемы только через
    утверждение каталога.
    """

    NONE = 0
    MOUNTAIN = 1
    HILL = 2
    PLATEAU = 3
    BASIN = 4
    RIDGE = 5
    CANYON = 6
    VOLCANO = 7
    ABYSSAL_HILL = 8
    IMPACT_CRATER = 9
    DUNE_FIELD = 10
    MID_OCEAN_RIDGE = 11
    TRENCH = 12
    RIFT = 13
    SHELF = 14


# Привязка «класс формы -> набор terrain-flow эффектов» (W-LF3). Группы
# описывают, какие плагины реагируют на класс, когда `landform_class`
# реально передан; без поля класса плагины работают как раньше (default None).
_ELEVATED_CLASSES = (LandformClass.MOUNTAIN, LandformClass.RIDGE,
                     LandformClass.PLATEAU, LandformClass.VOLCANO)
_HILL_CLASSES = _ELEVATED_CLASSES + (
    LandformClass.HILL, LandformClass.DUNE_FIELD,
    LandformClass.IMPACT_CRATER)
_LOW_CLASSES = (LandformClass.BASIN, LandformClass.CANYON,
                LandformClass.TRENCH, LandformClass.RIFT)


class TerrainFlowPlugin(Protocol):
    id: str
    name: str

    def apply(self, u: np.ndarray, v: np.ndarray, *, height_m: np.ndarray, slope: np.ndarray,
              dh_dx: np.ndarray, dh_dy: np.ndarray, lat_deg: np.ndarray,
              landform_class: np.ndarray | None = None) -> dict[str, Any]:
        ...


def landform_class_gate(landform_class: np.ndarray | None,
                        accepted: tuple[int, ...]) -> np.ndarray | None:
    """Маска 1.0/0.0 по принятым классам; `None` без поля класса.

    Привязка включается только когда поле класса реально передано:
    `None` (default) сохраняет прежнее поведение плагина без привязки.
    """
    if landform_class is None:
        return None
    codes = np.asarray(landform_class)
    accepted_codes = np.asarray(tuple(int(code) for code in accepted),
                                dtype=codes.dtype)
    return np.isin(codes, accepted_codes).astype(float)


def normalize_landform_class(landform_class: Any,
                             shape: tuple[int, ...]) -> np.ndarray:
    """Проверка категориального поля класса: целые коды, форма ветра."""
    arr = np.asarray(landform_class)
    if arr.ndim == 0:
        arr = np.full(shape, arr)
    if arr.shape != shape:
        raise ValueError(f"landform_class shape {arr.shape} != wind shape {shape}")
    if arr.dtype == np.bool_:
        raise ValueError("landform_class: ожидается категориальное поле кодов, не bool")
    if not np.issubdtype(arr.dtype, np.number):
        raise ValueError(f"landform_class: нечисловой dtype {arr.dtype}")
    if not np.all(np.isfinite(arr)):
        raise ValueError("landform_class: содержит NaN/inf")
    codes = arr.astype(np.int64)
    if not np.array_equal(codes, arr):
        raise ValueError("landform_class: коды должны быть целыми (nearest-сэмплинг)")
    if np.any(codes < 0):
        raise ValueError("landform_class: отрицательные коды недопустимы")
    return codes


@dataclass(frozen=True)
class TerrainFlowConfig:
    """Конфигурация terrain-flow плагинов (W-LF3).

    Дефолты совпадают с прежними константами dataclass-плагинов, поэтому
    `TerrainFlowConfig()` воспроизводит поведение до появления конфига.
    `enabled=False` отключает весь terrain-flow; `class_binding=False`
    игнорирует переданное поле `landform_class` (привязка по height/slope
    остаётся прежней).
    """

    enabled: bool = True
    class_binding: bool = True
    block_height_m: float = 3000.0
    drag_coeff: float = 0.35
    slope_coeff: float = 0.15
    channel_coeff: float = 0.10
    stability_n: float = 0.012
    gwd_coeff: float = 0.015
    blocking_coeff: float = 0.8
    max_drag_fraction: float = 0.6

    def __post_init__(self) -> None:
        numeric = {
            "block_height_m": self.block_height_m,
            "drag_coeff": self.drag_coeff,
            "slope_coeff": self.slope_coeff,
            "channel_coeff": self.channel_coeff,
            "stability_n": self.stability_n,
            "gwd_coeff": self.gwd_coeff,
            "blocking_coeff": self.blocking_coeff,
            "max_drag_fraction": self.max_drag_fraction,
        }
        for name, value in numeric.items():
            if not np.isfinite(float(value)) or float(value) < 0.0:
                raise ValueError(
                    f"TerrainFlowConfig.{name}: ожидается конечное >= 0, "
                    f"получено {value!r}")
        if self.block_height_m <= 0.0:
            raise ValueError("TerrainFlowConfig.block_height_m должен быть > 0")
        if self.stability_n <= 0.0:
            raise ValueError("TerrainFlowConfig.stability_n должен быть > 0")
        if self.max_drag_fraction > 1.0:
            raise ValueError(
                "TerrainFlowConfig.max_drag_fraction должен быть в [0, 1]")

    @classmethod
    def from_params(cls, params: Any) -> "TerrainFlowConfig":
        """Собрать конфиг из PlanetParams (или duck-typed объекта/маппинга).

        Отсутствующее поле берётся из дефолта: частичный params-объект
        (например, старый тестовый стаб) продолжает работать.
        """
        def value(name: str, default: Any) -> Any:
            if isinstance(params, dict):
                return params.get(name, default)
            return getattr(params, name, default)

        defaults = cls()
        return cls(
            enabled=bool(value("terrain_flow_enabled", defaults.enabled)),
            class_binding=bool(value("terrain_flow_class_binding",
                                     defaults.class_binding)),
            block_height_m=float(value("terrain_block_height_m",
                                       defaults.block_height_m)),
            drag_coeff=float(value("terrain_drag_coeff", defaults.drag_coeff)),
            slope_coeff=float(value("terrain_slope_coeff", defaults.slope_coeff)),
            channel_coeff=float(value("terrain_channel_coeff",
                                      defaults.channel_coeff)),
            stability_n=float(value("terrain_stability_n", defaults.stability_n)),
            gwd_coeff=float(value("terrain_gwd_coeff", defaults.gwd_coeff)),
            blocking_coeff=float(value("terrain_blocking_coeff",
                                       defaults.blocking_coeff)),
            max_drag_fraction=float(value("terrain_gwd_max_drag_fraction",
                                          defaults.max_drag_fraction)),
        )

    def to_dict(self) -> dict[str, Any]:
        return {
            "enabled": self.enabled,
            "classBinding": self.class_binding,
            "blockHeightM": self.block_height_m,
            "dragCoeff": self.drag_coeff,
            "slopeCoeff": self.slope_coeff,
            "channelCoeff": self.channel_coeff,
            "stabilityN": self.stability_n,
            "gwdCoeff": self.gwd_coeff,
            "blockingCoeff": self.blocking_coeff,
            "maxDragFraction": self.max_drag_fraction,
        }


@dataclass
class MountainBarrierPlugin:
    id: str = "terrain.mountain_barrier"
    name: str = "MountainBarrier"
    block_height_m: float = 3000.0
    drag_coeff: float = 0.35
    landform_classes: tuple[int, ...] = _ELEVATED_CLASSES

    @classmethod
    def from_config(cls, config: TerrainFlowConfig) -> "MountainBarrierPlugin":
        return cls(block_height_m=config.block_height_m,
                   drag_coeff=config.drag_coeff)

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg,
              landform_class=None):
        gate = landform_class_gate(landform_class, self.landform_classes)
        elev = np.maximum(0.0, height_m)
        drag = 1.0 / (1.0 + self.drag_coeff * (elev / max(1.0, self.block_height_m)))
        drag = np.clip(drag, 0.25, 1.0)
        if gate is not None:
            drag = np.where(gate > 0.0, drag, 1.0)
        u *= drag; v *= drag
        return {"dragMean": float(np.mean(drag)), "dragMin": float(np.min(drag))}


@dataclass
class HillSlopeDragPlugin:
    id: str = "terrain.hill_slope_drag"
    name: str = "HillSlopeDrag"
    slope_coeff: float = 0.15
    landform_classes: tuple[int, ...] = _HILL_CLASSES

    @classmethod
    def from_config(cls, config: TerrainFlowConfig) -> "HillSlopeDragPlugin":
        return cls(slope_coeff=config.slope_coeff)

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg,
              landform_class=None):
        gate = landform_class_gate(landform_class, self.landform_classes)
        drag = 1.0 / (1.0 + self.slope_coeff * slope * 1000.0)
        drag = np.clip(drag, 0.35, 1.0)
        if gate is not None:
            drag = np.where(gate > 0.0, drag, 1.0)
        u *= drag; v *= drag
        return {"dragMean": float(np.mean(drag)), "maxSlope": float(np.max(slope))}


@dataclass
class DepressionBasinChannelPlugin:
    id: str = "terrain.depression_channeling"
    name: str = "DepressionBasinChanneling"
    channel_coeff: float = 0.10
    landform_classes: tuple[int, ...] = _LOW_CLASSES

    @classmethod
    def from_config(cls, config: TerrainFlowConfig) -> "DepressionBasinChannelPlugin":
        return cls(channel_coeff=config.channel_coeff)

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg,
              landform_class=None):
        gate = landform_class_gate(landform_class, self.landform_classes)
        # Deflect around steep terrain and reduce uphill penetration; basins/depressions
        # have low/negative elevation so blocking comes mainly from surrounding slopes.
        grad_norm = np.hypot(dh_dx, dh_dy)
        safe = grad_norm > 1e-9
        gx = np.zeros_like(dh_dx); gy = np.zeros_like(dh_dy)
        gx[safe] = dh_dx[safe] / grad_norm[safe]
        gy[safe] = dh_dy[safe] / grad_norm[safe]
        into = u * gx + v * gy
        uphill_factor = np.clip(self.channel_coeff * slope * 2000.0, 0.0, 0.35)
        # lat_deg: (ny,) для растра и (N,) для меша (W-LF4); знак
        # расширяется по столбцам только для 2D-поля ветра.
        sign = np.sign(np.asarray(lat_deg, dtype=float))
        sign = np.where(sign == 0, 1.0, sign)
        sgn = sign[:, None] if np.ndim(u) == 2 else sign
        turn = np.clip(self.channel_coeff * 0.5 * slope * 1000.0, 0.0, 0.15)
        if gate is not None:
            uphill_factor = uphill_factor * gate
            turn = turn * gate
        u -= uphill_factor * into * gx
        v -= uphill_factor * into * gy
        u += turn * (-sgn * gy) * np.abs(into)
        v += turn * (sgn * gx) * np.abs(into)
        return {"maxUphillFactor": float(np.max(uphill_factor)), "maxTurn": float(np.max(turn))}


@dataclass
class LowLevelBlockingPlugin:
    """Subgrid low-level blocking parameterization (proxy).

    When flow is weak relative to obstacle height (small Froude-like number),
    block/reduce normal component into terrain. Uses constant N (stability)
    as proxy because vertical stratification is not in 2D state.
    """
    id: str = "terrain.low_level_blocking"
    name: str = "LowLevelBlocking"
    stability_n: float = 0.012  # 1/s, typical tropospheric buoyancy freq proxy
    min_height_m: float = 200.0
    coeff: float = 0.8
    landform_classes: tuple[int, ...] = _ELEVATED_CLASSES

    @classmethod
    def from_config(cls, config: TerrainFlowConfig) -> "LowLevelBlockingPlugin":
        return cls(stability_n=config.stability_n, coeff=config.blocking_coeff)

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg,
              landform_class=None):
        gate = landform_class_gate(landform_class, self.landform_classes)
        h = np.maximum(0.0, height_m)
        speed = np.hypot(u, v)
        # Fr = U / (N*h); small Fr => strong blocking
        fr = speed / np.maximum(1e-3, self.stability_n * np.maximum(h, 1.0))
        block = np.where(h >= self.min_height_m, np.clip(1.0 - fr, 0.0, 1.0), 0.0)
        # block only uphill/into-slope component
        grad_norm = np.hypot(dh_dx, dh_dy)
        safe = grad_norm > 1e-9
        gx = np.zeros_like(dh_dx); gy = np.zeros_like(dh_dy)
        gx[safe] = dh_dx[safe] / grad_norm[safe]
        gy[safe] = dh_dy[safe] / grad_norm[safe]
        into = u * gx + v * gy
        uphill = np.maximum(0.0, into)
        factor = np.clip(self.coeff * block, 0.0, 0.9)
        if gate is not None:
            factor = factor * gate
        u -= factor * uphill * gx
        v -= factor * uphill * gy
        return {"blockedFraction": float(np.mean(block)), "maxBlock": float(np.max(block)), "meanFr": float(np.mean(fr))}


@dataclass
class OrographicGravityWaveDragPlugin:
    """Subgrid orographic gravity-wave drag parameterization (proxy).

    Applies drag proportional to h * slope * N * U for significant terrain,
    representing momentum loss to unresolved gravity waves / form drag.
    """
    id: str = "terrain.orographic_gwd"
    name: str = "OrographicGravityWaveDrag"
    stability_n: float = 0.012
    min_height_m: float = 300.0
    coeff: float = 0.015
    max_drag_fraction: float = 0.6
    landform_classes: tuple[int, ...] = _ELEVATED_CLASSES

    @classmethod
    def from_config(cls, config: TerrainFlowConfig) -> "OrographicGravityWaveDragPlugin":
        return cls(stability_n=config.stability_n, coeff=config.gwd_coeff,
                   max_drag_fraction=config.max_drag_fraction)

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg,
              landform_class=None):
        gate = landform_class_gate(landform_class, self.landform_classes)
        h = np.maximum(0.0, height_m)
        speed = np.hypot(u, v)
        # dimensionless proxy drag fraction
        drag_frac = self.coeff * (h / 1000.0) * (slope * 1000.0) * (self.stability_n / 0.012)
        drag_frac = np.where(h >= self.min_height_m, np.clip(drag_frac, 0.0, self.max_drag_fraction), 0.0)
        if gate is not None:
            drag_frac = drag_frac * gate
        scale = 1.0 - drag_frac
        u *= scale
        v *= scale
        return {"meanDragFraction": float(np.mean(drag_frac)), "maxDragFraction": float(np.max(drag_frac))}


class TerrainFlowRegistry:
    """Реестр terrain-flow плагинов: id → фабрика по конфигу.

    Порядок регистрации детерминирован и сохраняется при сборке: список
    плагинов не зависит от порядка импортов или файловой системы.
    Дубликат id — ошибка конфигурации, а не тихая замена.
    """

    def __init__(self) -> None:
        self._factories: dict[str, Any] = {}

    def register(self, factory: Any) -> None:
        plugin_id = getattr(factory, "id", None)
        if not isinstance(plugin_id, str) or not plugin_id:
            raise ValueError(f"terrain-flow plugin {factory!r}: нет непустого id")
        if plugin_id in self._factories:
            raise ValueError(
                f"terrain-flow plugin id уже зарегистрирован: {plugin_id}")
        if not callable(getattr(factory, "from_config", None)):
            raise ValueError(
                f"terrain-flow plugin {plugin_id}: нет from_config(config)")
        self._factories[plugin_id] = factory

    def ids(self) -> list[str]:
        return list(self._factories)

    def get(self, plugin_id: str) -> Any:
        try:
            return self._factories[plugin_id]
        except KeyError:
            raise KeyError(f"terrain-flow plugin не найден: {plugin_id}") from None

    def build(self, config: TerrainFlowConfig | None = None) -> list[Any]:
        cfg = TerrainFlowConfig() if config is None else config
        if not cfg.enabled:
            return []
        return [self._factories[plugin_id].from_config(cfg)
                for plugin_id in self.ids()]


def default_registry() -> TerrainFlowRegistry:
    """Реестр пяти штатных terrain-flow плагинов в прежнем порядке."""
    registry = TerrainFlowRegistry()
    for factory in (MountainBarrierPlugin, HillSlopeDragPlugin,
                    DepressionBasinChannelPlugin, LowLevelBlockingPlugin,
                    OrographicGravityWaveDragPlugin):
        registry.register(factory)
    return registry


def default_terrain_flow_plugins(
        config: TerrainFlowConfig | None = None) -> list[Any]:
    # Separate terrain entities/features as pluggable domain objects.
    return default_registry().build(config)


def _apply_plugin_loop(uu: np.ndarray, vv: np.ndarray, *, h: np.ndarray,
                       slope: np.ndarray, dh_dx: np.ndarray,
                       dh_dy: np.ndarray, lat: np.ndarray,
                       plugins: list[Any],
                       class_codes: np.ndarray | None
                       ) -> tuple[np.ndarray, np.ndarray, dict[str, Any]]:
    """Общий цикл применения плагинов (растр и меш) + сводная диагностика.

    Поля `h`/`slope`/`dh_dx`/`dh_dy` уже приведены к форме ветра, `lat` — в
    конвенции вызывающего пути ((ny,) для растра, (N,) для меша), поэтому
    `DepressionBasinChannelPlugin` сам решает, расширять ли знак широты.
    `uu`/`vv` модифицируются плагинами на месте (как и раньше).
    """
    details = []
    for plugin in plugins:
        base_kwargs = dict(height_m=h, slope=slope, dh_dx=dh_dx, dh_dy=dh_dy,
                           lat_deg=lat)
        if class_codes is None:
            info = plugin.apply(uu, vv, **base_kwargs) or {}
        else:
            info = plugin.apply(uu, vv, **base_kwargs,
                                landform_class=class_codes) or {}
        detail = {"id": getattr(plugin, "id", plugin.__class__.__name__),
                  "name": getattr(plugin, "name", plugin.__class__.__name__),
                  **info}
        if class_codes is not None:
            accepted = tuple(getattr(plugin, "landform_classes", ()))
            detail["classFraction"] = float(np.mean(np.isin(
                class_codes, np.asarray(tuple(int(code) for code in accepted),
                                        dtype=class_codes.dtype))))
        details.append(detail)
    summary: dict[str, Any] = {
        "applied": bool(plugins),
        "pluginCount": len(plugins),
        "landformClassApplied": class_codes is not None,
        "plugins": details,
        "maxHeightM": float(np.max(h)),
        "minHeightM": float(np.min(h)),
        "maxSlope": float(np.max(slope)),
    }
    if class_codes is not None:
        values, counts = np.unique(class_codes, return_counts=True)
        summary["landformClassHistogram"] = {
            str(int(value)): int(count)
            for value, count in zip(values, counts)}
    return uu, vv, summary


def apply_terrain_flow_plugins(u: np.ndarray, v: np.ndarray, *, height_m: np.ndarray,
                               lat_deg: np.ndarray, radius: float,
                               plugins: list[Any] | None = None,
                               landform_class: Any | None = None,
                               class_binding: bool = True
                               ) -> tuple[np.ndarray, np.ndarray, dict[str, Any]]:
    """Применить terrain-flow плагины к полю ветра.

    `landform_class` (категориальное поле кодов, W-LF3) опционален: при
    `None` или `class_binding=False` плагины работают по height/slope, как
    раньше; при передаче поле проверяется по форме ветра и каждый плагин
    получает его для привязки своих эффектов к принятым классам.
    """
    plugins = default_terrain_flow_plugins() if plugins is None else list(plugins)
    uu = np.asarray(u, dtype=float).copy()
    vv = np.asarray(v, dtype=float).copy()
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full_like(uu, float(h))
    if h.shape != uu.shape:
        raise ValueError(f"height_m shape {h.shape} != wind shape {uu.shape}")
    class_codes: np.ndarray | None = None
    if landform_class is not None and class_binding:
        class_codes = normalize_landform_class(landform_class, uu.shape)
    ny, nx = uu.shape
    dx_m = 2.0 * np.pi * radius / max(1, nx)
    dy_m = np.pi * radius / max(1, ny)
    dh_dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) / (2.0 * dx_m)
    dh_dy = -((np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) / (2.0 * dy_m))  # northward
    slope = np.hypot(dh_dx, dh_dy)
    lat = np.asarray(lat_deg, dtype=float)
    return _apply_plugin_loop(
        uu, vv, h=h, slope=slope, dh_dx=dh_dx, dh_dy=dh_dy, lat=lat,
        plugins=plugins, class_codes=class_codes)


def apply_terrain_flow_cells(u: np.ndarray, v: np.ndarray, *,
                             height_m: Any, slope: Any, dh_dx: Any,
                             dh_dy: Any, lat_deg: Any,
                             plugins: list[Any] | None = None,
                             landform_class: Any | None = None,
                             class_binding: bool = True
                             ) -> tuple[np.ndarray, np.ndarray, dict[str, Any]]:
    """Terrain-flow на массивах ячеек `(N,)` (mesh, W-LF4).

    В отличие от растровой `apply_terrain_flow_plugins`, производные высоты и
    уклон уже посчитаны геометрией меша (`wind._mesh_surface_gradient`):
    здесь нет шагов `dx/dy` регулярной сетки. Все поля (`height_m`, `slope`,
    `dh_dx`, `dh_dy`, `lat_deg`) должны иметь форму ветра `(N,)` (скаляры
    транслируются). Плагины, конфиг и `landform_class` — те же, что на
    растре, поэтому коэффициенты drag/blocking/GWD общие для двух путей.
    """
    plugins = default_terrain_flow_plugins() if plugins is None else list(plugins)
    uu = np.asarray(u, dtype=float).copy()
    vv = np.asarray(v, dtype=float).copy()
    if uu.shape != vv.shape:
        raise ValueError(f"u shape {uu.shape} != v shape {vv.shape}")
    if uu.ndim != 1:
        raise ValueError(
            f"ячейки: ожидаются 1D-поля (N,), получено {uu.shape}")

    def _cell_field(value: Any, name: str) -> np.ndarray:
        arr = np.asarray(value, dtype=float)
        if arr.ndim == 0:
            arr = np.full(uu.shape, float(arr))
        if arr.shape != uu.shape:
            raise ValueError(
                f"{name} shape {arr.shape} != wind shape {uu.shape}")
        if not np.all(np.isfinite(arr)):
            raise ValueError(f"{name}: содержит NaN/inf")
        return arr

    if not np.all(np.isfinite(uu)) or not np.all(np.isfinite(vv)):
        raise ValueError("u/v: содержит NaN/inf")
    h = _cell_field(height_m, "height_m")
    sl = _cell_field(slope, "slope")
    gx = _cell_field(dh_dx, "dh_dx")
    gy = _cell_field(dh_dy, "dh_dy")
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != uu.shape:
        raise ValueError(f"lat_deg shape {lat.shape} != wind shape {uu.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    class_codes: np.ndarray | None = None
    if landform_class is not None and class_binding:
        class_codes = normalize_landform_class(landform_class, uu.shape)
    return _apply_plugin_loop(
        uu, vv, h=h, slope=sl, dh_dx=gx, dh_dy=gy, lat=lat,
        plugins=plugins, class_codes=class_codes)
