import json, os, subprocess, sys, tempfile
from pathlib import Path

def test_real_planetgen_to_worldsim_e2e_slow():
    if os.environ.get("RIFTFALL_SLOW_E2E") != "1":
        print("skip: set RIFTFALL_SLOW_E2E=1 to run real planetgen->worldsim E2E")
        return
    root = Path(__file__).resolve().parents[3]
    pg = root / 'tools' / 'planet-gen'
    ws = root / 'tools' / 'world-sim'
    py = sys.executable
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        out_pg = td / 'pg'
        cmd_pg = [py, '-m', 'planetgen.cli', '--seed', '0x5eed', '--out', str(out_pg),
                  '--grid', '24', '12', '--export-fields', 'all', '--moisture-prepass', 'fast']
        r = subprocess.run(cmd_pg, cwd=pg, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + '\n' + r.stderr
        state_path = out_pg / 'state.latest.json'
        assert state_path.exists()
        out_ws = td / 'ws'
        cmd_ws = [py, '-m', 'worldsim', '--state', str(state_path), '--out', str(out_ws),
                  '--steps', '2', '--dt-seconds', '86400', '--strict', '--strict-write-conflicts',
                  '--delta-every', '1', '--snapshot-every', '1', '--export-fields-every', '1']
        r2 = subprocess.run(cmd_ws, cwd=ws, capture_output=True, text=True)
        assert r2.returncode == 0, r2.stdout + '\n' + r2.stderr
        final = json.loads((out_ws / 'state.latest.json').read_text(encoding='utf-8'))
        prov = final.get('provenance', {})
        budget = prov.get('budget', {})
        assert budget.get('status') in ('ok', 'warn'), budget.get('status')
        hard = [c for c in budget.get('checks', []) if c.get('status') not in ('ok', 'warn', 'skipped')]
        assert not hard, hard[:3]
        diag = final.get('layers', {}).get('diagnostic', {})
        assert 'resources.resource_potential' in diag
        assert 'lithosphere.seismic_rate' in diag
        assert (out_ws / 'run-index.jsonl').exists()
        print('ok')

if __name__ == '__main__':
    test_real_planetgen_to_worldsim_e2e_slow()
