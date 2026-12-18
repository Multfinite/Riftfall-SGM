"""Внешние карты: режимы strict/soft/seed, реестр целей и врезка в state."""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.external_maps import (
    MAP_TARGETS, ExternalMapError, MapOverride, apply_elevation, apply_state_overrides,
    merge_categorical, merge_numeric, parse_map_spec,
)


def test_parse_specs_with_windows_paths():
    ov = parse_map_spec(r"elevation=Q:\Temp\m.json:strict")
    assert ov == MapOverride("elevation", r"Q:\Temp\m.json", "strict", None), ov
    ov = parse_map_spec(r"plate_id=Q:\Temp\p.json:seed:0.25")
    assert ov.mode == "seed" and ov.max_delta == 0.25, ov
    ov = parse_map_spec(r"koppen=Q:\Temp\k.json")
    assert ov.mode == "soft", "режим по умолчанию — soft"
    for bad in ("no_equals", "=Q:\\x.json", r"elevation=Q:\x.json:wrong"):
        try:
            parse_map_spec(bad)
            raise AssertionError(f"accepted bad spec {bad!r}")
        except ExternalMapError:
            pass
    print("specs ok")


def test_numeric_modes():
    base = [[10.0, 20.0], [30.0, 40.0]]
    over = [[1.0, None], [100.0, 100.0]]
    strict, _ = merge_numeric([[0.0, 0.0], [0.0, 0.0]], [[1.0, 2.0], [3.0, 4.0]], "strict", None)
    assert strict == [[1.0, 2.0], [3.0, 4.0]]
    try:
        merge_numeric(base, over, "strict", None)
        raise AssertionError("strict accepted nulls")
    except ExternalMapError:
        pass
    soft, _ = merge_numeric(base, over, "soft", None)
    assert soft == [[1.0, 20.0], [100.0, 100.0]], soft
    seed, stats = merge_numeric(base, over, "seed", 5.0)
    assert seed[0][0] == 6.0, "10 ограничено до 1+5"
    assert seed[0][1] == 20.0, "null -> генератор"
    assert seed[1][0] == 95.0, "100 ограничено до 100-5"
    assert stats["cellsChangedFromMap"] >= 1
    try:
        merge_numeric(base, [[1.0]], "soft", None)
        raise AssertionError("shape mismatch accepted")
    except ExternalMapError:
        pass
    print("numeric ok")


def test_categorical_modes():
    base = [["a", "b"], ["c", "d"]]
    over = [["a", None], ["x", "y"]]
    soft, _ = merge_categorical(base, over, "soft", None)
    assert soft == [["a", "b"], ["x", "y"]], soft
    seed, stats = merge_categorical(base, over, "seed", 0.25)  # лимит ceil: 1 клетка
    assert stats["diffCells"] == 2 and stats["diffLimit"] == 1, stats
    diffs = [(j, i) for j in range(2) for i in range(2) if seed[j][i] != base[j][i]]
    assert len(diffs) == 1, "ровно одна правка в пределах лимита"
    seed_all, _ = merge_categorical(base, over, "seed", None)
    assert seed_all == base, "без лимита основа = генератор (карта может меняться)"
    print("categorical ok")


def test_elevation_early_apply():
    # Поле рельефа узловое 3x3 (2x2 клетки), карта — клеточная 2x2.
    field = [[0.0, 10.0, 20.0], [30.0, 40.0, 50.0], [60.0, 70.0, 80.0]]
    with tempfile.TemporaryDirectory() as td:
        m = Path(td) / "elev.json"
        m.write_text(json.dumps({"kind": "grid", "values": [[None, 100.0], [None, None]]}), encoding="utf-8")
        out, reports = apply_elevation(field, [MapOverride("elevation", str(m), "soft", None)])
    assert reports[0]["status"] == "applied" and reports[0]["sha256"].startswith("sha256:")
    # карта раскрыта на углы: строка 0 -> [None, 100, 100], остальное из генератора
    assert out[0] == [0.0, 100.0, 100.0], out
    assert out[2] == [60.0, 70.0, 80.0], out
    print("elevation ok")


def test_state_overrides_and_provenance():
    state = {"layers": {"diagnostic": {
        "climate.koppen": {"kind": "mask", "units": "code", "data": [[33, 33], [33, 33]]},
        "lithosphere.boundary_type": {"kind": "mask", "units": "code", "data": [[1, 1], [1, 1]]},
    }}, "provenance": {}}
    assert "koppen" in MAP_TARGETS and MAP_TARGETS["koppen"]["layer"] == "diagnostic"
    with tempfile.TemporaryDirectory() as td:
        k = Path(td) / "k.json"
        k.write_text(json.dumps([[104, None], [None, 104]]), encoding="utf-8")
        b = Path(td) / "b.json"
        b.write_text(json.dumps([[2, 2], [2, 2]]), encoding="utf-8")
        reports = apply_state_overrides(state, [
            MapOverride("koppen", str(k), "soft", None),
            MapOverride("boundary_type", str(b), "seed", 0.0),
            MapOverride("unknown_kind", str(k), "soft", None),
        ])
    koppen = state["layers"]["diagnostic"]["climate.koppen"]["data"]
    assert koppen == [[104, 33], [33, 104]], koppen
    boundary = state["layers"]["diagnostic"]["lithosphere.boundary_type"]["data"]
    assert boundary == [[2, 2], [2, 2]], "seed с лимитом 0: карта-основа возвращается целиком"
    refs = state["provenance"]["externalRefs"]
    assert [r["status"] for r in refs] == ["applied", "applied", "degraded"], refs
    assert refs[2]["reason"], "пропуск не молчит"
    assert reports == refs
    print("state ok")


def test_missing_target_is_skipped_not_silent():
    state = {"layers": {}, "provenance": {}}
    with tempfile.TemporaryDirectory() as td:
        m = Path(td) / "k.json"
        m.write_text(json.dumps([[1]]), encoding="utf-8")
        reports = apply_state_overrides(state, [MapOverride("koppen", str(m), "soft", None)])
    assert reports[0]["status"] == "skipped" and reports[0]["reason"]
    print("skip ok")


if __name__ == "__main__":
    test_parse_specs_with_windows_paths()
    test_numeric_modes()
    test_categorical_modes()
    test_elevation_early_apply()
    test_state_overrides_and_provenance()
    test_missing_target_is_skipped_not_silent()
