
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import numpy as np

from planetgen.overlays import write_graticule_files
from planetgen.params import PlanetParams
from planetgen.vector_regions.vector_pipeline import run_pipeline_vector
from planetgen.vector_regions.vector_writers import write_vector_pipeline_artifacts


def _run_small():
    rng = np.random.default_rng(7)
    h = rng.normal(0, 800, size=(16, 32)).astype(np.float64)
    params = PlanetParams(plates_min=6, plates_max=6, grid=(32, 16), band_step_m=1000.0, land_fraction=0.35)
    return run_pipeline_vector(seed=7, field=h, params=params, sea_level=0.0)


def _make_skeleton_maps(maps: Path) -> None:
    maps.mkdir(parents=True, exist_ok=True)
    (maps / "graticule").mkdir(parents=True, exist_ok=True)
    hillshade = {"type": "FeatureCollection", "features": [
        {"type": "Feature", "properties": {"color": "#334455", "level": 0},
         "geometry": {"type": "Polygon", "coordinates": [[[0,0],[1,0],[1,1],[0,1],[0,0]]]}}
    ]}
    coast = {"type": "FeatureCollection", "features": [
        {"type": "Feature", "properties": {},
         "geometry": {"type": "LineString", "coordinates": [[0,0],[1,1]]}}
    ]}
    (maps / "relief-hillshade.geojson").write_text(json.dumps(hillshade), encoding="utf-8")
    (maps / "coast.geojson").write_text(json.dumps(coast), encoding="utf-8")
    write_graticule_files(maps)


def test_vector_writers_emit_contract_files_and_currents_layer():
    res = _run_small()
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td) / "maps"
        _make_skeleton_maps(maps)
        out = write_vector_pipeline_artifacts(maps, vector_result=res, seed="0x7", rng="pcg32")
        for name in [
            "climate/temperature-annual.geojson",
            "climate/precipitation-annual.geojson",
            "climate/temperature-annual.json",
            "wind-field.json",
            "wind-arrows.geojson",
            "currents-lines.geojson",
            "overlays.json",
            "layers.json",
        ]:
            assert (maps / name).exists(), name
        overlays = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        ids = [layer["id"] for layer in overlays["layers"]]
        assert "currents.lines" in ids  # V4c-b1-F1: layer declared even when empty
        assert "temperature.annual" in ids
        assert "precipitation.annual" in ids
        currents = json.loads((maps / "currents-lines.geojson").read_text(encoding="utf-8"))
        assert currents["type"] == "FeatureCollection"
        assert isinstance(currents.get("features"), list)
        for feat in currents["features"]:
            props = feat.get("properties", {})
            for k in ("kind", "code", "color", "level", "speed_ms", "length_deg"):
                assert k in props
        wind = json.loads((maps / "wind-field.json").read_text(encoding="utf-8"))
        assert wind["schema"] == "planet.wind/1"
        assert len(wind["points"]) > 0
        assert out["engine"] == "vector"
        assert out["currentsLines"]["overlay"] == "currents.lines"


def test_vector_writers_currents_layer_present_even_when_empty():
    res = _run_small()
    res2 = dict(res)
    fields = dict(res.get("fields", {}))
    n = len(res["graph"].domains)
    fields["is_water"] = np.zeros(n, dtype=np.float64)
    fields["ocean_u"] = np.zeros(n, dtype=np.float64)
    fields["ocean_v"] = np.zeros(n, dtype=np.float64)
    res2["fields"] = fields
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td) / "maps"
        _make_skeleton_maps(maps)
        out = write_vector_pipeline_artifacts(maps, vector_result=res2, seed="0x7", rng="pcg32")
        currents = json.loads((maps / "currents-lines.geojson").read_text(encoding="utf-8"))
        overlays = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        ids = [layer["id"] for layer in overlays["layers"]]
        assert currents["features"] == []
        assert "currents.lines" in ids
        assert out["currentsLines"]["features"] == 0


def test_vector_overlays_manifest_not_clobbered_by_skeleton_rewrite():
    """Regression for V4c-b2c1-R1 blocker.

    cli-level write_overlays(extra=[]) used to overwrite the full vector writer
    manifest, dropping climate/wind/currents layers. The writer-owned overlays.json
    must keep all vector layers; a skeleton-only manifest is the known-bad shape.
    """
    from planetgen.overlays import build_manifest

    res = _run_small()
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td) / "maps"
        _make_skeleton_maps(maps)
        out = write_vector_pipeline_artifacts(maps, vector_result=res, seed="0x7", rng="pcg32")

        overlays = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        ids = [layer["id"] for layer in overlays["layers"]]
        required = [
            "hillshade", "coast", "meridians", "parallels",
            "temperature.annual", "precipitation.annual",
            "wind.stems", "wind.heads", "currents.lines",
        ]
        for rid in required:
            assert rid in ids, f"missing overlay layer: {rid}"
        assert len(ids) == len(required), ids

        # Writer result must report the same full manifest (cli report source of truth).
        assert out["overlays"]["layers"] == len(required)
        assert out["layers"] == [
            "temperature.annual", "precipitation.annual", "wind.stems", "wind.heads", "currents.lines"
        ]

        # Characterize the old bad behavior: skeleton-only manifest has only 4 layers.
        skeleton = build_manifest("0x7", "pcg32", maps, extra=[])
        skeleton_ids = [layer["id"] for layer in skeleton["layers"]]
        assert skeleton_ids == ["hillshade", "coast", "meridians", "parallels"]
        assert len(skeleton_ids) < len(ids)

        # layers.json must stay consistent with the full overlays manifest.
        layers = json.loads((maps / "layers.json").read_text(encoding="utf-8"))
        layer_ids = [l["id"] for l in layers["layers"]]
        assert layer_ids == ids


if __name__ == "__main__":
    test_vector_writers_emit_contract_files_and_currents_layer()
    test_vector_writers_currents_layer_present_even_when_empty()
    test_vector_overlays_manifest_not_clobbered_by_skeleton_rewrite()
    print("OK")
