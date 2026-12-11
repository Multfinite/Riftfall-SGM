import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.plugins import PluginRegistry
from worldsim.runtime import step_state


def _state():
    return {
        "schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":2,"ny":1},
        "layers":{
            "static":{"lithosphere.province_type":{"kind":"label","units":"enum","data":[["craton","oceanic"]]}},
            "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,11]]}},
            "diagnostic":{
                "lithosphere.boundary_type":{"kind":"enum","units":"code","data":[["convergent","none"]]},
                "lithosphere.strain_rate":{"kind":"scalar","units":"1/s","data":[[0.2,0.0]]},
                "lithosphere.fault_density":{"kind":"scalar","units":"1/km2","data":[[0.3,0.0]]},
                "lithosphere.seismic_potential":{"kind":"scalar","units":"1","data":[[0.5,0.1]]},
            }
        }
    }


def test_seismic_plugin_publishes_canonical_events_and_resources():
    reg = PluginRegistry()
    reg.load_python_dir(Path(__file__).resolve().parents[1] / 'plugins')
    out = step_state(_state(), dt_seconds=86400, registry=reg, strict=True)
    ev = out['layers']['event']['sim.event']['data']
    assert isinstance(ev, list)
    assert len(ev) >= 1
    assert ev[0]['type'] == 'seismic_event'
    assert out['layers']['diagnostic']['lithosphere.seismic_event_count']['data'] >= 1
    assert 'resources.resource_potential' in out['layers']['diagnostic']
    # mirror
    assert out['provenance']['lastTick']['events'][0]['recordId'] == ev[0]['recordId']
    print('ok')


if __name__ == '__main__':
    test_seismic_plugin_publishes_canonical_events_and_resources()
