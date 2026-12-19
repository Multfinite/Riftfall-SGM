"""WP-4: sedimentation, volcanism and metamorphism plugins on a synthetic planet.state/1.

Standalone script: ``python tools/world-sim/tests/test_geo_process_surface.py``
"""
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from worldsim.plugins import PluginRegistry, plugin_from_module
from worldsim.runtime import step_state

# Only the WP-4 plugins are registered so this test stays independent of the
# other geologic-process packages that run in parallel.
PLUGIN_FILES = (
    "lithosphere_sedimentation.py",
    "lithosphere_volcanism.py",
    "lithosphere_metamorphism.py",
)


def _registry():
    reg = PluginRegistry()
    for name in PLUGIN_FILES:
        path = ROOT / "plugins" / name
        spec = importlib.util.spec_from_file_location(f"wp4_{path.stem}", path)
        assert spec is not None and spec.loader is not None, path
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        reg.register(plugin_from_module(module, source=str(path)))
    return reg


def _state():
    # Central basin (-1500 m) surrounded by a ridge: sedimentation must fill it.
    elevation = [
        [300.0, 250.0, 200.0, 250.0, 300.0],
        [250.0, 100.0, 50.0, 100.0, 250.0],
        [200.0, 50.0, -1500.0, 50.0, 200.0],
        [250.0, 100.0, 50.0, 100.0, 250.0],
        [300.0, 250.0, 200.0, 250.0, 300.0],
    ]
    heat = [
        [0.05, 0.09, 0.12, 0.09, 0.05],
        [0.09, 0.15, 0.20, 0.15, 0.09],
        [0.12, 0.20, 0.30, 0.20, 0.12],
        [0.09, 0.15, 0.20, 0.15, 0.09],
        [0.05, 0.09, 0.12, 0.09, 0.05],
    ]
    # Canon codes (geology-data-contract §5.2): 1=divergent, 3=subduction, 4=collision.
    boundary = [
        [1, 1, 1, 1, 3],
        [0, 0, 0, 0, 3],
        [0, 0, 4, 0, 3],
        [0, 0, 0, 0, 3],
        [1, 1, 1, 1, 3],
    ]
    runoff = [[5.0] * 5 for _ in range(5)]
    sediment = [[0.0] * 5 for _ in range(5)]
    sediment[2][2] = 500.0
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"nx": 5, "ny": 5},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m", "data": elevation},
                "lithosphere.sediment_thickness_m": {"kind": "scalar", "units": "m", "data": sediment},
            },
            "initial": {
                "energy.heat_flow_wm2": {"kind": "scalar", "units": "W/m2", "data": heat},
            },
            "diagnostic": {
                "lithosphere.boundary_type": {
                    "kind": "mask", "units": "code",
                    "legend": {"0": "undefined", "1": "divergent", "3": "subduction", "4": "collision"},
                    "data": boundary,
                },
                "hydrology.runoff_mm_day": {"kind": "scalar", "units": "mm/day", "data": runoff},
            },
        },
    }


def _run(state):
    return step_state(state, dt_seconds=86400, registry=_registry(), strict=True)


def test_sedimentation():
    state = _state()
    elev_before = [row[:] for row in state["layers"]["static"]["elevation_m"]["data"]]
    out = _run(state)
    diag = out["layers"]["diagnostic"]
    field = diag["lithosphere.sedimentation_rate_m"]
    assert field["proxy"] is True
    rate = field["data"]
    assert rate[2][2] > 0.0, rate          # basin centre fills
    assert rate[0][0] == 0.0, rate         # local high deposits nothing

    meta = diag["lithosphere.sedimentation_meta"]["data"]
    assert diag["lithosphere.sedimentation_meta"]["kind"] == "meta"
    assert meta["mode"] == "proxy"
    assert meta["deposition_cells"] >= 1
    assert meta["sedimentation_max_m"] > 0.0
    assert 0.0 < meta["sedimentation_mean_m"] <= meta["sedimentation_max_m"]

    # Purely diagnostic: static elevation is untouched.
    assert out["layers"]["static"]["elevation_m"]["data"] == elev_before

    # Erosion input amplifies deposition in the same basin.
    eroded = _state()
    erosion = [[0.0] * 5 for _ in range(5)]
    erosion[2][2] = 5.0
    eroded["layers"]["diagnostic"]["lithosphere.erosion_rate_m"] = {
        "kind": "scalar", "units": "m/tick", "data": erosion,
    }
    rate2 = _run(eroded)["layers"]["diagnostic"]["lithosphere.sedimentation_rate_m"]["data"]
    assert rate2[2][2] > rate[2][2], (rate2[2][2], rate[2][2])
    print("ok sedimentation")


