"""GPlates-типы как карты: каталог, растеризация GeoJSON и врезка в state."""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.litoform_maps import (
    LITOFORM_TYPES, apply_litoforms, load_features, parse_litoform_spec, rasterize_type,
)

# Квадрат вокруг центра карты + линия-разлом через него.
FIXTURE = {
    "type": "FeatureCollection",
    "features": [
        {"type": "Feature",
         "properties": {"gpml:type": "Craton", "name": "Test Craton"},
         "geometry": {"type": "Polygon", "coordinates": [
             [[-45.0, -30.0], [45.0, -30.0], [45.0, 30.0], [-45.0, 30.0], [-45.0, -30.0]]]}},
        {"type": "Feature",
         "properties": {"type": "Fault"},
         "geometry": {"type": "LineString", "coordinates": [[-40.0, 0.0], [40.0, 0.0]]}},
        {"type": "Feature",
         "properties": {"gpml:type": "Volcano"},
         "geometry": {"type": "Point", "coordinates": [10.0, 10.0]}},
        {"type": "Feature",
         "properties": {"gpml:type": "MadeUpType"},
         "geometry": {"type": "Point", "coordinates": [0.0, 0.0]}},
    ],
}


def _state(ny=12, nx=24):
    return {
        "schema": "planet.state/1", "meta": {"t": 0}, "grid": {"nx": nx, "ny": ny},
        "layers": {
            "static": {
                "lithosphere.province_type": {"kind": "mask", "units": "code",
                                              "data": [[0] * nx for _ in range(ny)]},
                "lithosphere.crust_type": {"kind": "mask", "units": "code",
                                           "data": [[0] * nx for _ in range(ny)]},
                "lithosphere.fault_id": {"kind": "mask", "units": "code",
                                         "data": [[0] * nx for _ in range(ny)]},
            },
            "diagnostic": {
                "lithosphere.boundary_type": {"kind": "mask", "units": "code",
                                              "data": [[0] * nx for _ in range(ny)]},
            },
        },
        "provenance": {},
    }


def test_catalog_covers_all_relevant_types():
    expected = {
        "Basin", "Craton", "ContinentalCrust", "ExtendedContinentalCrust",
        "TransitionalCrust", "OceanicCrust", "ContinentalFragment", "ContinentalRift",
        "PassiveContinentalBoundary", "Coastline", "MidOceanRidge", "SubductionZone",
        "Transform", "FractureZone", "SlabEdge", "IslandArc", "OrogenicBelt", "Fault",
        "HotSpot", "HotSpotTrail", "LargeIgneousProvince", "Volcano", "Seamount",
        "AseismicRidge", "Isochron", "Pluton", "Ophiolite", "Suture", "TerraneBoundary",
    }
    assert expected <= set(LITOFORM_TYPES), expected - set(LITOFORM_TYPES)
    print(f"catalog ok ({len(LITOFORM_TYPES)} types)")


def test_rasterization_area_line_point():
    feats = load_features(_write_fixture())
    crate = [f for f in feats if f["type"] == "Craton"]
    mask = rasterize_type(crate, 12, 24)
    assert mask[6][12] == 1, "центр карты внутри кратона"
    assert mask[0][0] == 0, "полюс вне кратона"
    fault = rasterize_type([f for f in feats if f["type"] == "Fault"], 12, 24)
    assert fault[6][12] == 1, "линия разлома через центр"
    volcano = rasterize_type([f for f in feats if f["type"] == "Volcano"], 12, 24)
    assert sum(map(sum, volcano)) == 1, "точка занимает одну клетку"
    print("raster ok")


def test_apply_writes_field_record_and_mask():
    state = _state()
    with tempfile.TemporaryDirectory() as td:
        masks = Path(td) / "masks"
        summary = apply_litoforms(state, _write_fixture(), mode="soft", masks_dir=masks)
        assert summary["features"] == 4, summary
        assert "MadeUpType" in summary["unknownTypes"], summary["unknownTypes"]
        assert summary["types"]["Craton"]["cells"] > 0
        prov = state["layers"]["static"]["lithosphere.province_type"]["data"]
        assert prov[6][12] == 1, "кратон записан кодом 1"
        fault_id = state["layers"]["static"]["lithosphere.fault_id"]["data"]
        assert any(v for row in fault_id for v in row), "разлом записан"
        plates = state["layers"]["static"]["lithosphere.plates"]["data"]
        types = {r["type"] for r in plates}
        assert {"Craton", "Fault", "Volcano"} <= types, types
        assert (masks / "Craton.json").exists() and (masks / "Volcano.json").exists()
        # общая карта особенностей экспортируется вместе с легендой ролей
        combined = json.loads((masks / "litoforms.json").read_text(encoding="utf-8"))
        legend = combined["legend"]
        craton_code = next(int(c) for c, v in legend.items() if v["type"] == "Craton")
        assert combined["values"][6][12] == craton_code, "центр карты занят кратоном"
        assert legend[str(craton_code)]["role"] == "plate_part"
        assert summary["combined"].endswith("litoforms.json")
    refs = state["provenance"]["externalRefs"]
    kinds = {r["mapKind"] for r in refs if r.get("status") == "applied"}
    assert "litoform.Craton" in kinds and "litoform.Fault" in kinds, kinds
    print("apply ok")


def test_strict_mode_fills_outside_with_zero():
    state = _state()
    summary = apply_litoforms(state, _write_fixture(), mode="strict")
    assert summary["types"]["Craton"]["status"] == "applied", summary["types"]["Craton"]
    prov = state["layers"]["static"]["lithosphere.province_type"]["data"]
    assert prov[0][0] == 0 and prov[6][12] == 1
    print("strict ok")


def test_spec_parsing():
    ov = parse_litoform_spec(r"Q:\Temp\features.geojson:seed:0.5")
    assert ov.path == r"Q:\Temp\features.geojson", ov
    assert ov.mode == "seed" and ov.max_delta == 0.5, ov
    print("spec ok")


_FIXTURE_PATH = None


def _write_fixture():
    global _FIXTURE_PATH
    if _FIXTURE_PATH is None:
        td = tempfile.mkdtemp(prefix="gplates_fixture_")
        path = Path(td) / "features.geojson"
        path.write_text(json.dumps(FIXTURE), encoding="utf-8")
        _FIXTURE_PATH = path
    return _FIXTURE_PATH


if __name__ == "__main__":
    test_catalog_covers_all_relevant_types()
    test_rasterization_area_line_point()
    test_apply_writes_field_record_and_mask()
    test_strict_mode_fills_outside_with_zero()
    test_spec_parsing()
