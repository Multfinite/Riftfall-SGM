import json, subprocess, sys, tempfile
from pathlib import Path


def test_worldsim_writes_run_index_for_deltas_and_globe_slices():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400},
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
        cmd = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out), "--steps", "2",
               "--delta-every", "1", "--snapshot-every", "2", "--export-fields-every", "1"]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr
        idx_path = out / "run-index.jsonl"
        assert idx_path.exists()
        rows = [json.loads(line) for line in idx_path.read_text(encoding="utf-8").splitlines() if line.strip()]
        # t0 + 2 ticks
        assert [row["t"] for row in rows] == [0, 86400, 172800]
        assert rows[0]["fieldSlice"]["index"] == "index.t000000000.json"
        assert rows[1]["delta"]["file"] == "delta.t000086400.json"
        assert rows[2]["fieldSlice"]["dir"] == "t000172800"
        print("ok")


if __name__ == "__main__":
    test_worldsim_writes_run_index_for_deltas_and_globe_slices()