def test_volcanism():
    out = _run(_state())
    diag = out["layers"]["diagnostic"]
    field = diag["lithosphere.volcanic_edifice_m"]
    assert field["proxy"] is True
    edifice = field["data"]
    assert edifice[1][1] == 0.0, edifice    # no boundary, no edifice
    assert any(edifice[j][4] > 0.0 for j in range(5)) or any(edifice[0][i] > 0.0 for i in range(5)), edifice

    meta = diag["lithosphere.volcanism_meta"]["data"]
    assert meta["mode"] == "proxy"
    assert meta["boundary_cells"] >= 1
    assert meta["edifice_cells"] >= 1
    assert meta["edifice_cells"] < meta["boundary_cells"], meta   # hash thinning, not a solid wall
    assert meta["edifice_max_m"] > 0.0
    assert meta["boundary_kind_counts"].get("subduction", 0) >= 1
    print("ok volcanism")


def test_metamorphism():
    out = _run(_state())
    diag = out["layers"]["diagnostic"]
    field = diag["lithosphere.metamorphic_facies"]
    assert field["proxy"] is True
    codes = {v for row in field["data"] for v in row}
    assert len(codes) >= 2, codes
    legend = field["legend"]
    assert all(str(c) in legend for c in codes), (codes, legend)

    meta = diag["lithosphere.metamorphism_meta"]["data"]
    assert meta["order"] == ["zeolite", "greenschist", "amphibolite", "granulite"]
    assert set(meta["enum"].values()) == set(meta["order"])
    assert meta["counts"]["zeolite"] >= 1 and meta["counts"]["granulite"] >= 1
    # Hotter + deeper centre is a higher grade than the cold corner.
    assert field["data"][2][2] > field["data"][0][0], field["data"]

    # Different heat flow gives different facies (cold planet vs hot planet).
    cold = _state()
    cold["layers"]["initial"]["energy.heat_flow_wm2"]["data"] = [[0.03] * 5 for _ in range(5)]
    hot = _state()
    hot["layers"]["initial"]["energy.heat_flow_wm2"]["data"] = [[0.40] * 5 for _ in range(5)]
    cold_codes = {v for row in _run(cold)["layers"]["diagnostic"]["lithosphere.metamorphic_facies"]["data"] for v in row}
    hot_codes = {v for row in _run(hot)["layers"]["diagnostic"]["lithosphere.metamorphic_facies"]["data"] for v in row}
    assert cold_codes != hot_codes, (cold_codes, hot_codes)
    print("ok metamorphism")


def test_determinism():
    a = _run(_state())
    b = _run(_state())
    for name in ("lithosphere.sedimentation_rate_m", "lithosphere.volcanic_edifice_m", "lithosphere.metamorphic_facies"):
        assert a["layers"]["diagnostic"][name]["data"] == b["layers"]["diagnostic"][name]["data"], name
    print("ok determinism")


def test_skips_without_inputs():
    no_boundary = _state()
    del no_boundary["layers"]["diagnostic"]["lithosphere.boundary_type"]
    out = _run(no_boundary)
    skipped = out["provenance"]["lastTick"]["skipped"]
    assert any(s.get("id") == "lithosphere.volcanism" and s.get("reason") == "missing-input" for s in skipped), skipped
    assert "lithosphere.sedimentation_rate_m" in out["layers"]["diagnostic"]

    no_heat = _state()
    del no_heat["layers"]["initial"]["energy.heat_flow_wm2"]
    out = _run(no_heat)
    skipped = out["provenance"]["lastTick"]["skipped"]
    assert any(s.get("id") == "lithosphere.metamorphism" and s.get("reason") == "missing-input" for s in skipped), skipped

    no_elevation = _state()
    del no_elevation["layers"]["static"]["elevation_m"]
    out = _run(no_elevation)
    skipped = out["provenance"]["lastTick"]["skipped"]
    assert any(s.get("id") == "lithosphere.sedimentation" and s.get("reason") == "missing-input" for s in skipped), skipped
    assert "lithosphere.volcanic_edifice_m" in out["layers"]["diagnostic"]
    assert "lithosphere.metamorphic_facies" in out["layers"]["diagnostic"]
    print("ok skips")


if __name__ == "__main__":
    test_sedimentation()
    test_volcanism()
    test_metamorphism()
    test_determinism()
    test_skips_without_inputs()
    print("all ok")
