import json, subprocess, sys, tempfile
from pathlib import Path


def _load(p: Path):
    return json.loads(p.read_text(encoding="utf-8"))


def test_delta_apply_cli_reconstructs_state():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        base = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400},
            "grid": {"nx": 2, "ny": 2},
            "layers": {
                "static": {"land_mask": {"kind": "mask", "units": "1", "data": [[1, 0], [0, 1]]}},
                "initial": {"atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0], [12.0, 13.0]]}},
                "diagnostic": {},
            },
        }
        target = json.loads(json.dumps(base))
        target["meta"]["t"] = 86400
        target["layers"]["initial"]["atmosphere.surface_temp_c"]["data"][0][0] = 10.5
        target["layers"]["diagnostic"]["x"] = {"kind": "scalar", "units": "1", "data": [[1, 2], [3, 4]]}

        # build delta using library
        sys.path.insert(0, str(root))
        from worldsim.delta import make_state_delta
        delta = make_state_delta(base, target, base_ref="state.t000000000.json")

        base_p = td / "base.json"
        delta_p = td / "delta.json"
        out_p = td / "out.json"
        base_p.write_text(json.dumps(base), encoding="utf-8")
        delta_p.write_text(json.dumps(delta), encoding="utf-8")

        cmd = [sys.executable, "-m", "worldsim.delta_apply", "--base", str(base_p), "--delta", str(delta_p), "--out", str(out_p)]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr
        got = _load(out_p)
        assert got == target
        print("ok")


if __name__ == "__main__":
    test_delta_apply_cli_reconstructs_state()
