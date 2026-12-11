import json, subprocess, sys, tempfile
from pathlib import Path

def test_convert_then_worldsim_import_e2e():
    root = Path(__file__).resolve().parents[3]
    ws = root / 'tools' / 'world-sim'
    py = sys.executable
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        inp = td / 'plates_export.json'
        inp.write_text(json.dumps({
            "frames": [
                {"t_s": 0, "plates": [{"id": "pA", "lon": -20.0, "lat": 10.0, "boundary_type": "divergent"}]},
                {"t_s": 1000, "plates": [{"id": "pA", "lon": -10.0, "lat": 10.0, "boundary_type": "divergent"}]},
            ]
        }), encoding='utf-8')
        res = td / 'plate-history'
        # convert
        r = subprocess.run([py, '-m', 'worldsim.gplates_convert', '--in', str(inp), '--out', str(res), '--mode', 'linear', '--id', 'demo-ph'],
                           cwd=ws, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + '\n' + r.stderr
        report = json.loads(r.stdout.strip().splitlines()[-1])
        assert report['status'] == 'ok'
        # minimal state
        state = {
            "schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":2,"ny":1},
            "layers":{"static":{}, "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,11]]}}, "diagnostic":{}}
        }
        sp = td / 'state.json'
        sp.write_text(json.dumps(state), encoding='utf-8')
        out = td / 'out'
        r2 = subprocess.run([py,'-m','worldsim','--state',str(sp),'--out',str(out),'--steps','1','--strict','--strict-write-conflicts','--plate-history',str(res)],
                            cwd=ws, capture_output=True, text=True)
        assert r2.returncode == 0, r2.stdout + '\n' + r2.stderr
        final = json.loads((out/'state.latest.json').read_text(encoding='utf-8'))
        refs = final.get('provenance',{}).get('externalRefs',[])
        assert refs and refs[-1]['status'] == 'applied'
        assert refs[-1]['frameCount'] == 2
        hist = final['layers']['history']['lithosphere.plate_history_ref']
        assert hist['data'][0]['type'] == 'plate_history_ref'
        print('ok')

if __name__ == '__main__':
    test_convert_then_worldsim_import_e2e()
