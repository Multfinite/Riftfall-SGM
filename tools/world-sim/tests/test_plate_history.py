"""Tests for the read-only ``planet.plate-history/1`` importer.

Written with stdlib ``unittest`` so they run without pytest installed; pytest
also discovers ``unittest.TestCase`` classes.  The ``write_fixture`` helper is
the shared fixture used by every test.

Run::

    python -m unittest discover -s tools/world-sim/tests -p 'test_plate_history.py' -v
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

# Make ``tools/world-sim`` importable as a (namespace) package root.
_TOOLS_WORLD_SIM = Path(__file__).resolve().parents[1]
if str(_TOOLS_WORLD_SIM) not in sys.path:
    sys.path.insert(0, str(_TOOLS_WORLD_SIM))

from worldsim.plate_history import (  # noqa: E402
    MODES,
    SCHEMA_ID,
    UINT64_MAX,
    Frame,
    Plate,
    PlateHistory,
    PlateHistoryError,
    load_plate_history,
    validate_frame,
    validate_manifest,
)


# --------------------------------------------------------------------------- #
# Fixture
# --------------------------------------------------------------------------- #
def _plate(plate_id, lon, lat, boundary_type=None, crust_type=None):
    record = {"id": plate_id, "lon": lon, "lat": lat}
    if boundary_type is not None:
        record["boundary_type"] = boundary_type
    if crust_type is not None:
        record["crust_type"] = crust_type
    return record


def write_fixture(root: Path, *, snapshots, mode="linear", schema=SCHEMA_ID,
                  grid="latlon", time_unit="s", resource_id="test-geo-1"):
    """Write a minimal ``planet.plate-history/1`` resource into ``root``.

    ``snapshots`` is a list of ``(t_s, filename, plates)`` triples.  Returns the
    resource directory path.
    """
    root = Path(root)
    manifest = {
        "schema": schema,
        "id": resource_id,
        "grid": grid,
        "time_unit": time_unit,
        "mode": mode,
        "frames": [{"t_s": t_s, "file": name} for t_s, name, _ in snapshots],
    }
    (root / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    for t_s, name, plates in snapshots:
        (root / name).write_text(
            json.dumps({"t_s": t_s, "plates": plates}), encoding="utf-8"
        )
    return root


class FixtureTestCase(unittest.TestCase):
    """Base class providing a fresh temp-dir fixture per test."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory(prefix="plate-history-")
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name) / "planet.plate-history"
        self.root.mkdir(parents=True)

    def fixture(self, snapshots, **kwargs):
        return write_fixture(self.root, snapshots=snapshots, **kwargs)


# --------------------------------------------------------------------------- #
# Loading / status / skipped
# --------------------------------------------------------------------------- #
class LoadTests(FixtureTestCase):
    def test_missing_resource_is_skipped(self):
        result = load_plate_history(self.root / "does-not-exist")
        self.assertEqual(result.status, "skipped")
        self.assertTrue(result.skipped)
        self.assertEqual(result.reason, "resource_not_found")
        self.assertIsNone(result.history)

    def test_directory_without_manifest_is_skipped(self):
        empty = self.root / "empty-resource"
        empty.mkdir()
        result = load_plate_history(empty)
        self.assertEqual(result.status, "skipped")
        self.assertTrue(result.skipped)
        self.assertEqual(result.reason, "resource_not_found")

    def test_load_valid_two_frames(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0)]),
                (1_000_000_000, "f1.json", [_plate("a", 10.0, 5.0)]),
            ]
        )
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "ok")
        self.assertFalse(result.skipped)
        self.assertIsNone(result.reason)
        self.assertIsNotNone(result.history)
        self.assertEqual(result.history.frame_count, 2)
        self.assertEqual(result.history.effective_mode, "linear")

    def test_manifest_file_path_is_accepted(self):
        self.fixture([(0, "f0.json", [_plate("a", 0.0, 0.0)])])
        result = load_plate_history(self.root / "manifest.json")
        self.assertEqual(result.status, "ok")
        self.assertEqual(result.history.frame_count, 1)

    def test_missing_frame_file_is_error_not_skip(self):
        manifest = {
            "schema": SCHEMA_ID,
            "frames": [{"t_s": 0, "file": "missing.json"}],
        }
        (self.root / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "error")
        self.assertFalse(result.skipped)
        self.assertEqual(result.reason, "io_error")

    def test_malformed_manifest_is_validation_error(self):
        (self.root / "manifest.json").write_text("{not json", encoding="utf-8")
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "error")
        self.assertEqual(result.reason, "io_error")


