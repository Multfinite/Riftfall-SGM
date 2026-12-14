"""Проверки сборки просмотрщика срезов: автономность, легенды, встраивание данных."""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.field_viewer import build_viewer


def test_viewer_embeds_fields_and_codes_legend():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        fields = td / "fields"
        fields.mkdir()
        (fields / "relief.height@1.json").write_text(json.dumps({
            "schema": "planet.field/1", "fieldId": "relief.height", "kind": "scalar",
            "units": "m", "data": {"v": [[1.0, 2.0], [3.0, 4.0]]},
        }), encoding="utf-8")
        (fields / "classify.koppen@1.json").write_text(json.dumps({
            "schema": "planet.field/1", "fieldId": "classify.koppen", "kind": "scalar",
            "units": "code", "data": {"v": [[33, 105], [104, 33]]},
        }), encoding="utf-8")
        state = td / "state.json"
        state.write_text(json.dumps({"layers": {"diagnostic": {
            "climate.koppen": {"legend": {"33": "Af", "104": "Cfa", "105": "Cfb"}}
        }}}), encoding="utf-8")

        out = td / "viewer.html"
        report = build_viewer(fields, out, state)
        assert report["fields"] == 2, report
        assert "classify.koppen" in report["legends"]
        html = out.read_text(encoding="utf-8")
        # данные встроены: файл открывается без сети
        assert '"relief.height"' in html and '"classify.koppen"' in html
        assert "Af" in html and "Cfa" in html
        assert "http://" not in html and "https://" not in html.split("<script")[0]
    print("viewer ok")


if __name__ == "__main__":
    test_viewer_embeds_fields_and_codes_legend()
