from __future__ import annotations

import json
import tempfile
import threading
import time
import unittest
import urllib.request
from pathlib import Path

import numpy as np

from planetgen.checkpoint import (
    compute_inputs_digest,
    load_checkpoint,
    load_sub_checkpoint_state,
    mark_stage_done,
    mark_stage_failed,
    mark_stage_running,
    mark_sub_checkpoint,
    new_checkpoint,
    save_checkpoint,
    save_sub_checkpoint_state,
    should_run_stage,
    sub_checkpoint_path,
)
from planetgen.progress import ProgressReporter, load_progress


def _read_progress(path: Path, *, timeout_s: float = 2.0) -> dict:
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        if path.exists():
            try:
                return load_progress(path)
            except Exception as exc:  # transient during atomic replace
                last = exc
        time.sleep(0.01)
    if last:
        raise last
    raise AssertionError(f"progress file not created: {path}")


class ProgressCheckpointTests(unittest.TestCase):
    def test_p1_progress_consistent_with_checkpoint(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "out"
            out.mkdir()
            progress_path = out / "progress.json"
            checkpoint_path = out / "checkpoint.json"

            digest = compute_inputs_digest({"seed": "0x5eed", "grid": [96, 48], "pipelineVersion": 1})
            ck = new_checkpoint(target="generator", seed="0x5eed", epoch="0x5eed@c1", inputs_digest=digest)

            reporter = ProgressReporter(
                out_dir=out,
                target="generator",
                seed="0x5eed",
                epoch="0x5eed@c1",
                progress_file=progress_path,
                stage_weights={"source": 1.0, "moisture": 7.0, "finalize": 1.0},
            )
            reporter.start()
            try:
                reporter.stage_started("source", message="source started")
                mark_stage_running(ck, "source", inputs_digest=digest)
                save_checkpoint(checkpoint_path, ck)
                time.sleep(0.01)
                reporter.stage_done("source", seconds=0.01, artifacts=["maps/relief.geojson"])
                mark_stage_done(ck, "source", inputs_digest=digest, seconds=0.01, artifacts=["maps/relief.geojson"])
                save_checkpoint(checkpoint_path, ck)

                reporter.stage_started("moisture", steps=10, message="moisture started")
                mark_stage_running(ck, "moisture", inputs_digest=digest, steps=10)
                for step in (2, 4, 6, 8, 10):
                    reporter.stage_step("moisture", step=step, steps=10)
                    if step == 8:
                        state_file = out / "checkpoint" / "moisture.step8.json"
                        save_sub_checkpoint_state(state_file, {"step": step, "w": [1.0, 2.0]})
                        mark_sub_checkpoint(
                            ck, "moisture", step=step, steps=10,
                            state_file=str(state_file), inputs_digest=digest,
                        )
                        save_checkpoint(checkpoint_path, ck)
                reporter.stage_done("moisture", seconds=0.05, artifacts=[])
                mark_stage_done(ck, "moisture", inputs_digest=digest, seconds=0.05, step=10, steps=10, artifacts=[])
                save_checkpoint(checkpoint_path, ck)

                reporter.stage_started("finalize")
                mark_stage_running(ck, "finalize", inputs_digest=digest)
                reporter.stage_done("finalize", seconds=0.01, artifacts=["report.json"])
                mark_stage_done(ck, "finalize", inputs_digest=digest, seconds=0.01, artifacts=["report.json"])
                save_checkpoint(checkpoint_path, ck)

                reporter.done(message="done")
            finally:
                reporter.stop()

            progress = _read_progress(progress_path)
            ck_loaded = load_checkpoint(checkpoint_path)
            assert ck_loaded is not None

            self.assertEqual(progress["schema"], "planet.progress/1")
            self.assertEqual(progress["status"], "done")
            self.assertEqual(progress["target"], "generator")
            self.assertEqual(progress["seed"], "0x5eed")
            self.assertEqual(progress["epoch"], "0x5eed@c1")
            self.assertEqual(progress["percent"], 100.0)

            for name in ("source", "moisture", "finalize"):
                self.assertEqual(progress["stages"][name]["status"], "done")
                self.assertEqual(ck_loaded["stages"][name]["status"], "done")
                self.assertEqual(ck_loaded["stages"][name]["inputsDigest"], digest)

            self.assertEqual(ck_loaded["stages"]["moisture"]["step"], 10)
            self.assertEqual(ck_loaded["stages"]["moisture"]["steps"], 10)
            self.assertEqual(progress["stages"]["moisture"]["step"], 10)
            self.assertEqual(progress["stages"]["moisture"]["steps"], 10)
            self.assertEqual(ck_loaded["stages"]["source"]["artifacts"], ["maps/relief.geojson"])
            self.assertEqual(progress["stages"]["source"]["artifacts"], ["maps/relief.geojson"])

    def test_p2_sub_checkpoint_roundtrip_npz_and_json(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "out"
            out.mkdir()

            npz_path = sub_checkpoint_path(out, "moisture", 2000, ext=".npz")
            state = {
                "step": np.int32(2000),
                "steps": np.int32(4800),
                "dt_seconds": np.float64(1800.0),
                "w": np.array([[1.0, 2.0], [3.5, 4.25]], dtype=np.float32),
                "t": np.array([10.0, -5.5, 0.0], dtype=np.float64),
            }
            save_sub_checkpoint_state(npz_path, state, fmt="npz")
            loaded = load_sub_checkpoint_state(npz_path)

            self.assertEqual(int(loaded["step"]), 2000)
            self.assertEqual(int(loaded["steps"]), 4800)
            self.assertEqual(float(loaded["dt_seconds"]), 1800.0)
            self.assertTrue(np.array_equal(loaded["w"], state["w"]))
            self.assertEqual(loaded["w"].dtype, state["w"].dtype)
            self.assertTrue(np.array_equal(loaded["t"], state["t"]))

            json_path = sub_checkpoint_path(out, "ebalance", 120, ext=".json")
            jstate = {"step": 120, "steps": 600, "t": [1.5, 2.5, 3.5], "note": "ok"}
            save_sub_checkpoint_state(json_path, jstate)
            self.assertEqual(load_sub_checkpoint_state(json_path), jstate)

            ck = new_checkpoint(target="generator", seed=1)
            digest = compute_inputs_digest({"seed": 1})
            mark_stage_running(ck, "moisture", inputs_digest=digest, steps=4800)
            mark_sub_checkpoint(ck, "moisture", step=2000, steps=4800, state_file=str(npz_path), inputs_digest=digest)
            save_checkpoint(out / "checkpoint.json", ck)
            ck2 = load_checkpoint(out / "checkpoint.json")
            assert ck2 is not None
            st = ck2["stages"]["moisture"]
            self.assertEqual(st["status"], "running")
            self.assertEqual(st["step"], 2000)
            self.assertEqual(st["steps"], 4800)
            self.assertEqual(st["lastSubCheckpoint"], "step=2000")
            self.assertEqual(st["stateFile"], str(npz_path))

    def test_should_run_stage_resume_logic(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            digest = compute_inputs_digest({"seed": 1, "grid": [8, 4]})
            ck = new_checkpoint(target="generator", seed=1, inputs_digest=digest)
            self.assertTrue(should_run_stage(ck, "moisture", inputs_digest=digest))

            mark_stage_done(ck, "moisture", inputs_digest=digest, artifacts=["a.bin"])
            self.assertTrue(should_run_stage(ck, "moisture", inputs_digest=digest, artifacts_base_dir=base))
            (base / "a.bin").write_bytes(b"x")
            self.assertFalse(should_run_stage(ck, "moisture", inputs_digest=digest, artifacts_base_dir=base))
            self.assertTrue(should_run_stage(ck, "moisture", inputs_digest="sha256:other", artifacts_base_dir=base))
            self.assertTrue(should_run_stage(ck, "moisture", inputs_digest=digest, artifacts_base_dir=base, rerun={"moisture"}))

            mark_stage_failed(ck, "moisture", error="boom", inputs_digest=digest)
            self.assertTrue(should_run_stage(ck, "moisture", inputs_digest=digest, artifacts_base_dir=base))

    def test_p3_http_progress_and_sse_smoke(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "out"
            out.mkdir()
            progress_path = out / "progress.json"

            reporter = ProgressReporter(
                out_dir=out,
                target="generator",
                seed="0x5eed",
                epoch="0x5eed@c1",
                progress_file=progress_path,
                port=0,  # ephemeral localhost port
                stage_weights={"a": 1.0, "b": 1.0},
            )
            reporter.start()
            port = reporter.http_port
            self.assertIsInstance(port, int)
            assert isinstance(port, int)
            self.assertGreater(port, 0)

            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/progress", timeout=3) as resp:
                    self.assertEqual(resp.status, 200)
                    body = json.loads(resp.read().decode("utf-8"))
                self.assertEqual(body["schema"], "planet.progress/1")
                self.assertEqual(body["target"], "generator")

                def drive() -> None:
                    reporter.stage_started("a", steps=2)
                    reporter.stage_step("a", step=1, steps=2)
                    reporter.stage_step("a", step=2, steps=2)
                    reporter.stage_done("a", seconds=0.01)
                    reporter.stage_started("b", steps=1)
                    reporter.stage_done("b", seconds=0.01)
                    reporter.done()

                t = threading.Thread(target=drive, daemon=True)
                t.start()

                req = urllib.request.Request(f"http://127.0.0.1:{port}/progress/events")
                with urllib.request.urlopen(req, timeout=3) as resp:
                    self.assertEqual(resp.status, 200)
                    ctype = resp.headers.get("Content-Type", "")
                    self.assertIn("text/event-stream", ctype)
                    seen_event = False
                    seen_progress = False
                    deadline = time.time() + 3.0
                    while time.time() < deadline and not (seen_event and seen_progress):
                        try:
                            line = resp.readline().decode("utf-8", errors="replace")
                        except Exception:
                            if time.time() >= deadline:
                                break
                            continue
                        if not line:
                            break
                        if line.startswith("event:"):
                            seen_event = True
                        if line.startswith("data:"):
                            payload = json.loads(line[len("data:"):].strip())
                            if payload.get("schema") == "planet.progress/1":
                                seen_progress = True
                                self.assertIn("status", payload)
                                self.assertIn("stages", payload)
                                if payload.get("status") == "done":
                                    break
                t.join(timeout=2.0)
                self.assertTrue(seen_event)
                self.assertTrue(seen_progress)

                progress = _read_progress(progress_path)
                self.assertEqual(progress["status"], "done")
                self.assertEqual(progress["stages"]["a"]["status"], "done")
                self.assertEqual(progress["stages"]["b"]["status"], "done")
            finally:
                reporter.stop()


if __name__ == "__main__":
    unittest.main()
