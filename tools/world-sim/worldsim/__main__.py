from __future__ import annotations

import argparse
import json
from pathlib import Path

from .plugins import PluginRegistry, parse_overrides
from .runtime import step_state
from .state import load_state, save_state
from .graph_viz import GraphProcessVizSink
from .delta import make_state_delta


def _write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    ap = argparse.ArgumentParser(description="World simulation tick runner (SIM-0)")
    ap.add_argument("--state", required=True, help="Input planet.state/1 JSON (or ignored when --resume finds latest)")
    ap.add_argument("--out", default="out", help="Output directory")
    ap.add_argument("--steps", type=int, default=1)
    ap.add_argument("--dt-seconds", type=int, default=86400)
    ap.add_argument("--plugins", default=str(Path(__file__).resolve().parents[1] / "plugins"), help="Plugin directory")
    ap.add_argument("--set", action="append", default=[], metavar="plugin.<id>.<key>=value", help="Plugin parameter override")
    ap.add_argument("--strict", action="store_true", help="Fail on plugin errors")
    ap.add_argument("--resume", action="store_true", help="Resume from <out>/state.latest.json if present")
    ap.add_argument("--checkpoint-every", type=int, default=1, help="Write checkpoint/progress every N ticks")
    ap.add_argument("--graph-viz-url", default=None, help="Graph-process-visualizer base URL")
    ap.add_argument("--graph-viz-id", default=None, help="Graph-process-visualizer process id")
    ap.add_argument("--snapshot-every", type=int, default=0, help="Write full state snapshot every N ticks (0=only latest/final)")
    ap.add_argument("--delta-every", type=int, default=0, help="Write delta snapshots every N ticks (0=disabled)")
    ap.add_argument("--delta-base", choices=["t0", "checkpoint"], default="checkpoint", help="Base for delta snapshots")
    args = ap.parse_args()

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    state_path = Path(args.state)
    latest = out / "state.latest.json"
    if args.resume and latest.exists():
        state_path = latest
    state = load_state(state_path)
    t0_state = json.loads(json.dumps(state))
    last_checkpoint_state = json.loads(json.dumps(state))
    last_checkpoint_ref = f"state.t{int(state['meta'].get('t', 0)):09d}.json"

    registry = PluginRegistry()
    overrides = parse_overrides(args.set)
    loaded = registry.load_python_dir(args.plugins, overrides=overrides)
    for pid, ov in overrides.items():
        try:
            p = registry.get(pid)
            p.parameters.update(ov)
        except Exception:
            pass

    history_path = out / "budget-history.jsonl"
    ck_path = out / "sim-checkpoint.json"
    progress_path = out / "progress.json"
    deltas_dir = out / "deltas"
    snaps_dir = out / "snapshots"
    total = max(0, args.steps)
    done = 0
    viz = None
    if args.graph_viz_url and args.graph_viz_id:
        viz = GraphProcessVizSink(args.graph_viz_url, args.graph_viz_id)
    else:
        viz = GraphProcessVizSink.from_env()
    for i in range(total):
        state = step_state(state, dt_seconds=args.dt_seconds, registry=registry, strict=bool(args.strict))
        done = i + 1
        t = int(state['meta']['t'])
        budget = (state.get("provenance") or {}).get("budget")
        if budget is not None:
            with history_path.open("a", encoding="utf-8", newline="\n") as fh:
                fh.write(json.dumps(budget, ensure_ascii=False) + "\n")

        do_checkpoint = args.checkpoint_every <= 1 or done % args.checkpoint_every == 0 or done == total
        do_snapshot = args.snapshot_every > 0 and (done % args.snapshot_every == 0 or done == total)
        do_delta = args.delta_every > 0 and (done % args.delta_every == 0 or done == total)

        if do_checkpoint or do_snapshot or do_delta:
            save_state(latest, state)
            ck = {
                "schema": "worldsim.checkpoint/1",
                "t": t,
                "dtSeconds": args.dt_seconds,
                "stepsDone": done,
                "stepsTotal": total,
                "sourceState": str(state_path),
            }
            prog = {
                "schema": "worldsim.progress/1",
                "status": "running" if done < total else "done",
                "t": t,
                "stepsDone": done,
                "stepsTotal": total,
                "percent": round(100.0 * done / max(1, total), 3),
                "budget": (budget or {}).get("status"),
            }
            _write_json(ck_path, ck)
            _write_json(progress_path, prog)
            if viz is not None:
                viz.post({"type":"tick","t":prog["t"],"stepsDone":done,"stepsTotal":total,"percent":prog["percent"],"budget":prog.get("budget")})

        # Full snapshot: either explicit cadence or default checkpoint snapshots.
        if do_snapshot or (args.snapshot_every == 0 and do_checkpoint):
            snap_name = f"state.t{t:09d}.json"
            save_state(out / snap_name, state)
            save_state(snaps_dir / snap_name, state)
            last_checkpoint_state = json.loads(json.dumps(state))
            last_checkpoint_ref = snap_name

        # Delta snapshot: store patch from t0 or last full checkpoint.
        if do_delta:
            base = t0_state if args.delta_base == "t0" else last_checkpoint_state
            base_ref = "state.t000000000.json" if args.delta_base == "t0" else last_checkpoint_ref
            delta = make_state_delta(base, state, base_ref=base_ref)
            _write_json(deltas_dir / f"delta.t{t:09d}.json", delta)

    if total == 0:
        save_state(latest, state)
        _write_json(progress_path, {"schema": "worldsim.progress/1", "status": "done", "t": state.get("meta", {}).get("t"), "stepsDone": 0, "stepsTotal": 0, "percent": 100.0})

    _write_json(out / "plugins.json", [p.summary() for p in loaded])
    budget = (state.get("provenance") or {}).get("budget")
    if budget is not None:
        _write_json(out / "budget-report.json", budget)
    print(json.dumps({
        "schema": state.get("schema"),
        "t": state.get("meta", {}).get("t"),
        "steps": args.steps,
        "plugins": [p.id for p in loaded],
        "enabledPlugins": [p.id for p in loaded if bool(p.parameters.get("enabled", True))],
        "budget": (budget or {}).get("status"),
        "storage": {"snapshotEvery": args.snapshot_every, "deltaEvery": args.delta_every, "deltaBase": args.delta_base},
    }, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
