import json, subprocess, sys, tempfile
from pathlib import Path


def test_worldsim_exports_planet_field_slices():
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
        cmd = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out), "--steps", "2", "--dt-seconds", "86400",
               "--export-fields-every", "1", "--export-fields-changed-only"]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr
        slice_dir = out / "field-slices" / "t000086400"
        assert slice_dir.exists()
        manifest = json.loads((slice_dir / "export-manifest.json").read_text(encoding="utf-8"))
        assert manifest["schema"] == "planet.sim-field-export/1"
        assert manifest["t"] == 86400
        temp = json.loads((slice_dir / "temperature.surface_c.json").read_text(encoding="utf-8"))
        assert temp["schema"] == "planet.field/1"
        assert temp["fieldId"] == "temperature.surface_c"
        assert temp["grid"]["coverage"] == "sphere"
        assert len(temp["data"]["v"]) == 2
        assert len(temp["data"]["v"][0]) == 2
        # changed-only: second slice should still exist and be valid
        idx2 = json.loads((out / "field-slices" / "index.t000172800.json").read_text(encoding="utf-8"))
        assert idx2["t"] == 172800
        print("ok")


if __name__ == "__main__":
    test_worldsim_exports_planet_field_slices()
