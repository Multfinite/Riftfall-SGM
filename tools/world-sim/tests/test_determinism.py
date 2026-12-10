import json, hashlib, sys, tempfile, subprocess
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


def _sha(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def test_worldsim_run_is_deterministic():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400},
            "grid": {"nx": 4, "ny": 2},
            "layers": {
                "static": {
                    "land_mask": {"kind": "mask", "units": "1", "data": [[1, 1, 0, 0], [1, 1, 0, 0]]},
                    "ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 0, 1, 1], [0, 0, 1, 1]]},
                    "elevation_m": {"kind": "scalar", "units": "m", "data": [[100, 1200, 0, 0], [100, 800, 0, 0]]},
                },
                "initial": {
                    "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10, 8, 12, 13], [9, 7, 11, 12]]},
                    "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": [[0.4, 0.7, 0.5, 0.3], [0.4, 0.6, 0.5, 0.3]]},
                    "atmosphere.precipitable_water_mm": {"kind": "scalar", "units": "mm", "data": [[10, 14, 12, 9], [10, 13, 11, 9]]},
                    "atmosphere.wind_u_ms": {"kind": "scalar", "units": "m/s", "data": [[5, 5, 5, 5], [5, 5, 5, 5]]},
                    "atmosphere.wind_v_ms": {"kind": "scalar", "units": "m/s", "data": [[0, 0, 0, 0], [0, 0, 0, 0]]},
                    "ocean.sst_c": {"kind": "scalar", "units": "C", "data": [[10, 8, 12, 13], [9, 7, 11, 12]]},
                    "ocean.salinity_psu": {"kind": "scalar", "units": "psu", "data": [[35, 35, 35, 35], [35, 35, 35, 35]]},
                    "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": [[0.05, 0.08, 0, 0], [0.05, 0.07, 0, 0]]},
                },
                "diagnostic": {"surface.albedo": {"kind": "scalar", "units": "1", "data": [[0.2, 0.25, 0.06, 0.06], [0.2, 0.24, 0.06, 0.06]]}},
            },
        }
        inp = td / "state.json"
        inp.write_text(json.dumps(state), encoding="utf-8")
        hashes = []
        for i in range(2):
            out = td / f"out{i}"
            cmd = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out), "--steps", "3", "--dt-seconds", "86400",
                   "--strict", "--strict-write-conflicts", "--delta-every", "1", "--snapshot-every", "2", "--export-fields-every", "1"]
            r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
            assert r.returncode == 0, r.stdout + "\n" + r.stderr
            hashes.append({
                "state": _sha(out / "state.latest.json"),
                "deltas": [_sha(p) for p in sorted((out / "deltas").glob("*.json"))],
                "run_index": _sha(out / "run-index.jsonl"),
            })
        assert hashes[0] == hashes[1]
        print("ok")


if __name__ == "__main__":
    test_worldsim_run_is_deterministic()
