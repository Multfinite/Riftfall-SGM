"""Sea-ice model for planetgen (sea-ice/1 contract).

Dependencies: numpy/stdlib only.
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
    """Sea-ice configuration. Defaults only, no side effects."""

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
                raise ValueError(f"{name} must be finite, got {value!r}")
        if not isinstance(self.enabled, bool) or not isinstance(self.bridge_enabled, bool):
            raise ValueError("enabled/bridge_enabled must be bool")
        if float(self.freeze_temp_c) >= 0.0:
            raise ValueError(f"freeze_temp_c must be < 0, got {self.freeze_temp_c!r}")
        if float(self.growth_m_per_day_k) <= 0.0:
            raise ValueError(
                f"growth_m_per_day_k must be > 0, got {self.growth_m_per_day_k!r}"
            )
        if float(self.melt_m_per_day_k) < 0.0:
            raise ValueError(
                f"melt_m_per_day_k must be >= 0, got {self.melt_m_per_day_k!r}"
            )
        if float(self.max_thickness_m) <= 0.0:
            raise ValueError(f"max_thickness_m must be > 0, got {self.max_thickness_m!r}")
        if float(self.full_fraction_thickness_m) <= 0.0:
            raise ValueError(
                "full_fraction_thickness_m must be > 0, "
                f"got {self.full_fraction_thickness_m!r}"
            )
        if not (0.0 <= float(self.bridge_fraction_threshold) <= 1.0):
            raise ValueError(
                "bridge_fraction_threshold must be in [0, 1], "
                f"got {self.bridge_fraction_threshold!r}"
            )
        if float(self.bridge_thickness_threshold_m) <= 0.0:
            raise ValueError(
                "bridge_thickness_threshold_m must be > 0, "
                f"got {self.bridge_thickness_threshold_m!r}"
            )

    @classmethod
    def from_params(cls, params: Any) -> "SeaIceConfig":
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
                raise ValueError(f"params.{param_name} is missing")
            kwargs[cfg_name] = getattr(params, param_name)
        return cls(**kwargs)


def _validate_month_days(month_days: Any) -> float:
    if not _is_finite_number(month_days):
        raise ValueError(f"month_days must be finite, got {month_days!r}")
    value = float(month_days)
    if value <= 0.0:
        raise ValueError(f"month_days must be > 0, got {month_days!r}")
    return value


def _validate_inputs(t_month: Any, is_water: Any) -> tuple[np.ndarray, np.ndarray]:
    t = np.asarray(t_month)
    w = np.asarray(is_water)
    if t.ndim < 2:
        raise ValueError(f"t_month must have ndim>=2, got shape={t.shape}")
    if t.shape[0] != 12:
        raise ValueError(f"t_month.shape[0] must be 12, got {t.shape[0]}")
    if w.shape != t.shape[1:]:
        raise ValueError(
            f"is_water.shape {w.shape} does not match t_month.shape[1:] {t.shape[1:]}"
        )
    if w.dtype.kind != "b":
        raise ValueError(f"is_water must be boolean, got dtype={w.dtype}")
    if not np.all(np.isfinite(t.astype(float, copy=False))):
        raise ValueError("t_month contains NaN/inf")
    return np.array(t, dtype=np.float64, copy=True), np.array(w, dtype=bool, copy=True)


def grid_adjacency(*args: Any, **kwargs: Any) -> list[list[int]]:
    """Build 4-neighbour adjacency for a 2D grid.

    Accepted forms:
      * ``grid_adjacency((ny, nx))`` / ``grid_adjacency([ny, nx])`` - shape tuple;
      * ``grid_adjacency(nx, ny)`` - first nx, then ny (per task spec);
      * ``grid_adjacency(nx=..., ny=...)``.

    Returns a list of length ``ny*nx``; ``adj[i]`` contains neighbour indices
    in row-major order ``i = j*nx + i_col``.
    """
    nx = kwargs.get("nx")
    ny = kwargs.get("ny")
    shape = kwargs.get("shape")

    positional = list(args)
    if shape is None and len(positional) == 1 and isinstance(positional[0], (tuple, list)):
        shape = positional[0]
    elif shape is None and len(positional) >= 2 and not isinstance(positional[0], (tuple, list)):
        # task spec: grid_adjacency(nx, ny)
        nx = positional[0]
        ny = positional[1]
    elif shape is None and len(positional) == 1 and not isinstance(positional[0], (tuple, list)):
        # single int -> treat as 1D with no neighbours
        n = int(positional[0])
        if n < 0:
            raise ValueError("grid size must be >= 0")
        return [[] for _ in range(n)]

    if shape is not None and isinstance(shape, (tuple, list)):
        if len(shape) == 1:
            n = int(shape[0])
            if n < 0:
                raise ValueError("grid size must be >= 0")
            return [[] for _ in range(n)]
        if len(shape) == 2:
            # array shape convention: (ny, nx)
            ny = shape[0]
            nx = shape[1]

    if nx is None or ny is None:
        raise ValueError("grid_adjacency requires nx and ny")
    nx = int(nx)
    ny = int(ny)
    if nx <= 0 or ny <= 0:
        raise ValueError(f"grid dimensions must be > 0, got nx={nx}, ny={ny}")

    n = ny * nx
    adj: list[list[int]] = [[] for _ in range(n)]
    for j in range(ny):
        for i in range(nx):
            idx = j * nx + i
            if i > 0:
                adj[idx].append(idx - 1)
            if i < nx - 1:
                adj[idx].append(idx + 1)
            if j > 0:
                adj[idx].append(idx - nx)
            if j < ny - 1:
                adj[idx].append(idx + nx)
    return adj


def _resolve_adjacency(adjacency: Any, shape: tuple[int, ...]) -> list[list[int]] | None:
    """Normalise adjacency input to a list of neighbour-index lists."""
    if adjacency is None:
        return None
    if isinstance(adjacency, str):
        if adjacency == "grid4":
            if len(shape) != 2:
                raise ValueError("adjacency='grid4' requires a 2D spatial shape")
            return grid_adjacency(shape)
        raise ValueError(f"unknown adjacency mode: {adjacency!r}")

    if not isinstance(adjacency, (list, tuple)):
        raise ValueError(f"adjacency must be None, 'grid4' or a list, got {type(adjacency)!r}")

    adj = [list(x) for x in adjacency]
    if len(shape) == 1:
        n = int(shape[0])
    else:
        n = int(np.prod(shape))
    if len(adj) != n:
        raise ValueError(
            f"adjacency length {len(adj)} does not match spatial size {n}"
        )
    for i, nbrs in enumerate(adj):
        for v in nbrs:
            if isinstance(v, (np.integer,)):
                v = int(v)
            if not isinstance(v, int):
                raise ValueError(f"adjacency[{i}] contains non-int neighbour {v!r}")
            if v < 0 or v >= n:
                raise ValueError(f"adjacency[{i}] neighbour {v} out of range [0, {n})")
    # make sure lists contain plain ints
    return [[int(v) for v in nbrs] for nbrs in adj]


def _apply_bridge_connectivity(
    base_mask: np.ndarray, water: np.ndarray, adjacency: list[list[int]]
) -> np.ndarray:
    """Keep only fast-ice components touching land in >=2 distinct cells."""
    original_shape = base_mask.shape
    mask = np.asarray(base_mask, dtype=bool).ravel().copy()
    w = np.asarray(water, dtype=bool).ravel()
    n = mask.size
    if len(adjacency) != n:
        raise ValueError("adjacency size mismatch in connectivity step")

    visited = [False] * n
    for start in range(n):
        if not mask[start] or visited[start]:
            continue
        # BFS over fast-ice cells
        comp: list[int] = []
        stack = [start]
        visited[start] = True
        while stack:
            u = stack.pop()
            comp.append(u)
            for v in adjacency[u]:
                if 0 <= v < n and mask[v] and not visited[v]:
                    visited[v] = True
                    stack.append(v)
        # count distinct adjacent land cells
        land_cells: set[int] = set()
        for u in comp:
            for v in adjacency[u]:
                if 0 <= v < n and not w[v]:
                    land_cells.add(v)
        if len(land_cells) < 2:
            for u in comp:
                mask[u] = False
    return mask.reshape(original_shape).astype(np.uint8)


def ice_bridge_mask(
    ice_fraction: np.ndarray,
    thickness_m: np.ndarray,
    is_water: np.ndarray,
    cfg: SeaIceConfig,
    adjacency: Any = None,
) -> np.ndarray:
    """Fast-ice / ice-bridge mask.

    Without ``adjacency`` (None) the mask is computed per-cell as before.
    With ``adjacency`` (a neighbour list or ``'grid4'``) only connected
    components of fast-ice that touch at least 2 distinct land cells are kept;
    isolated fast-ice or fast-ice touching land on a single side is removed.

    Connectivity metric (documented): a component is a bridge iff the set of
    distinct land cells adjacent to it has size >= 2.
    """
    if not isinstance(cfg, SeaIceConfig):
        raise ValueError("cfg must be SeaIceConfig")
    cfg.validate()
    fraction = np.asarray(ice_fraction, dtype=np.float64)
    thickness = np.asarray(thickness_m, dtype=np.float64)
    water = np.asarray(is_water, dtype=bool)
    if fraction.shape != water.shape or thickness.shape != water.shape:
        raise ValueError(
            "ice_fraction/thickness_m/is_water shapes must match, got "
            f"{fraction.shape}, {thickness.shape}, {water.shape}"
        )
    if water.dtype.kind != "b":
        raise ValueError(f"is_water must be boolean, got dtype={water.dtype}")
    if not np.all(np.isfinite(fraction)) or not np.all(np.isfinite(thickness)):
        raise ValueError("ice_fraction/thickness_m contains NaN/inf")

    if not cfg.enabled:
        return np.zeros(water.shape, dtype=np.uint8)

    mask = (
        water
        & (fraction >= float(cfg.bridge_fraction_threshold))
        & (thickness >= float(cfg.bridge_thickness_threshold_m))
        & bool(cfg.bridge_enabled)
    )
    base = mask.astype(np.uint8)

    resolved = _resolve_adjacency(adjacency, water.shape)
    if resolved is None:
        return base
    if not bool(cfg.bridge_enabled):
        return np.zeros(water.shape, dtype=np.uint8)
    return _apply_bridge_connectivity(base, water, resolved)


def sea_ice_fields(
    t_month: np.ndarray,
    is_water: np.ndarray,
    cfg: SeaIceConfig,
    month_days: float = SEA_ICE_MONTH_DAYS_DEFAULT,
    adjacency: Any = None,
) -> dict[str, np.ndarray]:
    """Compute monthly/annual sea-ice fields.

    ``adjacency`` is applied to monthly and annual bridge/fast_ice/flow masks.
    Use ``adjacency='grid4'`` for a 2D (ny, nx) grid or pass a neighbour list
    for a 1D mesh.
    """
    if not isinstance(cfg, SeaIceConfig):
        raise ValueError("cfg must be SeaIceConfig")
    cfg.validate()
    dt_days = _validate_month_days(month_days)
    t, water = _validate_inputs(t_month, is_water)

    months = t.shape[0]
    spatial_shape = t.shape[1:]
    resolved_adjacency = _resolve_adjacency(adjacency, spatial_shape)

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
        bridge_m = ice_bridge_mask(fraction, h, active, cfg, adjacency=resolved_adjacency if resolved_adjacency is not None else adjacency)
        bridge[m] = bridge_m
        fast_ice[m] = bridge_m
        flow_month[m] = (active & (bridge_m == 0)).astype(np.uint8)

    ice_fraction_annual = np.mean(ice_fraction, axis=0, dtype=np.float64)
    ice_thickness_annual = np.mean(ice_thickness, axis=0, dtype=np.float64)
    ice_bridge_mask_annual = ice_bridge_mask(
        ice_fraction_annual, ice_thickness_annual, active, cfg,
        adjacency=resolved_adjacency if resolved_adjacency is not None else adjacency,
    )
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
