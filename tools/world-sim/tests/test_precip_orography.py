import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.state import validate_state
from worldsim.runtime import step_state
from worldsim.plugins import PluginRegistry


def test_orographic_uplift_increases_precipitation_proxy():
    base = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 3, "ny": 2},
        "layers": {
            "static": {
                "ocean_mask": {"kind":"mask","units":"1","data":[[0,0,0],[0,0,0]]},
                "elevation_m": {"kind":"scalar","units":"m","data":[[0,1000,0],[0,1000,0]]},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind":"scalar","units":"C","data":[[15,15,15],[15,15,15]]},
                "atmosphere.cloud_fraction": {"kind":"scalar","units":"1","data":[[0.6,0.6,0.6],[0.6,0.6,0.6]]},
                "atmosphere.wind_u_ms": {"kind":"scalar","units":"m/s","data":[[10,10,10],[10,10,10]]},
                "atmosphere.wind_v_ms": {"kind":"scalar","units":"m/s","data":[[0,0,0],[0,0,0]]},
            },
            "diagnostic": {},
        },
    }
    validate_state(base)
    reg = PluginRegistry()
    reg.load_python_dir(Path(__file__).resolve().parents[1] / "plugins")
    out = step_state(base, dt_seconds=86400, registry=reg)
    precip = out["layers"]["diagnostic"]["atmosphere.precipitation_rate_mm_day"]["data"]
    # wind blows eastward: west slope (col 0) gets uplift, lee/east side (col 2) gets shadow
    assert precip[0][0] > precip[0][2]
    assert "atmosphere.orographic_uplift" in out["layers"]["diagnostic"]
    print("ok")


if __name__ == "__main__":
    test_orographic_uplift_increases_precipitation_proxy()
