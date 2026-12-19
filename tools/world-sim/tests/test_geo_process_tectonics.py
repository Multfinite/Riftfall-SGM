"""WP-3: tectonic forcing and erosion plugins on a synthetic planet.state/1.

Standalone script: ``python tools/world-sim/tests/test_geo_process_tectonics.py``
"""
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from worldsim.plugins import PluginRegistry, plugin_from_module
from worldsim.runtime import step_state

# Only the WP-3 plugins are registered so this test stays independent of the
# other geologic-process packages that run in parallel.
PLUGIN_FILES = ("lithosphere_tectonic_forcing.py", "lithosphere_erosion.py")


def _registry():
    reg = PluginRegistry()
    for name in PLUGIN_FILES:
        path = ROOT / "plugins" / name
        spec = importlib.util.spec_from_file_location(f"wp3_{path.stem}", path)
        assert spec is not None and spec.loader is not None, path
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        reg.register(plugin_from_module(module, source=str(path)))
    return reg


def _state(with_boundary=True):
    elevation = [
        [100.0, 200.0, 300.0],
        [150.0, 250.0, 350.0],
        [200.0, 300.0, 400.0],
    ]
    strain = [
        [0.2, 0.4, 0.1],
        [0.3, 0.5, 0.2],
        [0.1, 0.2, 0.3],
    ]
    runoff = [
        [1.0, 5.0, 10.0],
        [2.0, 6.0, 12.0],
        [3.0, 7.0, 14.0],
    ]
    diagnostic = {
        "lithosphere.strain_rate": {"kind": "scalar", "units": "1/s", "data": strain},
        "hydrology.runoff_mm_day": {"kind": "scalar", "units": "mm/day", "data": runoff},
    }
    if with_boundary:
        # Canon codes (geology-data-contract §5.2): 1=divergent, 2=convergent,
        # 5=transform. Centre is convergent, its neighbours divergent.
        diagnostic["lithosphere.boundary_type"] = {
            "kind": "mask", "units": "code",
            "legend": {"0": "undefined", "1": "divergent", "2": "convergent", "5": "transform"},
            "data": [[1, 1, 5], [1, 2, 1], [1, 1, 1]],
        }
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 3, "ny": 3},
        "layers": {
            "static": {"elevation_m": {"kind": "scalar", "units": "m", "data": elevation}},
            "initial": {},
            "diagnostic": diagnostic,
        },
    }


def test_tectonic_forcing():
    out = step_state(_state(), dt_seconds=86400, registry=_registry(), strict=True)
    diag = out["layers"]["diagnostic"]
    up = diag["lithosphere.tectonic_uplift_m"]["data"]
    down = diag["lithosphere.tectonic_subsidence_m"]["data"]
    assert diag["lithosphere.tectonic_uplift_m"]["proxy"] is True
    assert diag["lithosphere.tectonic_subsidence_m"]["proxy"] is True
    assert up[1][1] > 0.0, up                    # convergent centre uplifts
    assert down[1][0] > 0.0, down                # divergent neighbour subsides
    assert up[1][0] == 0.0 and down[1][1] == 0.0  # one direction per cell
    assert up[0][2] == 0.0 and down[0][2] == 0.0  # transform: no vertical motion

    meta = diag["lithosphere.tectonic_forcing"]["data"]
    assert diag["lithosphere.tectonic_forcing"]["kind"] == "meta"
    assert meta["mode"] == "proxy"
    assert meta["uplift_cells"] >= 1 and meta["subsidence_cells"] >= 1
    assert meta["shear_cells"] == 1
    assert meta["uplift_max_m"] > 0.0 and meta["subsidence_max_m"] > 0.0
    assert meta["boundary_code_counts"]["2"] >= 1

    # dt is a fraction of a day: half a day gives half the vertical magnitude.
    half = step_state(_state(), dt_seconds=43200, registry=_registry(), strict=True)
    half_up = half["layers"]["diagnostic"]["lithosphere.tectonic_uplift_m"]["data"]
    assert abs(half_up[1][1] - up[1][1] / 2.0) < 1e-12, (half_up[1][1], up[1][1])

    # Canon names (incl. the `rift` divergent refinement) are accepted too.
    named = _state()
    named["layers"]["diagnostic"]["lithosphere.boundary_type"]["data"] = [
        ["divergent", "rift", "transform"],
        ["divergent", "subduction", "divergent"],
        ["divergent", "divergent", "divergent"],
    ]
    named_out = step_state(named, dt_seconds=86400, registry=_registry(), strict=True)
    named_diag = named_out["layers"]["diagnostic"]
    assert named_diag["lithosphere.tectonic_uplift_m"]["data"][1][1] > 0.0
    assert named_diag["lithosphere.tectonic_subsidence_m"]["data"][0][1] > 0.0
    print("ok tectonic_forcing")


def test_erosion():
    state = _state()
    elev_before = [row[:] for row in state["layers"]["static"]["elevation_m"]["data"]]
    out = step_state(state, dt_seconds=86400, registry=_registry(), strict=True)
    diag = out["layers"]["diagnostic"]
    rate = diag["lithosphere.erosion_rate_m"]["data"]
    assert diag["lithosphere.erosion_rate_m"]["proxy"] is True
    assert rate[0][2] > 0.0, rate      # cell on a slope erodes
    assert rate[0][0] == 0.0, rate     # local low corner has no descending neighbour

    meta = diag["lithosphere.erosion_meta"]["data"]
    assert diag["lithosphere.erosion_meta"]["kind"] == "meta"
    assert meta["slope_cells"] >= 1
    assert meta["erosion_max_m"] > 0.0
    assert 0.0 < meta["erosion_mean_m"] <= meta["erosion_max_m"]

    # Purely diagnostic: static elevation is untouched.
    assert out["layers"]["static"]["elevation_m"]["data"] == elev_before

    # Runoff amplifies erosion at the same slope.
    dry = _state()
    del dry["layers"]["diagnostic"]["hydrology.runoff_mm_day"]
    dry_out = step_state(dry, dt_seconds=86400, registry=_registry(), strict=True)
    dry_rate = dry_out["layers"]["diagnostic"]["lithosphere.erosion_rate_m"]["data"]
    assert rate[0][2] > dry_rate[0][2], (rate[0][2], dry_rate[0][2])
    print("ok erosion")


def test_tectonic_skip_without_boundary():
    out = step_state(_state(with_boundary=False), dt_seconds=86400, registry=_registry(), strict=True)
    skipped = out["provenance"]["lastTick"]["skipped"]
    assert any(s.get("id") == "lithosphere.tectonic_forcing" and s.get("reason") == "missing-input" for s in skipped), skipped
    # Erosion has its mandatory input and still applies.
    assert "lithosphere.erosion_rate_m" in out["layers"]["diagnostic"]
    print("ok skip")


if __name__ == "__main__":
    test_tectonic_forcing()
    test_erosion()
    test_tectonic_skip_without_boundary()
    print("all ok")
