"""Schema/manifest for landform plugins.

Landforms are declarative relief modifiers. They declare reads/writes and
provenance so the pipeline can reason about ordering and attribution.

This module also defines the landform classification schema:
- LandformClass enum values (0..14)
- classifier writer/reads/writes manifest constants
- is_* mask helpers
"""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass, field
from typing import Any

READS_HEIGHT = ("relief.height",)
WRITES_HEIGHT = ("relief.height",)

# ---------------------------------------------------------------------------
# Landform classification (topography.landform_classifier)
# Single writer: topography.landform_classifier
# ---------------------------------------------------------------------------

CLASSIFIER_ID = "topography.landform_classifier"
CLASSIFIER_READS = ("relief.height",)
CLASSIFIER_WRITES = ("topography.landform_class", "topography.landform_id")


class LandformClass:
    """Stable landform class codes (grid cell layer)."""

    NONE = 0
    MOUNTAIN = 1
    HILL = 2
    PLATEAU = 3
    BASIN = 4
    RIDGE = 5
    CANYON = 6
    VOLCANO = 7
    ABYSSAL_HILL = 8
    # Reserved codes: geometric classifier (height/slope) does not emit these
    # (no reliable signal). They remain available for explicit form labels/events.
    IMPACT_CRATER = 9
    DUNE_FIELD = 10
    MID_OCEAN_RIDGE = 11
    TRENCH = 12
    RIFT = 13
    SHELF = 14


LANDFORM_CLASS_NAMES: dict[int, str] = {
    LandformClass.NONE: "none",
    LandformClass.MOUNTAIN: "mountain",
    LandformClass.HILL: "hill",
    LandformClass.PLATEAU: "plateau",
    LandformClass.BASIN: "basin",
    LandformClass.RIDGE: "ridge",
    LandformClass.CANYON: "canyon",
    LandformClass.VOLCANO: "volcano",
    LandformClass.ABYSSAL_HILL: "abyssal_hill",
    LandformClass.IMPACT_CRATER: "impact_crater",
    LandformClass.DUNE_FIELD: "dune_field",
    LandformClass.MID_OCEAN_RIDGE: "mid_ocean_ridge",
    LandformClass.TRENCH: "trench",
    LandformClass.RIFT: "rift",
    LandformClass.SHELF: "shelf",
}

LANDFORM_CLASS_VALUES: tuple[int, ...] = tuple(LANDFORM_CLASS_NAMES.keys())
LANDFORM_CLASS_BY_NAME: dict[str, int] = {v: k for k, v in LANDFORM_CLASS_NAMES.items()}


def is_none(value: int) -> bool:
    return int(value) == LandformClass.NONE


def is_mountain(value: int) -> bool:
    return int(value) == LandformClass.MOUNTAIN


def is_hill(value: int) -> bool:
    return int(value) == LandformClass.HILL


def is_plateau(value: int) -> bool:
    return int(value) == LandformClass.PLATEAU


def is_basin(value: int) -> bool:
    return int(value) == LandformClass.BASIN


def is_ridge(value: int) -> bool:
    return int(value) == LandformClass.RIDGE


def is_canyon(value: int) -> bool:
    return int(value) == LandformClass.CANYON


def is_volcano(value: int) -> bool:
    return int(value) == LandformClass.VOLCANO


def is_abyssal_hill(value: int) -> bool:
    return int(value) == LandformClass.ABYSSAL_HILL


def is_impact_crater(value: int) -> bool:
    return int(value) == LandformClass.IMPACT_CRATER


def is_dune_field(value: int) -> bool:
    return int(value) == LandformClass.DUNE_FIELD


def is_mid_ocean_ridge(value: int) -> bool:
    return int(value) == LandformClass.MID_OCEAN_RIDGE


def is_trench(value: int) -> bool:
    return int(value) == LandformClass.TRENCH


def is_rift(value: int) -> bool:
    return int(value) == LandformClass.RIFT


def is_shelf(value: int) -> bool:
    return int(value) == LandformClass.SHELF


def is_landform(value: int, name: str) -> bool:
    """Generic mask by class name.

    Raises a clear ``KeyError`` listing the valid names when ``name`` is
    unknown (e.g. a typo), instead of an opaque mapping lookup failure.
    """
    try:
        code = LANDFORM_CLASS_BY_NAME[name]
    except KeyError:
        valid = ", ".join(sorted(LANDFORM_CLASS_BY_NAME))
        raise KeyError(
            f"unknown landform class name {name!r}; valid names: {valid}"
        ) from None
    return int(value) == code


IS_MASKS: dict[str, Callable[[int], bool]] = {
    "none": is_none,
    "mountain": is_mountain,
    "hill": is_hill,
    "plateau": is_plateau,
    "basin": is_basin,
    "ridge": is_ridge,
    "canyon": is_canyon,
    "volcano": is_volcano,
    "abyssal_hill": is_abyssal_hill,
    "impact_crater": is_impact_crater,
    "dune_field": is_dune_field,
    "mid_ocean_ridge": is_mid_ocean_ridge,
    "trench": is_trench,
    "rift": is_rift,
    "shelf": is_shelf,
}


@dataclass(frozen=True)
class LandformManifest:
    """Static declaration of a landform."""

    id: str
    name: str
    version: str = "1.0.0"
    reads: tuple[str, ...] = READS_HEIGHT
    writes: tuple[str, ...] = WRITES_HEIGHT
    parameters: dict[str, Any] = field(default_factory=dict)

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "version": self.version,
            "reads": list(self.reads),
            "writes": list(self.writes),
            "parameters": dict(self.parameters),
        }


def default_manifest(name: str, parameters: dict[str, Any] | None = None) -> LandformManifest:
    return LandformManifest(
        id=f"lithosphere.relief.{name}",
        name=name,
        parameters=dict(parameters or {}),
    )


def classifier_manifest() -> LandformManifest:
    """Manifest for the single landform classifier writer."""
    return LandformManifest(
        id=CLASSIFIER_ID,
        name="landform_classifier",
        reads=CLASSIFIER_READS,
        writes=CLASSIFIER_WRITES,
    )
