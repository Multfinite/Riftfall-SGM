"""Vector-first слой: records, GeoJSON, шов, индекс, экспорт из state."""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import vector_features as vf
from planetgen.vector_index import VectorIndex, geometry_contains_point


def test_outline_records_mapxy_to_lonlat():
    # квадрат в map-координатах [0,360]x[0,180]: x=180..190 -> lon 0..10, y=80..90 -> lat 10..0
    piece = [[180, 90], [190, 90], [190, 80], [180, 80], [180, 90]]
    recs = vf.outline_records([(7, [piece])])
    assert len(recs) == 1
    rec = recs[0]
    assert rec["recordSchema"] == vf.VECTOR_RECORD_SCHEMA
    assert rec["type"] == "plate_outline"
    assert rec["properties"]["plateId"] == 7
    geom = rec["geometry"]
    assert geom["type"] == "Polygon"
    ring = geom["coordinates"][0]
    lons = [p[0] for p in ring]
    lats = [p[1] for p in ring]
    assert min(lons) >= -180 and max(lons) <= 180
    assert min(lats) >= -90 and max(lats) <= 90
    # x=180 -> lon=0; y=90 -> lat=0
    assert [0.0, 0.0] in ring


def test_vector_records_points_and_polygons():
    ny, nx = 16, 32
    point_grid = [[0] * nx for _ in range(ny)]
    point_grid[2][3] = 5
    # крупная связная область неправильной формы (эллипс): идеальный
    # прямоугольник даёт вырожденные узлы 0.5 в маршевых квадратах, реальные
    # маски имеют неровные края и контурятся уверенно.
    poly_grid = [[0] * nx for _ in range(ny)]
    for j in range(ny):
        for i in range(nx):
            if ((j - 8) / 4.5) ** 2 + ((i - 16) / 9.0) ** 2 <= 1.0:
                poly_grid[j][i] = 1
    features = {
        "lithosphere.volcano_id": {"data": point_grid},
        "lithosphere.ophiolite_id": {"data": poly_grid},
    }
    recs = vf.vector_records_from_features(features, ny, nx)
    by_lito = {r["properties"]["litoform"]: r for r in recs}
    assert "Volcano" in by_lito
    assert by_lito["Volcano"]["geometry"]["type"] in ("Point", "MultiPoint")
    assert "Ophiolite" in by_lito
    assert by_lito["Ophiolite"]["geometry"]["type"] in ("Polygon", "MultiPolygon")


def test_feature_collection_and_write(tmp_path=None):
    piece = [[0, 0], [10, 0], [10, 10], [0, 10], [0, 0]]
    rec = vf.vector_record("r1", "lithosphere_feature", "Volcano",
                          {"type": "Polygon", "coordinates": [piece]})
    fc = vf.to_feature_collection([rec])
    assert fc["type"] == "FeatureCollection"
    assert len(fc["features"]) == 1
    assert fc["features"][0]["properties"]["litoform"] == "Volcano"
    import tempfile, os
    d = Path(tempfile.mkdtemp())
    n = vf.write_geojson(d / "x.geojson", [rec])
    assert n == 1
    doc = json.loads((d / "x.geojson").read_text(encoding="utf-8"))
    assert doc["features"][0]["geometry"]["type"] == "Polygon"


def test_vector_index_point_in_polygon():
    geom = {"type": "Polygon", "coordinates": [[[0, 0], [10, 0], [10, 10], [0, 10], [0, 0]]]}
    rec = {"recordId": "a", "geometry": geom}
    idx = VectorIndex(cell_deg=4.0).build([rec])
    assert idx.query_point(5, 5) == ["a"]
    assert idx.query_point(50, 50) == []
    assert geometry_contains_point(geom, 5, 5) is True
    assert geometry_contains_point(geom, -5, 5) is False


def test_split_ring_no_jump_closed():
    ring = [[0, 0], [10, 0], [10, 10], [0, 10], [0, 0]]
    parts = vf.split_ring_antimeridian(ring)
    assert len(parts) == 1
    assert parts[0][0] == parts[0][-1]  # замкнуто


def test_records_from_state_and_l1_export():
    piece = [[0, 0], [10, 0], [10, 10], [0, 10], [0, 0]]
    outline = vf.outline_records([(1, [piece])])[0]
    feat = vf.vector_record("f1", "lithosphere_feature", "Volcano",
                            {"type": "Point", "coordinates": [5, 5]})
    state = {"layers": {"static": {
        "lithosphere.plate_outlines": {"kind": "table", "data": [outline]},
        "lithosphere.vector_features": {"kind": "table", "data": [feat]},
    }}}
    o, f = vf.records_from_state(state)
    assert len(o) == 1 and len(f) == 1
    import tempfile
    d = Path(tempfile.mkdtemp())
    rep = vf.export_l1_topology(state, d / "l1.json")
    assert rep["polygons"] >= 1
    doc = json.loads((d / "l1.json").read_text(encoding="utf-8"))
    assert doc["schema"] == "planet.topology-l1/1"
    assert doc["polygons"][0]["vertices"]


if __name__ == "__main__":
    test_outline_records_mapxy_to_lonlat()
    test_vector_records_points_and_polygons()
    test_feature_collection_and_write()
    test_vector_index_point_in_polygon()
    test_split_ring_no_jump_closed()
    test_records_from_state_and_l1_export()
    print("vector_features ok")
