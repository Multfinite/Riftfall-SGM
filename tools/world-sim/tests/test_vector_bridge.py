#!/usr/bin/env python3
"""E1/E2: one-way vector -> grid bridge (explicit derived cache, not a source).

Standalone script: ``python tools/world-sim/tests/test_vector_bridge.py``
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from worldsim.vector_bridge import (  # noqa: E402
    BOUNDARY_CODES,
    derive_vector_diagnostic_grids,
)

NY, NX = 18, 36


def _state(vector_records=None):
    static = {
        "lithosphere.vector_features": {
            "kind": "table", "units": "1",
            "data": list(vector_records or []),
            "recordSchema": "planet.geology/vector-feature/1",
        },
    }
    return {
        "schema": "planet.state/1",
        "meta": {"t": 0, "dtSeconds": 86400},
        "grid": {"ny": NY, "nx": NX},
        "layers": {"static": static, "initial": {}, "diagnostic": {}},
    }


def _line_record(lito, coords):
    return {
        "recordId": f"feat:test-{lito}",
        "recordSchema": "planet.geology/vector-feature/1",
        "type": "feature",
        "geometry": {"type": "MultiLineString", "coordinates": coords},
        "properties": {"litoform": lito},
    }


def check(name, ok, detail=""):
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    return 0 if ok else 1


def test_cache_regenerated_after_reload():
    from worldsim.state import save_state, load_state
    from worldsim.runtime import step_state
    import tempfile, os

    st = _state([_line_record("SubductionZone", [[(-40.0, -10.0), (40.0, 10.0)]])])
    st["meta"] = {"t": 0, "dtSeconds": 86400}
    derive_vector_diagnostic_grids(st)
    before = st["layers"]["static"]["lithosphere.fault_id"]["data"]
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "state.json")
        save_state(path, st)
        loaded = load_state(path)
        assert "lithosphere.fault_id" not in loaded["layers"].get("static", {})
        out = step_state(loaded, dt_seconds=86400)
    after = out["layers"]["static"]["lithosphere.fault_id"]["data"]
    assert after == before, "тик регенерирует must-поле побайтно из вектора"
    assert "lithosphere.fault_slip_rate_mm_yr" in out["layers"].get("initial", {})
    return 0


def test_hydro_vector_tables_derive_grids():
    st = _state()
    st["layers"]["static"]["hydrosphere.river_network"] = {
        "kind": "table", "units": "1", "data": [{
            "recordId": "river:1", "type": "river",
            "geometry": {"type": "LineString",
                         "coordinates": [[-60.0, 0.0], [60.0, 0.0]]},
            "widthM": 120.0, "depthM": 3.0,
        }],
    }
    st["layers"]["static"]["hydrosphere.lakes"] = {
        "kind": "table", "units": "1", "data": [{
            "recordId": "lake:1", "properties": {"lakeId": 3, "levelM": 250.0},
            "geometry": {"type": "Polygon", "coordinates": [[
                [-20.0, -10.0], [20.0, -10.0], [20.0, 10.0], [-20.0, 10.0], [-20.0, -10.0],
            ]]},
        }],
    }
    rep = derive_vector_diagnostic_grids(st)
    assert rep["status"] == "derived", rep
    static = st["layers"]["static"]
    initial = st["layers"]["initial"]
    assert "hydrosphere.river_mask" in static
    assert any(v for row in static["hydrosphere.river_mask"]["data"] for v in row)
    assert static["hydrosphere.river_mask"]["cache"] == "derived-regenerable"
    lake = static["hydrosphere.lake_id"]["data"]
    assert any(v == 3 for row in lake for v in row), "озеро залито по полигону"
    assert "hydrosphere.lake_level_m" in initial
    assert any(v == 250.0 for row in initial["hydrosphere.lake_level_m"]["data"] for v in row)
    assert any(v for row in initial["hydrosphere.river_discharge_m3s"]["data"] for v in row)
    return 0


def test_cache_not_persisted():
    from worldsim.state import save_state, load_state, strip_derived_cache
    from worldsim.delta import make_state_delta
    import tempfile, os

    st = _state([_line_record("Transform", [[(-60.0, 0.0), (60.0, 0.0)]])])
    derive_vector_diagnostic_grids(st)
    assert "lithosphere.fault_id" in st["layers"]["diagnostic"]
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "state.json")
        save_state(path, st)
        loaded = load_state(path)
        diag = loaded["layers"].get("diagnostic", {})
        for fid in ("lithosphere.boundary_type", "lithosphere.strain_rate",
                    "lithosphere.fault_density", "lithosphere.fault_id",
                    "lithosphere.fault_type", "lithosphere.fault_slip_rate_mm_yr"):
            assert fid not in diag, fid
    base = _state()
    delta = make_state_delta(base, st, base_ref="t0")
    text = str(delta)
    assert "derived-regenerable" not in text
    return 0


def main() -> int:
    failures = 0

    # 1. No vector input -> nothing written, no fake zero grids.
    st = _state()
    rep = derive_vector_diagnostic_grids(st)
    failures += check("нет вектора - нет сеток (без фейковых нулей)",
                      rep["status"] == "no-vector-input"
                      and "lithosphere.boundary_type" not in st["layers"]["diagnostic"],
                      str(rep))

    # 2. A transform arc across the map derives non-zero grids along it.
    st = _state([_line_record("Transform",
                              [[(-80.0, 0.0), (80.0, 0.0)]])])
    rep = derive_vector_diagnostic_grids(st)
    diag = st["layers"]["diagnostic"]
    boundary = diag["lithosphere.boundary_type"]["data"]
    strain = diag["lithosphere.strain_rate"]["data"]
    density = diag["lithosphere.fault_density"]["data"]
    nonzero = [(j, i) for j in range(NY) for i in range(NX) if boundary[j][i]]
    failures += check("дуга растеризована в boundary_type",
                      rep["status"] == "derived" and len(nonzero) > 10, str(rep))
    failures += check("код transform проставлен",
                      all(boundary[j][i] == BOUNDARY_CODES["transform"] for j, i in nonzero),
                      str({boundary[j][i] for j, i in nonzero}))
    failures += check("strain_rate ненулевой вдоль дуги",
                      max(max(r) for r in strain) > 0.0)
    failures += check("fault_density ненулевой вдоль дуги",
                      max(max(r) for r in density) > 0.0)
    failures += check("прокси-мета: derivedFrom + digest + cache",
                      diag["lithosphere.boundary_type"].get("proxy") is True
                      and diag["lithosphere.boundary_type"].get("cache") == "derived-regenerable"
                      and diag["lithosphere.boundary_type"].get("derivedFromDigest"),
                      str(diag["lithosphere.boundary_type"].get("cache")))
    failures += check("provenance.derivedInputs записан",
                      any(r.get("id") == "runtime.vector-bridge"
                          for r in st["provenance"].get("derivedInputs", [])))

    # 3. Cache reuse: second run with unchanged vector table keeps the cache.
    before = st["layers"]["diagnostic"]["lithosphere.boundary_type"]["data"]
    rep2 = derive_vector_diagnostic_grids(st)
    after = st["layers"]["diagnostic"]["lithosphere.boundary_type"]["data"]
    failures += check("неизменный вектор - кэш переиспользован",
                      rep2["status"] == "cache-fresh" and before == after, str(rep2))

    # 4. Changed vector table -> digest changes -> cache refreshed.
    st["layers"]["static"]["lithosphere.vector_features"]["data"] = [
        _line_record("SubductionZone", [[(0.0, -60.0), (0.0, 60.0)]])]
    rep3 = derive_vector_diagnostic_grids(st)
    boundary2 = st["layers"]["diagnostic"]["lithosphere.boundary_type"]["data"]
    codes = {v for row in boundary2 for v in row if v}
    failures += check("изменённый вектор - кэш пересчитан",
                      rep3["status"] == "derived"
                      and codes == {BOUNDARY_CODES["subduction"]}, f"{rep3} codes={codes}")

    # 5. One-way: the vector table is not mutated by derivation.
    snapshot = str(st["layers"]["static"]["lithosphere.vector_features"])
    derive_vector_diagnostic_grids(st, force=True)
    failures += check("векторный вход не изменяется (одно направление)",
                      snapshot == str(st["layers"]["static"]["lithosphere.vector_features"]))

    failures += check("производный кэш не персистится", test_cache_not_persisted() == 0)
    failures += check("кэш регенерируется после перезагрузки", test_cache_regenerated_after_reload() == 0)
    failures += check("гидро-таблицы выводят сетки", test_hydro_vector_tables_derive_grids() == 0)

    print(f"\n{'всё прошло' if failures == 0 else f'провалов {failures}'}")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
