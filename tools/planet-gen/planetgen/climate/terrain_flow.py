from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Protocol

import numpy as np


class TerrainFlowPlugin(Protocol):
    id: str
    name: str

    def apply(self, u: np.ndarray, v: np.ndarray, *, height_m: np.ndarray, slope: np.ndarray,
              dh_dx: np.ndarray, dh_dy: np.ndarray, lat_deg: np.ndarray) -> dict[str, Any]:
        ...


@dataclass
class MountainBarrierPlugin:
    id: str = "terrain.mountain_barrier"
    name: str = "MountainBarrier"
    block_height_m: float = 3000.0
    drag_coeff: float = 0.35

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg):
        elev = np.maximum(0.0, height_m)
        drag = 1.0 / (1.0 + self.drag_coeff * (elev / max(1.0, self.block_height_m)))
        drag = np.clip(drag, 0.25, 1.0)
        u *= drag; v *= drag
        return {"dragMean": float(np.mean(drag)), "dragMin": float(np.min(drag))}


@dataclass
class HillSlopeDragPlugin:
    id: str = "terrain.hill_slope_drag"
    name: str = "HillSlopeDrag"
    slope_coeff: float = 0.15

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg):
        drag = 1.0 / (1.0 + self.slope_coeff * slope * 1000.0)
        drag = np.clip(drag, 0.35, 1.0)
        u *= drag; v *= drag
        return {"dragMean": float(np.mean(drag)), "maxSlope": float(np.max(slope))}


@dataclass
class DepressionBasinChannelPlugin:
    id: str = "terrain.depression_channeling"
    name: str = "DepressionBasinChanneling"
    channel_coeff: float = 0.10

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg):
        # Deflect around steep terrain and reduce uphill penetration; basins/depressions
        # have low/negative elevation so blocking comes mainly from surrounding slopes.
        grad_norm = np.hypot(dh_dx, dh_dy)
        safe = grad_norm > 1e-9
        gx = np.zeros_like(dh_dx); gy = np.zeros_like(dh_dy)
        gx[safe] = dh_dx[safe] / grad_norm[safe]
        gy[safe] = dh_dy[safe] / grad_norm[safe]
        into = u * gx + v * gy
        uphill_factor = np.clip(self.channel_coeff * slope * 2000.0, 0.0, 0.35)
        u -= uphill_factor * into * gx
        v -= uphill_factor * into * gy
        sgn = np.sign(lat_deg)[:, None]
        sgn = np.where(sgn == 0, 1.0, sgn)
        turn = np.clip(self.channel_coeff * 0.5 * slope * 1000.0, 0.0, 0.15)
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

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg):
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

    def apply(self, u, v, *, height_m, slope, dh_dx, dh_dy, lat_deg):
        h = np.maximum(0.0, height_m)
        speed = np.hypot(u, v)
        # dimensionless proxy drag fraction
        drag_frac = self.coeff * (h / 1000.0) * (slope * 1000.0) * (self.stability_n / 0.012)
        drag_frac = np.where(h >= self.min_height_m, np.clip(drag_frac, 0.0, self.max_drag_fraction), 0.0)
        scale = 1.0 - drag_frac
        u *= scale
        v *= scale
        return {"meanDragFraction": float(np.mean(drag_frac)), "maxDragFraction": float(np.max(drag_frac))}


def default_terrain_flow_plugins() -> list[Any]:
    # Separate terrain entities/features as pluggable domain objects.
    return [
        MountainBarrierPlugin(),
        HillSlopeDragPlugin(),
        DepressionBasinChannelPlugin(),
        LowLevelBlockingPlugin(),
        OrographicGravityWaveDragPlugin(),
    ]


def apply_terrain_flow_plugins(u: np.ndarray, v: np.ndarray, *, height_m: np.ndarray, lat_deg: np.ndarray,
                               radius: float, plugins: list[Any] | None = None) -> tuple[np.ndarray, np.ndarray, dict[str, Any]]:
    plugins = default_terrain_flow_plugins() if plugins is None else plugins
    uu = np.asarray(u, dtype=float).copy()
    vv = np.asarray(v, dtype=float).copy()
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full_like(uu, float(h))
    if h.shape != uu.shape:
        raise ValueError(f"height_m shape {h.shape} != wind shape {uu.shape}")
    ny, nx = uu.shape
    dx_m = 2.0 * np.pi * radius / max(1, nx)
    dy_m = np.pi * radius / max(1, ny)
    dh_dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) / (2.0 * dx_m)
    dh_dy = -((np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) / (2.0 * dy_m))  # northward
    slope = np.hypot(dh_dx, dh_dy)
    details = []
    for plugin in plugins:
        info = plugin.apply(uu, vv, height_m=h, slope=slope, dh_dx=dh_dx, dh_dy=dh_dy, lat_deg=np.asarray(lat_deg, dtype=float)) or {}
        details.append({"id": getattr(plugin, "id", plugin.__class__.__name__), "name": getattr(plugin, "name", plugin.__class__.__name__), **info})
    return uu, vv, {
        "applied": True,
        "plugins": details,
        "maxHeightM": float(np.max(h)),
        "minHeightM": float(np.min(h)),
        "maxSlope": float(np.max(slope)),
    }
