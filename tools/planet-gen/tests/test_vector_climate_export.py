#!/usr/bin/env python3
"""VEC-V3b-4: domain-level climate classification + direct dissolved vector export."""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import numpy as np

from planetgen.vector_regions import (
    DomainGraph,
    relief_builder as rb,
    domain_aggregation as da,
    domain_climate as dc,
    vector_export as ve,
)
from planetgen.climate import polygons as _polys
from planetgen.climate import classify as _cls


def _small_height_water():
    height = [
        [-100.0, -100.0, 100.0, 200.0],
        [-100.0, -100.0, 150.0, 250.0],
    ]
    water = [[1 if h < 0 else 0 for h in row] for row in height]
    return height, water


def test_classify_basic():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    assert isinstance(res, dict)
    # water domains excluded
    water_ids = [d.id for d in g.domains if d.is_water or str(d.kind).lower() in ("ocean", "shelf")]
    for wid in water_ids:
        assert wid not in res, (wid, list(res.keys()))
    # land domains present
    land_ids = [d.id for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf"))]
    for lid in land_ids:
        assert lid in res
    # provenance
    assert res.temperatureSource == "provided" or res.temperatureSource == "proxy-lapse"
    assert res.precipitationSource in ("provided", "none")
    assert "temperatureSource" in res.provenance
    assert "precipitationSource" in res.provenance
    print("classify basic ok", len(res), "land domains")


def test_classify_proxy_provenance():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height)  # no temp/precip
    assert res.temperatureSource == "proxy-lapse"
    assert res.precipitationSource == "none"
    assert res.provenance["temperatureSource"] == "proxy-lapse"
    assert res.provenance["precipitationSource"] == "none"
    print("proxy provenance ok")


def test_classify_provided_temp_precip():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    temp = [[5.0, 5.0, 15.0, 20.0], [5.0, 5.0, 18.0, 22.0]]
    precip = [[200.0, 200.0, 800.0, 1200.0], [200.0, 200.0, 900.0, 1300.0]]
    res = dc.classify_domains(g, height_m=height, temperature_c=temp,
                              precipitation_mm_yr=precip, is_water=water)
    assert res.temperatureSource == "provided"
    assert res.precipitationSource == "provided"
    print("provided temp/precip ok")


def test_determinism_classify():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    r1 = dc.classify_domains(g, height_m=height, is_water=water)
    r2 = dc.classify_domains(g, height_m=height, is_water=water)
    assert dict(r1) == dict(r2)
    assert r1.provenance == r2.provenance
    print("classify determinism ok")


def test_export_basic():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    assert fc["type"] == "FeatureCollection"
    assert isinstance(fc["features"], list)
    assert len(fc["features"]) > 0
    # features count << domains (no 12k seams) -- here domains small, but features <= unique codes
    assert len(fc["features"]) <= len(set(res.values())) + 1
    # valid geojson-ish
    for f in fc["features"]:
        assert f["type"] == "Feature"
        assert "geometry" in f
        assert f["geometry"]["type"] == "MultiPolygon"
        assert "properties" in f
        assert "code" in f["properties"]
        assert "label" in f["properties"]
        assert "color" in f["properties"]
    print("export basic ok", len(fc["features"]), "features")


def test_export_water_excluded():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    # water domains should not appear: check total domains in features? just ensure features exist and no crash
    # area coverage land-only: sum of feature polygon areas? skip; check properties domains counts
    total_land_domains = sum(f["properties"].get("domains", 0) for f in fc["features"])
    land_domain_count = sum(1 for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf")))
    assert total_land_domains == land_domain_count, (total_land_domains, land_domain_count)
    print("water excluded ok", total_land_domains, "land domains")


def test_export_determinism():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    f1 = ve.export_climate_polygons(g, res, is_water=water)
    f2 = ve.export_climate_polygons(g, res, is_water=water)
    assert f1 == f2
    print("export determinism ok")


def test_export_antimeridian_safe():
    # crossing polygon domain not in relief builder; test _antimeridian_safe_pieces reuse indirectly
    # just ensure export runs on a graph with domains whose polygons may cross? Use small grid.
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water, antimeridian_safe=True)
    # check no ring has lon jump > 180
    for f in fc["features"]:
        for poly in f["geometry"]["coordinates"]:
            for ring in poly:
                for i in range(len(ring) - 1):
                    assert abs(ring[i+1][0] - ring[i][0]) <= 180.0 + 1e-9
    print("antimeridian safe ok")


