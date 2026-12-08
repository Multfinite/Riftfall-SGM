"""Generation/simulation progress reporter (planet.progress/1).

Atomic progress.json writes + optional stdlib HTTP server exposing /progress
(JSON snapshot) and /progress/events (SSE). No external dependencies.

Integration points (cli/pipeline): create ProgressReporter, call start(),
then stage_started/stage_step/stage_done/stage_failed around stages, and
finally done()/fail() + stop().
"""

from __future__ import annotations

import json
import os
import queue
import threading
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

SCHEMA = "planet.progress/1"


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


class ProgressReporter:
    """Thread-safe progress state with atomic file writes and optional SSE HTTP."""

    def __init__(
        self,
        *,
        out_dir: str | Path,
        target: str,
        seed: str | int,
        epoch: str | None = None,
        progress_file: str | Path | None = None,
        port: int | None = None,
        stage_weights: dict[str, float] | None = None,
    ) -> None:
        self.out_dir = Path(out_dir)
        self.target = str(target)
        self.seed = seed if isinstance(seed, str) else hex(int(seed))
        self.epoch = epoch if epoch is not None else f"{self.seed}@c1"
        self.progress_file = Path(progress_file) if progress_file else self.out_dir / "progress.json"
        self.port = int(port) if port is not None else None
        self._lock = threading.RLock()
        self._subscribers: list[queue.Queue[str]] = []
        self._server: ThreadingHTTPServer | None = None
        self._server_thread: threading.Thread | None = None
        self._started_at = _utc_now()
        now = self._started_at
        self._state: dict[str, Any] = {
            "schema": SCHEMA,
            "status": "running",
            "target": self.target,
            "seed": self.seed,
            "epoch": self.epoch,
            "stage": None,
            "step": None,
            "steps": None,
            "percent": 0.0,
            "message": "starting",
            "startedAt": now,
            "updatedAt": now,
            "stages": {},
            "error": None,
        }
        # Weights for percent computation (sum arbitrary; normalized). Unknown stages get weight 1.
        self._stage_weights = dict(stage_weights or {})
        self._write_locked()

    # --- internal ---------------------------------------------------------

    def _compute_percent(self) -> float:
        weights = self._stage_weights
        stages = self._state["stages"]
        if not stages:
            return 0.0
        if not weights:
            # fallback: equal weight per known stage
            total = len(stages)
            done = 0.0
            for st in stages.values():
                status = st.get("status")
                if status == "done":
                    done += 1.0
                elif status == "running":
                    step, steps = st.get("step"), st.get("steps")
                    if isinstance(step, (int, float)) and isinstance(steps, (int, float)) and steps > 0:
                        done += max(0.0, min(1.0, float(step) / float(steps)))
            return round(100.0 * done / total, 2)
        total_w = float(sum(weights.get(name, 1.0) for name in stages)) or 1.0
        acc = 0.0
        for name, st in stages.items():
            w = float(weights.get(name, 1.0))
            status = st.get("status")
            if status == "done":
                acc += w
            elif status == "running":
                step, steps = st.get("step"), st.get("steps")
                if isinstance(step, (int, float)) and isinstance(steps, (int, float)) and steps > 0:
                    acc += w * max(0.0, min(1.0, float(step) / float(steps)))
        return round(100.0 * acc / total_w, 2)

    def _write_locked(self) -> None:
        self._state["updatedAt"] = _utc_now()
        self._state["percent"] = self._compute_percent()
        _atomic_write_json(self.progress_file, self._state)

    def _publish_locked(self, event: str, data: dict[str, Any]) -> None:
        payload = f"event: {event}\ndata: {json.dumps(data, ensure_ascii=False)}\n\n"
        dead: list[queue.Queue[str]] = []
        for q in list(self._subscribers):
            try:
                q.put_nowait(payload)
            except Exception:
                dead.append(q)
        for q in dead:
            try:
                self._subscribers.remove(q)
            except ValueError:
                pass

    def _snapshot_locked(self) -> dict[str, Any]:
        # json round-trip to detach from internal mutation
        return json.loads(json.dumps(self._state, ensure_ascii=False))

    # --- public API -------------------------------------------------------

    def start(self) -> "ProgressReporter":
        """Write initial snapshot and start HTTP server (if port configured)."""
        with self._lock:
            self._write_locked()
            self._publish_locked("progress", self._snapshot_locked())
            if self.port is not None and self._server is None:
                self._start_server_locked()
        return self

    def _start_server_locked(self) -> None:
        reporter = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, fmt: str, *args: Any) -> None:  # noqa: A003
                return  # silence

            def _send_json(self, code: int, data: dict[str, Any]) -> None:
                body = json.dumps(data, ensure_ascii=False).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self) -> None:  # noqa: N802
                path = self.path.split("?", 1)[0].rstrip("/") or "/"
                if path == "/progress":
                    with reporter._lock:
                        snap = reporter._snapshot_locked()
                    self._send_json(200, snap)
                    return
                if path == "/progress/events":
                    self.send_response(200)
                    self.send_header("Content-Type", "text/event-stream")
                    self.send_header("Cache-Control", "no-cache")
                    self.send_header("Connection", "keep-alive")
                    self.send_header("X-Accel-Buffering", "no")
                    self.end_headers()
                    q: queue.Queue[str] = queue.Queue(maxsize=256)
                    with reporter._lock:
                        reporter._subscribers.append(q)
                        initial = f"event: progress\ndata: {json.dumps(reporter._snapshot_locked(), ensure_ascii=False)}\n\n"
                    try:
                        self.wfile.write(initial.encode("utf-8"))
                        self.wfile.flush()
                        while True:
                            try:
                                item = q.get(timeout=15.0)
                            except queue.Empty:
                                item = ": keepalive\n\n"
                            try:
                                self.wfile.write(item.encode("utf-8"))
                                self.wfile.flush()
                            except Exception:
                                break
                    finally:
                        with reporter._lock:
                            try:
                                reporter._subscribers.remove(q)
                            except ValueError:
                                pass
                    return
                self._send_json(404, {"error": "not found", "paths": ["/progress", "/progress/events"]})

        try:
            server = ThreadingHTTPServer(("127.0.0.1", self.port), Handler)
        except OSError:
            # fallback: bind ephemeral port (caller can read http_port)
            server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = int(server.server_address[1])
        self._server = server
        self._server_thread = threading.Thread(target=server.serve_forever, name="progress-http", daemon=True)
        self._server_thread.start()

    @property
    def http_port(self) -> int | None:
        return self.port if self._server is not None else None

    def stage_started(self, name: str, *, steps: int | None = None, message: str | None = None) -> None:
        with self._lock:
            st = self._state["stages"].setdefault(name, {})
            st.update({"status": "running", "seconds": st.get("seconds", 0.0)})
            st.pop("error", None)
            if steps is not None:
                st["steps"] = int(steps)
                st.setdefault("step", 0)
            st["startedAt"] = _utc_now()
            self._state["stage"] = name
            self._state["step"] = st.get("step")
            self._state["steps"] = st.get("steps")
            self._state["message"] = message or f"{name} started"
            self._write_locked()
            self._publish_locked("stage.started", self._snapshot_locked())

    def stage_step(self, name: str, *, step: int, steps: int | None = None, message: str | None = None) -> None:
        with self._lock:
            st = self._state["stages"].setdefault(name, {"status": "running"})
            st["status"] = "running"
            st["step"] = int(step)
            if steps is not None:
                st["steps"] = int(steps)
            self._state["stage"] = name
            self._state["step"] = st.get("step")
            self._state["steps"] = st.get("steps")
            self._state["message"] = message or f"{name} step {st.get('step')}/{st.get('steps')}"
            self._write_locked()
            self._publish_locked("stage.updated", self._snapshot_locked())

    def stage_done(
        self,
        name: str,
        *,
        seconds: float | None = None,
        artifacts: list[str] | None = None,
        message: str | None = None,
    ) -> None:
        with self._lock:
            st = self._state["stages"].setdefault(name, {})
            st["status"] = "done"
            if seconds is not None:
                st["seconds"] = float(seconds)
            if artifacts is not None:
                st["artifacts"] = list(artifacts)
            if "step" in st and "steps" in st and st["steps"]:
                st["step"] = st["steps"]
            st["finishedAt"] = _utc_now()
            self._state["message"] = message or f"{name} done"
            self._write_locked()
            self._publish_locked("stage.done", self._snapshot_locked())

    def stage_failed(self, name: str, *, error: str, seconds: float | None = None) -> None:
        with self._lock:
            st = self._state["stages"].setdefault(name, {})
            st["status"] = "failed"
            st["error"] = str(error)
            if seconds is not None:
                st["seconds"] = float(seconds)
            st["finishedAt"] = _utc_now()
            self._state["stage"] = name
            self._state["status"] = "failed"
            self._state["error"] = str(error)
            self._state["message"] = f"{name} failed: {error}"
            self._write_locked()
            self._publish_locked("stage.failed", self._snapshot_locked())

    def done(self, *, message: str = "done") -> None:
        with self._lock:
            self._state["status"] = "done"
            self._state["message"] = message
            self._state["step"] = None
            self._state["steps"] = None
            self._state["percent"] = 100.0
            self._state["finishedAt"] = _utc_now()
            self._write_locked()
            self._publish_locked("done", self._snapshot_locked())

    def fail(self, *, error: str, stage: str | None = None) -> None:
        with self._lock:
            if stage:
                st = self._state["stages"].setdefault(stage, {})
                st["status"] = "failed"
                st["error"] = str(error)
                st["finishedAt"] = _utc_now()
            self._state["status"] = "failed"
            self._state["error"] = str(error)
            self._state["message"] = f"failed: {error}"
            self._state["finishedAt"] = _utc_now()
            self._write_locked()
            self._publish_locked("stage.failed", self._snapshot_locked())

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return self._snapshot_locked()

    def stop(self) -> None:
        server = None
        with self._lock:
            server = self._server
            self._server = None
        if server is not None:
            try:
                server.shutdown()
            except Exception:
                pass
            try:
                server.server_close()
            except Exception:
                pass
        if self._server_thread is not None:
            self._server_thread.join(timeout=2.0)
            self._server_thread = None

    def __enter__(self) -> "ProgressReporter":
        return self.start()

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        if exc is not None:
            try:
                self.fail(error=str(exc))
            except Exception:
                pass
        self.stop()


def load_progress(path: str | Path) -> dict[str, Any]:
    return json.loads(Path(path).read_text(encoding="utf-8"))
