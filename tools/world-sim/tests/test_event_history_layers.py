"""W1-S1.0: additive event/history layers, ordered delta changes, append op.

Covers [А] Q1/Q4/Q12:
- event/history are additive layer classes of planet.state/1;
- layers.event.* is canonical, provenance.lastTick.events is a mirror;
- delta changes are ordered, `len` is optional/ignored, `append` is an
  ordinary list change;
- field export / delta stitch do not trip over the new table layers.
"""
import json
import subprocess
import sys
import tempfile
from copy import deepcopy
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.delta import apply_delta, apply_state_delta, diff_data, make_state_delta
from worldsim.field_export import export_state_fields
from worldsim.plugins import PHASE_SIM_TICK, PluginRegistry, PluginSpec
from worldsim.runtime import step_state
from worldsim.state import validate_state


def _base_state():
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400, "seed": "0x1"},
        "grid": {"nx": 2, "ny": 2, "originLon": -180.0, "originLat": 90.0},
        "layers": {
            "static": {"land_mask": {"kind": "mask", "units": "1", "data": [[1, 0], [0, 1]]}},
            "initial": {"atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0], [12.0, 13.0]]}},
            "diagnostic": {},
            "event": {"lithosphere.seismic_event": {"kind": "table", "units": "1", "appendOnly": True, "data": []}},
            "history": {"lithosphere.plate_history_ref": {"kind": "table", "units": "1", "appendOnly": True, "data": []}},
        },
        "provenance": {"source": "t0"},
    }


def test_append_op_and_ordered_sparse_semantics():
    # `append` is an ordinary change on a list [А] Q12.
    assert apply_delta([1, 2], {"op": "append", "value": 3}) == [1, 2, 3]
    # Changes are applied in list order: later overrides earlier [А] Q12.
    ordered = {"op": "sparse", "changes": [
        {"i": 0, "d": {"op": "set", "value": 9}},
        {"i": 0, "d": {"op": "set", "value": 5}},
    ]}
    assert apply_delta([0, 1], ordered) == [5, 1]
    # `len` is optional and ignored, even when stale (old deltas stay valid).
    with_len = {"op": "sparse", "len": 999, "changes": [{"i": 0, "d": {"op": "set", "value": 7}}]}
    assert apply_delta([0, 1], with_len) == [7, 1]
    # No `len` is emitted by the builder.
    d = diff_data([0, 1], [7, 1])
    assert d["op"] == "sparse" and "len" not in d
    # Append at the current end index extends the list; holes are rejected.
    at_end = {"op": "sparse", "changes": [{"i": 2, "d": {"op": "append", "value": "x"}}]}
    assert apply_delta(["a", "b"], at_end) == ["a", "b", "x"]
    try:
        apply_delta(["a"], {"op": "sparse", "changes": [{"i": 3, "d": {"op": "set", "value": "z"}}]})
    except ValueError:
        pass
    else:
        raise AssertionError("sparse index beyond end must be rejected")


def test_state_delta_event_history_roundtrip():
    base = _base_state()
    new = deepcopy(base)
    new["meta"]["t"] = 86400
    new["layers"]["event"]["lithosphere.seismic_event"]["data"].append(
        {"recordId": "seismic:t00086400:0001", "eventType": "earthquake"})
    new["layers"]["history"]["lithosphere.plate_history_ref"]["data"].append(
        {"recordId": "phr-1", "frameId": "ma-120", "mode": "bake-at-gen"})

    d = make_state_delta(base, new, base_ref="state.t000000000.json")
    assert "event" in d["layers"] and "history" in d["layers"]
    data_patch = d["layers"]["event"]["changes"]["lithosphere.seismic_event"]["changes"]["data"]
    assert data_patch["op"] == "sparse" and "len" not in data_patch
    assert [c["d"]["op"] for c in data_patch["changes"]] == ["append"]
    assert apply_state_delta(base, d) == new


