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
    def _assert_finite_number(self, value, msg):
        self.assertIsInstance(value, (int, float), msg)
        self.assertTrue(math.isfinite(float(value)), msg)

    def _assert_diag_numbers_finite(self, obj, path="diag"):
        if isinstance(obj, dict):
            for k, v in obj.items():
                self._assert_diag_numbers_finite(v, f"{path}.{k}")
        elif isinstance(obj, (list, tuple)):
            for i, v in enumerate(obj):
                self._assert_diag_numbers_finite(v, f"{path}[{i}]")
        elif isinstance(obj, (int, float)) and not isinstance(obj, bool):
            self.assertTrue(math.isfinite(float(obj)), f"non-finite number at {path}: {obj!r}")

    def test_e2e_shape_determinism_and_polygons(self):
        h, w = _make_height_water(ny=12, nx=24, seed=11)
        r1 = vp.run_pipeline_vector(seed=42, width=24, height=12, field=h, water=w, sea_level=0.0, export=True)
        r2 = vp.run_pipeline_vector(seed=42, width=24, height=12, field=h, water=w, sea_level=0.0, export=True)

        for key in ("fields", "koppen", "biomes", "polygons", "provenance", "diagnostics", "meta", "stages"):
            self.assertIn(key, r1)

        # stage keys present and stable
        expected_stages = {"aggregation", "energy", "energy_transport", "wind", "ocean", "sea_ice", "moisture", "water_transport", "classify"}
        self.assertEqual(set(r1["stages"].keys()), expected_stages)
        self.assertEqual(set(r2["stages"].keys()), expected_stages)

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
        # koppen/biomes aligned by domain id set
        self.assertEqual(set(int(k) for k in r1["koppen"].keys()), set(int(k) for k in r1["biomes"].keys()))
        for did, bcode in r1["biomes"].items():
            self.assertIsInstance(int(did), int)
            self.assertIsInstance(int(bcode), int)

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

        # diagnostics: machine-readable and finite where present
        mr = diag.get("mass_residual")
        self._assert_finite_number(mr, "top-level diagnostics.mass_residual must be finite")
        for sec in ("energy", "water", "moisture", "ocean", "wind", "cfl", "area"):
            self.assertIn(sec, diag)
            self._assert_diag_numbers_finite(diag.get(sec), f"diagnostics.{sec}")
        # required concrete diagnostics keys (real stage keys)
        self.assertIn("mass_residual", diag["water"])
        self.assertIn("mass_residual_rel", diag["moisture"])
        self.assertIn("cfl_max", diag["moisture"])
        self.assertIn("n_sub", diag["moisture"])
        self.assertIn("speed_mean", diag["ocean"])
        self.assertIn("mass_conservation", diag["ocean"])
        self.assertIn("flux_residual", diag["ocean"])
        self.assertIn("n_ocean_domains", diag["ocean"])
        self.assertIn("divergence_before_max", diag["ocean"])
        self.assertIn("energy_transport", diag["energy"])
        self.assertIn("mass_residual", diag["energy"]["energy_transport"])
        self.assertIn("n_sub", diag["energy"]["energy_transport"])
        self.assertIn("energy", diag["cfl"])
        self.assertIn("moisture", diag["cfl"])
        self.assertIn("water_transport", diag["cfl"])
        self.assertIn("n_sub_moisture", diag["cfl"])
        self.assertIn("n_sub_water", diag["cfl"])
        self.assertIn("n_sub_energy", diag["cfl"])
        self._assert_finite_number(diag["cfl"]["energy"], "cfl.energy")
        self._assert_finite_number(diag["cfl"]["moisture"], "cfl.moisture")
        self._assert_finite_number(diag["cfl"]["water_transport"], "cfl.water_transport")

    def test_small_invalid_input_raises(self):
        h = np.ones((1, 4), dtype=float)
        with self.assertRaisesRegex(ValueError, r"shape \(ny>=2, nx>=2\)"):
            vp.run_pipeline_vector(seed=1, width=4, height=1, field=h, water=np.zeros_like(h, dtype=np.uint8))
        h2 = np.ones((4, 1), dtype=float)
        with self.assertRaisesRegex(ValueError, r"shape \(ny>=2, nx>=2\)"):
            vp.run_pipeline_vector(seed=1, width=1, height=4, field=h2, water=np.zeros_like(h2, dtype=np.uint8))
        h3 = np.ones((4, 4), dtype=float)
        h3[0, 0] = np.nan
        with self.assertRaisesRegex(ValueError, r"NaN/inf"):
            vp.run_pipeline_vector(seed=1, width=4, height=4, field=h3, water=np.zeros_like(h3, dtype=np.uint8))
        bad = np.ones((3, 4), dtype=float)
        # real mismatch (not swapped): width/height do not correspond to shape (ny=3,nx=4)
        with self.assertRaisesRegex(ValueError, r"do not match field shape"):
            vp.run_pipeline_vector(seed=1, width=2, height=2, field=bad, water=np.zeros_like(bad, dtype=np.uint8))

    def test_water_dominant_graceful(self):
        # mostly ocean but still has some land to keep land-only classification meaningful
        h = -np.ones((10, 20), dtype=np.float64) * 100.0
        h[4:6, 8:12] = 200.0
        w = (h <= 0.0).astype(np.uint8)
        r = vp.run_pipeline_vector(seed=2, width=20, height=10, field=h, water=w, sea_level=0.0, export=True)
        self.assertIn("polygons", r)
        self.assertEqual(r["provenance"]["builder_strategy"], "relief-anchored")
        self.assertGreater(r["diagnostics"]["land_domain_count"], 0)
        self.assertIsInstance(r["diagnostics"]["mass_residual"], (int, float))
        self.assertTrue(math.isfinite(float(r["diagnostics"]["mass_residual"])))

    def test_stage_map_symbols_resolve(self):
        # STAGE_MAP must reference real module:function symbols
        for stage, spec in vp.STAGE_MAP.items():
            self.assertIsInstance(stage, str)
            self.assertIsInstance(spec, str)
            # allow composite spec like "mod:fn1/fn2"
            mod_part, sym_part = spec.split(":", 1)
            module = __import__(mod_part, fromlist=[sym_part.split("/")[0]])
            for sym in sym_part.split("/"):
                self.assertTrue(hasattr(module, sym), f"missing symbol for stage {stage}: {spec} -> {sym}")


if __name__ == "__main__":
    unittest.main()
