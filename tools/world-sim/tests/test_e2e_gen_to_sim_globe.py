import json, subprocess, sys, tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'planet-gen'))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import PlanetParams
from planetgen.state_export import build_t0_state, write_t0_state
from worldsim.delta import apply_state_delta


def _load(p: Path):
    return json.loads(p.read_text(encoding="utf-8"))


def test_e2e_generated_t0_to_worldsim_deltas_and_globe_slices():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        params = PlanetParams()
        ny, nx = 6, 12
        field = [[0.0 for _ in range(nx + 1)] for _ in range(ny + 1)]
        climate = {
            "version": 1,
            "grid": [nx, ny],
            "is_water": np.array([[1 if i < nx // 2 else 0 for i in range(nx)] for _ in range(ny)], dtype=np.uint8),
            "t_annual": np.full((ny, nx), 12.0, dtype=np.float32),
            "albedo": np.full((ny, nx), 0.2, dtype=np.float32),
            "moisture": {
                "cloudiness": np.full((ny, nx), 0.4, dtype=np.float32),
                "p_annual": np.full((ny, nx), 500.0, dtype=np.float32),
                "e_annual": np.full((ny, nx), 450.0, dtype=np.float32),
                "w": np.full((ny, nx), 12.0, dtype=np.float32),
            },
            "ocean": {
                "t_ocean": np.full((ny, nx), 9.0, dtype=np.float32),
                "salinity": np.full((ny, nx), 35.0, dtype=np.float32),
            },
            "diagnostics": {"moisture": {"balanceRatio": 1.0}},
        }
        t0 = build_t0_state(seed=0x5EED, epoch="0x5eed@c1", params=params, field=field, climate=climate, report={})
        inp = td / "state.t000000.json"
        write_t0_state(inp, t0)
        out = td / "out"
        cmd = [
            sys.executable, "-m", "worldsim",
            "--state", str(inp), "--out", str(out),
            "--steps", "2", "--dt-seconds", "86400",
            "--delta-every", "1", "--snapshot-every", "1", "--delta-base", "t0",
            "--export-fields-every", "1",
        ]
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + "\n" + r.stderr

        base = _load(out / "state.t000000000.json")
        for t in (86400, 172800):
            delta = _load(out / "deltas" / f"delta.t{t:09d}.json")
            rebuilt = apply_state_delta(base, delta)
            assert rebuilt == _load(out / f"state.t{t:09d}.json")

        # Globe slices exist for t0 and each tick.
        for t in (0, 86400, 172800):
            temp = out / "field-slices" / f"t{t:09d}" / "temperature.surface_c.json"
            assert temp.exists()
            doc = _load(temp)
            assert doc["schema"] == "planet.field/1"
            assert len(doc["data"]["v"]) == ny
            assert len(doc["data"]["v"][0]) == nx
            # also export terrain feature slice when present in state
            terrain = out / "field-slices" / f"t{t:09d}" / "state.diagnostic.terrain.class.json"
            # terrain class is produced by SIM plugin and may be exported after t0/ticks
            if t > 0:
                assert terrain.exists(), terrain
        print("ok")


if __name__ == "__main__":
    test_e2e_generated_t0_to_worldsim_deltas_and_globe_slices()
