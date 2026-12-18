"""Compatibility adapter for legacy relief plugins.

Legacy plugins expose NAME/PARAMETERS/activate/apply (and optional
modify_isolines) as plain module-level objects. This adapter wraps them into
Landform instances with a manifest and provenance.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from .schema import default_manifest


@dataclass
class LegacyReliefAdapter:
    """Wrap a legacy plugin module/object as a landform."""

    legacy: Any
    source: str = ""

    def __post_init__(self) -> None:
        name = getattr(self.legacy, "NAME", getattr(self.legacy, "name", "unknown"))
        parameters = dict(getattr(self.legacy, "PARAMETERS", getattr(self.legacy, "parameters", {})))
        self.name = name
        self.parameters = parameters
        self.manifest = default_manifest(name, parameters)
        self.id = self.manifest.id
        self.reads = self.manifest.reads
        self.writes = self.manifest.writes
        self.source = self.source or str(getattr(self.legacy, "source", ""))
        self.kind = getattr(self.legacy, "kind", "legacy")

    def activate(self, ctx) -> bool:
        fn = getattr(self.legacy, "activate", None)
        return True if fn is None else bool(fn(ctx))

    def apply(self, ctx) -> None:
        fn = getattr(self.legacy, "apply", None)
        if fn is None:
            raise RuntimeError(f"плагин {self.name}: нет функции apply")
        # propagate per-call params to legacy object when possible
        if hasattr(self.legacy, "parameters") and isinstance(ctx.params, dict):
            try:
                self.legacy.parameters = dict(ctx.params)
            except Exception:
                pass
        fn(ctx)

    def modify_isolines(self, ctx):
        fn = getattr(self.legacy, "modify_isolines", None)
        if fn is None:
            return None
        return fn(ctx)

    def provenance(self, *, status: str, detail: str | None = None) -> dict[str, Any]:
        rec: dict[str, Any] = {
            "id": self.id,
            "name": self.name,
            "kind": self.kind,
            "source": self.source,
            "status": status,
            "reads": list(self.reads),
            "writes": list(self.writes),
            "parameters": dict(self.parameters),
        }
        if detail:
            rec["detail"] = detail
        return rec

    def summary(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "kind": self.kind,
            "source": self.source,
            "parameters": dict(self.parameters),
            "reads": list(self.reads),
            "writes": list(self.writes),
        }


def from_legacy_relief_plugin(plugin: Any, *, source: str = "") -> LegacyReliefAdapter:
    return LegacyReliefAdapter(plugin, source=source)
