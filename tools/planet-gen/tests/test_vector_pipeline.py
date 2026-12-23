import math
import os
import sys
import unittest

import numpy as np

TESTS = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(TESTS)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

from planetgen.vector_regions import domain_graph as dg
from planetgen.vector_regions import vector_pipeline as vp


def _make_height_water(ny=12, nx=24, sea_level=0.0, seed=7):
    rng = np.random.default_rng(seed)
    lat = np.linspace(90.0 - 90.0 / ny, -90.0 + 90.0 / ny, ny)
    lon = np.linspace(-180.0 + 180.0 / nx, 180.0 - 180.0 / nx, nx)
    lon2, lat2 = np.meshgrid(lon, lat)
    # deterministic synthetic planet: ocean belt + two continents + ridge
    height = (
        800.0 * np.sin(np.radians(lat2) * 1.3)
        + 600.0 * np.cos(np.radians(lon2) * 2.0) * np.cos(np.radians(lat2))
        + 250.0 * np.sin(np.radians(lon2 - 30.0) * 3.0) * np.sin(np.radians(lat2 * 2.0))
        - 200.0
    )
    # add small deterministic roughness
    height = height + (rng.standard_normal((ny, nx)) * 30.0)
    # force some ocean
    height[0:2, :] -= 500.0
    height[-2:, :] -= 400.0
    water = (height <= sea_level).astype(np.uint8)
    # guarantee both land and ocean
    assert water.any()
    assert (~water.astype(bool)).any()
    return height.astype(np.float64), water


class TestVectorPipeline(unittest.TestCase):
    def test_e2e_shape_determinism_and_polygons(self):
        h, w = _make_height_water(ny=12, nx=24, seed=11)
        r1 = vp.run_pipeline_vector(seed=42, width=24, height=12, field=h, water=w, sea_level=0.0, export=True)
        r2 = vp.run_pipeline_vector(seed=42, width=24, height=12, field=h, water=w, sea_level=0.0, export=True)

        for key in ("fields", "koppen", "biomes", "polygons", "provenance", "diagnostics", "meta"):
            self.assertIn(key, r1)

        graph = r1["graph"]
        self.assertIsInstance(graph, dg.DomainGraph)
        self.assertGreater(graph.n_domains, 0)
        self.assertGreater(graph.n_edges, 0)

        # fields present
        fields = r1["fields"]
        for key in ("height", "water", "temperature", "wind_u", "wind_v", "ocean_u", "ocean_v", "moisture", "precipitation"):
            self.assertIn(key, fields)
            arr = np.asarray(fields[key])
            self.assertEqual(arr.shape[0], graph.n_domains)
            self.assertTrue(np.all(np.isfinite(arr.astype(np.float64))))

        # determinism
        self.assertEqual(r1["meta"]["seed"], r2["meta"]["seed"])
        self.assertEqual(r1["provenance"]["builder_strategy"], r2["provenance"]["builder_strategy"])
        np.testing.assert_allclose(fields["temperature"], r2["fields"]["temperature"], rtol=0, atol=0)
        np.testing.assert_allclose(fields["precipitation"], r2["fields"]["precipitation"], rtol=0, atol=0)
        self.assertEqual(r1["koppen"], r2["koppen"])
        self.assertEqual(r1["biomes"], r2["biomes"])
        self.assertEqual(r1["polygons"], r2["polygons"])

        # polygons valid geojson and dissolved (feature count << domains)
        poly = r1["polygons"]
        self.assertIsInstance(poly, dict)
        self.assertEqual(poly.get("type"), "FeatureCollection")
        feats = poly.get("features")
        self.assertIsInstance(feats, list)
        self.assertGreater(len(feats), 0)
        self.assertLess(len(feats), graph.n_domains)
        for feat in feats:
            self.assertEqual(feat.get("type"), "Feature")
            geom = feat.get("geometry")
            self.assertIsInstance(geom, dict)
            self.assertIn(geom.get("type"), ("Polygon", "MultiPolygon"))
            props = feat.get("properties", {})
            self.assertIsInstance(props, dict)
            # code present in one of common keys
            self.assertTrue(any(k in props for k in ("code", "koppen", "class", "biome", "value")))

        # classification land-only (no codes for water domains)
        land_ids = {int(d.id) for d in graph.domains if not bool(getattr(d, "is_water", False))}
        water_ids = {int(d.id) for d in graph.domains if bool(getattr(d, "is_water", False))}
        self.assertTrue(land_ids)
        self.assertTrue(water_ids)
        for did in r1["koppen"].keys():
            self.assertIn(int(did), land_ids)
            self.assertNotIn(int(did), water_ids)

        # provenance / diagnostics
        prov = r1["provenance"]
        self.assertEqual(prov["strategy"], "relief-anchored")
        self.assertEqual(prov["builder_strategy"], "relief-anchored")
        self.assertIn("stage_map", prov)
        self.assertIn("coverage", prov)
        self.assertEqual(prov["coverage"]["domain_count"], graph.n_domains)
        diag = r1["diagnostics"]
        self.assertIn("area", diag)
        self.assertLessEqual(float(diag["area"]["rel_error"]), 1e-3)
        self.assertTrue(bool(diag["area"]["passes_1e_3"]))
        self.assertEqual(int(diag["missing_land"]), 0)
        # mass residual is machine-readable
        mr = diag.get("mass_residual")
        self.assertTrue(mr is None or isinstance(mr, (int, float)))
        if isinstance(mr, (int, float)):
            self.assertTrue(math.isfinite(float(mr)))

    def test_small_invalid_input_raises(self):
        h = np.ones((1, 4), dtype=float)
        with self.assertRaises(ValueError):
            vp.run_pipeline_vector(seed=1, width=4, height=1, field=h, water=np.zeros_like(h, dtype=np.uint8))
        h2 = np.ones((4, 1), dtype=float)
        with self.assertRaises(ValueError):
            vp.run_pipeline_vector(seed=1, width=1, height=4, field=h2, water=np.zeros_like(h2, dtype=np.uint8))
        h3 = np.ones((4, 4), dtype=float)
        h3[0, 0] = np.nan
        with self.assertRaises(ValueError):
            vp.run_pipeline_vector(seed=1, width=4, height=4, field=h3, water=np.zeros_like(h3, dtype=np.uint8))

    def test_water_dominant_graceful(self):
        # mostly ocean but still has some land to keep land-only classification meaningful
        h = -np.ones((10, 20), dtype=np.float64) * 100.0
        h[4:6, 8:12] = 200.0
        w = (h <= 0.0).astype(np.uint8)
        r = vp.run_pipeline_vector(seed=2, width=20, height=10, field=h, water=w, sea_level=0.0, export=True)
        self.assertIn("polygons", r)
        self.assertEqual(r["provenance"]["builder_strategy"], "relief-anchored")
        self.assertGreater(r["diagnostics"]["land_domain_count"], 0)


if __name__ == "__main__":
    unittest.main()
