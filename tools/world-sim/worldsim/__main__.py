from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

from .plate_history import MODES, SCHEMA_ID, load_plate_history
from .plugins import PluginRegistry, parse_overrides
from .runtime import step_state
from .state import load_state, save_state
from .graph_viz import GraphProcessVizSink
from .delta import make_state_delta
from .field_export import export_state_fields


def _write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            digest.update(chunk)
    return "sha256:" + digest.hexdigest()


def _plate_ref_id(path: str, mode: str | None) -> str:
    """Stable id per resource+mode so resumes never duplicate the reference."""

    payload = f"{path}|{mode or ''}".encode("utf-8")
    return "phr-" + hashlib.blake2b(payload, digest_size=6).hexdigest()


def _apply_plate_history(state: dict, path: str | None, mode: str | None = None) -> dict:
    """Read-only plate-history import: externalRefs + history ref, no motion.

    Contract docs/contracts/geology-data-contract.md §4.8/§7.3/G8/G16 [А]
    Q1/Q2/Q3/Q7/Q10: ``status`` is applied|skipped|degraded, ``geo_t_s`` is a
    uint64 seconds value, ``interpolation`` is linear|static (static when the
    resource has one frame), and the history field is an appendOnly table with
    immutable records.  The resource is referenced as ``read-at-sim``; nothing
    is baked into ``static`` and no plate position is ever written.
    """

    if not path:
        return {
            "status": "skipped", "skipped": True, "reason": "not_configured",
            "error": None, "schema": SCHEMA_ID, "path": None, "refId": None,
            "frameCount": 0, "interpolation": None, "imported": False, "reused": False,
        }

    given = str(path)
    result = load_plate_history(given, mode=mode)
    ref_id = _plate_ref_id(given, mode)

    prov = state.setdefault("provenance", {})
    refs = prov.setdefault("externalRefs", [])
    if not isinstance(refs, list):
        refs = []
        prov["externalRefs"] = refs
    existing = next(
        (r for r in refs if isinstance(r, dict) and r.get("refId") == ref_id), None
    )
    if existing is not None:
        return {
            "status": existing.get("status"),
            "skipped": existing.get("status") == "skipped",
            "reason": existing.get("reason"),
            "error": existing.get("error"),
            "schema": SCHEMA_ID,
            "path": existing.get("sourcePath", given),
            "refId": ref_id,
            "frameCount": int(existing.get("frameCount") or 0),
            "interpolation": existing.get("interpolation"),
            "imported": existing.get("status") == "applied",
            "reused": True,
        }

    ref = {
        "refId": ref_id,
        "kind": "plate-history",
        "schema": SCHEMA_ID,
        "ref": given,
        "sourcePath": result.path,
        "resourceId": None,
        "frameId": None,
        "frameSha256": None,
        "manifestSha256": None,
        "geo_t_s": None,
        "mode": "read-at-sim",
        "interpolation": None,
        "frameCount": 0,
        "referenceFrame": None,
        "appliedAtT": int(state.get("meta", {}).get("t", 0)),
        "status": "skipped",
        "skipped": result.skipped,
        "reason": result.reason,
        "error": result.error,
        "timeUnit": "s",
        "producer": "worldsim.plate_history_import@0.1.0",
    }

    hist_layer = state.setdefault("layers", {}).setdefault("history", {})
    field_id = "lithosphere.plate_history_ref"
    field = hist_layer.get(field_id)
    if not isinstance(field, dict) or not isinstance(field.get("data"), list):
        field = {
            "kind": "table", "units": "1", "source": "imported",
            "appendOnly": True, "recordSchema": "planet.geology/record/1",
            "tier": "must", "data": [],
        }
    # normalize scaffold+import shape (keep contract keys, expose summary fields)
    field.setdefault("kind", "table")
    field.setdefault("units", "1")
    field.setdefault("source", "imported")
    field.setdefault("appendOnly", True)
    field.setdefault("recordSchema", "planet.geology/record/1")
    field.setdefault("data", [])
    hist_layer[field_id] = field
    data = field["data"]

    history = result.history
    if history is not None:
        manifest_path = Path(history.source_path) if history.source_path else None
        frame_files = history.frame_files
        frames = []
        for index, frame in enumerate(history.frames):
            name = frame_files[index] if index < len(frame_files) else None
            frame_path = None
            if name and manifest_path is not None:
                candidate = Path(name)
                frame_path = (
                    candidate if candidate.is_absolute() else manifest_path.parent / candidate
                )
            frames.append({
                "index": index,
                "frameId": Path(name).stem if name else None,
                "file": name,
                "geo_t_s": int(frame.t_s),
                "frameSha256": (
                    _sha256_file(frame_path)
                    if frame_path is not None and frame_path.is_file() else None
                ),
                "plateCount": len(frame.plates),
                "plateIds": [plate.id for plate in frame.plates],
            })
        manifest_hash = (
            _sha256_file(manifest_path)
            if manifest_path is not None and manifest_path.is_file() else None
        )
        ref.update({
            "status": "applied",
            "skipped": False,
            "reason": None,
            "error": None,
            "resourceId": history.id,
            "sourcePath": history.source_path or given,
            "manifestSha256": manifest_hash,
            "frameId": frames[0]["frameId"] if frames else None,
            "frameSha256": frames[0]["frameSha256"] if frames else None,
            "geo_t_s": frames[0]["geo_t_s"] if frames else None,
            "interpolation": history.effective_mode,
            "frameCount": history.frame_count,
        })
        data.append({
            "recordId": ref_id + ":ref",
            "recordSchema": "planet.geology/record/1",
            "type": "plate_history_ref",
            "refId": ref_id,
            "schema": SCHEMA_ID,
            "resourceId": history.id,
            "sourcePath": given,
            "manifestSha256": manifest_hash,
            "geo_t_s": int(history.frames[0].t_s),
            "geo_tRange_s": {
                "start_s": frames[0]["geo_t_s"], "end_s": frames[-1]["geo_t_s"],
            },
            "interpolation": history.effective_mode,
            "frameCount": history.frame_count,
            "frames": frames,
            "proxy": False,
            "source": "imported",
            "producer": "worldsim.plate_history_import@0.1.0",
            "status": "applied",
        })
    elif result.status == "error":
        ref["status"] = "degraded"

    refs.append(ref)
    # convenience summary on field (keeps scaffold keys, adds normalized summary)
    field["status"] = ref.get("status")
    field["frameCount"] = ref.get("frameCount")
    field["interpolation"] = ref.get("interpolation")
    field["resourceId"] = ref.get("resourceId")
    field["refId"] = ref_id
    return {
        "status": ref["status"],
        "skipped": bool(ref["skipped"]),
        "reason": ref["reason"],
        "error": ref["error"],
        "schema": SCHEMA_ID,
        "path": given,
        "refId": ref_id,
        "frameCount": int(ref["frameCount"]),
        "interpolation": ref["interpolation"],
        "imported": ref["status"] == "applied",
        "reused": False,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="World simulation tick runner (SIM-0)")
    ap.add_argument("--state", required=True, help="Input planet.state/1 JSON (or ignored when --resume finds latest)")
    ap.add_argument("--out", default="out", help="Output directory")
    ap.add_argument("--steps", type=int, default=1)
    ap.add_argument("--dt-seconds", type=int, default=86400)
    ap.add_argument("--plugins", default=str(Path(__file__).resolve().parents[1] / "plugins"), help="Plugin directory")
    ap.add_argument("--set", action="append", default=[], metavar="plugin.<id>.<key>=value", help="Plugin parameter override")
    ap.add_argument("--strict", action="store_true", help="Fail on plugin errors")
    ap.add_argument("--strict-write-conflicts", action="store_true", help="Fail if multiple plugins declare writes to the same field")
    ap.add_argument("--resume", action="store_true", help="Resume from <out>/state.latest.json if present")
    ap.add_argument("--checkpoint-every", type=int, default=1, help="Write checkpoint/progress every N ticks")
    ap.add_argument("--graph-viz-url", default=None, help="Graph-process-visualizer base URL")
    ap.add_argument("--graph-viz-id", default=None, help="Graph-process-visualizer process id")
    ap.add_argument("--snapshot-every", type=int, default=0, help="Write full state snapshot every N ticks (0=only latest/final)")
    ap.add_argument("--delta-every", type=int, default=0, help="Write delta snapshots every N ticks (0=disabled)")
    ap.add_argument("--delta-base", choices=["t0", "checkpoint"], default="checkpoint", help="Base for delta snapshots")
    ap.add_argument("--export-fields-every", type=int, default=0, help="Export globe/visualizer field slices every N ticks (0=disabled)")
    ap.add_argument("--export-fields-dir", default=None, help="Directory for exported field slices (default: <out>/field-slices)")
    ap.add_argument("--export-fields", default="all", help="Comma-separated field ids/names to export, or 'all'")
    ap.add_argument("--export-fields-changed-only", action="store_true", help="Export only changed fields (static fields still exported on first slice)")
    ap.add_argument("--plate-history", default=None, help="Optional planet.plate-history/1 resource (dir or manifest.json)")
    ap.add_argument("--plate-history-mode", choices=MODES, default=None, help="Interpolation for multi-frame history (linear|static); a single snapshot is always static")
    args = ap.parse_args()

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    state_path = Path(args.state)
    latest = out / "state.latest.json"
    if args.resume and latest.exists():
        state_path = latest
    state = load_state(state_path)
    plate_history_ref = _apply_plate_history(state, args.plate_history, args.plate_history_mode)
    # Explicit report even when the resource is absent/malformed; every status
    # is machine-readable (G8).  Written before t0 snapshots so delta bases
    # include the imported reference.
    _write_json(out / "plate-history-report.json", plate_history_ref)

    history_path = out / "budget-history.jsonl"
    ck_path = out / "sim-checkpoint.json"
    progress_path = out / "progress.json"
    deltas_dir = out / "deltas"
    snaps_dir = out / "snapshots"
    run_index_path = out / "run-index.jsonl"

    # Preserve original t0 base for delta recovery across resumes.
    t0_candidate = out / "state.t000000000.json"
    if t0_candidate.exists():
        t0_state = load_state(t0_candidate)
        t0_t = int(t0_state.get("meta", {}).get("t", 0))
        t0_ref = t0_candidate.name
    else:
        t0_state = json.loads(json.dumps(state))
        t0_t = int(state.get("meta", {}).get("t", 0))
        t0_ref = f"state.t{t0_t:09d}.json"
        save_state(out / t0_ref, t0_state)
        save_state(snaps_dir / t0_ref, t0_state)

    # Current checkpoint base: latest snapshot if resuming, else t0.
    last_checkpoint_state = json.loads(json.dumps(state))
    last_checkpoint_ref = t0_ref
    if args.resume and latest.exists():
        # If an explicit latest snapshot exists in snapshots/, prefer it as base name.
        cur_t = int(state.get("meta", {}).get("t", 0))
        cur_name = f"state.t{cur_t:09d}.json"
        if (snaps_dir / cur_name).exists() or (out / cur_name).exists():
            last_checkpoint_ref = cur_name

    registry = PluginRegistry()
    overrides = parse_overrides(args.set)
    loaded = registry.load_python_dir(args.plugins, overrides=overrides)
    for pid, ov in overrides.items():
        try:
            p = registry.get(pid)
            p.parameters.update(ov)
        except Exception:
            pass
    global_params = {"strict_write_conflicts": bool(args.strict_write_conflicts)}
    field_slices_dir = Path(args.export_fields_dir) if args.export_fields_dir else (out / "field-slices")
    export_fields_selected = None
    if str(args.export_fields).strip().lower() not in ("all", "*", ""):
        export_fields_selected = {x.strip() for x in str(args.export_fields).split(',') if x.strip()}
    prev_export_cache = None
    total = max(0, args.steps)
    done = 0
    viz = None
    if args.graph_viz_url and args.graph_viz_id:
        viz = GraphProcessVizSink(args.graph_viz_url, args.graph_viz_id)
    else:
        viz = GraphProcessVizSink.from_env()

    # Export t0 field slices for globe playback (visualizer needs initial frame too).
    if args.export_fields_every > 0:
        t0_export_t = int(t0_state.get("meta", {}).get("t", 0))
        slice_dir = field_slices_dir / f"t{t0_export_t:09d}"
        manifest = export_state_fields(
            t0_state, slice_dir, t=t0_export_t, dt_seconds=args.dt_seconds,
            selected=export_fields_selected,
            changed_only=False,
            previous=None,
            prefix="")
        prev_export_cache = manifest.get("_cache", prev_export_cache)
        t0_index = {k: v for k, v in manifest.items() if k != "_cache"}
        _write_json(field_slices_dir / f"index.t{t0_export_t:09d}.json", t0_index)
        if not (args.resume and latest.exists()):
            with run_index_path.open("a", encoding="utf-8", newline="\n") as fh:
                fh.write(json.dumps({"t": t0_export_t, "step": 0, "snapshot": t0_ref, "delta": None, "fieldSlice": {"dir": f"t{t0_export_t:09d}", "index": f"index.t{t0_export_t:09d}.json", "count": len(t0_index.get('fields', []))}}, ensure_ascii=False) + "\n")

    for i in range(total):
        state = step_state(state, dt_seconds=args.dt_seconds, registry=registry, strict=bool(args.strict), global_params=global_params)
        done = i + 1
        t = int(state['meta']['t'])
        budget = (state.get("provenance") or {}).get("budget")
        if budget is not None:
            with history_path.open("a", encoding="utf-8", newline="\n") as fh:
                fh.write(json.dumps(budget, ensure_ascii=False) + "\n")

        do_checkpoint = args.checkpoint_every <= 1 or done % args.checkpoint_every == 0 or done == total
        do_snapshot = args.snapshot_every > 0 and (done % args.snapshot_every == 0 or done == total)
        do_delta = args.delta_every > 0 and (done % args.delta_every == 0 or done == total)
        run_record = {"t": t, "step": done, "delta": None, "snapshot": None, "fieldSlice": None}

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
            run_record["snapshot"] = snap_name

        # Delta snapshot: store patch from t0 or last full checkpoint.
        if do_delta:
            base = t0_state if args.delta_base == "t0" else last_checkpoint_state
            base_ref = t0_ref if args.delta_base == "t0" else last_checkpoint_ref
            delta = make_state_delta(base, state, base_ref=base_ref)
            dname = f"delta.t{t:09d}.json"
            _write_json(deltas_dir / dname, delta)
            run_record["delta"] = {"file": dname, "baseRef": base_ref}

        # Field slices for globe/visualizer (full 2D fields), optional changed-only mode.
        do_field_export = args.export_fields_every > 0 and (done % args.export_fields_every == 0 or done == total)
        if do_field_export:
            slice_dir = field_slices_dir / f"t{t:09d}"
            manifest = export_state_fields(
                state, slice_dir, t=t, dt_seconds=args.dt_seconds,
                selected=export_fields_selected,
                changed_only=bool(args.export_fields_changed_only),
                previous=prev_export_cache,
                prefix="")
            prev_export_cache = manifest.get("_cache", prev_export_cache)
            idx = {k: v for k, v in manifest.items() if k != "_cache"}
            idx_name = f"index.t{t:09d}.json"
            _write_json(field_slices_dir / idx_name, idx)
            run_record["fieldSlice"] = {"dir": f"t{t:09d}", "index": idx_name, "count": len(idx.get('fields', []))}

        if run_record["delta"] is not None or run_record["snapshot"] is not None or run_record["fieldSlice"] is not None:
            with run_index_path.open("a", encoding="utf-8", newline="\n") as fh:
                fh.write(json.dumps(run_record, ensure_ascii=False) + "\n")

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
        "plateHistory": plate_history_ref,
        "storage": {
            "snapshotEvery": args.snapshot_every,
            "deltaEvery": args.delta_every,
            "deltaBase": args.delta_base,
            "exportFieldsEvery": args.export_fields_every,
            "exportFieldsDir": str(field_slices_dir),
            "exportFieldsChangedOnly": bool(args.export_fields_changed_only),
        },
    }, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
