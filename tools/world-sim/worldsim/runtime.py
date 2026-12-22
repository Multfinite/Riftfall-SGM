from __future__ import annotations

import hashlib
import json
from dataclasses import dataclass, field
from typing import Any

from .plugins import PHASE_SIM_TICK, PluginRegistry, PluginSpec
from .state import SCHEMA
from .budgets import budget_report

# [А] Q1/Q4: event/history are additive layer classes. The canonical event
# store is layers.event.*; provenance.lastTick.events is only a debug mirror.
EVENT_LAYER = "event"
DEFAULT_EVENT_FIELD = "sim.event"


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
    # Machine-readable input diagnostics emitted by plugins. A "skip" means the
    # plugin cannot apply at all; "degraded" means it applies but ignores an
    # empty/mismatched input. run_plugins folds these into the provenance record.
    input_events: list[dict[str, Any]] = field(default_factory=list)

    def get_layer(self, cls: str, field_id: str, default: Any = None) -> Any:
        return self.state.get("layers", {}).get(cls, {}).get(field_id, default)

    def set_layer(self, cls: str, field_id: str, value: Any) -> None:
        self.state.setdefault("layers", {}).setdefault(cls, {})[field_id] = value

    def _record_input(self, kind: str, reason: str, details: dict[str, Any]) -> None:
        self.input_events.append({"kind": kind, "reason": str(reason), "details": dict(details)})

    def skip(self, reason: str, **details: Any) -> None:
        """Report that the plugin cannot apply; the record becomes status=skipped.

        Convention: call skip(...) then return from step/init_state immediately.
        """
        self._record_input("skip", reason, details)

    def degrade(self, reason: str, **details: Any) -> None:
        """Report an ignored empty/mismatched input while still applying."""
        self._record_input("degraded", reason, details)


def _events_digest(records: list[dict[str, Any]]) -> str:
    """Stable checksum over canonical event records (provenance/determinism)."""
    payload = json.dumps(records, sort_keys=True, ensure_ascii=False, separators=(",", ":"))
    return "sha256:" + hashlib.sha256(payload.encode("utf-8")).hexdigest()


def publish_events(ctx: SimulationContext, *, t: int | None = None) -> list[dict[str, Any]]:
    """Fold ctx.events into the canonical append-only layers.event.* store.

    [А] Q4: layers.event.* is canonical; provenance.lastTick.events is only a
    debug mirror/index. Records are normalized to the record shape, assigned a
    deterministic recordId and deduplicated by recordId, so repeat ticks stay
    append-only and the mirror cannot drift from the canonical store.

    Returns the canonical records published on this tick (for the mirror).
    An empty ctx.events is a no-op: states without events are left untouched.
    """
    if not ctx.events:
        return []
    rec_t = int(t if t is not None else ctx.t)
    layer = ctx.state.setdefault("layers", {}).setdefault(EVENT_LAYER, {})
    published: list[dict[str, Any]] = []
    for idx, raw in enumerate(ctx.events):
        if not isinstance(raw, dict):
            continue
        rec = dict(raw)
        field_id = str(rec.pop("fieldId", None) or DEFAULT_EVENT_FIELD)
        rec.setdefault("recordSchema", "planet.geology/record/1")
        rec.setdefault("recordId", f"{field_id}:t{rec_t:09d}:{idx:04d}")
        rec.setdefault("t", rec_t)
        rec.setdefault("dtSeconds", ctx.dt_seconds)
        rec.setdefault("proxy", True)
        rec.setdefault("source", "derived")
        field = layer.setdefault(field_id, {
            "kind": "table",
            "units": "1",
            "appendOnly": True,
            "recordSchema": "planet.geology/record/1",
            "data": [],
        })
        data = field.get("data")
        if not isinstance(data, list):
            data = field["data"] = []
        if any(isinstance(e, dict) and e.get("recordId") == rec["recordId"] for e in data):
            continue
        data.append(rec)
        published.append(rec)
    return published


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
        before_events = len(ctx.input_events)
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
            events = ctx.input_events[before_events:]
            skips = [e for e in events if e.get("kind") == "skip"]
            degraded = [e for e in events if e.get("kind") == "degraded"]
            if skips:
                # A plugin that called ctx.skip(...) must not be reported as applied.
                rec["status"] = "skipped"
                rec["reason"] = skips[0]["reason"]
                rec["skipEvents"] = skips
            else:
                rec["status"] = "applied"
                if plugin.diagnostics:
                    rec["diagnostics"] = plugin.diagnostics(ctx)
            if degraded:
                rec["degradedInputs"] = degraded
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


# Minimal flux metadata (additive). Units are proxy units reported by plugins.
FLUX_META: dict[str, dict[str, str]] = {
    "atmosphere.precip_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "atmosphere.rain_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "atmosphere.snow_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "atmosphere.evap_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "atmosphere.net_water_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_balance"},
    "hydrology.runoff_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "hydrology.infiltration_mm": {"class": "water", "units": "mm/step", "kind": "proxy_mass_flux"},
    "cryosphere.snow_melt_mm": {"class": "ice", "units": "mm/step", "kind": "proxy_mass_flux"},
    "energy.solar_forcing_wm2": {"class": "energy", "units": "W/m^2", "kind": "proxy_forcing"},
}


def _flux_meta(name: str) -> dict[str, str]:
    if name in FLUX_META:
        return dict(FLUX_META[name])
    n = str(name)
    cls = "water" if any(x in n for x in ("precip", "rain", "snow", "evap", "water", "runoff", "infiltration", "moisture", "salinity")) else (
        "ice" if "ice" in n or "melt" in n else ("energy" if any(x in n for x in ("energy", "solar", "forcing", "heat", "temp")) else "other")
    )
    units = "W/m^2" if cls == "energy" else ("mm/step" if cls in ("water", "ice") else "unknown")
    return {"class": cls, "units": units, "kind": "proxy"}


