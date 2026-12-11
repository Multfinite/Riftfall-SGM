import json, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.gplates_convert import convert_to_resource
from worldsim.plate_history import load_plate_history


def test_convert_minimal_json_to_plate_history_resource():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        inp = td / 'export.json'
        inp.write_text(json.dumps({
            "frames": [
                {"t_s": 0, "plates": [{"id": "p1", "lon": 0.0, "lat": 0.0, "crust_type": "oceanic"}]},
                {"t_s": 1000, "plates": [{"id": "p1", "lon": 10.0, "lat": 0.0, "crust_type": "oceanic"}]},
            ]
        }), encoding='utf-8')
        out = td / 'res'
        report = convert_to_resource(inp, out, mode='linear', resource_id='demo')
        assert report['status'] == 'ok'
        assert report['frameCount'] == 2
        loaded = load_plate_history(out)
        assert loaded.status == 'ok'
        s500 = loaded.history.sample(500)
        assert abs(s500.plates[0].lon - 5.0) < 1e-6
        print('ok')


def test_convert_single_snapshot_forces_static():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        inp = td / 'one.json'
        inp.write_text(json.dumps({"t_s": 0, "plates": [{"id": "a", "lon": 1, "lat": 2}]}), encoding='utf-8')
        out = td / 'res'
        report = convert_to_resource(inp, out, mode='linear')
        assert report['mode'] == 'static'
        loaded = load_plate_history(out)
        assert loaded.status == 'ok'
        assert loaded.history.effective_mode == 'static'
        print('ok')

def test_convert_minimal_gpml_text_to_resource():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        inp = td / 'plates.gpml'
        inp.write_text(
            '<gplates:PlateBoundaries>'
            '<gml:Point><gml:pos>22.0 -25.0</gml:pos></gml:Point>'
            '<Lat>-12.5</Lat><Lon>0.0</Lon>'
            '</gplates:PlateBoundaries>',
            encoding='utf-8')
        out = td / 'res'
        report = convert_to_resource(inp, out, mode='linear', resource_id='gpml-demo')
        assert report['status'] == 'ok'
        loaded = load_plate_history(out)
        assert loaded.status == 'ok'
        s0 = loaded.history.sample(0)
        # GML <pos> is (lat lon): 22.0 -25.0 -> lat 22, lon -25
        assert any(abs(p.lat - 22.0) < 1e-9 and abs(p.lon + 25.0) < 1e-9 for p in s0.plates)
        assert any(abs(p.lat + 12.5) < 1e-9 and abs(p.lon - 0.0) < 1e-9 for p in s0.plates)
        print('ok')

if __name__ == '__main__':
    test_convert_minimal_json_to_plate_history_resource()
    test_convert_single_snapshot_forces_static()
    test_convert_minimal_gpml_text_to_resource()
