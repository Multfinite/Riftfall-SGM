import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.state import validate_state
from worldsim.runtime import step_state
from worldsim.plugins import PluginRegistry


def test_snowpack_accumulates_and_melts():
    state = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 2, "ny": 1},
        "layers": {
            "static": {
                "land_mask": {"kind": "mask", "units": "1", "data": [[1, 1]]},
                "ocean_mask": {"kind": "mask", "units": "1", "data": [[0, 0]]},
                "elevation_m": {"kind": "scalar", "units": "m", "data": [[100, 100]]},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": [[-5.0, 5.0]]},
                "atmosphere.cloud_fraction": {"kind": "scalar", "units": "1", "data": [[0.8, 0.8]]},
                "atmosphere.precipitable_water_mm": {"kind": "scalar", "units": "mm", "data": [[10.0, 10.0]]},
                "atmosphere.wind_u_ms": {"kind": "scalar", "units": "m/s", "data": [[1.0, 1.0]]},
                "atmosphere.wind_v_ms": {"kind": "scalar", "units": "m/s", "data": [[0.0, 0.0]]},
                "hydrology.soil_moisture_m": {"kind": "scalar", "units": "m", "data": [[0.05, 0.05]]},
            },
            "diagnostic": {
                "surface.albedo": {"kind": "scalar", "units": "1", "data": [[0.3, 0.2]]},
            },
        },
    }
    validate_state(state)
    reg = PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
    # run a few steps so precipitation/snowpack evolve
    out = state
    for _ in range(5):
        out = step_state(out, dt_seconds=86400, registry=reg)
    swe = out["layers"]["initial"]["cryosphere.snow_swe_m"]["data"][0]
    melt = out["layers"]["diagnostic"]["cryosphere.snow_melt_mm_day"]["data"][0]
    # cold cell should keep/accumulate some snow, warm cell should melt more (or have little SWE)
    assert swe[0] >= 0.0
    assert swe[1] >= 0.0
    assert swe[0] >= swe[1] - 1e-6
    assert melt[1] >= 0.0
    print("ok")


if __name__ == "__main__":
    test_snowpack_accumulates_and_melts()