def _accumulate_ledger(state: dict[str, Any], *, t: int, dt_seconds: int, fluxes: dict[str, float]) -> dict[str, Any]:
    prov = state.setdefault("provenance", {})
    ledger = prov.setdefault("budgetLedger", {
        "schema": "planet.budget-ledger/1",
        "dtSeconds": int(dt_seconds),
        "steps": 0,
        "totals": {},
        "last": {},
        "bySphere": {},
        "byClass": {},
        "drift": {},
        "fluxMeta": {},
    })
    ledger["dtSeconds"] = int(dt_seconds)
    ledger["t"] = int(t)
    ledger["steps"] = int(ledger.get("steps", 0)) + 1
    ledger["last"] = {k: float(v) for k, v in fluxes.items()}
    totals = ledger.setdefault("totals", {})
    by_sphere = ledger.setdefault("bySphere", {})
    by_class = ledger.setdefault("byClass", {})
    drift = ledger.setdefault("drift", {})
    flux_meta = ledger.setdefault("fluxMeta", {})
    for k, v in fluxes.items():
        fv = float(v)
        totals[k] = float(totals.get(k, 0.0)) + fv
        sphere = str(k).split(".", 1)[0] if "." in str(k) else "global"
        sph = by_sphere.setdefault(sphere, {})
        sph[k] = float(sph.get(k, 0.0)) + fv
        meta = _flux_meta(str(k))
        flux_meta[str(k)] = meta
        cls = meta["class"]
        c = by_class.setdefault(cls, {"units": meta.get("units", "unknown"), "total": 0.0, "count": 0})
        c["total"] = float(c.get("total", 0.0)) + fv
        c["count"] = int(c.get("count", 0)) + 1
        c["units"] = meta.get("units", c.get("units", "unknown"))
        # Drift = cumulative signed total per class (proxy). Near-zero is not expected for all classes;
        # this makes accumulation explicit and machine-checkable.
        drift[cls] = float(drift.get(cls, 0.0)) + fv
    return ledger


def step_state(state: dict[str, Any], *, dt_seconds: int, registry: PluginRegistry | None = None, strict: bool = True, global_params: dict[str, Any] | None = None) -> dict[str, Any]:
    if state.get("schema") != SCHEMA:
        raise ValueError(f"unsupported schema: {state.get('schema')!r}")
    prev = json.loads(json.dumps(state))
    out = json.loads(json.dumps(state))  # cheap deep copy for skeleton
    # E1/E2: one-way vector->grid cache. When vector-native GEN wrote boundary
    # arcs (vector-feature tables), derive the legacy diagnostic grids the SIM
    # plugins consume. Explicit, digest-keyed, regenerable; if the vector
    # tables are absent nothing is written and plugins skip honestly.
    if bool((global_params or {}).get("vector_bridge", True)):
        from .vector_bridge import derive_vector_diagnostic_grids
        derive_vector_diagnostic_grids(
            out,
            planet_radius_km=float((global_params or {}).get("planet_radius_km", 9556.5) or 9556.5),
        )
    meta = out.setdefault("meta", {})
    t = int(meta.get("t", 0))
    ctx = SimulationContext(state=out, dt_seconds=int(dt_seconds), t=t, params=dict(global_params or {}))
    plugins = registry.list(phase=PHASE_SIM_TICK) if registry else []
    run_plugins(ctx, plugins, phase=PHASE_SIM_TICK, strict=strict)
    new_t = t + int(dt_seconds)
    # [А] Q4: publish the event bus into the canonical layers.event.* store
    # before the debug mirror is written.
    canonical_events = publish_events(ctx, t=new_t)
    meta["t"] = new_t
    meta["dtSeconds"] = int(dt_seconds)
    meta["producer"] = "worldsim"
    meta.setdefault("history", [])
    meta["history"].append({"t": new_t, "dtSeconds": int(dt_seconds), "plugins": [r["id"] for r in ctx.provenance if r.get("status") == "applied"]})
    ledger = _accumulate_ledger(out, t=new_t, dt_seconds=int(dt_seconds), fluxes=ctx.fluxes)
    skipped = [
        {"id": r.get("id"), "phase": r.get("phase"), "reason": r.get("reason"), "skipEvents": r.get("skipEvents", [])}
        for r in ctx.provenance if r.get("status") == "skipped"
    ]
    degraded = [
        {"id": r.get("id"), "phase": r.get("phase"), "degradedInputs": r.get("degradedInputs", [])}
        for r in ctx.provenance if r.get("degradedInputs")
    ]
    out.setdefault("provenance", {})["lastTick"] = {
        "t": new_t,
        "plugins": ctx.provenance,
        "skipped": skipped,
        "degraded": degraded,
        "fluxes": dict(ctx.fluxes),
        # Mirror/index of the canonical layers.event.* records (never a second
        # source of truth): same records, plus a checksum for G10 [А] Q4.
        "events": [dict(e) for e in canonical_events],
        "eventsDigest": _events_digest(canonical_events),
    }
    budget = budget_report(out, t=new_t, dt_seconds=int(dt_seconds), prev_state=prev)
    if ctx.fluxes:
        budget["fluxes"] = dict(ctx.fluxes)
    budget["ledger"] = {
        "steps": ledger.get("steps"),
        "totals": ledger.get("totals", {}),
        "byClass": ledger.get("byClass", {}),
        "drift": ledger.get("drift", {}),
        "fluxMeta": ledger.get("fluxMeta", {}),
    }
    budget["context"] = {"skippedPlugins": skipped, "degradedPlugins": degraded}
    out.setdefault("provenance", {})["budget"] = budget
    return out
