import json, subprocess, sys, tempfile
from pathlib import Path

def test_worldsim_plate_history_and_geo_plugins_smoke():
    root = Path(__file__).resolve().parents[3]
    ws = root / 'tools' / 'world-sim'
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        # minimal state with geo fields present
        state = {
            "schema":"planet.state/1","meta":{"t":0,"dtSeconds":86400},"grid":{"nx":2,"ny":1},
            "layers":{
                "static":{
                    "elevation_m":{"kind":"scalar","units":"m","data":[[100,10]]},
                    "lithosphere.province_type":{"kind":"label","units":"enum","data":[["craton","oceanic"]]},
                    "hydrosphere.river_mask":{"kind":"mask","units":"1","data":[[0,1]]},
                },
                "initial":{"atmosphere.surface_temp_c":{"kind":"scalar","units":"C","data":[[10,11]]}},
                "diagnostic":{
                    "lithosphere.boundary_type":{"kind":"enum","units":"code","data":[["convergent","none"]]},
                    "lithosphere.strain_rate":{"kind":"scalar","units":"1/s","data":[[0.2,0.0]]},
                    "lithosphere.fault_density":{"kind":"scalar","units":"1/km2","data":[[0.3,0.0]]},
                    "lithosphere.seismic_potential":{"kind":"scalar","units":"1","data":[[0.5,0.1]]},
                },
            }
        }
        state_path = td / 'state.json'
        state_path.write_text(json.dumps(state), encoding='utf-8')
        # plate history fixture
        ph = td / 'ph'
        (ph/'frames').mkdir(parents=True)
        (ph/'frames'/'frame_000.json').write_text(json.dumps({"t_s":0,"plates":[{"id":"p1","lon":0.0,"lat":0.0}]}), encoding='utf-8')
        (ph/'manifest.json').write_text(json.dumps({"schema":"planet.plate-history/1","resourceId":"r1","grid":"latlon","timeUnit":"s","mode":"static","frames":[{"t_s":0,"file":"frames/frame_000.json"}]}), encoding='utf-8')
        out = td / 'out'
        cmd=[sys.executable,'-m','worldsim','--state',str(state_path),'--out',str(out),'--steps','2','--dt-seconds','86400','--strict','--strict-write-conflicts','--delta-every','1','--snapshot-every','1','--export-fields-every','1','--plate-history',str(ph)]
        r=subprocess.run(cmd,cwd=ws,capture_output=True,text=True)
        assert r.returncode==0, r.stdout+'\n'+r.stderr
        final=json.loads((out/'state.latest.json').read_text(encoding='utf-8'))
        prov=final.get('provenance',{})
        assert prov.get('budget',{}).get('status')=='ok'
        refs=prov.get('externalRefs',[])
        assert refs and refs[-1].get('status') in ('applied','skipped','degraded')
        hist=(final.get('layers',{}).get('history',{}) or {}).get('lithosphere.plate_history_ref')
        assert isinstance(hist,dict)
        # Канонический field+record contract: контейнер без G1V1/scaffold-summary ключей.
        assert set(hist.keys()) == {"kind","units","source","appendOnly","recordSchema","tier","data"}
        assert hist["kind"] == "table"
        assert hist["appendOnly"] is True
        assert hist["recordSchema"] == "planet.geology/record/1"
        assert isinstance(hist["data"], list) and len(hist["data"]) == 1
        rec = hist["data"][0]
        assert rec["type"] == "plate_history_ref"
        assert rec["status"] == "applied"
        assert rec["refId"] == refs[-1].get("refId")
        assert rec["interpolation"] in ("static","linear")
        # import summary lives in provenance ref / record, not on field container
        for k in ("status","frameCount","interpolation","resourceId","refId","layout","proxy","producer"):
            assert k not in hist
        diag=final.get('layers',{}).get('diagnostic',{})
        assert 'resources.resource_potential' in diag
        assert 'lithosphere.seismic_rate' in diag
        assert (out/'run-index.jsonl').exists()
        print('ok')

if __name__=='__main__':
    test_worldsim_plate_history_and_geo_plugins_smoke()
