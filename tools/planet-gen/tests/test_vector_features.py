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


def test_line_centerline_coordinates_global():
    # регрессия: центры клеток (0..nx, 0..ny) нельзя передавать в map_xy_to_lonlat
    # (градусы [0,360]x[0,180]); иначе все линии уезжают в северо-западный угол.
    ny, nx = 16, 32
    grid = [[0] * nx for _ in range(ny)]
    for i in range(4, 21):
        grid[8][i] = 1  # горизонтальная линия у среднего ряда (~экватор)
    geom = vf.mask_grid_to_lines(grid, ny, nx)
    assert geom is not None and geom["type"] in ("LineString", "MultiLineString")
    lines = geom["coordinates"] if geom["type"] == "MultiLineString" else [geom["coordinates"]]
    pts = [p for line in lines for p in line]
    lons = [p[0] for p in pts]
    lats = [p[1] for p in pts]
    assert -180 <= min(lons) and max(lons) <= 180
    assert max(lons) - min(lons) > 150          # линия протяжённая по долготе
    assert -15 < sum(lats) / len(lats) < 5      # средние широты, не 58..90


def test_trace_typed_boundaries_two_plates():
    rows, cols = 16, 32
    labels = [[0] * (cols // 2) + [1] * (cols // 2) for _ in range(rows)]
    def classify_ocean(p, q, lon, lat):
        return "MidOceanRidge" if {int(p), int(q)} == {0, 1} else None

    res = vf.trace_typed_boundaries(labels, classify_ocean)
    assert "MidOceanRidge" in res, res.keys()
    g = res["MidOceanRidge"]
    assert g["type"] in ("LineString", "MultiLineString")
    lines = g["coordinates"] if g["type"] == "MultiLineString" else [g["coordinates"]]
    pts = [p for ln in lines for p in ln]
    assert pts and all(-180 <= x <= 180 and -90 <= y <= 90 for x, y in pts)
    def classify_cont(p, q, lon, lat):
        return "ContinentalRift" if {int(p), int(q)} == {0, 1} else None

    res2 = vf.trace_typed_boundaries(labels, classify_cont)
    assert "ContinentalRift" in res2, res2.keys()


def test_typed_lines_full_geometry_multipart_geojson_and_midpoint():
    calls = []

    def classify(p, q, lon, lat):
        calls.append((p, q, round(lon, 6), round(lat, 6)))
        return "SubductionZone" if {p, q} == {0, 1} else None

    # 5+ точек: полная геометрия не обрезается до 2 координат.
    arc5 = [(0.0, 0.0), (10.0, 0.0), (20.0, 0.0), (30.0, 0.0), (40.0, 0.0)]
    res = vf.typed_lines_from_shared_edges([(0, 1, arc5)], classify)
    assert "SubductionZone" in res
    geom = res["SubductionZone"]
    assert geom["type"] == "LineString"
    assert geom["coordinates"] == [[0.0, 0.0], [10.0, 0.0], [20.0, 0.0], [30.0, 0.0], [40.0, 0.0]]
    # representative point = length-weighted midpoint всей полилинии (середина 20,0)
    assert calls[-1][2:] == (20.0, 0.0)

    # GeoJSON LineString тоже парсится.
    calls.clear()
    res_ls = vf.typed_lines_from_shared_edges(
        [(0, 1, {"type": "LineString", "coordinates": arc5})], classify)
    assert res_ls["SubductionZone"]["coordinates"] == geom["coordinates"]
    assert calls[-1][2:] == (20.0, 0.0)

    # MultiLineString / multi-part: выбирается midpoint самой длинной части.
    # Короткая часть около lon=100 (длина 1 градус), длинная часть около lon=0..40.
    calls.clear()
    short = [[100.0, 0.0], [101.0, 0.0]]
    longp = [[0.0, 0.0], [10.0, 0.0], [20.0, 0.0], [30.0, 0.0], [40.0, 0.0]]
    res_ml = vf.typed_lines_from_shared_edges(
        [(0, 1, {"type": "MultiLineString", "coordinates": [short, longp]})], classify)
    assert calls[-1][2:] == (20.0, 0.0), calls
    out = res_ml["SubductionZone"]
    assert out["type"] == "MultiLineString"
    # обе части присутствуют, геометрия не обрезана
    assert len(out["coordinates"]) == 2
    assert out["coordinates"][0] == short
    assert out["coordinates"][1] == longp

    # Seam/multi-part через список частей (не GeoJSON-обёртка) тоже поддерживается.
    calls.clear()
    res_parts = vf.typed_lines_from_shared_edges([(0, 1, [short, longp])], classify)
    assert calls[-1][2:] == (20.0, 0.0)
    assert res_parts["SubductionZone"]["coordinates"] == [short, longp]

    # Контракт planar 2-точечное ребро: midpoint как раньше (середина отрезка).
    calls.clear()
    res2 = vf.typed_lines_from_shared_edges([(0, 1, [(10.0, 0.0), (30.0, 0.0)])], classify)
    assert calls[-1][2:] == (20.0, 0.0)
    assert res2["SubductionZone"]["type"] == "LineString"
    assert res2["SubductionZone"]["coordinates"] == [[10.0, 0.0], [30.0, 0.0]]

    # Wrap-aware / seam: дуга пересекает антимеридиан; _shared_edge_parts режет
    # её на части по шву, representative-точка берётся по самой длинной части
    # (length-weighted midpoint), classify получает эту точку.
    calls.clear()
    seam_arc = [(170.0, 0.0), (178.0, 0.0), (-174.0, 0.0), (-170.0, 0.0)]
    res_seam = vf.typed_lines_from_shared_edges([(0, 1, seam_arc)], classify)
    # После split: [[170,0],[178,0]] (len 8, longest) и [[-174,0],[-170,0]] (len 4).
    # Midpoint самой длинной части = 174.0.
    assert calls[-1][2:] == (174.0, 0.0), calls
    seam_geom = res_seam["SubductionZone"]
    assert seam_geom["type"] in ("LineString", "MultiLineString")
    seam_pts = (seam_geom["coordinates"] if seam_geom["type"] == "LineString"
                else [p for part in seam_geom["coordinates"] for p in part])
    # Все исходные точки сохранены (разрез по шву может добавить вершины, но не теряет).
    assert len(seam_pts) >= 4
    lons = {round(float(p[0]), 3) for p in seam_pts}
    for lon in (170.0, 178.0, -174.0, -170.0):
        assert lon in lons

    print("typed_lines multipart/midpoint ok")


if __name__ == "__main__":
    test_outline_records_mapxy_to_lonlat()
    test_vector_records_points_and_polygons()
    test_feature_collection_and_write()
    test_vector_index_point_in_polygon()
    test_split_ring_no_jump_closed()
    test_records_from_state_and_l1_export()
    test_line_centerline_coordinates_global()
    test_trace_typed_boundaries_two_plates()
    test_typed_lines_full_geometry_multipart_geojson_and_midpoint()
    print("vector_features ok")
