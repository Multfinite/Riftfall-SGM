import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.map_import import _elev_cell_grid, cell_grid_shape, build_chunk_plan, import_state_to_l1


def _state_with(elev, *, grid=None, ocean=None, temp=None):
    ny = len(elev) - 1
    nx = len(elev[0]) - 1
    # default cell-shaped ocean/temp matching ny,nx
    if ocean is None:
        ocean = [[0 for _ in range(nx)] for _ in range(ny)]
    if temp is None:
        temp = [[10.0 for _ in range(nx)] for _ in range(ny)]
    st = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400, "orbit": {"schema": "planet.orbit/1", "eccentricity": 0.0, "obliquityDeg": 0.0}},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": elev},
                "ocean_mask": {"kind": "mask", "units": "1", "data": ocean},
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C", "data": temp},
            },
            "diagnostic": {},
        },
    }
    if grid is not None:
        st["grid"] = grid
    return st


def test_node_grid_2x2_averages_to_1x1():
    # 2x2 node grid -> 1x1 cell grid; value is average of 4 corners.
    elev = [[10.0, 20.0],
            [30.0, 40.0]]
    st = _state_with(elev, grid={"nx": 1, "ny": 1}, ocean=[[0]], temp=[[5.0]])
    raw = st["layers"]["static"]["elevation_m"]["data"]
    assert cell_grid_shape(st, raw) == (1, 1)
    got = _elev_cell_grid(st, 1, 1)
    assert got == [[25.0]], got
    print("node 2x2->1x1 ok")


def test_node_grid_5x7_averages_to_4x6():
    # 5 rows (ny+1=5) x 7 cols (nx+1=7) node grid -> 4x6 cell grid.
    ny_n, nx_n = 5, 7
    elev = [[float(j * 100 + i) for i in range(nx_n)] for j in range(ny_n)]
    ny, nx = 4, 6
    st = _state_with(elev, grid={"nx": nx, "ny": ny},
                     ocean=[[0] * nx for _ in range(ny)],
                     temp=[[0.0] * nx for _ in range(ny)])
    raw = elev
    assert cell_grid_shape(st, raw) == (4, 6)
    got = _elev_cell_grid(st, ny, nx)
    assert len(got) == ny and all(len(r) == nx for r in got)
    # spot-check a few cells: average of 4 corners.
    for j in (0, 2, 3):
        for i in (0, 3, 5):
            expected = (elev[j][i] + elev[j + 1][i] + elev[j][i + 1] + elev[j + 1][i + 1]) / 4.0
            assert abs(got[j][i] - expected) < 1e-9, (j, i, got[j][i], expected)
    # also verify full-grid equivalence
    for j in range(ny):
        for i in range(nx):
            expected = (elev[j][i] + elev[j + 1][i] + elev[j][i + 1] + elev[j + 1][i + 1]) / 4.0
            assert abs(got[j][i] - expected) < 1e-9
    print("node 5x7->4x6 ok")


def test_cell_grid_shape_priority():
    # Priority: state.grid -> cell-field (ocean_mask) -> elevation shape.
    # 1) state.grid wins even if elevation is node-grid.
    elev_nodes = [[1, 2, 3], [4, 5, 6], [7, 8, 9]]  # 3x3 nodes
    st = _state_with(elev_nodes, grid={"nx": 2, "ny": 2},
                     ocean=[[0, 0], [0, 0]], temp=[[0, 0], [0, 0]])
    assert cell_grid_shape(st, elev_nodes) == (2, 2)

    # 2) no state.grid: cell-field shape used.
    st2 = _state_with(elev_nodes, grid=None,
                      ocean=[[0, 0], [0, 0]], temp=[[0, 0], [0, 0]])
    assert cell_grid_shape(st2, elev_nodes) == (2, 2)

    # 3) no state.grid and no matching cell field: fall back to elevation shape.
    st3 = {
        "schema": "planet.state/1",
        "meta": {},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": [[1, 2], [3, 4]]},
                # ocean_mask wrong/missing -> fallback to elev
            },
            "initial": {},
            "diagnostic": {},
        },
    }
    assert cell_grid_shape(st3, [[1, 2], [3, 4]]) == (2, 2)
    print("cell_grid_shape priority ok")


def test_wrong_shape_elevation_fallback_no_exception():
    # Wrong-shape elevation (not ny,nx and not ny+1,nx+1) falls back to default
    # numeric grid (zeros) without exception. This characterizes defensive behavior.
    ny, nx = 2, 3
    bad_elev = [[1.0, 2.0, 3.0, 4.0]]  # 1x4, mismatched
    st = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400, "orbit": {"schema": "planet.orbit/1"}},
        "grid": {"nx": nx, "ny": ny},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": bad_elev},
                "ocean_mask": {"kind": "mask", "units": "1", "data": [[0] * nx for _ in range(ny)]},
            },
            "initial": {},
            "diagnostic": {},
        },
    }
    got = _elev_cell_grid(st, ny, nx)
    # defensive fallback: numeric_grid returns default 0.0 when shape mismatches
    assert got == [[0.0] * nx for _ in range(ny)], got
    print("wrong-shape elevation fallback ok")


def test_wrong_shape_ocean_fallback_no_exception():
    # Wrong-shape ocean mask: characterized defensive behavior (no exception).
    # Both import_state_to_l1 and build_chunk_plan detect the shape mismatch and
    # fall back to deriving ocean from elevation (< 0). We document this as the
    # current defensive fallback; no logic change / no raise added.
    ny, nx = 2, 2
    elev = [[-10.0, 10.0], [20.0, -5.0]]  # cell grid (ny,nx), two cells below 0
    bad_ocean = [[1, 0, 0]]  # wrong shape
    st = {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400, "orbit": {"schema": "planet.orbit/1"}},
        "grid": {"nx": nx, "ny": ny},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": elev},
                "ocean_mask": {"kind": "mask", "units": "1", "data": bad_ocean},
            },
            "initial": {},
            "diagnostic": {},
        },
    }
    # import_state_to_l1: wrong-shape ocean -> derive from elevation (<0), no exception.
    l1 = import_state_to_l1(st, world_id="w")
    assert l1["l1"]["schema"] == "planet.topology-l1/1"

    # build_chunk_plan: same fallback -> derives ocean from elevation (<0), no exception.
    plan = build_chunk_plan(st, l1["l1"], world_id="w", cx=0, cz=0)
    assert plan is not None
    ocean_blocks = plan["fields"]["ocean_mask"]
    flat = [v for row in ocean_blocks for v in row]
    # Negative-elevation cells (-10, -5) produce ocean blocks; positive produce land.
    assert any(v == 1 for v in flat), flat
    assert any(v == 0 for v in flat), flat
    # Spot-check characterized corners (nearest-sampled elevation sign drives ocean when mask missing/wrong-shape).
    # top-left area samples near elev[0][0] = -10 => ocean.
    assert ocean_blocks[0][0] == 1
    # bottom-left area samples near elev[1][0] = 20 => land.
    assert ocean_blocks[-1][0] == 0
    # top row stays ocean-dominant for this tiny grid (negative elevation influence).
    assert sum(ocean_blocks[0]) >= 8
    # bottom row stays land-dominant.
    assert sum(ocean_blocks[-1]) == 0
    print("wrong-shape ocean fallback ok (characterized: derives from elevation, no exception)")


if __name__ == "__main__":
    test_node_grid_2x2_averages_to_1x1()
    test_node_grid_5x7_averages_to_4x6()
    test_cell_grid_shape_priority()
    test_wrong_shape_elevation_fallback_no_exception()
    test_wrong_shape_ocean_fallback_no_exception()
