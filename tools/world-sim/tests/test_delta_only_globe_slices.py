import json, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from worldsim.delta import apply_state_delta


def _load(p: Path):
    return json.loads(p.read_text(encoding="utf-8"))


def test_worldsim_delta_only_from_t0_with_globe_slices():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400, "seed": "0x1"},
            "grid": {"nx": 2, "ny": 2, "originLon": -180.0, "originLat": 90.0, "cellLonDeg": 180.0, "cellLatDeg": 90.0},
            "layers": {
                "static": {"ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 1], [1, 0]]}},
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
            "--steps", "3", "--dt-seconds", "86400",
            "--delta-every", "1", "--snapshot-every", "0", "--checkpoint-every", "999",
            "--delta-base", "t0",
            "--export-fields-every", "1",
        ]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr

        # Deltas exist for each tick; only t0 snapshot is guaranteed in this mode.
        assert (out / "state.t000000000.json").exists()
        base = _load(out / "state.t000000000.json")
        for t in (86400, 172800, 259200):
            d = _load(out / "deltas" / f"delta.t{t:09d}.json")
            rebuilt = apply_state_delta(base, d)
            # no full per-tick snapshots in delta-only mode; compare to latest only for final
            if t == 259200:
                assert rebuilt == _load(out / "state.latest.json")
            else:
                assert rebuilt["meta"]["t"] == t
                assert rebuilt["schema"] == "planet.state/1"

        # Globe slices exist (full fields), even in delta-only state storage mode.
        for t in (0, 86400, 172800, 259200):
            p = out / "field-slices" / f"t{t:09d}" / "temperature.surface_c.json"
            assert p.exists(), p
            doc = _load(p)
            assert doc["schema"] == "planet.field/1"
            assert len(doc["data"]["v"]) == 2

        print("ok")


if __name__ == "__main__":
    test_worldsim_delta_only_from_t0_with_globe_slices()
