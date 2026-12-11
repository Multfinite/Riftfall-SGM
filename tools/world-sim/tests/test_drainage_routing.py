import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from worldsim.plugins import PluginRegistry
from worldsim.runtime import step_state

def test_drainage_routing_grid_proxy():
    reg=PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1]/'plugins')
    state={"schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":3,"ny":2},
    "layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","data":[[100,50,10],[80,40,0]]},
    "hydrosphere.river_mask":{"kind":"mask","units":"1","data":[[0,0,1],[0,0,1]]},
    "lithosphere.basin_id":{"kind":"mask","units":"code","data":[["b0","b0","b1"],["b0","b1","b1"]]}},
    "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,10,10],[10,10,10]]}},"diagnostic":{}}}
    out=step_state(state,dt_seconds=86400,registry=reg,strict=True)
    d=out['layers']['diagnostic']['hydrosphere.drainage_routing']['data']
    assert d['mode'].startswith('grid')
    assert out['layers']['diagnostic']['hydrosphere.river_discharge_m3s']['data']>0
    assert out['layers']['diagnostic']['hydrosphere.drainage_flow_accum']['data']>0
    # flow direction grid and accumulated discharge grid
    fd = out['layers']['diagnostic']['hydrosphere.flow_direction_d4']['data']
    assert len(fd)==2 and len(fd[0])==3
    # lowest cell (j=1,i=2,elev=0) should be sink
    assert fd[1][2] == -1
    acc = out['layers']['diagnostic']['hydrosphere.drainage_flow_accum_m3_day_grid']['data']
    assert acc[1][2] >= acc[0][2]  # receives flow
    rn = out['layers']['diagnostic']['hydrosphere.river_network']['data']
    assert isinstance(rn, list) and len(rn) >= 1
    assert rn[0]['discharge_m3s'] > 0
    assert 'basin_flow_accum' in d and isinstance(d['basin_flow_accum'], dict)
    print('ok')


def test_drainage_routing_uses_runoff_budget():
    # Call plugin directly to avoid other plugins overwriting runoff_mm_day.
    import importlib.util
    p = Path(__file__).resolve().parents[1] / 'plugins' / 'hydrology_drainage_routing.py'
    spec = importlib.util.spec_from_file_location('dr', p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    state={"schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":2,"ny":1},
    "layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","data":[[10,0]]}},
    "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,10]]}},
    "diagnostic":{"hydrology.runoff_mm_day":{"kind":"scalar","units":"mm/day","data":[[5.0,5.0]]}}}}
    class Ctx:
        dt_seconds=86400; params={}; fluxes={}
        def degrade(self,*a,**k): pass
        def skip(self,*a,**k): pass
    ctx=Ctx(); ctx.state=state
    m.step(ctx)
    d=state['layers']['diagnostic']['hydrosphere.drainage_routing']['data']
    assert d['runoff_source'] == 'diagnostic.hydrology.runoff_mm_day'
    assert d['runoff_mm_day_mean'] == 5.0
    # 5 mm/day over 2 cells * 1e6 m2 = 10000 m3/day total to sinks
    assert d['runoff_m3_day_total'] == 10000.0
    print('ok')

if __name__=='__main__':
    test_drainage_routing_grid_proxy()
    test_drainage_routing_uses_runoff_budget()