def test_runtime_publishes_events_to_canonical_layer():
    def emit(ctx):
        ctx.events.append({"fieldId": "lithosphere.seismic_event",
                           "recordId": "seismic:fixed:0001", "type": "earthquake"})
        ctx.events.append({"type": "storm_system", "intensity": 0.7})

    reg = PluginRegistry()
    reg.register(PluginSpec(id="test.event_emitter", name="EventEmitter",
                            phases=(PHASE_SIM_TICK,), sphere="lithosphere",
                            reads=(), writes=(), step=emit))
    state = _base_state()
    out = step_state(state, dt_seconds=86400, registry=reg)

    ev = out["layers"]["event"]
    seismic = ev["lithosphere.seismic_event"]["data"]
    generic = ev["sim.event"]["data"]
    assert [r["recordId"] for r in seismic] == ["seismic:fixed:0001"]
    assert len(generic) == 1
    assert seismic[0]["t"] == 86400 and seismic[0]["dtSeconds"] == 86400
    # lastTick.events is a mirror of the canonical records, not a second truth.
    last = out["provenance"]["lastTick"]
    assert last["events"] == seismic + generic
    assert last["eventsDigest"].startswith("sha256:")
    assert out["layers"]["static"] == state["layers"]["static"]

    # A second tick dedupes explicit recordIds and appends new auto-id records.
    out2 = step_state(out, dt_seconds=86400, registry=reg)
    ev2 = out2["layers"]["event"]
    assert len(ev2["lithosphere.seismic_event"]["data"]) == 1
    assert len(ev2["sim.event"]["data"]) == 2
    all_ids = [r["recordId"] for r in
               ev2["lithosphere.seismic_event"]["data"] + ev2["sim.event"]["data"]]
    assert len(all_ids) == len(set(all_ids))


def test_field_export_ignores_event_history_layers():
    state = _base_state()
    state["layers"]["event"]["lithosphere.seismic_event"]["data"].append(
        {"recordId": "seismic:t00086400:0001"})
    with tempfile.TemporaryDirectory() as td:
        manifest = export_state_fields(state, td, t=0, dt_seconds=86400)
        fids = [f["fieldId"] for f in manifest["fields"]]
        assert not any(f.startswith("state.event.") or f.startswith("state.history.") for f in fids)
        assert all(k[0] in ("static", "initial", "diagnostic") for k in manifest["_cache"])


def test_delta_apply_cli_with_event_history():
    root = Path(__file__).resolve().parents[1]
    base = _base_state()
    new = deepcopy(base)
    new["meta"]["t"] = 86400
    new["layers"]["event"]["lithosphere.seismic_event"]["data"].append(
        {"recordId": "seismic:t00086400:0001", "eventType": "earthquake"})
    delta = make_state_delta(base, new, base_ref="base.json")
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        (td / "base.json").write_text(json.dumps(base), encoding="utf-8")
        (td / "delta.json").write_text(json.dumps(delta), encoding="utf-8")
        r = subprocess.run(
            [sys.executable, "-m", "worldsim.delta_apply", "--base", str(td / "base.json"),
             "--delta", str(td / "delta.json"), "--out", str(td / "out.json")],
            cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr
        got = json.loads((td / "out.json").read_text(encoding="utf-8"))
        assert got == new


def test_cli_with_event_history_state_smoke():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        inp = td / "state.json"
        inp.write_text(json.dumps(_base_state()), encoding="utf-8")
        out = td / "out"
        r = subprocess.run(
            [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out),
             "--steps", "2", "--dt-seconds", "86400", "--delta-every", "1",
             "--snapshot-every", "0", "--checkpoint-every", "999", "--delta-base", "t0",
             "--export-fields-every", "1"],
            cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr

        base = json.loads((out / "state.t000000000.json").read_text(encoding="utf-8"))
        validate_state(base)
        delta = json.loads((out / "deltas" / "delta.t000086400.json").read_text(encoding="utf-8"))
        rebuilt = apply_state_delta(base, delta)
        validate_state(rebuilt)
        assert "event" in rebuilt["layers"] and "history" in rebuilt["layers"]
        idx = json.loads((out / "field-slices" / "index.t000086400.json").read_text(encoding="utf-8"))
        assert not any(f["fieldId"].startswith("state.event") for f in idx["fields"])


if __name__ == "__main__":
    test_append_op_and_ordered_sparse_semantics()
    test_state_delta_event_history_roundtrip()
    test_runtime_publishes_events_to_canonical_layer()
    test_field_export_ignores_event_history_layers()
    test_delta_apply_cli_with_event_history()
    test_cli_with_event_history_state_smoke()
    print("ok")
