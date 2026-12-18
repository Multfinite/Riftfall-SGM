"""Landform plugin system.

Public API:
- LandformContext / PluginContext
- load_landforms / apply_landforms / parse_overrides
- from_legacy_relief_plugin
- classifier: classify_landforms / apply_classifier_to_extras
"""
from .adapter import LegacyReliefAdapter, from_legacy_relief_plugin
from .classifier import apply_classifier_to_extras, classify_landforms, label_components
from .context import LandformContext, PluginContext
from .registry import apply_landforms, load_landforms, parse_overrides
from .schema import (
    CLASSIFIER_ID,
    CLASSIFIER_READS,
    CLASSIFIER_WRITES,
    LANDFORM_CLASS_BY_NAME,
    LANDFORM_CLASS_NAMES,
    LANDFORM_CLASS_VALUES,
    LandformClass,
    LandformManifest,
    classifier_manifest,
    default_manifest,
    IS_MASKS,
    is_abyssal_hill,
    is_basin,
    is_canyon,
    is_dune_field,
    is_hill,
    is_impact_crater,
    is_landform,
    is_mid_ocean_ridge,
    is_mountain,
    is_none,
    is_plateau,
    is_ridge,
    is_rift,
    is_shelf,
    is_trench,
    is_volcano,
)

__all__ = [
    "CLASSIFIER_ID",
    "CLASSIFIER_READS",
    "CLASSIFIER_WRITES",
    "IS_MASKS",
    "LANDFORM_CLASS_BY_NAME",
    "LANDFORM_CLASS_NAMES",
    "LANDFORM_CLASS_VALUES",
    "LandformClass",
    "LandformContext",
    "LandformManifest",
    "LegacyReliefAdapter",
    "PluginContext",
    "apply_classifier_to_extras",
    "apply_landforms",
    "classify_landforms",
    "classifier_manifest",
    "default_manifest",
    "from_legacy_relief_plugin",
    "is_abyssal_hill",
    "is_basin",
    "is_canyon",
    "is_dune_field",
    "is_hill",
    "is_impact_crater",
    "is_landform",
    "is_mid_ocean_ridge",
    "is_mountain",
    "is_none",
    "is_plateau",
    "is_ridge",
    "is_rift",
    "is_shelf",
    "is_trench",
    "is_volcano",
    "label_components",
    "load_landforms",
    "parse_overrides",
]
