"""Test WP-5 crustal geo processes: permafrost/glaciers and karst/caves.

Standalone script: python tools/world-sim/tests/test_geo_process_crustal.py
"""
import importlib.util
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.plugins import PluginRegistry, plugin_from_module
from worldsim.runtime import step_state
from worldsim.state import validate_state

PLUGINS_DIR = Path(__file__).resolve().parents[1] / "plugins"


def _load_plugin(filename):
    path = PLUGINS_DIR / filename
    spec = importlib.util.spec_from_file_location(f"test_plugin_{path.stem}", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return plugin_from_module(module, source=str(path))


def _state():
    # 2x3 grid: cold north (row 0), warm south (row 1); wet south, dry north.
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 3, "ny": 2},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m",
                                "data": [[200.0, 1800.0, 3200.0], [50.0, 300.0, 600.0]]},
                "lithosphere.province_type": {
                    "kind": "mask", "units": "code",
                    "data": [[0, 1, 0], [2, 1, 0]],
                    "legend": {"0": "undifferentiated", "1": "craton", "2": "terrane"},
                },
            },
            "initial": {
                "atmosphere.surface_temp_c": {"kind": "scalar", "units": "C",
                                              "data": [[-14.0, -6.0, -1.0], [4.0, 14.0, 22.0]]},
                "atmosphere.precipitation_mm_year": {
                    "kind": "scalar", "units": "mm/year",
                    "data": [[300.0, 600.0, 900.0], [2000.0, 2600.0, 3200.0]],
                },
                "lithosphere.sediment_thickness_m": {
                    "kind": "scalar", "units": "m",
                    "data": [[0.0, 400.0, 0.0], [1200.0, 800.0, 200.0]],
                },
            },
            "diagnostic": {},
        },
    }


def _grid(diag, field):
    return diag[field]["data"]


def _flatten(grid):
    return [float(v) for row in grid for v in row]


def test_crustal_processes():
    state = _state()
    validate_state(state)
    reg = PluginRegistry()
    reg.register(_load_plugin("cryosphere_permafrost.py"))
    reg.register(_load_plugin("lithosphere_karst.py"))
    out = step_state(state, dt_seconds=86400, registry=reg, strict=True)
    diag = out["layers"]["diagnostic"]

    # Both plugins must actually apply (no silent skip).
    for rec in out["provenance"]["lastTick"]["plugins"]:
        assert rec["status"] == "applied", f"{rec['id']}: {rec.get('reason')}"

    # --- permafrost / glaciers ---
    perm = _grid(diag, "cryosphere.permafrost_fraction")
    assert all(0.0 <= v <= 1.0 for v in _flatten(perm))
    cold_mean = sum(perm[0]) / len(perm[0])
    warm_mean = sum(perm[1]) / len(perm[1])
    assert cold_mean > warm_mean + 0.5, (cold_mean, warm_mean)
    for i in range(len(perm[0])):
        assert perm[0][i] >= perm[1][i], (i, perm[0][i], perm[1][i])
    assert perm[0][0] > 0.99  # -14 C: full permafrost
    assert perm[1][2] < 0.01  # 22 C: none

    active = _grid(diag, "cryosphere.active_layer_depth_m")
    assert all(v >= 0.0 for v in _flatten(active))
    assert max(active[1]) > max(active[0])  # warm south thaws deeper

    glacier = _grid(diag, "cryosphere.glacier_mask")
    assert sum(sum(row) for row in glacier) >= 1, glacier
    assert glacier[0][1] == 1  # cold and high
    assert glacier[1][2] == 0  # warm

    # --- karst / caves ---
    karst = _grid(diag, "lithosphere.karst_intensity")
    assert all(v >= 0.0 for v in _flatten(karst))
    assert all(v <= 1.0 for v in _flatten(karst))
    assert karst[1][2] > 0.0, karst  # warm + wet
    assert karst[0][0] < 0.01, karst  # -14 C: frozen, karst nearly stops
    assert karst[1][2] >= karst[0][2], karst  # warmth boosts karst

    caves = _grid(diag, "lithosphere.cave_density")
    assert any(v > 0.0 for v in _flatten(caves)), caves

    # --- meta records ---
    for field in ("lithosphere.karst_meta", "cryosphere.permafrost_meta"):
        assert field in diag, field
        meta = diag[field]
        assert meta["kind"] == "meta"
        assert meta["proxy"] is True
        assert isinstance(meta["data"], dict) and meta["data"].get("mode") == "proxy"
        assert meta["data"].get("cells") == 6

    print("ok")


if __name__ == "__main__":
    test_crustal_processes()
