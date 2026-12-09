import json, subprocess, sys, tempfile
from pathlib import Path

def test_worldsim_cli_smoke():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state = {
            "schema": "planet.state/1",
            "meta": {"t": 0, "dtSeconds": 86400},
            "grid": {"nx": 2, "ny": 2},
            "layers": {
                "static": {"ocean_mask": {"kind":"mask","units":"1","data":[[0,1],[1,0]]}},
                "initial": {
                    "atmosphere.surface_temp_c": {"kind":"scalar","units":"C","data":[[10.0,11.0],[12.0,13.0]]},
                    "atmosphere.cloud_fraction": {"kind":"scalar","units":"1","data":[[0.3,0.4],[0.5,0.2]]},
                    "hydrology.soil_moisture_m": {"kind":"scalar","units":"m","data":[[0.05,0.0],[0.0,0.06]]},
                },
                "diagnostic": {"surface.albedo": {"kind":"scalar","units":"1","data":[[0.2,0.06],[0.06,0.2]]}},
            },
        }
        inp = td / "state.json"
        inp.write_text(json.dumps(state), encoding="utf-8")
        out = td / "out"
        cmd = [sys.executable, "-m", "worldsim", "--state", str(inp), "--out", str(out), "--steps", "2", "--dt-seconds", "86400"]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr
        payload = json.loads(r.stdout.strip().splitlines()[-1])
        assert payload["t"] == 172800
        assert (out / "state.latest.json").exists()
        assert (out / "budget-report.json").exists()
        assert (out / "plugins.json").exists()

if __name__ == '__main__':
    test_worldsim_cli_smoke()
    print('ok')
