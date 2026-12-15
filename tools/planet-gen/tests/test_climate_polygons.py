"""Полигональные карты климата: Кёппен/биомы — категории, осадки — изополя."""
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate.polygons import (
    banded_collection, categorical_collection, write_climate_polygons,
)


def _koppen_grid():
    # 8x4: слева жарко-влажный (Af=33), справа умеренный (Cfb=105).
    g = [[33, 33, 33, 33, 105, 105, 105, 105] for _ in range(4)]
    return np.asarray(g, dtype=np.uint8)


def test_categorical_collection_has_polygons_per_code():
    coll = categorical_collection(_koppen_grid(), labeler=lambda c: {33: "Af", 105: "Cfb"}[c],
                                  tolerance_deg=0.3)
    assert coll["type"] == "FeatureCollection"
    labels = sorted(f["properties"]["label"] for f in coll["features"])
    assert labels == ["Af", "Cfb"], labels
    for f in coll["features"]:
        assert f["geometry"]["type"] == "MultiPolygon"
        assert f["geometry"]["coordinates"], f["properties"]
        assert f["properties"]["color"].startswith("#") and len(f["properties"]["color"]) == 7
    print("categorical ok")


def test_banded_collection_gradient():
    grid = np.tile(np.linspace(0.0, 100.0, 8), (4, 1))
    coll = banded_collection(grid, step=25.0, units="мм/год", tolerance_deg=0.3)
    assert len(coll["features"]) >= 2, len(coll["features"])
    for f in coll["features"]:
        assert f["geometry"]["type"] == "MultiPolygon"
        assert "level" in f["properties"] and "label" in f["properties"]
    print("banded ok")


def test_write_climate_polygons_files_and_layers():
    class Params:
        band_tolerance_deg = 0.3
        vector_lat_clamp_deg = 90.0

    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        climate = {
            "classify": {
                "koppen": _koppen_grid(),
                "biome_id": np.asarray([[1, 1, 1, 1, 2, 2, 2, 2]] * 4, dtype=np.uint8),
            },
            "moisture": {
                "precip_mm_year": np.tile(np.linspace(100.0, 900.0, 8), (4, 1)),
            },
            # Левая половина — океан: климатические полигоны не должны её покрывать.
            "is_water": np.asarray([[1, 1, 1, 1, 0, 0, 0, 0]] * 4, dtype=bool),
        }
        block, layers = write_climate_polygons(maps, Params(), climate)
        for name in ("koppen.geojson", "biomes.geojson", "precipitation-annual.geojson"):
            path = maps / "climate" / name
            assert path.is_file(), name
            doc = json.loads(path.read_text(encoding="utf-8"))
            assert doc["type"] == "FeatureCollection" and doc["features"], name
            assert block[name]["features"] == len(doc["features"])
        assert {layer["id"] for layer in layers} == {
            "climate.koppen", "climate.biomes", "climate.precipitation"}, layers
        assert all(layer["group"] == "climate" for layer in layers)
        # Таблица климата для точечных запросов (включая океан) записана.
        pts_path = maps / "climate" / "climate-points.json"
        assert pts_path.is_file() and "climate-points.json" in block
        pts = json.loads(pts_path.read_text(encoding="utf-8"))
        assert pts["schema"] == "planet.climate-points/1"
        assert pts["grid"]["nx"] == 8 and pts["grid"]["ny"] == 4
        assert pts["is_water"][0][0] == 1 and pts["is_water"][0][7] == 0
    print("write ok")


def test_climate_polygons_clipped_to_land():
    # Океан (левая половина) не даёт полигонов: центр левой половины вне фич.
    mask = np.asarray([[True, True, True, True, False, False, False, False]] * 4)
    coll = categorical_collection(_koppen_grid(), labeler=lambda c: {33: "Af", 105: "Cfb"}[c],
                                  tolerance_deg=0.3, land_mask=~mask)
    assert coll["features"], "land polygons expected"
    for f in coll["features"]:
        coords = f["geometry"]["coordinates"]
        for poly in coords:
            for ring in poly:
                for x, _y in ring:
                    # вершины — в правой (суша) половине мира; сечение -180
                    # допустимо (тот же меридиан, что и +180)
                    assert x >= -0.5 or abs(x + 180.0) < 0.5, f["properties"]
    print("clip ok")


def test_climate_point_query_land_and_ocean():
    from planetgen.climate.point import climate_at
    pts = {
        "schema": "planet.climate-points/1",
        "grid": {"nx": 4, "ny": 2, "lonMin": -180.0, "latMax": 90.0,
                 "lonStep": 90.0, "latStep": 90.0},
        "legend": {"33": "Af", "105": "Cfb"},
        "koppen": [[33, 33, 105, 105], [33, 33, 105, 105]],
        "biome_id": [[1, 1, 2, 2], [1, 1, 2, 2]],
        "is_water": [[1, 1, 0, 0], [1, 1, 0, 0]],
    }
    ocean = climate_at(pts, 0.0, -135.0)
    assert ocean["ocean"] is True and ocean["koppen"] == "Af", ocean
    land = climate_at(pts, 45.0, 45.0)
    assert land["ocean"] is False and land["koppen"] == "Cfb", land
    print("point ok")


if __name__ == "__main__":
    test_categorical_collection_has_polygons_per_code()
    test_banded_collection_gradient()
    test_write_climate_polygons_files_and_layers()
    test_climate_polygons_clipped_to_land()
    test_climate_point_query_land_and_ocean()
