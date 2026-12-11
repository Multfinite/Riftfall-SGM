"""No-op diagnostics: empty/missing/mismatched inputs must be explicit in provenance."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.plugins import PluginRegistry, PluginSpec, PHASE_SIM_TICK
from worldsim.runtime import SimulationContext, run_plugins, step_state


def _base_state():
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 2, "ny": 2},
        "layers": {
            "static": {
                "ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 1], [1, 0]]},
                "elevation_m": {"kind": "scalar", "units": "m", "data": [[0, 100], [0, 100]]},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0], [12.0, 13.0]]},
                "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": [[0.3, 0.4], [0.5, 0.2]]},
            },
            "diagnostic": {"surface.albedo": {"kind": "scalar", "units": "1", "data": [[0.2, 0.2], [0.2, 0.2]]}},
        },
    }


def _registry():
    reg = PluginRegistry()
    reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
    return reg


def _record(out, plugin_id, phase="simulation_tick"):
    recs = [r for r in out["provenance"]["lastTick"]["plugins"]
            if r.get("id") == plugin_id and r.get("phase") == phase]
    assert recs, f"no provenance record for {plugin_id}/{phase}"
    return recs[-1]


def test_missing_required_input_is_reported_as_skip():
    state = _base_state()
    state["layers"]["initial"].pop("atmosphere.cloud_fraction")
    out = step_state(state, dt_seconds=86400, registry=_registry())
    rec = _record(out, "atmosphere.precipitation")
    assert rec["status"] == "skipped"
    assert rec["reason"] == "missing-input"
    assert rec["skipEvents"][0]["details"]["field"] == "initial.atmosphere.cloud_fraction"
    assert "atmosphere.precipitation_rate_mm_day" not in out["layers"]["diagnostic"]


def test_empty_input_grid_is_reported_as_skip():
    state = _base_state()
    state["layers"]["initial"]["atmosphere.cloud_fraction"] = {
        "kind": "scalar", "units": "1", "data": []
    }
    out = step_state(state, dt_seconds=86400, registry=_registry())
    rec = _record(out, "atmosphere.precipitation")
    assert rec["status"] == "skipped"
    assert rec["reason"] == "empty-grid"
    assert rec["skipEvents"][0]["details"]["actual"] == [0, 0]


def test_mismatched_input_grid_is_reported_as_degraded_not_silent():
    state = _base_state()
    # driving grid is 2x2, temperature arrives as 1x2: plugin still applies but must report it
    state["layers"]["initial"]["atmosphere.surface_temp_c"]["data"] = [[1.0, 2.0]]
    out = step_state(state, dt_seconds=86400, registry=_registry())
    rec = _record(out, "atmosphere.precipitation")
    assert rec["status"] == "applied"
    degraded = rec.get("degradedInputs", [])
    assert any(e["reason"] == "shape-mismatch"
               and e["details"].get("field") == "initial.atmosphere.surface_temp_c"
               and e["details"].get("expected") == [2, 2]
               and e["details"].get("actual") == [1, 2]
               for e in degraded), degraded


def test_skip_reasons_persist_in_lasttick_and_budget_context():
    state = _base_state()
    state["layers"]["initial"].pop("atmosphere.cloud_fraction")
    state["layers"]["initial"].pop("atmosphere.surface_temp_c")
    out = step_state(state, dt_seconds=86400, registry=_registry())
    last = out["provenance"]["lastTick"]
    assert any(s["id"] == "atmosphere.precipitation" and s["reason"] == "missing-input"
               for s in last["skipped"])
    assert any(s["id"] == "cryosphere.sea_ice" and s["reason"] == "missing-input"
               for s in last["skipped"])
    ctx_skips = out["provenance"]["budget"]["context"]["skippedPlugins"]
    assert any(s["id"] == "atmosphere.precipitation" and s["reason"] == "missing-input"
               for s in ctx_skips)
    assert any(s["id"] == "cryosphere.sea_ice" and s["reason"] == "missing-input"
               for s in ctx_skips)
    assert out["provenance"]["budget"]["status"] in ("ok", "warn", "fail")


def test_runtime_ctx_skip_records_reason():
    ctx = SimulationContext(state={"grid": {"nx": 1, "ny": 1}, "layers": {}}, dt_seconds=1)

    def skipper(c):
        c.skip("synthetic-reason", field="x.y", detail=7)

    spec = PluginSpec(id="x.skip", name="X", version="1", sphere="test",
                      phases=(PHASE_SIM_TICK,), step=skipper)
    recs = run_plugins(ctx, [spec])
    assert recs[0]["status"] == "skipped"
    assert recs[0]["reason"] == "synthetic-reason"
    assert recs[0]["skipEvents"][0]["details"] == {"field": "x.y", "detail": 7}


def test_runtime_ctx_degrade_keeps_applied_status():
    ctx = SimulationContext(state={"grid": {"nx": 1, "ny": 1}, "layers": {}}, dt_seconds=1)

    def degraded(c):
        c.degrade("shape-mismatch", field="a.b", expected=[1, 1], actual=[2, 2])
        c.state["marker"] = True

    spec = PluginSpec(id="x.degrade", name="X", version="1", sphere="test",
                      phases=(PHASE_SIM_TICK,), step=degraded)
    recs = run_plugins(ctx, [spec])
    assert recs[0]["status"] == "applied"
    assert ctx.state["marker"] is True
    assert recs[0]["degradedInputs"][0]["reason"] == "shape-mismatch"


def test_existing_disabled_skip_reason_unchanged():
    ctx = SimulationContext(state={"grid": {"nx": 1, "ny": 1}, "layers": {}}, dt_seconds=1)
    spec = PluginSpec(id="x.disabled", name="X", version="1", sphere="test",
                      phases=(PHASE_SIM_TICK,), parameters={"enabled": False},
                      step=lambda c: c.state.update(marker=True))
    recs = run_plugins(ctx, [spec])
    assert recs[0]["status"] == "skipped"
    assert recs[0]["reason"] == "disabled"
    assert "marker" not in ctx.state


if __name__ == "__main__":
    for _name in sorted(n for n in dir() if n.startswith("test_")):
        globals()[_name]()
    print("ok")
