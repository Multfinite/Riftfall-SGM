import json, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from worldsim.delta import apply_state_delta


def _load(p: Path):
    return json.loads(p.read_text(encoding="utf-8"))


def test_worldsim_resume_keeps_t0_delta_base():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400, "seed": "0x1"},
            "grid": {"nx": 2, "ny": 2, "originLon": -180.0, "originLat": 90.0, "cellLonDeg": 180.0, "cellLatDeg": 90.0},
            "layers": {
                "static": {"ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 1], [1, 0]]}},
                "initial": {"atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0], [12.0, 13.0]]}},
                "diagnostic": {"surface.albedo": {"kind": "scalar", "units": "1", "data": [[0.2, 0.06], [0.06, 0.2]]}},
            },
        }
        inp = td / "state.json"
        inp.write_text(json.dumps(state), encoding="utf-8")
        out = td / "out"

        cmd1 = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out),
                "--steps", "2", "--dt-seconds", "86400", "--delta-every", "1", "--snapshot-every", "1",
                "--delta-base", "t0", "--export-fields-every", "1"]
        r1 = subprocess.run(cmd1, cwd=root, capture_output=True, text=True)
        assert r1.returncode == 0, r1.stdout + "\n" + r1.stderr

        cmd2 = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out), "--resume",
                "--steps", "2", "--dt-seconds", "86400", "--delta-every", "1", "--snapshot-every", "1",
                "--delta-base", "t0", "--export-fields-every", "1"]
        r2 = subprocess.run(cmd2, cwd=root, capture_output=True, text=True)
        assert r2.returncode == 0, r2.stdout + "\n" + r2.stderr

        # t0 base preserved and used for deltas after resume.
        t0 = _load(out / "state.t000000000.json")
        for t in (86400, 172800, 259200, 345600):
            d = _load(out / "deltas" / f"delta.t{t:09d}.json")
            assert d["baseRef"] == "state.t000000000.json"
            rebuilt = apply_state_delta(t0, d)
            assert rebuilt == _load(out / f"state.t{t:09d}.json")

        # Globe slices cover initial + resumed ticks.
        for t in (0, 86400, 172800, 259200, 345600):
            assert (out / "field-slices" / f"t{t:09d}" / "temperature.surface_c.json").exists()

        print("ok")


if __name__ == "__main__":
    test_worldsim_resume_keeps_t0_delta_base()
