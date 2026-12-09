import json, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from worldsim.delta import apply_state_delta


def _load(p: Path):
    return json.loads(p.read_text(encoding="utf-8"))


def test_worldsim_delta_recovery_from_checkpoint_base():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400, "seed": "0x1"},
            "grid": {"nx": 2, "ny": 2, "originLon": -180.0, "originLat": 90.0, "cellLonDeg": 180.0, "cellLatDeg": 90.0},
            "layers": {
                "static": {
                    "ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 1], [1, 0]]},
                    "land_mask": {"kind": "mask", "units": "1", "data": [[1, 0], [0, 1]]},
                },
                "initial": {
                    "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0], [12.0, 13.0]]},
                    "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": [[0.3, 0.4], [0.5, 0.2]]},
                },
                "diagnostic": {"surface.albedo": {"kind": "scalar", "units": "1", "data": [[0.2, 0.06], [0.06, 0.2]]}},
            },
        }
        inp = td / "state.json"
        inp.write_text(json.dumps(state), encoding="utf-8")
        out = td / "out"
        cmd = [
            sys.executable, "-m", "worldsim",
            "--state", str(inp), "--out", str(out),
            "--steps", "4", "--dt-seconds", "86400",
            "--delta-every", "1", "--snapshot-every", "2", "--delta-base", "checkpoint",
            "--export-fields-every", "2",
        ]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr

        # Checkpoint snapshots: t0, t172800, t345600
        for name in ("state.t000000000.json", "state.t000172800.json", "state.t000345600.json"):
            assert (out / name).exists(), name

        # Deltas exist for each tick and recover to a full snapshot when snapshot exists.
        for t in (86400, 172800, 259200, 345600):
            delta = _load(out / "deltas" / f"delta.t{t:09d}.json")
            base = _load(out / delta["baseRef"])
            rebuilt = apply_state_delta(base, delta)
            full_path = out / f"state.t{t:09d}.json"
            if full_path.exists():
                full = _load(full_path)
                assert rebuilt == full, f"checkpoint-delta recovery mismatch at t={t}"

        # Final delta must recover to latest state.
        final = _load(out / "state.latest.json")
        dlast = _load(out / "deltas" / "delta.t000345600.json")
        rebuilt_last = apply_state_delta(_load(out / dlast["baseRef"]), dlast)
        assert rebuilt_last == final

        # Globe slices exported at t0 and every 2 ticks (and final tick if aligned).
        assert (out / "field-slices" / "t000000000" / "temperature.surface_c.json").exists()
        assert (out / "field-slices" / "t000172800" / "temperature.surface_c.json").exists()
        assert (out / "field-slices" / "t000345600" / "temperature.surface_c.json").exists()
        print("ok")


if __name__ == "__main__":
    test_worldsim_delta_recovery_from_checkpoint_base()
