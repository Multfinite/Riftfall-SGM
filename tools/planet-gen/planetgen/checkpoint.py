"""Stage checkpoint model and helpers (planet.checkpoint/1).

Atomic save/load, inputsDigest computation, resume decision, and sub-checkpoint
state save/load for iterative stages (npz/json). Stdlib only (numpy imported
only when npz state is used).
"""

from __future__ import annotations

import hashlib
import json
import os
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Mapping

SCHEMA = "planet.checkpoint/1"


def _replace_file(tmp: Path, path: Path) -> None:
    try:
        os.replace(tmp, path)
    except PermissionError:
        # Windows/SMB can deny atomic rename over an existing target.
        if path.exists():
            bak = path.with_name(path.name + '.bak')
            try:
                if bak.exists():
                    bak.unlink()
            except Exception:
                pass
            try:
                os.replace(path, bak)
            except Exception:
                # last resort: direct overwrite
                path.write_bytes(Path(tmp).read_bytes())
                try:
                    tmp.unlink()
                except Exception:
                    pass
                return
            try:
                os.replace(tmp, path)
            finally:
                try:
                    if bak.exists():
                        bak.unlink()
                except Exception:
                    pass
        else:
            raise

def _utc_now() -> str:
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")


def _atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    payload = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
    with open(tmp, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(payload)
        fh.flush()
        os.fsync(fh.fileno())
    _replace_file(tmp, path)


def canonical_json(data: Any) -> str:
    """Deterministic JSON for digest/comparison (sorted keys, compact)."""
    return json.dumps(data, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def compute_inputs_digest(payload: Mapping[str, Any]) -> str:
    """sha256 digest over canonical JSON of payload (params/versions/seed/grid/rng...)."""
    raw = canonical_json(dict(payload)).encode("utf-8")
    return "sha256:" + hashlib.sha256(raw).hexdigest()


def new_checkpoint(
    *,
    target: str,
    seed: str | int,
    epoch: str | None = None,
    rng: str = "pcg32",
    config_digest: str | None = None,
    inputs_digest: str | None = None,
    pipeline_version: int = 1,
    climate_version: int = 1,
) -> dict[str, Any]:
    seed_s = seed if isinstance(seed, str) else hex(int(seed))
    return {
        "schema": SCHEMA,
        "kind": "checkpoint",
        "target": str(target),
        "seed": seed_s,
        "rng": str(rng),
        "epoch": epoch if epoch is not None else f"{seed_s}@c1",
        "configDigest": config_digest,
        "inputsDigest": inputs_digest,
        "pipelineVersion": int(pipeline_version),
        "climateVersion": int(climate_version),
        "updatedAt": _utc_now(),
        "stages": {},
    }


def load_checkpoint(path: str | Path) -> dict[str, Any] | None:
    path = Path(path)
    if not path.exists():
        return None
    return json.loads(path.read_text(encoding="utf-8"))


def save_checkpoint(path: str | Path, checkpoint: dict[str, Any]) -> None:
    checkpoint = dict(checkpoint)
    checkpoint["updatedAt"] = _utc_now()
    _atomic_write_json(Path(path), checkpoint)


def get_stage(checkpoint: dict[str, Any], name: str) -> dict[str, Any]:
    stages = checkpoint.setdefault("stages", {})
    return stages.setdefault(name, {})


def mark_stage_running(
    checkpoint: dict[str, Any],
    name: str,
    *,
    inputs_digest: str | None = None,
    step: int | None = None,
    steps: int | None = None,
    state_file: str | None = None,
) -> dict[str, Any]:
    st = get_stage(checkpoint, name)
    st["status"] = "running"
    st["startedAt"] = _utc_now()
    if inputs_digest is not None:
        st["inputsDigest"] = inputs_digest
    if step is not None:
        st["step"] = int(step)
    if steps is not None:
        st["steps"] = int(steps)
    if state_file is not None:
        st["stateFile"] = str(state_file)
    st.pop("error", None)
    return st


def mark_stage_done(
    checkpoint: dict[str, Any],
    name: str,
    *,
    inputs_digest: str | None = None,
    seconds: float | None = None,
    artifacts: list[str] | None = None,
    step: int | None = None,
    steps: int | None = None,
) -> dict[str, Any]:
    st = get_stage(checkpoint, name)
    st["status"] = "done"
    st["finishedAt"] = _utc_now()
    if inputs_digest is not None:
        st["inputsDigest"] = inputs_digest
    if seconds is not None:
        st["seconds"] = float(seconds)
    if artifacts is not None:
        st["artifacts"] = list(artifacts)
    if step is not None:
        st["step"] = int(step)
    if steps is not None:
        st["steps"] = int(steps)
    # stage finished - sub-checkpoint state is no longer authoritative
    st.pop("stateFile", None)
    st.pop("lastSubCheckpoint", None)
    return st


def mark_stage_failed(
    checkpoint: dict[str, Any],
    name: str,
    *,
    error: str,
    inputs_digest: str | None = None,
    seconds: float | None = None,
) -> dict[str, Any]:
    st = get_stage(checkpoint, name)
    st["status"] = "failed"
    st["finishedAt"] = _utc_now()
    st["error"] = str(error)
    if inputs_digest is not None:
        st["inputsDigest"] = inputs_digest
    if seconds is not None:
        st["seconds"] = float(seconds)
    return st


def mark_sub_checkpoint(
    checkpoint: dict[str, Any],
    name: str,
    *,
    step: int,
    steps: int,
    state_file: str,
    inputs_digest: str | None = None,
) -> dict[str, Any]:
    st = get_stage(checkpoint, name)
    st["status"] = "running"
    st["step"] = int(step)
    st["steps"] = int(steps)
    st["stateFile"] = str(state_file)
    st["lastSubCheckpoint"] = f"step={int(step)}"
    if inputs_digest is not None:
        st["inputsDigest"] = inputs_digest
    st["updatedAt"] = _utc_now()
    return st


def _artifacts_exist(base_dir: str | Path, artifacts: list[str] | None) -> bool:
    if not artifacts:
        return True  # nothing to verify
    base = Path(base_dir)
    return all((base / a).exists() for a in artifacts)


def should_run_stage(
    checkpoint: dict[str, Any] | None,
    name: str,
    *,
    inputs_digest: str,
    artifacts_base_dir: str | Path | None = None,
    force: bool = False,
    rerun: set[str] | None = None,
) -> bool:
    """Return True when stage must run (no valid done checkpoint)."""
    if force:
        return True
    if rerun and name in rerun:
        return True
    if not checkpoint:
        return True
    st = (checkpoint.get("stages") or {}).get(name)
    if not st:
        return True
    if st.get("status") != "done":
        return True
    if st.get("inputsDigest") != inputs_digest:
        return True
    if artifacts_base_dir is not None:
        if not _artifacts_exist(artifacts_base_dir, st.get("artifacts")):
            return True
    return False


def sub_checkpoint_path(out_dir: str | Path, stage: str, step: int, ext: str = ".npz") -> Path:
    safe = "".join(ch if ch.isalnum() or ch in ("-", "_") else "_" for ch in stage)
    ext = ext if ext.startswith(".") else "." + ext
    return Path(out_dir) / "checkpoint" / f"{safe}.step{int(step)}{ext}"


def save_sub_checkpoint_state(
    path: str | Path,
    state: Mapping[str, Any],
    *,
    fmt: str | None = None,
) -> Path:
    """Save iterative-stage state (npz/json) atomically.

    fmt: 'npz' | 'json' | None (infer from extension).
    For npz, values must be numpy-compatible arrays/scalars.
    """
    path = Path(path)
    fmt = (fmt or path.suffix.lstrip(".")).lower()
    path.parent.mkdir(parents=True, exist_ok=True)
    if fmt == "npz":
        import numpy as np  # local import: only when used

        tmp = path.with_suffix(path.suffix + ".tmp")
        with open(tmp, "wb") as fh:
            np.savez_compressed(fh, **{k: v for k, v in state.items()})
            fh.flush()
            os.fsync(fh.fileno())
        _replace_file(tmp, path)
        return path
    if fmt == "json":
        def _default(obj: Any) -> Any:
            try:
                import numpy as np

                if isinstance(obj, np.ndarray):
                    return obj.tolist()
                if isinstance(obj, (np.floating, np.integer)):
                    return obj.item()
            except Exception:
                pass
            raise TypeError(f"not JSON serializable: {type(obj)!r}")

        tmp = path.with_suffix(path.suffix + ".tmp")
        payload = json.dumps(dict(state), ensure_ascii=False, default=_default)
        with open(tmp, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(payload)
            fh.flush()
            os.fsync(fh.fileno())
        _replace_file(tmp, path)
        return path
    raise ValueError(f"unsupported sub-checkpoint format: {fmt!r}")


def load_sub_checkpoint_state(path: str | Path, *, fmt: str | None = None) -> dict[str, Any]:
    """Load sub-checkpoint state (npz/json)."""
    path = Path(path)
    fmt = (fmt or path.suffix.lstrip(".")).lower()
    if fmt == "npz":
        import numpy as np

        with np.load(path, allow_pickle=False) as data:
            return {k: data[k] for k in data.files}
    if fmt == "json":
        return json.loads(path.read_text(encoding="utf-8"))
    raise ValueError(f"unsupported sub-checkpoint format: {fmt!r}")


def clear_sub_checkpoint_state(path: str | Path) -> None:
    path = Path(path)
    try:
        path.unlink()
    except FileNotFoundError:
        return


# --- stage artifact persistence (MVP) --------------------------------------

def stage_artifact_path(out_dir: str | Path, stage: str, ext: str = ".pkl") -> Path:
    safe = "".join(ch if ch.isalnum() or ch in ("-", "_") else "_" for ch in stage)
    ext = ext if ext.startswith(".") else "." + ext
    return Path(out_dir) / "checkpoint" / "stages" / f"{safe}{ext}"


def save_stage_artifact(
    out_dir: str | Path,
    stage: str,
    payload: Any,
    *,
    inputs_digest: str | None = None,
    ext: str = ".pkl",
) -> Path:
    """Atomically save a stage artifact (pickle) with digest metadata."""
    import pickle

    path = stage_artifact_path(out_dir, stage, ext=ext)
    path.parent.mkdir(parents=True, exist_ok=True)
    envelope = {
        "schema": SCHEMA,
        "kind": "stage-artifact",
        "stage": str(stage),
        "inputsDigest": inputs_digest,
        "savedAt": _utc_now(),
        "payload": payload,
    }
    tmp = path.with_suffix(path.suffix + ".tmp")
    with open(tmp, "wb") as fh:
        pickle.dump(envelope, fh, protocol=4)
        fh.flush()
        os.fsync(fh.fileno())
    _replace_file(tmp, path)
    return path


def load_stage_artifact(
    out_dir: str | Path,
    stage: str,
    *,
    inputs_digest: str | None = None,
    ext: str = ".pkl",
) -> Any | None:
    """Load stage artifact payload if present and digest matches (when given)."""
    import pickle

    path = stage_artifact_path(out_dir, stage, ext=ext)
    if not path.exists():
        return None
    try:
        with open(path, "rb") as fh:
            env = pickle.load(fh)
    except Exception:
        return None
    if not isinstance(env, dict) or env.get("kind") != "stage-artifact":
        return None
    if env.get("stage") != str(stage):
        return None
    if inputs_digest is not None and env.get("inputsDigest") != inputs_digest:
        return None
    return env.get("payload")


def clear_stage_artifact(out_dir: str | Path, stage: str, ext: str = ".pkl") -> None:
    path = stage_artifact_path(out_dir, stage, ext=ext)
    try:
        path.unlink()
    except FileNotFoundError:
        return
