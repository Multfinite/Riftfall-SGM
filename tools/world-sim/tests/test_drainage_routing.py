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

def test_drainage_followup2_objects():
    # reach geometry, catchments, water bodies, budget meta (D2)
    reg=PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1]/'plugins')
    state={"schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":5,"ny":3},
    "layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","data":[[50,40,30,20,10],[45,35,25,15,5],[40,30,20,10,0]]},
    "ocean_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,1],[0,0,0,0,1],[0,0,0,0,1]]},
    "lake_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,0],[0,0,0,0,0],[0,0,0,0,0]]},
    "lake_id":{"kind":"label","units":"code","data":[[0,0,0,0,0],[0,0,0,0,0],[0,0,0,0,0]]},
    "hydrosphere.river_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,1],[0,0,1,0,1],[0,0,0,0,1]]},
    "lithosphere.basin_id":{"kind":"mask","units":"code","data":[["b0","b0","b0","b0","b1"],["b0","b0","b0","b0","b1"],["b0","b0","b0","b0","b1"]]}},
    "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,10,10,10,10],[10,10,10,10,10],[10,10,10,10,10]]},
    "atmosphere.precipitation_mm_day":{"kind":"scalar","units":"mm/day","data":[[2,2,2,2,2],[2,2,2,2,2],[2,2,2,2,2]]}},
    "diagnostic":{"hydrology.runoff_mm_day":{"kind":"scalar","units":"mm/day","data":[[5,5,5,5,5],[5,5,5,5,5],[5,5,5,5,5]]}}}}
    out=step_state(state,dt_seconds=86400,registry=reg,strict=True)
    diag=out['layers']['diagnostic']
    reaches=diag['hydrosphere.river_reaches']['data']
    assert isinstance(reaches, list) and len(reaches) >= 1
    r0=reaches[0]
    assert r0['reach_id']
    assert r0['catchment_area_m2'] > 0
    assert r0['width_m'] > 0 and r0['depth_m'] > 0
    assert 'path_cells_ij' in r0 and len(r0['path_cells_ij']) >= 1
    assert r0['velocity_m_s'] >= 0.0
    cats=diag['hydrosphere.catchments']['data']
    assert isinstance(cats, list) and len(cats) >= 1
    assert any(c['basin_id'] == 'b0' for c in cats) or len(cats) >= 2
    wbs=diag['hydrosphere.water_bodies']['data']
    assert isinstance(wbs, list) and len(wbs) >= 1
    assert any(w.get('body') == 'ocean' for w in wbs)
    d=diag['hydrosphere.drainage_routing']['data']
    for k in ('routing_total_m3_day','land_sink_m3_day','closure_residual_m3_day'):
        assert k in d and d[k] is not None, k
    assert d['routing_total_m3_day'] > 0
    # closure: ocean + lake + land ~= routing total (per-m3day accounting, allow small slack)
    resid = abs(d['closure_residual_m3_day'])
    assert resid <= 0.05 * max(1.0, d['routing_total_m3_day']), (resid, d)
    rn=diag['hydrosphere.river_network']['data']
    segs=[x for x in rn if x.get('type')=='river_segment']
    if segs:
        assert segs[0].get('width_m', 0) > 0
    print('ok')


def test_drainage_followup3_all_rivers():
    # все реки (не top-K): reach объекты с Strahler, lake volume/level, evap proxy, per-catchment budget
    reg=PluginRegistry(); reg.load_python_dir(Path(__file__).resolve().parents[1]/'plugins')
    state={"schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":7,"ny":3},
    "layers":{"static":{"elevation_m":{"kind":"scalar","units":"m","data":[[70,60,50,40,30,20,10],[65,55,45,35,25,15,5],[60,50,40,30,20,10,0]]},
    "ocean_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,0,0,1],[0,0,0,0,0,0,1],[0,0,0,0,0,0,1]]},
    "lake_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,0,0,0],[0,0,1,1,0,0,0],[0,0,0,0,0,0,0]]},
    "lake_id":{"kind":"label","units":"code","data":[[0,0,0,0,0,0,0],[0,0,"L1","L1",0,0,0],[0,0,0,0,0,0,0]]},
    "hydrosphere.river_mask":{"kind":"mask","units":"1","data":[[0,0,0,0,0,0,1],[0,0,1,1,0,0,1],[0,0,1,0,0,0,1]]},
    "lithosphere.basin_id":{"kind":"mask","units":"code","data":[["b0","b0","b0","b0","b1","b1","b1"],["b0","b0","b0","b0","b1","b1","b1"],["b0","b0","b0","b0","b1","b1","b1"]]}},
    "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[20,20,20,20,20,20,20],[20,20,20,20,20,20,20],[20,20,20,20,20,20,20]]},
    "atmosphere.cloud_fraction":{"kind":"scalar","units":"1","data":[[0.4,0.4,0.4,0.4,0.4,0.4,0.4],[0.4,0.4,0.4,0.4,0.4,0.4,0.4],[0.4,0.4,0.4,0.4,0.4,0.4,0.4]]}},
    "diagnostic":{"hydrology.runoff_mm_day":{"kind":"scalar","units":"mm/day","data":[[5,5,5,5,5,5,5],[5,5,5,5,5,5,5],[5,5,5,5,5,5,5]]}}}}
    out=step_state(state,dt_seconds=86400,registry=reg,strict=True)
    diag=out['layers']['diagnostic']
    reaches=diag['hydrosphere.river_reaches']['data']
    # нужно хотя бы 2 river reach объекта (все реки, не топ-1)
    assert len(reaches) >= 2, reaches
    for r in reaches:
        assert r['strahler_order'] >= 1
        assert r['width_m'] > 0 and r['depth_m'] > 0
        assert r['catchment_area_m2'] > 0
    d=diag['hydrosphere.drainage_routing']['data']
    assert d.get('evap_mm_day_mean') is not None, d
    wbs=diag['hydrosphere.water_bodies']['data']
    lakes=[w for w in wbs if w.get('body')=='lake']
    # озеро L1 должно существовать как объект (если inflow>0) с volume/level
    if lakes:
        l0=lakes[0]
        assert l0.get('area_m2', 0) > 0
        assert l0.get('volume_m3_proxy', 0) > 0
        assert 'level_m' in l0
    cats=diag['hydrosphere.catchments']['data']
    assert all('upstream_basins' in c for c in cats)
    assert all('budget_residual_m3_day' in c for c in cats)
    print('ok')


if __name__=='__main__':
    test_drainage_routing_grid_proxy()
    test_drainage_routing_uses_runoff_budget()
    test_drainage_followup2_objects()
    test_drainage_followup3_all_rivers()
