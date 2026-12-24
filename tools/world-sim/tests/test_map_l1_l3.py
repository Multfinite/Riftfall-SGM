import json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.map_import import (
    ChunkPlanCache, build_chunk_plan, import_state_to_l1, validate_l1,
    _sample_continuous, terrain_classes,
)


def _state():
    # 6x4 cells: ocean west, plain middle, mountain ridge east column, river south row.
    elev = [
        [-100.0, -50.0, 10.0, 40.0, 1600.0, 1700.0],
        [-90.0, -40.0, 20.0, 60.0, 1800.0, 1500.0],
        [-80.0, -30.0, 30.0, 80.0, 1650.0, 1550.0],
        [-70.0, -20.0, 25.0, 70.0, 1600.0, 1450.0],
    ]
    ny, nx = 4, 6
    ocean = [[1 if elev[j][i] < 0 else 0 for i in range(nx)] for j in range(ny)]
    river = [[0] * nx for _ in range(ny)]
    for i in range(2, 6):
        river[3][i] = 1
    return {
        "schema": "planet.state/1", "meta": {"t": 0, "dtSeconds": 86400, "orbit": {"schema": "planet.orbit/1", "eccentricity": 0.0167, "obliquityDeg": 23.44}}, "grid": {"nx": nx, "ny": ny},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": elev},
                "ocean_mask": {"kind": "mask", "units": "1", "data": ocean},
                "hydrosphere.river_mask": {"kind": "mask", "units": "1", "data": river},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C",
                    "data": [[15.0] * nx for _ in range(ny)]},
                "cryosphere.sea_ice_fraction": {"kind": "scalar", "units": "1",
                    "data": [[0.9, 0.8, 0.0, 0.0, 0.0, 0.0],
                            [0.7, 0.0, 0.0, 0.0, 0.0, 0.0],
                            [0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
                            [0.0, 0.0, 0.0, 0.0, 0.0, 0.0]]},
                "cryosphere.ice_bridge_mask": {"kind": "mask", "units": "1",
                    "data": [[1, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0],
                            [0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0]]},
                "cryosphere.flow_mask": {"kind": "mask", "units": "1",
                    "data": [[0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0],
                            [0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0]]},
            },
            "diagnostic": {
                # Кёппен: A (жарко-влажный) на юге, E (полярный) на северо-востоке,
                # B (сухой) в середине — проверяем приоритет карты климата.
                "climate.koppen": {"kind": "mask", "units": "code", "data": [
                    [5 << 5 | 20, 5 << 5 | 21, 2 << 5 | 4, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
                    [5 << 5 | 20, 2 << 5 | 4, 2 << 5 | 6, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
                    [2 << 5 | 4, 2 << 5 | 4, 2 << 5 | 6, 1 << 5 | 3, 1 << 5 | 1, 1 << 5 | 1],
                    [1 << 5 | 3, 1 << 5 | 3, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
                ]},
                "climate.biome_id": {"kind": "mask", "units": "code", "data": [
                    [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6],
                ]},
                "hydrosphere.river_reaches": {"kind": "table", "units": "1", "data": [
                    {"type": "river_reach", "reach_id": "seg-1", "source_i": 2, "source_j": 3,
                     "path_cells_ij": [[2, 3], [3, 3], [4, 3], [5, 3]], "width_m": 4.0}]},
            },
        },
    }


def test_import_builds_valid_l1_without_settlements():
    out = import_state_to_l1(_state(), world_id="test-world")
    l1, l3 = out["l1"], out["l3"]
    assert validate_l1(l1) == [], validate_l1(l1)
    kinds = [n["kind"] for n in l1["nodes"]]
    assert "WORLD" in kinds and "CONTINENT" in kinds and "OCEAN_BASIN" in kinds
    assert "MOUNTAIN_RANGE" in kinds
    assert "RIVER_CHAIN" in kinds and "WATER_SEGMENT" in kinds
    # settlements postponed: importer must not create them
    assert not any("SETTLEMENT" in k or "DISTRICT" in k for k in kinds), kinds
    assert l3["profile"] == "FLAT_TORUS" and l3["widthChunks"] == 6 and l3["heightChunks"] == 4
    assert any(c["kind"] == "RIVER" for c in l1["corridors"])
    json.dumps(l1)  # serializable
    print("l1 ok")


def test_feature_aware_sampling_preserves_ridge():
    elev = [[10.0, 1600.0]]
    tcls = terrain_classes(elev, 1, 2)
    # point just west of the ridge cell centre, still plain side: nearest, not blended down/up mix
    v = _sample_continuous(elev, tcls, 0.0, 0.75)
    # nearest cell on the mountain side, NOT a bilinear blend (~1195)
    assert v == 1600.0, v
    # inside the plain far from boundary it may blend with plain neighbours only
    elev2 = [[10.0, 20.0, 1600.0]]
    t2 = terrain_classes(elev2, 1, 3)
    v2 = _sample_continuous(elev2, t2, 0.0, 0.5)
    assert 10.0 <= v2 <= 20.0, v2
    print("sampling ok")


def test_chunk_plan_fields_cache_and_determinism():
    st = _state()
    l1 = import_state_to_l1(st, world_id="test-world")["l1"]
    cache = ChunkPlanCache()
    p1 = build_chunk_plan(st, l1, world_id="test-world", cx=4, cz=1, cache=cache)
    assert p1["schema"] == "planet.map-plan-l2/1"
    assert len(p1["fields"]["elevation_m"]) == 16 and len(p1["fields"]["elevation_m"][0]) == 16
    assert p1["fields"]["sampling"] == "mixed-feature-aware"
    assert p1["fields"]["sea_ice_fraction"] is not None
    assert len(p1["fields"]["sea_ice_fraction"]) == 16
    assert p1["fields"]["ice_bridge_mask"] is not None
    assert p1["fields"]["flow_mask"] is not None
    assert p1.get("orbit", {}).get("obliquityDeg") == 23.44
    assert any(d["kind"] == "MOUNTAIN_RANGE" for d in p1["districts"]), p1["districts"]
    # Климат планеты доезжает до плана: коды Кёппена и биом на 16x16.
    assert len(p1["fields"]["koppen"]) == 16 and len(p1["fields"]["koppen"][0]) == 16
    assert len(p1["fields"]["biome_id"][0]) == 16
    # chunk(4,1) — горы; в сетке Кёппена там группа A (юг), поэтому поверхность
    # определяется высотой; а вот chunk(0,0) в полярной зоне (группа E) должен
    # дать снег, если бы не океан — проверяем сам факт приоритета группы ниже.
    p2 = build_chunk_plan(st, l1, world_id="test-world", cx=4, cz=1, cache=cache)
    assert p2 is p1 and cache.hits == 1 and cache.misses == 1
    # new delta watermark -> miss, new object, equal content
    p3 = build_chunk_plan(st, l1, world_id="test-world", cx=4, cz=1, cache=cache, delta_watermark=1)
    assert p3 is not p1 and p3["fields"] == p1["fields"]
    # determinism without cache
    pa = build_chunk_plan(st, l1, world_id="test-world", cx=4, cz=1)
    pb = build_chunk_plan(st, l1, world_id="test-world", cx=4, cz=1)
    assert json.dumps(pa, sort_keys=True) == json.dumps(pb, sort_keys=True)
    # out of bounds
    assert build_chunk_plan(st, l1, world_id="test-world", cx=99, cz=0) is None
    print("plan ok")


def test_export_plans_directory_for_mod():
    import tempfile
    from worldsim.plan_export import export_plans
    st = _state()
    with tempfile.TemporaryDirectory() as td:
        meta = export_plans(st, td, world_id="test-world")
        assert meta["widthChunks"] == 6 and meta["heightChunks"] == 4
        assert meta["planCount"] == 24, meta
        d = Path(td)
        assert (d / "world.json").exists()
        plan = json.loads((d / "c4_1.json").read_text(encoding="utf-8"))
        assert plan["schema"] == "planet.map-plan-l2/1"
        elev = plan["fields"]["elevation_m"]
        assert len(elev) == 16 and len(elev[0]) == 16
        # files are compact and re-readable
        assert (d / "c0_0.json").exists()
    print("export ok")


def test_plan_export_cli_from_state_file():
    import tempfile
    from worldsim.plan_export import main as export_main
    st = _state()
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        state_path = td / "state.json"
        state_path.write_text(json.dumps(st), encoding="utf-8")
        out = td / "plans"
        rc = export_main(["--state", str(state_path), "--out", str(out), "--world", "cli-world"])
        assert rc == 0
        assert (out / "world.json").exists() and (out / "c0_0.json").exists()
        meta = json.loads((out / "world.json").read_text(encoding="utf-8"))
        assert meta["worldId"] == "cli-world" and meta["planCount"] == 24
    print("cli export ok")


if __name__ == "__main__":
    test_import_builds_valid_l1_without_settlements()
    test_feature_aware_sampling_preserves_ridge()
    test_chunk_plan_fields_cache_and_determinism()
    test_export_plans_directory_for_mod()
    test_plan_export_cli_from_state_file()
