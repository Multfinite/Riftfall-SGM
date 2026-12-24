import json, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.map_import import build_chunk_plan, import_state_to_l1
from worldsim.plan_export import export_plans


def _base_state(*, with_ice=True, with_climate_ids=True):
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
    layers = {
        "static": {
            "elevation_m": {"kind": "scalar", "units": "m", "data": elev},
            "ocean_mask": {"kind": "mask", "units": "1", "data": ocean},
            "hydrosphere.river_mask": {"kind": "mask", "units": "1", "data": river},
        },
        "initial": {
            "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C",
                "data": [[15.0] * nx for _ in range(ny)]},
        },
        "diagnostic": {},
    }
    if with_ice:
        ice = [[0.75 if elev[j][i] < 0 else 0.0 for i in range(nx)] for j in range(ny)]
        layers["initial"]["cryosphere.sea_ice_fraction"] = {"kind": "scalar", "units": "1", "data": ice}
    if with_climate_ids:
        layers["diagnostic"]["climate.koppen"] = {"kind": "mask", "units": "code", "data": [
            [5 << 5 | 20, 5 << 5 | 21, 2 << 5 | 4, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
            [5 << 5 | 20, 2 << 5 | 4, 2 << 5 | 6, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
            [2 << 5 | 4, 2 << 5 | 4, 2 << 5 | 6, 1 << 5 | 3, 1 << 5 | 1, 1 << 5 | 1],
            [1 << 5 | 3, 1 << 5 | 3, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1, 1 << 5 | 1],
        ]}
        layers["diagnostic"]["climate.biome_id"] = {"kind": "mask", "units": "code", "data": [
            [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6], [1, 2, 3, 4, 5, 6],
        ]}
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400, "orbit": {"schema": "planet.orbit/1", "eccentricity": 0.0167, "obliquityDeg": 23.44}},
        "grid": {"nx": nx, "ny": ny},
        "layers": layers,
    }


def _is_int_grid(g):
    assert isinstance(g, list) and len(g) == 16 and all(isinstance(r, list) and len(r) == 16 for r in g), g
    for r in g:
        for v in r:
            assert isinstance(v, int) and not isinstance(v, bool), (type(v), v)


def test_contract_with_ice():
    st = _base_state(with_ice=True, with_climate_ids=True)
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        meta = export_plans(st, td, world_id="contract-world")
        assert meta["schema"] == "planet.map-plans/1"
        assert meta["worldId"] == "contract-world"
        assert meta["widthChunks"] == 6 and meta["heightChunks"] == 4
        assert meta["planCount"] == 24
        assert meta["filePattern"] == "c<cx>_<cz>.json"
        d = td
        assert (d / "world.json").exists()
        plan = json.loads((d / "c0_0.json").read_text(encoding="utf-8"))
        assert plan["schema"] == "planet.map-plan-l2/1"
        fields = plan["fields"]
        elev = fields["elevation_m"]
        assert isinstance(elev, list) and len(elev) == 16 and all(len(r) == 16 for r in elev)
        ocean = fields["ocean_mask"]
        assert isinstance(ocean, list) and len(ocean) == 16 and all(len(r) == 16 for r in ocean)
        river = fields["river_mask"]
        assert isinstance(river, list) and len(river) == 16 and all(len(r) == 16 for r in river)
        # int grids
        _is_int_grid(fields["surface_class"])
        _is_int_grid(fields["koppen"])
        _is_int_grid(fields["biome_id"])
        ice = fields["sea_ice_fraction"]
        assert isinstance(ice, list) and len(ice) == 16 and all(len(r) == 16 for r in ice)
        for r in ice:
            for v in r:
                assert isinstance(v, (int, float)) and not isinstance(v, bool)
        # value propagation: chunk (0,0) ocean cells should carry ~0.75
        assert any(v > 0.5 for row in ice for v in row), ice
    print("contract with ice ok")


def test_contract_without_ice():
    st = _base_state(with_ice=False, with_climate_ids=True)
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        meta = export_plans(st, td, world_id="noice-world")
        assert meta["planCount"] == 24
        plan = json.loads((td / "c0_0.json").read_text(encoding="utf-8"))
        assert plan["schema"] == "planet.map-plan-l2/1"
        fields = plan["fields"]
        # sea_ice_fraction must be absent or null (mod-safe)
        assert fields.get("sea_ice_fraction") is None
        # int grids valid or absent, never null inside
        for key in ("surface_class", "koppen", "biome_id"):
            if key in fields and fields[key] is not None:
                _is_int_grid(fields[key])
        # ocean/river/elev still present
        assert len(fields["elevation_m"]) == 16
        assert len(fields["ocean_mask"]) == 16
        assert len(fields["river_mask"]) == 16
    print("contract without ice ok")


def test_contract_without_climate_ids():
    st = _base_state(with_ice=False, with_climate_ids=False)
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        meta = export_plans(st, td, world_id="noids-world")
        assert meta["planCount"] == 24
        plan = json.loads((td / "c0_0.json").read_text(encoding="utf-8"))
        fields = plan["fields"]
        assert fields.get("sea_ice_fraction") is None
        for key in ("koppen", "biome_id"):
            if key in fields and fields[key] is not None:
                _is_int_grid(fields[key])
        # surface_class always present int grid
        _is_int_grid(fields["surface_class"])
    print("contract without climate ids ok")


if __name__ == "__main__":
    test_contract_with_ice()
    test_contract_without_ice()
    test_contract_without_climate_ids()
