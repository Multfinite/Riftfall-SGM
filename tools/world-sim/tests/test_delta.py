import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.delta import make_state_delta, apply_state_delta


def test_delta_roundtrip():
    base = {
        "schema":"planet.state/1",
        "meta":{"t":0,"dtSeconds":86400},
        "grid":{"nx":2,"ny":2},
        "layers":{
            "static":{"land_mask":{"kind":"mask","units":"1","data":[[1,0],[0,1]]}},
            "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10.0,11.0],[12.0,13.0]]}},
            "diagnostic":{}
        },
        "provenance":{"source":"t0"}
    }
    new = {
        "schema":"planet.state/1",
        "meta":{"t":86400,"dtSeconds":86400},
        "grid":{"nx":2,"ny":2},
        "layers":{
            "static":{"land_mask":{"kind":"mask","units":"1","data":[[1,0],[0,1]]}},
            "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10.5,11.0],[12.0,13.2]]}},
            "diagnostic":{"x":{"kind":"scalar","units":"1","data":[[1,2],[3,4]]}}
        },
        "provenance":{"source":"t0","step":1}
    }
    d = make_state_delta(base, new, base_ref="state.t000000000.json")
    assert d["schema"] == "planet.state-delta/1"
    rebuilt = apply_state_delta(base, d)
    assert rebuilt == new
    print("ok")

if __name__ == "__main__":
    test_delta_roundtrip()
