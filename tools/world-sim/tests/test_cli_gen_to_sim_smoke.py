import json, subprocess, sys, tempfile
from pathlib import Path

def test_cli_generate_then_worldsim_smoke():
    repo = Path(__file__).resolve().parents[3]
    planet_gen = repo / 'tools' / 'planet-gen'
    world_sim = repo / 'tools' / 'world-sim'
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        out = td / 'gen'
        cmd = [sys.executable, '-m', 'planetgen.cli', '--seed', '0x5eed', '--out', str(out), '--grid', '16', '8', '--export-fields', 'none']
        r = subprocess.run(cmd, cwd=planet_gen, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + '\n' + r.stderr
        state = out / 'state.t000000.json'
        assert state.exists(), f'missing {state}'
        s = json.loads(state.read_text(encoding='utf-8'))
        assert s.get('schema') == 'planet.state/1'
        init = ((s.get('layers') or {}).get('initial') or {})
        # real pipeline mapping must be present (non-empty grids)
        for k in ['atmosphere.surface_temp_c','atmosphere.cloud_fraction','ocean.sst_c','ocean.salinity_psu','cryosphere.sea_ice_fraction','hydrology.soil_moisture_m']:
            d = (init.get(k) or {}).get('data')
            assert isinstance(d, list) and len(d) > 0, k
        sim_out = td / 'sim'
        cmd2 = [sys.executable, '-m', 'worldsim', '--state', str(state), '--out', str(sim_out), '--steps', '2', '--dt-seconds', '86400', '--strict', '--strict-write-conflicts', '--delta-every', '1', '--snapshot-every', '1', '--delta-base', 't0', '--export-fields-every', '1']
        r2 = subprocess.run(cmd2, cwd=world_sim, capture_output=True, text=True)
        assert r2.returncode == 0, r2.stdout + '\n' + r2.stderr
        res = json.loads(r2.stdout.strip().splitlines()[-1])
        assert res.get('budget') == 'ok'
        assert (sim_out / 'run-index.jsonl').exists()
        assert (sim_out / 'deltas' / 'delta.t000086400.json').exists()
        # delta recovery
        rec = subprocess.run([sys.executable, '-m', 'worldsim.delta_apply', '--base', str(sim_out/'state.t000000000.json'), '--delta', str(sim_out/'deltas'/'delta.t000172800.json'), '--out', str(sim_out/'recovered.json')], cwd=world_sim, capture_output=True, text=True)
        assert rec.returncode == 0, rec.stdout + '\n' + rec.stderr
        a=json.loads((sim_out/'recovered.json').read_text(encoding='utf-8'))
        b=json.loads((sim_out/'state.t000172800.json').read_text(encoding='utf-8'))
        assert a==b
        print('ok')

if __name__ == '__main__':
    test_cli_generate_then_worldsim_smoke()
