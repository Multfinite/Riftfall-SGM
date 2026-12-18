"""Registry/loader for landform plugins.

Supports:
- built-in landforms moved to planetgen.landforms.forms
- legacy Python plugins in a directory (plugins/*.py)
- legacy native plugins (*.dll/*.so/*.dylib) via planetgen.plugins loader

The returned objects expose a uniform interface: name/parameters/activate/apply
plus manifest/reads/writes/provenance.
"""
from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Any

from .adapter import LegacyReliefAdapter, from_legacy_relief_plugin
from .context import LandformContext
from .forms import (
    abyssal_hills,
    canyon,
    depression_basin,
    dune_field,
    hills,
    impact_crater,
    mid_ocean_ridge,
    mountain_range,
    plateau,
    ridge,
    rift,
    shelf,
    trench,
    volcano,
)


BUILTIN = {
    "abyssal_hills": abyssal_hills,
    "canyon": canyon,
    "depression_basin": depression_basin,
    "dune_field": dune_field,
    "hills": hills,
    "impact_crater": impact_crater,
    "mid_ocean_ridge": mid_ocean_ridge,
    "mountain_range": mountain_range,
    "plateau": plateau,
    "ridge": ridge,
    "rift": rift,
    "shelf": shelf,
    "trench": trench,
    "volcano": volcano,
}


def parse_overrides(items: list[str]) -> dict[str, dict[str, Any]]:
    from ..plugins import parse_overrides as _parse

    return _parse(items)


def _wrap_builtin(module: Any, overrides: dict[str, dict[str, Any]] | None = None) -> LegacyReliefAdapter:
    overrides = overrides or {}
    name = getattr(module, "NAME")
    params = dict(getattr(module, "PARAMETERS", {}))
    params.update(overrides.get(name, {}))

    # Small shim object so adapter can hold per-instance params.
    shim = type("BuiltinLandform", (), {})()
    shim.NAME = name
    shim.PARAMETERS = params
    shim.activate = getattr(module, "activate", lambda ctx: True)
    shim.apply = getattr(module, "apply")
    shim.modify_isolines = getattr(module, "modify_isolines", None)
    shim.kind = "python"
    shim.source = getattr(module, "__file__", f"builtin:{name}")
    return from_legacy_relief_plugin(shim, source=shim.source)


def load_landforms(directory: Path | str | None, overrides: dict[str, dict[str, Any]] | None = None,
                   *, include_builtin: bool = True) -> list[LegacyReliefAdapter]:
    """Load built-in and external landforms.

    Semantics (LF-F1W1): a falsy `directory` (`None` or `""`) means
    "no external plugin directory": external plugins are not loaded
    (`""` must not be treated as `Path("")`, i.e. the current directory/CWD).
    Built-in landforms are loaded when `include_builtin=True` (default);
    pass `include_builtin=False` to disable built-ins explicitly.
    """
    overrides = overrides or {}
    landforms: list[LegacyReliefAdapter] = []
    if include_builtin:
        for name in sorted(BUILTIN):
            landforms.append(_wrap_builtin(BUILTIN[name], overrides))

    if not directory:
        # falsy (None or "") means: no external plugin directory.
        return landforms
    root = Path(directory)
    if not root.exists():
        return landforms

    # Legacy python/native plugins from directory (excluding builtins duplicated).
    from ..plugins import load_plugins as load_legacy

    for plugin in load_legacy(root, overrides):
        if plugin.name in BUILTIN:
            # Keep builtin as canonical, but allow directory override only when
            # it is not the same canonical implementation? Prefer directory to
            # support user overrides; mark source.
            # Replace builtin with directory version.
            landforms = [lf for lf in landforms if lf.name != plugin.name]
        landforms.append(from_legacy_relief_plugin(plugin, source=plugin.source))

    landforms.sort(key=lambda item: item.name)
    return landforms


def apply_landforms(landforms: list[LegacyReliefAdapter], ctx: LandformContext) -> list[dict[str, Any]]:
    """Apply landforms in order; return provenance records."""
    provenance: list[dict[str, Any]] = []
    for landform in landforms:
        try:
            ctx.params = dict(landform.parameters)
            # Opt-in гейтинг (LF-FINAL/B1): экспериментальные формы по умолчанию
            # выключены; выключенные пропускаются без применения и без ошибки.
            if not bool(landform.parameters.get("enabled", getattr(landform, "enabled", True))):
                provenance.append(landform.provenance(status="skipped", detail="disabled"))
                continue
            if not landform.activate(ctx):
                provenance.append(landform.provenance(status="skipped", detail="activate-false"))
                continue
            landform.apply(ctx)
            provenance.append(landform.provenance(status="applied"))
        except Exception as error:  # noqa: BLE001
            provenance.append(landform.provenance(status="error", detail=f"{type(error).__name__}: {error}"))
            print(f"плагин {landform.name} упал: {error}")
    return provenance
