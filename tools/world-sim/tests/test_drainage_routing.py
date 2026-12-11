import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from worldsim.plugins import PluginRegistry
from worldsim.runtime import step_state

def test_drainage_routing_grid_proxy():
    reg=PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1]/'plugins')
    state={"schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":3,"ny":2},
    "layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","data":[[100,50,10],[80,40,0]]},
    "hydrosphere.river_mask":{"kind":"mask","units":"1","data":[[0,0,1],[0,0,1]]}},
    "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,10,10],[10,10,10]]}},"diagnostic":{}}}
    out=step_state(state,dt_seconds=86400,registry=reg,strict=True)
    d=out['layers']['diagnostic']['hydrosphere.drainage_routing']['data']
    assert d['mode']=='grid'
    assert out['layers']['diagnostic']['hydrosphere.river_discharge_m3s']['data']>0
    assert out['layers']['diagnostic']['hydrosphere.drainage_flow_accum']['data']>0
    print('ok')

if __name__=='__main__':
    test_drainage_routing_grid_proxy()
