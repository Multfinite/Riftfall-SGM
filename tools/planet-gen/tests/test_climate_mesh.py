"""Тесты меш-слоя климата (T01: каркас; T02 расширит полным набором).

T01 проверяет: каркас `planetgen/climate/mesh.py` импортируется, константы и
API соответствуют контракту `docs/contracts/climate-mesh-contract.md`,
тривиальные аксессоры работают, заглушки честно бросают NotImplementedError,
контракт фиксирует выбранную стратегию спайка и решение по решателю.
Запуск standalone: `python tests/test_climate_mesh.py` (cwd tools/planet-gen).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import mesh


ROOT = Path(__file__).resolve().parents[3]
CONTRACT = ROOT / "docs" / "contracts" / "climate-mesh-contract.md"


def test_mesh_module_constants_and_api():
    assert mesh.SCHEMA == "planet.climate-mesh/1"
    assert mesh.VERSION == 1
    assert mesh.GRID_STRATEGY == "icosahedral_geodesic"
    assert mesh.DEFAULT_RADIUS_KM == 6371.0
    assert mesh.DEFAULT_FREQ == 64
    assert mesh.DEFAULT_REFINE_LEVELS == 2
    assert mesh.LOOKUP_METHOD == "spherical-point-in-polygon"
    assert mesh.NEAREST_METHOD == "nearest-center"
    assert mesh.TIE_RULE == "min-cell-id"
    assert mesh.SOLVER_DECISION == "own-cg"
    assert mesh.FIELD_DTYPES == ("float64", "uint8")
    for name in ("Cell", "Edge", "Mesh", "build_mesh", "save_mesh",
                 "load_mesh", "save_fields", "load_fields"):
        assert hasattr(mesh, name), name
    print("constants/api ok")


def test_mesh_skeleton_accessors_and_stubs():
    cell0 = mesh.Cell(id=0, center_lon=0.0, center_lat=0.0, area_m2=1.0,
                      polygon=[[[[0.0, 0.0], [1.0, 0.0], [0.0, 0.0]]]],
                      neighbors=[1])
    cell1 = mesh.Cell(id=1, center_lon=90.0, center_lat=0.0, area_m2=1.0,
                      polygon=[[[[90.0, 0.0], [91.0, 0.0], [90.0, 0.0]]]],
                      neighbors=[0])
    edge = mesh.Edge(a=0, b=1, length_m=100.0, shared_length_m=50.0)
    m = mesh.Mesh(radius_m=6371000.0, strategy=mesh.GRID_STRATEGY,
                  params={"freq": 64}, cells=[cell0, cell1], edges=[edge])
    assert m.n_cells == 2 and m.n_edges == 1
    nb = m.neighbors(0)
    assert nb == [1]
    nb.append(99)  # копия не мутирует Mesh
    assert m.cells[0].neighbors == [1]

    for call in (
        lambda: m.cell_index(0.0, 0.0),
        lambda: m.nearest_center_index(0.0, 0.0),
        lambda: m.to_dict(),
        lambda: m.validate(),
        lambda: mesh.Mesh.from_dict({"schema": mesh.SCHEMA}),
        lambda: mesh.build_mesh(),
        lambda: mesh.save_mesh(m, "x.npz"),
        lambda: mesh.load_mesh("x.npz"),
        lambda: mesh.save_fields("x.npz", {}),
        lambda: mesh.load_fields("x.npz"),
    ):
        try:
            call()
        except NotImplementedError:
            pass
        else:
            raise AssertionError("заглушка T01 должна бросать NotImplementedError")
    print("skeleton accessors/stubs ok")


def test_contract_fixes_t01_decisions():
    assert CONTRACT.is_file(), CONTRACT
    text = CONTRACT.read_text(encoding="utf-8")
    assert "status: draft" in text
    assert "status: approved" not in text
    assert "approved` ставит только владелец" in text
    for needle in (
        "planet.climate-mesh/1",
        "icosahedral_geodesic",
        "own-cg",
        "areaM2",
        "sharedLengthM",
        "cell_index",
        "nearest_center_index",
        "to_dict",
        "save_mesh",
        "fields/",
        "mesh_strategy_spike.py",
        "План реализации T02",
    ):
        assert needle in text, needle
    print("contract decisions ok")


if __name__ == "__main__":
    test_mesh_module_constants_and_api()
    test_mesh_skeleton_accessors_and_stubs()
    test_contract_fixes_t01_decisions()
