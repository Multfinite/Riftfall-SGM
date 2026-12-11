"""W2-HIST: plate-history reference import into planet.state/1 via the CLI.

Covers docs/contracts/geology-data-contract.md §4.8/§7.3 and G8/G16 [А]
Q1/Q2/Q3/Q7/Q10: the resource is a read-only ``read-at-sim`` reference, the
provenance record carries an explicit status, and ``geo_t_s``/``interpolation``
are stored without any plate motion.

Run::

    python -m unittest discover -s tools/world-sim/tests -p 'test_plate_history_import_cli.py' -v
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

_TESTS_DIR = Path(__file__).resolve().parent
_TOOLS_WORLD_SIM = _TESTS_DIR.parent
for _path in (str(_TOOLS_WORLD_SIM), str(_TESTS_DIR)):
    if _path not in sys.path:
        sys.path.insert(0, _path)

from test_plate_history import FixtureTestCase, _plate  # noqa: E402
from worldsim.__main__ import _apply_plate_history  # noqa: E402
from worldsim.plate_history import SCHEMA_ID, UINT64_MAX  # noqa: E402

FIELD_ID = "lithosphere.plate_history_ref"


def _base_state():
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 2, "ny": 2},
        "layers": {
            "static": {
                "land_mask": {"kind": "mask", "units": "1", "data": [[1, 0], [0, 1]]}
            },
            "initial": {},
            "diagnostic": {},
        },
    }


class PlateHistoryImportTests(FixtureTestCase):
    def _ref(self):
        return self.state["provenance"]["externalRefs"][0]

    def _record(self):
        return self.state["layers"]["history"][FIELD_ID]["data"][0]

    def test_single_snapshot_is_static_and_never_moves_plates(self):
        self.fixture(
            [(0, "f0.json", [_plate("alpha", 3.0, -7.0, "convergent", "oceanic")])],
            mode="linear",
        )
        self.state = _base_state()
        report = _apply_plate_history(self.state, self.root)

        self.assertEqual(report["status"], "applied")
        self.assertFalse(report["skipped"])
        self.assertIsNone(report["error"])
        self.assertEqual(report["interpolation"], "static")
        self.assertEqual(report["frameCount"], 1)
        self.assertTrue(report["imported"])

        ref = self._ref()
        self.assertEqual(ref["status"], "applied")  # contract enum, not "ok"
        self.assertEqual(ref["mode"], "read-at-sim")
        self.assertEqual(ref["schema"], SCHEMA_ID)
        self.assertEqual(ref["geo_t_s"], 0)
        self.assertEqual(ref["interpolation"], "static")
        self.assertTrue(ref["refId"].startswith("phr-"))
        self.assertTrue(ref["manifestSha256"].startswith("sha256:"))
        self.assertTrue(ref["frameSha256"].startswith("sha256:"))
        self.assertEqual(ref["appliedAtT"], 0)

        field = self.state["layers"]["history"][FIELD_ID]
        self.assertEqual(field["kind"], "table")
        self.assertEqual(field["units"], "1")
        self.assertEqual(field["source"], "imported")
        self.assertTrue(field["appendOnly"])
        self.assertEqual(field["tier"], "must")
        record = self._record()
        self.assertEqual(record["geo_t_s"], 0)
        self.assertEqual(record["geo_tRange_s"], {"start_s": 0, "end_s": 0})
        self.assertEqual(record["interpolation"], "static")
        self.assertEqual(record["frames"][0]["plateIds"], ["alpha"])
        self.assertEqual(record["frames"][0]["file"], "f0.json")

        # No plate motion: static fields and the layer set are untouched.
        self.assertEqual(self.state["layers"]["static"], _base_state()["layers"]["static"])
        self.assertNotIn("lithosphere.plates", self.state["layers"]["static"])

    def test_multi_frame_summary_and_linear_interpolation(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0), _plate("b", 1.0, 1.0)]),
                (100, "f1.json", [_plate("a", 5.0, 5.0)]),
            ],
            mode="linear",
        )
        self.state = _base_state()
        report = _apply_plate_history(self.state, self.root)

        self.assertEqual(report["interpolation"], "linear")
        self.assertEqual(report["frameCount"], 2)
        record = self._record()
        self.assertEqual(
            [frame["geo_t_s"] for frame in record["frames"]], [0, 100]
        )
        self.assertEqual(
            [frame["plateCount"] for frame in record["frames"]], [2, 1]
        )
        self.assertEqual(record["frames"][0]["plateIds"], ["a", "b"])
        self.assertEqual(record["geo_tRange_s"], {"start_s": 0, "end_s": 100})

    def test_uint64_seconds_and_static_override(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0)]),
                (UINT64_MAX, "f1.json", [_plate("a", 1.0, 1.0)]),
            ],
            mode="linear",
        )
        self.state = _base_state()
        report = _apply_plate_history(self.state, self.root, mode="static")
        self.assertEqual(report["interpolation"], "static")
        self.assertEqual(self._ref()["interpolation"], "static")
        self.assertEqual(self._record()["frames"][1]["geo_t_s"], UINT64_MAX)

    def test_missing_resource_is_skipped_with_reason(self):
        self.state = _base_state()
        missing = self.root / "absent"
        report = _apply_plate_history(self.state, missing)

        self.assertEqual(report["status"], "skipped")
        self.assertTrue(report["skipped"])
        self.assertEqual(report["reason"], "resource_not_found")
        self.assertFalse(report["imported"])
        self.assertEqual(self._ref()["status"], "skipped")
        self.assertEqual(self._ref()["reason"], "resource_not_found")
        self.assertEqual(self.state["layers"]["history"][FIELD_ID]["data"], [])

    def test_malformed_resource_is_degraded_with_explicit_error(self):
        self.state = _base_state()
        (self.root / "manifest.json").write_text("{not json", encoding="utf-8")
        report = _apply_plate_history(self.state, self.root)

        self.assertEqual(report["status"], "degraded")
        self.assertFalse(report["skipped"])
        self.assertEqual(report["reason"], "io_error")
        self.assertTrue(report["error"])
        self.assertEqual(self._ref()["status"], "degraded")
        self.assertTrue(self._ref()["error"])
        self.assertEqual(self.state["layers"]["history"][FIELD_ID]["data"], [])

    def test_same_resource_twice_is_reused_not_duplicated(self):
        self.fixture([(0, "f0.json", [_plate("a", 0.0, 0.0)])])
        self.state = _base_state()
        _apply_plate_history(self.state, self.root)
        second = _apply_plate_history(self.state, self.root)
        self.assertTrue(second["reused"])
        self.assertEqual(len(self.state["provenance"]["externalRefs"]), 1)
        self.assertEqual(len(self.state["layers"]["history"][FIELD_ID]["data"]), 1)


class PlateHistoryCliTests(FixtureTestCase):
    def _cli(self, *args):
        env = os.environ.copy()
        current = env.get("PYTHONPATH", "")
        env["PYTHONPATH"] = str(_TOOLS_WORLD_SIM) + (
            os.pathsep + current if current else ""
        )
        command = [sys.executable, "-m", "worldsim"] + [str(a) for a in args]
        return subprocess.run(
            command,
            cwd=str(_TOOLS_WORLD_SIM),
            env=env,
            capture_output=True,
            text=True,
        )

    def test_cli_writes_report_and_reference_into_state(self):
        self.fixture([(0, "f0.json", [_plate("a", 1.0, 2.0)])], mode="linear")
        state_in = self.root / "state.json"
        out = self.root / "out"
        state_in.write_text(json.dumps(_base_state()), encoding="utf-8")

        completed = self._cli(
            "--state", state_in, "--out", out, "--steps", "0",
            "--plate-history", self.root,
        )
        self.assertEqual(completed.returncode, 0, completed.stderr)
        payload = json.loads(completed.stdout.strip().splitlines()[-1])
        self.assertEqual(payload["plateHistory"]["status"], "applied")
        self.assertEqual(payload["plateHistory"]["interpolation"], "static")

        report = json.loads((out / "plate-history-report.json").read_text(encoding="utf-8"))
        self.assertEqual(report, payload["plateHistory"])
        state = json.loads((out / "state.latest.json").read_text(encoding="utf-8"))
        self.assertEqual(len(state["provenance"]["externalRefs"]), 1)
        self.assertEqual(state["provenance"]["externalRefs"][0]["status"], "applied")
        record = state["layers"]["history"][FIELD_ID]["data"][0]
        self.assertEqual(record["frames"][0]["plateIds"], ["a"])
        t0 = json.loads((out / "state.t000000000.json").read_text(encoding="utf-8"))
        self.assertEqual(len(t0["provenance"]["externalRefs"]), 1)

    def test_cli_without_flag_reports_not_configured(self):
        state_in = self.root / "state.json"
        state_in.write_text(json.dumps(_base_state()), encoding="utf-8")
        out = self.root / "out"
        completed = self._cli("--state", state_in, "--out", out, "--steps", "0")
        self.assertEqual(completed.returncode, 0, completed.stderr)
        payload = json.loads(completed.stdout.strip().splitlines()[-1])
        self.assertEqual(payload["plateHistory"]["status"], "skipped")
        self.assertEqual(payload["plateHistory"]["reason"], "not_configured")
        state = json.loads((out / "state.latest.json").read_text(encoding="utf-8"))
        self.assertNotIn("externalRefs", state.get("provenance", {}))

    def test_cli_missing_resource_reports_skipped(self):
        state_in = self.root / "state.json"
        state_in.write_text(json.dumps(_base_state()), encoding="utf-8")
        out = self.root / "out"
        completed = self._cli(
            "--state", state_in, "--out", out, "--steps", "0",
            "--plate-history", self.root / "absent",
        )
        self.assertEqual(completed.returncode, 0, completed.stderr)
        payload = json.loads(completed.stdout.strip().splitlines()[-1])
        self.assertEqual(payload["plateHistory"]["status"], "skipped")
        self.assertEqual(payload["plateHistory"]["reason"], "resource_not_found")
        report = json.loads((out / "plate-history-report.json").read_text(encoding="utf-8"))
        self.assertEqual(report["status"], "skipped")

    def test_cli_does_not_modify_static_fields(self):
        self.fixture([(0, "f0.json", [_plate("a", 4.0, 5.0)])])
        state_in = self.root / "state.json"
        base = _base_state()
        state_in.write_text(json.dumps(base), encoding="utf-8")
        out = self.root / "out"
        completed = self._cli(
            "--state", state_in, "--out", out, "--steps", "0",
            "--plate-history", self.root,
        )
        self.assertEqual(completed.returncode, 0, completed.stderr)
        state = json.loads((out / "state.latest.json").read_text(encoding="utf-8"))
        self.assertEqual(state["layers"]["static"], base["layers"]["static"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
