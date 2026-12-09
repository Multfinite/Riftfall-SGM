from __future__ import annotations

import json
from dataclasses import dataclass, field
from typing import Any

from .plugins import PHASE_SIM_TICK, PluginRegistry, PluginSpec
from .state import SCHEMA
from .budgets import budget_report


@dataclass
class SimulationContext:
    state: dict[str, Any]
    dt_seconds: int
    t: int = 0
    rng_seed: int = 0
    params: dict[str, Any] = field(default_factory=dict)
    fluxes: dict[str, float] = field(default_factory=dict)
    events: list[dict[str, Any]] = field(default_factory=list)
    provenance: list[dict[str, Any]] = field(default_factory=list)

    def get_layer(self, cls: str, field_id: str, default: Any = None) -> Any:
        return self.state.get("layers", {}).get(cls, {}).get(field_id, default)

    def set_layer(self, cls: str, field_id: str, value: Any) -> None:
        self.state.setdefault("layers", {}).setdefault(cls, {})[field_id] = value


def detect_write_conflicts(plugins: list[PluginSpec]) -> list[dict[str, Any]]:
    writers: dict[str, list[str]] = {}
    for p in plugins:
        for w in p.writes:
            writers.setdefault(str(w), []).append(p.id)
    conflicts = []
    for field_name, ids in sorted(writers.items()):
        if len(ids) > 1:
            conflicts.append({"field": field_name, "writers": ids, "status": "conflict"})
    return conflicts


def run_plugins(ctx: SimulationContext, plugins: list[PluginSpec], *, phase: str = PHASE_SIM_TICK, strict: bool = True) -> list[dict[str, Any]]:
    results: list[dict[str, Any]] = []
    conflicts = detect_write_conflicts(plugins)
    if conflicts:
        ctx.state.setdefault("provenance", {}).setdefault("writeConflicts", []).extend(conflicts)
        strict_conflicts = bool((ctx.params or {}).get("strict_write_conflicts", False))
        rec_conf = {"id": "runtime.write_conflicts", "version": "1", "sphere": "runtime", "phase": phase, "status": "warn", "conflicts": conflicts}
        if strict_conflicts:
            rec_conf["status"] = "error"
            results.append(rec_conf)
            ctx.provenance.extend(results)
            raise ValueError(f"write conflicts detected: {conflicts}")
        results.append(rec_conf)
    for plugin in plugins:
        rec: dict[str, Any] = {"id": plugin.id, "version": plugin.version, "sphere": plugin.sphere, "phase": phase, "status": "skipped"}
        prev_params = ctx.params
        try:
            merged = {**(prev_params or {}), **(plugin.parameters or {})}
            ctx.params = merged
            if phase not in plugin.phases:
                rec["reason"] = "phase-not-supported"
                results.append(rec); continue
            if not bool(merged.get("enabled", True)):
                rec["reason"] = "disabled"
                results.append(rec); continue
            if not plugin.activate(ctx):
                rec["reason"] = "activate-false"
                results.append(rec); continue
            fn = plugin.step if phase == PHASE_SIM_TICK else plugin.init_state
            if fn is None:
                rec["reason"] = "no-handler"
                results.append(rec); continue
            fn(ctx)
            rec["status"] = "applied"
            if plugin.diagnostics:
                rec["diagnostics"] = plugin.diagnostics(ctx)
        except Exception as e:
            rec["status"] = "error"
            rec["error"] = f"{type(e).__name__}: {e}"
            if strict:
                results.append(rec)
                ctx.provenance.extend(results)
                raise
        finally:
            ctx.params = prev_params
        results.append(rec)
    ctx.provenance.extend(results)
    return results


def _accumulate_ledger(state: dict[str, Any], *, t: int, dt_seconds: int, fluxes: dict[str, float]) -> dict[str, Any]:
    prov = state.setdefault("provenance", {})
    ledger = prov.setdefault("budgetLedger", {
        "schema": "planet.budget-ledger/1",
        "dtSeconds": int(dt_seconds),
        "steps": 0,
        "totals": {},
        "last": {},
        "bySphere": {},
    })
    ledger["dtSeconds"] = int(dt_seconds)
    ledger["t"] = int(t)
    ledger["steps"] = int(ledger.get("steps", 0)) + 1
    ledger["last"] = {k: float(v) for k, v in fluxes.items()}
    totals = ledger.setdefault("totals", {})
    by_sphere = ledger.setdefault("bySphere", {})
    for k, v in fluxes.items():
        fv = float(v)
        totals[k] = float(totals.get(k, 0.0)) + fv
        sphere = str(k).split(".", 1)[0] if "." in str(k) else "global"
        sph = by_sphere.setdefault(sphere, {})
        sph[k] = float(sph.get(k, 0.0)) + fv
    return ledger


def step_state(state: dict[str, Any], *, dt_seconds: int, registry: PluginRegistry | None = None, strict: bool = True, global_params: dict[str, Any] | None = None) -> dict[str, Any]:
    if state.get("schema") != SCHEMA:
        raise ValueError(f"unsupported schema: {state.get('schema')!r}")
    prev = json.loads(json.dumps(state))
    out = json.loads(json.dumps(state))  # cheap deep copy for skeleton
    meta = out.setdefault("meta", {})
    t = int(meta.get("t", 0))
    ctx = SimulationContext(state=out, dt_seconds=int(dt_seconds), t=t, params=dict(global_params or {}))
    plugins = registry.list(phase=PHASE_SIM_TICK) if registry else []
    run_plugins(ctx, plugins, phase=PHASE_SIM_TICK, strict=strict)
    new_t = t + int(dt_seconds)
    meta["t"] = new_t
    meta["dtSeconds"] = int(dt_seconds)
    meta["producer"] = "worldsim"
    meta.setdefault("history", [])
    meta["history"].append({"t": new_t, "dtSeconds": int(dt_seconds), "plugins": [r["id"] for r in ctx.provenance if r.get("status") == "applied"]})
    ledger = _accumulate_ledger(out, t=new_t, dt_seconds=int(dt_seconds), fluxes=ctx.fluxes)
    out.setdefault("provenance", {})["lastTick"] = {
        "t": new_t,
        "plugins": ctx.provenance,
        "fluxes": dict(ctx.fluxes),
        "events": list(ctx.events),
    }
    budget = budget_report(out, t=new_t, dt_seconds=int(dt_seconds), prev_state=prev)
    if ctx.fluxes:
        budget["fluxes"] = dict(ctx.fluxes)
    budget["ledger"] = {"steps": ledger.get("steps"), "totals": ledger.get("totals", {})}
    out.setdefault("provenance", {})["budget"] = budget
    return out