# --------------------------------------------------------------------------- #
# Single snapshot => static
# --------------------------------------------------------------------------- #
class SingleSnapshotTests(FixtureTestCase):
    def test_single_snapshot_forces_static_even_when_linear_requested(self):
        self.fixture(
            [(0, "f0.json", [_plate("a", 3.0, -7.0)])],
            mode="linear",
        )
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "ok")
        history = result.history
        self.assertEqual(history.default_mode, "linear")
        self.assertEqual(history.effective_mode, "static")

        sample = history.sample(500, mode="linear")
        self.assertEqual(sample.mode, "static")
        self.assertFalse(sample.interpolated)
        self.assertEqual(sample.source_frames, (0, 0))
        self.assertEqual(sample.plates[0].lon, 3.0)
        self.assertEqual(sample.plates[0].lat, -7.0)

    def test_static_mode_on_multi_frame_history(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0)]),
                (100, "f1.json", [_plate("a", 10.0, 10.0)]),
            ],
            mode="static",
        )
        history = load_plate_history(self.root).history
        self.assertEqual(history.effective_mode, "static")
        sample = history.sample(50)  # uses manifest default (static)
        self.assertEqual(sample.mode, "static")
        self.assertEqual(sample.plates[0].lon, 0.0)  # held last frame <= 50


# --------------------------------------------------------------------------- #
# Interpolation
# --------------------------------------------------------------------------- #
class SamplingTests(FixtureTestCase):
    def _two_frame_history(self, mode="linear"):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0, "convergent", "oceanic")]),
                (100, "f1.json", [_plate("a", 10.0, 20.0, "divergent", "continental")]),
            ],
            mode=mode,
        )
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "ok")
        return result.history

    def test_linear_interpolation_midpoint(self):
        history = self._two_frame_history()
        sample = history.sample(50)
        self.assertEqual(sample.mode, "linear")
        self.assertTrue(sample.interpolated)
        self.assertEqual(sample.source_frames, (0, 1))
        self.assertEqual(len(sample.plates), 1)
        self.assertAlmostEqual(sample.plates[0].lon, 5.0)
        self.assertAlmostEqual(sample.plates[0].lat, 10.0)
        # Categorical fields are carried, never interpolated.
        self.assertEqual(sample.plates[0].boundary_type, "convergent")
        self.assertEqual(sample.plates[0].crust_type, "oceanic")

    def test_linear_before_and_after_frames_held(self):
        history = self._two_frame_history()
        before = history.sample(0)
        after = history.sample(1000)
        self.assertEqual(before.source_frames, (0, 0))
        self.assertFalse(before.interpolated)
        self.assertEqual(before.plates[0].lon, 0.0)
        self.assertEqual(after.source_frames, (1, 1))
        self.assertFalse(after.interpolated)
        self.assertEqual(after.plates[0].lon, 10.0)

    def test_static_override_on_linear_history(self):
        history = self._two_frame_history()
        sample = history.sample(50, mode="static")
        self.assertEqual(sample.mode, "static")
        self.assertFalse(sample.interpolated)
        self.assertEqual(sample.plates[0].lon, 0.0)

    def test_antimeridian_shortest_arc(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 170.0, 0.0)]),
                (100, "f1.json", [_plate("a", -170.0, 0.0)]),
            ]
        )
        history = load_plate_history(self.root).history
        sample = history.sample(50)
        # Shortest arc crosses the antimeridian: 170 -> 180/-180 -> -170.
        self.assertAlmostEqual(abs(sample.plates[0].lon), 180.0, places=6)

    def test_plate_present_only_in_upper_frame_is_carried(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0)]),
                (100, "f1.json", [_plate("a", 10.0, 0.0), _plate("b", 20.0, 0.0)]),
            ]
        )
        history = load_plate_history(self.root).history
        sample = history.sample(50)
        by_id = {p.id: p for p in sample.plates}
        self.assertIn("b", by_id)
        self.assertEqual(by_id["b"].lon, 20.0)  # unchanged

    def test_sample_is_read_only(self):
        history = self._two_frame_history()
        original = [(p.id, p.lon, p.lat) for p in history.frames[0].plates]
        history.sample(50)
        history.sample(75, mode="static")
        current = [(p.id, p.lon, p.lat) for p in history.frames[0].plates]
        self.assertEqual(original, current)

    def test_uint64_boundaries(self):
        self.fixture(
            [
                (0, "f0.json", [_plate("a", 0.0, 0.0)]),
                (UINT64_MAX, "f1.json", [_plate("a", 1.0, 1.0)]),
            ]
        )
        result = load_plate_history(self.root)
        self.assertEqual(result.status, "ok")
        sample = result.history.sample(UINT64_MAX - 1)
        self.assertEqual(sample.source_frames, (0, 1))
        self.assertTrue(sample.interpolated)

    def test_invalid_sample_inputs(self):
        history = self._two_frame_history()
        with self.assertRaises(ValueError):
            history.sample(-1)
        with self.assertRaises(ValueError):
            history.sample(UINT64_MAX + 1)
        with self.assertRaises(ValueError):
            history.sample(50, mode="cubic")


