from __future__ import annotations

"""Generic phenomenon plugin registry for GEN-0/SIM-0.

Extends the existing relief plugin pattern (plugins.py) with:
- sphere/phase metadata
- dependency-ordered deterministic execution
- read/write declarations
- provenance records
- compatibility adapter for legacy relief plugins (activate/apply/modify_isolines)
"""

from dataclasses import dataclass, field
from typing import Any, Callable
import json
from pathlib import Path
import importlib.util
import sys

PHASE_GENERATION = "generation_initial"
PHASE_SIM_TICK = "simulation_tick"


@dataclass
class PhenomenonPlugin:
    id: str
    name: str
    version: str = "0.0.0"
    sphere: str = "unknown"
    phases: tuple[str, ...] = ()
    depends_on: tuple[str, ...] = ()
    provides: tuple[str, ...] = ()
    reads: tuple[str, ...] = ()
    writes: tuple[str, ...] = ()
    parameters: dict[str, Any] = field(default_factory=dict)
    activate: Callable[[Any], bool] = lambda ctx: True
    init_state: Callable[[Any], None] | None = None
    step: Callable[[Any], None] | None = None
    diagnostics: Callable[[Any], dict[str, Any]] | None = None
    source: str = ""
    legacy_kind: str | None = None

    def summary(self) -> dict[str, Any]:
        return {
            "id": self.id, "name": self.name, "version": self.version,
            "sphere": self.sphere, "phases": list(self.phases),
            "dependsOn": list(self.depends_on), "provides": list(self.provides),
            "reads": list(self.reads), "writes": list(self.writes),
            "parameters": dict(self.parameters), "source": self.source,
            "legacyKind": self.legacy_kind,
        }


class PhenomenonRegistry:
    def __init__(self) -> None:
        self._plugins: dict[str, PhenomenonPlugin] = {}

    def register(self, plugin: PhenomenonPlugin) -> None:
        if plugin.id in self._plugins:
            raise ValueError(f"duplicate plugin id: {plugin.id}")
        self._plugins[plugin.id] = plugin

    def get(self, plugin_id: str) -> PhenomenonPlugin:
        return self._plugins[plugin_id]

    def list(self, *, sphere: str | None = None, phase: str | None = None) -> list[PhenomenonPlugin]:
        items = list(self._plugins.values())
        if sphere:
            items = [p for p in items if p.sphere == sphere]
        if phase:
            items = [p for p in items if phase in p.phases]
        return self.resolve_order(items)

    def resolve_order(self, plugins: list[PhenomenonPlugin] | None = None) -> list[PhenomenonPlugin]:
        items = list(self._plugins.values()) if plugins is None else list(plugins)
        by_id = {p.id: p for p in items}
        incoming: dict[str, set[str]] = {p.id: {d for d in p.depends_on if d in by_id} for p in items}
        ready = sorted([pid for pid, deps in incoming.items() if not deps])
        order: list[str] = []
        while ready:
            pid = ready.pop(0)
            order.append(pid)
            for other in sorted(incoming.keys()):
                deps = incoming[other]
                if pid in deps:
                    deps.remove(pid)
                    if not deps and other not in order and other not in ready:
                        ready.append(other)
                        ready.sort()
        if len(order) != len(items):
            missing = sorted(set(by_id) - set(order))
            raise ValueError(f"plugin dependency cycle or missing dependency: {missing}")
        return [by_id[pid] for pid in order]

    def validate_write_conflicts(self, plugins: list[PhenomenonPlugin] | None = None) -> None:
        items = self.resolve_order(plugins)
        seen: dict[str, str] = {}
        for p in items:
            for field_name in p.writes:
                if field_name in seen:
                    raise ValueError(f"write conflict for {field_name}: {seen[field_name]} and {p.id}")
                seen[field_name] = p.id


def parse_overrides(items: list[str]) -> dict[str, dict[str, Any]]:
    out: dict[str, dict[str, Any]] = {}
    for item in items:
        if "=" not in item:
            raise ValueError(f"expected plugin.<id>.<key>=value, got {item!r}")
        left, raw = item.split("=", 1)
        parts = left.split(".")
        if len(parts) < 3 or parts[0] != "plugin":
            raise ValueError(f"expected plugin.<id>.<key>=value, got {item!r}")
        plugin_id = ".".join(parts[1:-1])
        key = parts[-1]
        try:
            value: Any = json.loads(raw)
        except Exception:
            value = raw
        out.setdefault(plugin_id, {})[key] = value
    return out


def from_legacy_relief_plugin(plugin: Any, *, default_sphere: str = "lithosphere") -> PhenomenonPlugin:
    """Adapt existing planetgen.plugins.Plugin to PhenomenonPlugin."""
    name = getattr(plugin, "name")
    params = dict(getattr(plugin, "parameters", {}))
    source = str(getattr(plugin, "source", ""))
    legacy_kind = getattr(plugin, "kind", None)

    def _apply(ctx: Any) -> None:
        fn = getattr(plugin, "apply")
        fn(ctx)

    return PhenomenonPlugin(
        id=f"{default_sphere}.relief.{name}",
        name=name,
        version="legacy",
        sphere=default_sphere,
        phases=(PHASE_GENERATION,),
        depends_on=(),
        provides=(f"relief.{name}",),
        reads=("relief.height",),
        writes=("relief.height",),
        parameters=params,
        activate=getattr(plugin, "activate", lambda ctx: True),
        init_state=_apply,
        step=None,
        diagnostics=None,
        source=source,
        legacy_kind=legacy_kind,
    )


def load_legacy_relief_plugins(directory: str | Path | None, overrides: list[str] | dict[str, dict[str, Any]] | None = None) -> list[PhenomenonPlugin]:
    from .plugins import load_plugins as load_legacy, parse_overrides as parse_legacy

    ov: dict[str, dict[str, Any]]
    if overrides is None:
        ov = {}
    elif isinstance(overrides, list):
        ov = parse_legacy(overrides)
    else:
        ov = overrides
    legacy = load_legacy(directory, ov)
    return [from_legacy_relief_plugin(p) for p in legacy]
