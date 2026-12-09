import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.state import validate_state
from worldsim.runtime import step_state
from worldsim.plugins import PluginRegistry


def test_step_state_smoke():
    state = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 2, "ny": 2},
        "layers": {
            "static": {
                "land_mask": {"kind": "mask", "units": "1", "data": [[1,0],[0,1]]},
                "ocean_mask": {"kind": "mask", "units": "1", "data": [[0,1],[1,0]]},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[10.0, 11.0],[12.0, 13.0]]},
                "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": [[0.3,0.4],[0.5,0.2]]},
            },
            "diagnostic": {"surface.albedo": {"kind":"scalar","units":"1","data":[[0.2,0.2],[0.2,0.2]]}},
        },
    }
    validate_state(state)
    reg = PluginRegistry()
    reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
    out = step_state(state, dt_seconds=86400, registry=reg)
    assert out["meta"]["t"] == 86400
    assert out["provenance"]["budget"]["schema"] == "planet.budget-report/1"
    diag = out["layers"]["diagnostic"]
    init = out["layers"]["initial"]
    assert "energy.solar_forcing_wm2" in diag
    assert "biosphere.population_impacts" in diag
    assert "biosphere.vegetation_cover" in init
    assert "ocean.sst_c" in init
    assert "hydrology.soil_moisture_m" in init


if __name__ == "__main__":
    test_step_state_smoke()
    print("ok")