def test_export_precip_banded():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    precip = [[100.0, 100.0, 800.0, 1200.0], [100.0, 100.0, 900.0, 1300.0]]
    fc = ve.export_climate_polygons(g, None, is_water=water, precip=precip)
    assert fc["type"] == "FeatureCollection"
    assert len(fc["features"]) > 0
    for f in fc["features"]:
        assert "level" in f["properties"]
        assert "high" in f["properties"]
        assert "unit" in f["properties"]
    print("precip banded ok", len(fc["features"]))


def test_integration_relief_builder():
    field = [
        [100.0, 100.0, -100.0, -100.0],
        [100.0, 100.0, -100.0, -100.0],
        [100.0, 100.0, -100.0, -100.0],
    ]
    nx, ny = 4, 3
    g = rb.build_relief_domain_graph(field, nx, ny, sea_level=0.0)
    water = [[0 if h > 0 else 1 for h in row] for row in field]
    res = dc.classify_domains(g, height_m=field, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    assert len(fc["features"]) > 0
    # polygon count << domains: features <= domains
    assert len(fc["features"]) <= g.n_domains
    # water domains excluded from land count
    land_ids = [d.id for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf"))]
    total = sum(f["properties"].get("domains", 0) for f in fc["features"])
    assert total == len(land_ids), (total, len(land_ids))
    print("integration ok", g.n_domains, "domains", len(fc["features"]), "features")


def test_schema_metadata():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    # metadata in provenance
    assert "temperatureSource" in res.provenance
    assert "precipitationSource" in res.provenance
    assert res.summary["n_domains"] == g.n_domains
    # feature props have code/label/color/level
    for f in fc["features"]:
        p = f["properties"]
        assert "code" in p and "label" in p and "color" in p and "level" in p
    print("schema metadata ok")


def test_json_valid():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    text = json.dumps(fc)
    parsed = json.loads(text)
    assert parsed["type"] == "FeatureCollection"
    print("json valid ok")


def test_classify_aridity():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water, scheme="aridity")
    # codes are aridity ints; labels 'aridity-{code}'
    for did, code in res.items():
        assert res.labels[did] == f"aridity-{code}", (res.labels[did], code)
    print("aridity scheme ok", sorted(set(res.values())))


def test_export_units_parameter():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    precip = [[100.0, 100.0, 800.0, 1200.0], [100.0, 100.0, 900.0, 1300.0]]
    fc = ve.export_climate_polygons(g, None, is_water=water, precip=precip, units="mm/yr")
    assert fc["features"]
    for f in fc["features"]:
        assert f["properties"]["unit"] == "mm/yr"
        assert "mm/yr" in f["properties"]["label"]
    # default
    fc2 = ve.export_climate_polygons(g, None, is_water=water, precip=precip)
    for f in fc2["features"]:
        assert f["properties"]["unit"] == "mm/year"
    print("units parameter ok")


def test_export_2d_water_mask():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    water2d = np.asarray(water, dtype=int)
    res = dc.classify_domains(g, height_m=height, is_water=water2d)
    fc = ve.export_climate_polygons(g, res, is_water=water2d)
    water_ids = [d.id for d in g.domains if d.is_water or str(d.kind).lower() in ("ocean", "shelf")]
    total = sum(f["properties"].get("domains", 0) for f in fc["features"])
    land_count = sum(1 for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf")))
    assert total == land_count
    print("2d water mask ok", total)


def test_2d_raster_failure_raises():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    bad = [[1.0, 2.0], [3.0, float("nan")]]
    try:
        dc.classify_domains(g, height_m=bad, is_water=water)
        raise AssertionError("expected ValueError for NaN 2D raster")
    except ValueError:
        pass
    print("2d raster failure raises ok")


def test_export_antimeridian_crossing():
    from planetgen.vector_regions.domain_graph import Domain, DomainGraph
    poly = [[[[-179.0, 0.0], [179.0, 0.0], [179.0, 1.0], [-179.0, 1.0], [-179.0, 0.0]]]]
    d = Domain(id=0, centroid_lon=0.0, centroid_lat=0.5, area_m2=1.0, polygon=poly,
               neighbors=[], representative_xyz=(1.0, 0.0, 0.0))
    g = DomainGraph(radius_m=1.0, domains=[d], edges=[])
    fc = ve.export_climate_polygons(g, {0: 1}, is_water=[False], antimeridian_safe=True)
    assert fc["features"]
    for f in fc["features"]:
        for poly_coords in f["geometry"]["coordinates"]:
            for ring in poly_coords:
                for i in range(len(ring) - 1):
                    assert abs(ring[i + 1][0] - ring[i][0]) <= 180.0 + 1e-9
    print("antimeridian crossing ok")


def test_polygon_count_less_than_domains():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    # features <= unique codes <= domains
    assert len(fc["features"]) <= g.n_domains
    print("polygon count ok", len(fc["features"]), "<=", g.n_domains)


def test_area_coverage_land_only():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    res = dc.classify_domains(g, height_m=height, is_water=water)
    fc = ve.export_climate_polygons(g, res, is_water=water)
    land_ids = [d.id for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf"))]
    total = sum(f["properties"].get("domains", 0) for f in fc["features"])
    assert total == len(land_ids)
    print("area coverage land-only ok", total)


def test_monthly_koppen_determinism_and_full_land_coverage():
    height, water = _small_height_water()
    nx, ny = 4, 2
    g = rb.build_relief_domain_graph(height, nx, ny, sea_level=0.0)
    temp = [[5.0, 5.0, 15.0, 20.0], [5.0, 5.0, 18.0, 22.0]]
    precip = [[200.0, 200.0, 800.0, 1200.0], [200.0, 200.0, 900.0, 1300.0]]
    r1 = dc.classify_domains(g, height_m=height, temperature_c=temp, precipitation_mm_yr=precip, is_water=water)
    r2 = dc.classify_domains(g, height_m=height, temperature_c=temp, precipitation_mm_yr=precip, is_water=water)
    assert dict(r1) == dict(r2)
    land_ids = [d.id for d in g.domains if not (d.is_water or str(d.kind).lower() in ("ocean", "shelf"))]
    # all land domains classified, no missing/default
    assert set(r1.keys()) == set(land_ids)
    assert all(int(r1[d]) >= 0 for d in land_ids)
    # provenance shows monthly inputs used
    assert r1.provenance["proxy"]["sbar_w_m2"] == "monthly_insolation (insolation.monthly_flux_cells)"
    assert r1.provenance["proxy"]["precip_month"] == "monthly_precip_climatology_cells"
    print("monthly koppen determinism+coverage ok", len(land_ids))


def main():
    test_classify_basic()
    test_classify_proxy_provenance()
    test_classify_provided_temp_precip()
    test_determinism_classify()
    test_export_basic()
    test_export_water_excluded()
    test_export_determinism()
    test_export_antimeridian_safe()
    test_export_precip_banded()
    test_integration_relief_builder()
    test_schema_metadata()
    test_json_valid()
    test_classify_aridity()
    test_export_units_parameter()
    test_export_2d_water_mask()
    test_2d_raster_failure_raises()
    test_export_antimeridian_crossing()
    test_polygon_count_less_than_domains()
    test_area_coverage_land_only()
    test_monthly_koppen_determinism_and_full_land_coverage()
    print("ALL VEC-V3b-4 TESTS OK")


if __name__ == "__main__":
    main()