# --------------------------------------------------------------------------- #
# Strict validators / manual construction
# --------------------------------------------------------------------------- #
class ValidationTests(unittest.TestCase):
    def _manifest(self, **overrides):
        manifest = {
            "schema": SCHEMA_ID,
            "frames": [{"t_s": 0, "file": "f0.json"}],
        }
        manifest.update(overrides)
        return manifest

    def test_all_modes_are_exact(self):
        self.assertEqual(tuple(MODES), ("linear", "static"))

    def test_validate_manifest_accepts_minimal(self):
        self.assertEqual(validate_manifest(self._manifest()), self._manifest())

    def test_validate_manifest_bad_schema(self):
        with self.assertRaises(PlateHistoryError):
            validate_manifest(self._manifest(schema="planet.plate-history/2"))

    def test_validate_manifest_empty_frames(self):
        with self.assertRaises(PlateHistoryError):
            validate_manifest(self._manifest(frames=[]))

    def test_validate_manifest_non_increasing_times(self):
        with self.assertRaises(PlateHistoryError):
            validate_manifest(
                self._manifest(
                    frames=[{"t_s": 5, "file": "a"}, {"t_s": 5, "file": "b"}]
                )
            )

    def test_validate_manifest_rejects_bool_and_overflow_t_s(self):
        with self.assertRaises(PlateHistoryError):
            validate_manifest(self._manifest(frames=[{"t_s": True, "file": "a"}]))
        with self.assertRaises(PlateHistoryError):
            validate_manifest(self._manifest(frames=[{"t_s": UINT64_MAX + 1, "file": "a"}]))

    def test_validate_manifest_bad_mode_grid_time_unit(self):
        for key, value in (("mode", "cubic"), ("grid", "xyz"), ("time_unit", "ms")):
            with self.subTest(key=key), self.assertRaises(PlateHistoryError):
                validate_manifest(self._manifest(**{key: value}))

    def test_validate_frame_rejects_missing_plates(self):
        with self.assertRaises(PlateHistoryError):
            validate_frame({"t_s": 0})

    def test_validate_frame_rejects_duplicate_ids(self):
        with self.assertRaises(PlateHistoryError):
            validate_frame(
                {
                    "t_s": 0,
                    "plates": [_plate("a", 0.0, 0.0), _plate("a", 1.0, 1.0)],
                }
            )

    def test_validate_frame_rejects_out_of_range_lon_lat(self):
        with self.assertRaises(PlateHistoryError):
            validate_frame({"t_s": 0, "plates": [_plate("a", 181.0, 0.0)]})
        with self.assertRaises(PlateHistoryError):
            validate_frame({"t_s": 0, "plates": [_plate("a", 0.0, -91.0)]})

    def test_validate_frame_time_mismatch(self):
        with self.assertRaises(PlateHistoryError):
            validate_frame({"t_s": 1, "plates": []}, expected_t_s=0)

    def test_manual_plate_history_single_frame_is_static(self):
        history = PlateHistory(
            {"schema": SCHEMA_ID, "mode": "linear"},
            [Frame(0, (Plate("a", 1.0, 2.0),))],
        )
        self.assertEqual(history.effective_mode, "static")
        self.assertEqual(history.sample(9).plates[0].lon, 1.0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
