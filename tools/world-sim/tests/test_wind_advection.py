import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.state import validate_state
from worldsim.runtime import step_state
from worldsim.plugins import PluginRegistry


def test_moisture_advection_moves_cloud_downwind():
    state = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 5, "ny": 1, "originLon": -180.0, "originLat": 0.0},
        "layers": {
            "static": {"land_mask": {"kind":"mask","units":"1","data":[[1,1,1,1,1]]}},
            "initial": {
                "atmosphere.surface_temp_c": {"kind":"scalar","units":"C","data":[[15,15,15,15,15]]},
                "atmosphere.cloud_fraction": {"kind":"scalar","units":"1","data":[[0.0,1.0,0.0,0.0,0.0]]},
                "atmosphere.precipitable_water_mm": {"kind":"scalar","units":"mm","data":[[5,20,5,5,5]]},
                "atmosphere.wind_u_ms": {"kind":"scalar","units":"m/s","data":[[50,50,50,50,50]]},
                "atmosphere.wind_v_ms": {"kind":"scalar","units":"m/s","data":[[0,0,0,0,0]]},
            },
            "diagnostic": {},
        },
    }
    validate_state(state)
    reg = PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
    out = step_state(state, dt_seconds=86400, registry=reg)
    cloud = out["layers"]["initial"]["atmosphere.cloud_fraction"]["data"][0]
    # eastward wind should move some cloud from index 1 toward index 2
    assert cloud[2] > 0.05
    assert cloud[1] < 0.95
    print("ok")


if __name__ == "__main__":
    test_moisture_advection_moves_cloud_downwind()
