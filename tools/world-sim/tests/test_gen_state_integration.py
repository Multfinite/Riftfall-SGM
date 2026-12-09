import json, sys, tempfile
from pathlib import Path
import numpy as np

# import planetgen
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'planet-gen'))
# import worldsim
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import PlanetParams
from planetgen.state_export import build_t0_state, build_budget_report, write_t0_state
from worldsim.state import load_state
from worldsim.runtime import step_state
from worldsim.plugins import PluginRegistry


def test_generated_t0_runs_in_worldsim():
    params = PlanetParams()
    ny, nx = 6, 12
    field = [[0.0 for _ in range(nx + 1)] for _ in range(ny + 1)]
    climate = {
        "version": 1,
        "grid": [nx, ny],
        "is_water": np.array([[1 if i< nx//2 else 0 for i in range(nx)] for _ in range(ny)], dtype=np.uint8),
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
    state = build_t0_state(seed=0x5EED, epoch="0x5eed@c1", params=params, field=field, climate=climate, report={})
    budget = build_budget_report(climate=climate)
    assert budget["schema"] == "planet.budget-report/1"
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "state.t000000.json"
        write_t0_state(p, state)
        loaded = load_state(p)
        reg = PluginRegistry()
        reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
        out = step_state(loaded, dt_seconds=86400, registry=reg)
        assert out["meta"]["t"] == 86400
        assert out["provenance"]["budget"]["status"] in {"ok", "warn", "fail"}
        assert "biosphere.population_impacts" in out["layers"]["diagnostic"]


if __name__ == "__main__":
    test_generated_t0_runs_in_worldsim()
    print("ok")
