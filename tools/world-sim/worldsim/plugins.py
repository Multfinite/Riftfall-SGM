from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable
import importlib.util
import sys

PHASE_GENERATION = "generation_initial"
PHASE_SIM_TICK = "simulation_tick"


@dataclass
class PluginSpec:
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

    def summary(self) -> dict[str, Any]:
        return {
            "id": self.id, "name": self.name, "version": self.version,
            "sphere": self.sphere, "phases": list(self.phases),
            "dependsOn": list(self.depends_on), "provides": list(self.provides),
            "reads": list(self.reads), "writes": list(self.writes),
            "parameters": dict(self.parameters), "source": self.source,
        }


class PluginRegistry:
    def __init__(self) -> None:
        self._plugins: dict[str, PluginSpec] = {}

    def register(self, plugin: PluginSpec) -> None:
        if plugin.id in self._plugins:
            raise ValueError(f"duplicate plugin id: {plugin.id}")
        self._plugins[plugin.id] = plugin

    def get(self, plugin_id: str) -> PluginSpec:
        return self._plugins[plugin_id]

    def list(self, *, sphere: str | None = None, phase: str | None = None, enabled_only: bool = False) -> list[PluginSpec]:
        items = list(self._plugins.values())
        if sphere:
            items = [p for p in items if p.sphere == sphere]
        if phase:
            items = [p for p in items if phase in p.phases]
        if enabled_only:
            items = [p for p in items if bool(p.parameters.get("enabled", True))]
        return self.resolve_order(items)

    def resolve_order(self, plugins: list[PluginSpec] | None = None) -> list[PluginSpec]:
        items = list(self._plugins.values()) if plugins is None else list(plugins)
        by_id = {p.id: p for p in items}
        deps = {p.id: [d for d in p.depends_on if d in by_id] for p in items}
        incoming = {pid: set(ds) for pid, ds in deps.items()}
        ready = sorted([pid for pid, ds in incoming.items() if not ds])
        order: list[str] = []
        while ready:
            pid = ready.pop(0)
            order.append(pid)
            for other, ds in incoming.items():
                if pid in ds:
                    ds.remove(pid)
                    if not ds and other not in order and other not in ready:
                        ready.append(other)
                        ready.sort()
        if len(order) != len(items):
            missing = sorted(set(by_id) - set(order))
            raise ValueError(f"plugin dependency cycle or missing dep: {missing}")
        return [by_id[pid] for pid in order]

    def load_python_dir(self, directory: str | Path, overrides: dict[str, dict[str, Any]] | None = None) -> list[PluginSpec]:
        overrides = overrides or {}
        root = Path(directory)
        if not root.is_dir():
            return []
        loaded: list[PluginSpec] = []
        for path in sorted(root.glob("*.py")):
            if path.name.startswith("_"):
                continue
            spec = importlib.util.spec_from_file_location(f"worldsim_plugin_{path.stem}", path)
            if spec is None or spec.loader is None:
                raise RuntimeError(f"cannot load plugin: {path}")
            module = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = module
            spec.loader.exec_module(module)
            plugin = plugin_from_module(module, source=str(path), overrides=overrides)
            self.register(plugin)
            loaded.append(plugin)
        return self.resolve_order(loaded)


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


def plugin_from_module(module: Any, *, source: str = "", overrides: dict[str, dict[str, Any]] | None = None) -> PluginSpec:
    overrides = overrides or {}
    plugin_id = getattr(module, "ID", getattr(module, "NAME", None))
    name = getattr(module, "NAME", plugin_id)
    if not plugin_id or not name:
        raise RuntimeError(f"plugin module missing ID/NAME: {source}")
    params = dict(getattr(module, "PARAMETERS", {}))
    params.update(overrides.get(str(plugin_id), {}))
    params.update(overrides.get(str(name), {}))  # legacy alias
    return PluginSpec(
        id=str(plugin_id),
        name=str(name),
        version=str(getattr(module, "VERSION", "0.0.0")),
        sphere=str(getattr(module, "SPHERE", "unknown")),
        phases=tuple(getattr(module, "PHASES", ())),
        depends_on=tuple(getattr(module, "DEPENDS_ON", ())),
        provides=tuple(getattr(module, "PROVIDES", ())),
        reads=tuple(getattr(module, "READS", ())),
        writes=tuple(getattr(module, "WRITES", ())),
        parameters=params,
        activate=getattr(module, "activate", lambda ctx: True),
        init_state=getattr(module, "init_state", None),
        step=getattr(module, "step", getattr(module, "apply", None)),
        diagnostics=getattr(module, "diagnostics", None),
        source=source,
    )


