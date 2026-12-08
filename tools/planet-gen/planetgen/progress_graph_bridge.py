"""Bridge planet.progress/1 (progress.json / SSE) to graph-process-visualizer.

Usage:
  python -m planetgen.progress_graph_bridge --progress-file out/progress.json --viz-url http://localhost:8787 --process-id sim-1

Works for generator and any simulation server that writes planet.progress/1.
"""
from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

from .graph_viz import GraphProcessVizSink


def _load(path: Path) -> dict | None:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception:
        return None


def _push(sink: GraphProcessVizSink, snap: dict, seen: set[str]) -> None:
    stages = snap.get("stages") or {}
    if not seen:
        sink.ensure_process(list(stages.keys()) or ["run"], direction="LR", meta={"source": "planet.progress/1"})
        seen.update(stages.keys())
    for name, st in stages.items():
        status = st.get("status")
        step = st.get("step")
        steps = st.get("steps")
        pct = (100.0 * float(step) / float(steps)) if isinstance(step, (int, float)) and isinstance(steps, (int, float)) and steps else None
        msg = None
        if status == "running":
            msg = f"{name} {step}/{steps}" if steps else f"{name} running"
            sink.state(name, status="running", progress=pct, message=msg)
        elif status == "done":
            sink.mark_done(name, "done")
        elif status == "failed":
            sink.mark_failed(name, st.get("error") or "failed")
        elif status == "pending":
            sink.state(name, status="pending", progress=0, message="pending")
    overall = snap.get("status")
    if overall == "done":
        sink.state("__overall__", status="done", progress=100.0, message=snap.get("message") or "done")
    elif overall == "failed":
        sink.state("__overall__", status="error", message=snap.get("error") or "failed")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--progress-file", required=True)
    ap.add_argument("--viz-url", required=True)
    ap.add_argument("--process-id", required=True)
    ap.add_argument("--name", default="process")
    ap.add_argument("--poll", type=float, default=1.0)
    args = ap.parse_args(argv)

    sink = GraphProcessVizSink(args.viz_url, args.process_id, name=args.name)
    path = Path(args.progress_file)
    last = None
    seen: set[str] = set()
    while True:
        snap = _load(path)
        if snap and snap != last:
            _push(sink, snap, seen)
            last = snap
            if snap.get("status") in ("done", "failed"):
                return 0
        time.sleep(max(0.2, args.poll))


if __name__ == "__main__":
    raise SystemExit(main())