"""Execution context for landforms.

This mirrors the legacy PluginContext but lives in the landforms package so
new landforms do not depend on the old plugins module.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any


@dataclass
class LandformContext:
    """Mutable generation state passed to a landform."""

    field: list[list[float]]
    nx: int
    ny: int
    width: float
    height: float
    params: dict[str, Any] = field(default_factory=dict)
    relief: dict[str, Any] = field(default_factory=dict)

    def latitudes(self) -> list[float]:
        return [90.0 - 180.0 * j / self.ny for j in range(self.ny + 1)]

    def longitudes(self) -> list[float]:
        return [360.0 * i / self.nx - 180.0 for i in range(self.nx + 1)]


# Backward-compatible alias used by older code.
PluginContext = LandformContext
