"""A5 offline-мост: векторные площади и rescue-decision parity с растром.

Только чистые векторные функции и read-only parity на крошечной синтетике.
Живой build_plates/tectonics/state НЕ переключаются и НЕ модифицируются;
plates импортируется лениво внутри parity_report и вызывается только на
изолированных глубоких копиях синтетических labels/areas. Без тяжёлого растра,
сети и state-файлов. Стиль — как test_vector_voronoi.py: самостоятельные
test_* функции, запуск напрямую (python tests/test_vector_plates_bridge.py
из tools/planet-gen с PYTHONPATH=.) или через tools/run_tests.py.
"""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.vector_voronoi import (  # noqa: E402
    vector_voronoi,
    lonlat_to_unit,
    bisector_exists,
)
from planetgen.vector_plates_bridge import (  # noqa: E402
    vector_plate_areas,
    rescue_decision_vector,
    parity_report,
    raster_want_threshold_fraction,
    PlateAreaMap,
    DECISION_KEEP,
    DECISION_RESCUE,
    DECISION_MERGE,
    DECISION_DROP,
)


# ───────────────────────── векторные площади ─────────────────────────

def test_vector_plate_areas_two_sites_half_sum():
    # два симметричных сайта на одном меридиане: две полусферы, ~0.5/0.5, сумма ~1
    sites = [(-10.0, 0.0), (10.0, 0.0)]
    cells, _edges = vector_voronoi(sites)

    pmap = vector_plate_areas(cells)

    assert isinstance(pmap, dict)
    assert isinstance(pmap, PlateAreaMap)
    assert set(pmap.keys()) == {0, 1}
    assert all(0.40 <= pmap[i] <= 0.60 for i in (0, 1)), dict(pmap)
    assert abs(sum(pmap.values()) - 1.0) < 0.05, dict(pmap)
    # метаданные полного замкнутого покрытия, без remainder/unclosed
    assert pmap.complete is True
    assert pmap.unclosed == []
    assert pmap.remainder == []
    assert pmap.closed_rings == len(cells)
    assert abs(pmap.total - 1.0) < 0.05


def test_vector_plate_areas_small_site_gets_small_fraction():
    # центр (0,0) стиснут четырьмя близкими соседями: его ячейка ~2°x2°, малая доля;
    # внешние ячейки большие; покрытие бокса по-прежнему суммируется ~1.
    sites = [(0.0, 0.0), (2.0, 0.0), (-2.0, 0.0), (0.0, 2.0), (0.0, -2.0)]
    cells, _edges = vector_voronoi(sites)

    pmap = vector_plate_areas(cells)

    assert set(pmap.keys()) == set(range(5))
    center = pmap[0]
    assert 0.0 < center < 1e-2, center            # ~1e-4 доли сферы, не ноль и не велика
    for pid in (1, 2, 3, 4):
        assert pmap[pid] > center                # соседние/внешние ячейки крупнее
    assert all(0.0 <= v <= 1.0 for v in pmap.values())
    assert abs(pmap.total - 1.0) < 0.05, pmap.total
    assert pmap.complete is True


def test_vector_plate_areas_empty_and_missing_are_honest_no_fake_zero():
    # пустая/потерянная ячейка: 0.0 в areas + unclosed/remainder, без исключения.
    cells, _ = vector_voronoi([(-20.0, -5.0), (20.0, -5.0), (0.0, 25.0)])
    mixed = dict(cells)
    mixed[9] = []  # явно вырожденная ячейка без полигона

    pmap = vector_plate_areas(mixed, plate_ids=list(range(10)))

    assert pmap[9] == 0.0
    assert 9 in pmap.unclosed
    assert any(r.get("plate_id") == 9 for r in pmap.remainder)
    # id 7,8 вообще без геометрии: НЕ получают фейковый 0.0 в areas, но в remainder/unclosed
    assert 7 not in pmap and 8 not in pmap
    assert 7 in pmap.unclosed and 8 in pmap.unclosed
    assert any(r.get("plate_id") == 7 and r.get("kind") == "missing-geometry"
               for r in pmap.remainder)
    assert pmap.complete is False


# ───────────────────────── rescue_decision_vector ─────────────────────────

def test_rescue_keep_above_threshold():
    decision, reason = rescue_decision_vector(
        0, 0.5, min_area_fraction=5e-4, globally_dominated=False)
    assert decision == DECISION_KEEP
    assert reason and "keep" in reason.lower()


def test_rescue_below_threshold_with_neighbor_is_rescue_candidate():
    decision, reason = rescue_decision_vector(
        0, 1e-4, min_area_fraction=5e-4, globally_dominated=False,
        neighbor_info=[{"plate_id": 1, "area_fraction": 0.4,
                        "eligible_donor": True, "within_reach": True}])
    assert decision == DECISION_RESCUE, (decision, reason)
    low = reason.lower()
    assert "rescue" in low and "a6" in low
    # предикат чистый: не мутирует и ссылается на растровый аналог steal
    assert "не мутирует" in low or "без мутаций" in low or "ворует" in low


def test_rescue_global_weight_dominance_bisector_absent_is_merge_candidate():
    si = lonlat_to_unit(-10.0, 0.0)
    sj = lonlat_to_unit(10.0, 0.0)
    dn = math.sqrt(sum((a - b) ** 2 for a, b in zip(si, sj)))
    # |w_j - w_i| = 1.0 > dn ~0.347 -> биссектора нет (глобальное доминирование)
    assert bisector_exists(dn, 0.0, 1.0) is False

    decision, reason = rescue_decision_vector(
        0, 0.0, min_area_fraction=5e-4,
        bisector_dn=dn, w_self=0.0, w_strongest=1.0,
        neighbor_info=[{"plate_id": 1, "dominates_self": True,
                        "eligible_donor": True, "within_reach": True,
                        "bisector_exists": False}],
        has_closed_ring=False, unclosed=True)

    # донор доступен и есть соседство, но биссектор отсутствует -> не drop, а merge-candidate
    assert decision == DECISION_MERGE, (decision, reason)
    low = reason.lower()
    assert "merge" in low and "bisector" in low
    assert "0x5eed" in reason and "q:" in low  # честный гейт A6/сид/Q:\Temp


def test_rescue_drop_degenerate_vector_only_no_raster_analog():
    decision, reason = rescue_decision_vector(
        0, 0.0, min_area_fraction=5e-4, globally_dominated=True,
        has_closed_ring=False, unclosed=True, neighbor_info=[])

    assert decision == DECISION_DROP, (decision, reason)
    low = reason.lower()
    assert "drop" in low
    # честно: у растра нет drop/merge, это vector-only advisory, без удаления данных
    assert "растровый аналог отсутствует" in low or "vector-only" in low
    assert "не удаляет" in low or "гейт" in low


def test_rescue_is_dominant_plate_is_keep_donor():
    # сам доминатор (давит соседа) — донор, а не rescue-таргет; даже при малой area
    decision, reason = rescue_decision_vector(
        1, 0.01, min_area_fraction=5e-4, is_dominant=True)
    assert decision == DECISION_KEEP, (decision, reason)
    assert "доминатор" in reason.lower() or "dominant" in reason.lower()


def test_rescue_threshold_derived_from_raster_want_when_no_explicit():
    # без min_area_fraction, но с radius/grid: порог выводится из растрового want;
    # ниже порога + не доминирует -> rescue; выше -> keep.
    thr = raster_want_threshold_fraction(radius_deg=12.0, cols=720, rows=360)
    want = thr["want_fraction"]

    d_small, _ = rescue_decision_vector(
        0, want * 0.1, radius_deg=12.0, cols=720, rows=360,
        globally_dominated=False,
        neighbor_info=[{"plate_id": 1, "eligible_donor": True, "within_reach": True}])
    d_big, _ = rescue_decision_vector(
        0, want * 10.0, radius_deg=12.0, cols=720, rows=360,
        globally_dominated=False)
    assert d_small == DECISION_RESCUE
    assert d_big == DECISION_KEEP

    # совсем без порога и радиуса — честная ошибка входа, а не молчащий дефолт
    try:
        rescue_decision_vector(0, 0.1)
    except ValueError:
        pass
    else:
        raise AssertionError("ожидался ValueError при отсутствии min_area_fraction/radius_deg")


# ───────────────────────── незамкнутые дуги: partial, без фейка ─────────────────────────

def test_unclosed_arcs_surface_in_report_no_exception_no_fake_closure():
    cells, edges = vector_voronoi([(-20.0, -5.0), (20.0, -5.0), (0.0, 25.0)])
    assert edges
    i, j, pts = edges[0]

    # одна открытая planar-дуга (2-точечное ребро) не замыкается в кольцо:
    # vector_plate_areas не падает, complete=False, unclosed по обоим id, remainder;
    # площади замкнутых ячеек сохранены (частичная сумма), фейкового замыкания нет.
    pmap = vector_plate_areas(cells, arcs=[(i, j, pts)])

    assert isinstance(pmap, PlateAreaMap)
    assert pmap.complete is False
    assert i in pmap.unclosed and j in pmap.unclosed, pmap.unclosed
    assert pmap.remainder and pmap.closed_arc_rings == []
    assert pmap.closed_rings == len(cells)
    assert pmap.total and abs(pmap.total - 1.0) < 0.05
    # площади ячеек на месте (не обнулены из-за незамкнутой дуги)
    assert set(pmap.keys()) == set(cells.keys())
    assert all(pmap[k] > 0 for k in cells)


# ───────────────────────── соответствие порогов растровому want ─────────────────────────

def test_raster_want_threshold_matches_derived_units():
    info = raster_want_threshold_fraction(radius_deg=12.0, cols=720, rows=360,
                                         width=360.0, height=180.0)
    # cell=(0.5*0.5)*(pi/2)=pi/8; expected=pi*144/(pi/2)/2 = 144 = r^2;
    # want=max(3*cell~1.18, 0.25*144=36)=36 нормир. ед.; доля 36/64800 ~= 5.56e-4.
    assert abs(info["cell_map_units"] - math.pi / 8.0) < 1e-9
    assert abs(info["expected_map_units"] - 144.0) < 1e-9
    assert abs(info["want_map_units"] - 36.0) < 1e-6
    assert abs(info["want_fraction"] - 5.556e-4) / 5.556e-4 < 0.05
    # 3-клеточный floor как доля сферы 3*pi/(2*720*360) ~= 1.82e-5
    assert abs(info["three_cell_fraction"] - 1.818e-5) / 1.818e-5 < 0.05
    # номинальный кап (1-cos12)/2 ~= 0.0109; want/кап ~= 0.051 (а не 0.25)
    assert abs(info["nominal_cap_fraction"] - 0.01093) < 5e-4
    assert info["want_over_cap_ratio"] is not None
    assert abs(info["want_over_cap_ratio"] - 0.051) < 0.01
    assert any("expected=r^2" in s or "r^2" in s for s in info["correspondence"])

    # грубая синтетическая сетка 72x36: 3-клеточный floor доминирует (крупные ячейки)
    coarse = raster_want_threshold_fraction(radius_deg=12.0, cols=72, rows=36,
                                            width=360.0, height=180.0)
    # cell=25*pi/2~39.27; 3cell~117.8 > 0.25*144=36; want_frac=117.8/64800~1.82e-3
    assert abs(coarse["want_fraction"] - 1.818e-3) / 1.818e-3 < 0.05


# ───────────────────────── parity_report: структура и синтетика ─────────────────────────

def test_parity_report_structure_and_synthetic_probe():
    report = parity_report(cols=72, rows=36)  # лёгкая синтетика, без боевого растра/сети

    # обязательная структура присутствует всегда (векторная часть посчитана)
    for key in ("raster_comparable", "vector_fractions", "raster_fractions",
                "max_area_divergence", "rescue_cases", "decision_matches",
                "decision_mismatches", "divergent_cases", "threshold",
                "remainder", "notes"):
        assert key in report, key

    # векторные доли equal-two ~0.5/0.5, сумма ~1
    vf = report["vector_fractions"].get("equal_two")
    assert vf is not None and set(vf.keys()) == {"0", "1"}
    assert all(0.40 <= v <= 0.60 for v in vf.values()), vf
    assert abs(sum(vf.values()) - 1.0) < 0.05

    # пороги посчитаны и для боевой, и для синтетической сетки
    assert "live_720x360_r12" in report["threshold"]
    assert "synthetic_grid" in report["threshold"]
    assert report["threshold"]["synthetic_grid"]["want_fraction"] > 0

    # аналитическая задокументированная дивергенция доминирования присутствует
    div_cases = report["divergent_cases"]
    assert any("global-weight-dominance" in c.get("case", "") for c in div_cases)
    dom = next(c for c in div_cases if "global-weight-dominance" in c.get("case", ""))
    assert dom["vector_decision"] == DECISION_MERGE
    assert dom.get("bisector_exists") is False
    assert dom.get("spherical_bisector_is_none") is True
    assert "0x5eed" in dom["status"] and "q:" in dom["status"].lower()

    if report["raster_comparable"]:
        # растр изолированно вызвался на синтетических копиях: есть числа и match
        rf = report["raster_fractions"].get("equal_two")
        assert rf is not None and len(rf) == 2
        assert all(0.40 <= x <= 0.60 for x in rf), rf
        assert report["max_area_divergence"] is not None
        assert report["max_area_divergence"] < 0.05, report["max_area_divergence"]
        assert report["rescue_cases"], "ожидаются rescue_cases (vector + isolated raster)"
        # на равных больших половинах rescue no-op и вектор keep -> match
        assert report["decision_matches"] >= 2, report["decision_matches"]
        assert report["decision_mismatches"] == 0
        assert any(c.get("raster_action") == "rescue-noop" for c in report["rescue_cases"])
        assert any(c.get("vector_decision") == DECISION_KEEP for c in report["rescue_cases"])
    else:
        # растр изолированно не вызвался: честная причина, без мока; векторные числа есть
        assert report["raster_comparability_reason"], "ожидается reason при raster_comparable=False"
        assert report["vector_fractions"].get("equal_two")
        assert any("не мока" in n.lower() or "raster_comparable=false" in n.lower()
                   for n in report["notes"])


def test_parity_report_is_pure_no_board_mutation():
    # parity_report не принимает боевых данных и возвращает новый dict; повторный вызов
    # даёт эквивалентную структуру (детерминированно, без состояния/файлов).
    a = parity_report(cols=48, rows=24)
    b = parity_report(cols=48, rows=24)
    assert a["raster_comparable"] == b["raster_comparable"]
    assert a["vector_fractions"] == b["vector_fractions"]
    assert set(a.keys()) == set(b.keys())


if __name__ == "__main__":
    test_vector_plate_areas_two_sites_half_sum()
    test_vector_plate_areas_small_site_gets_small_fraction()
    test_vector_plate_areas_empty_and_missing_are_honest_no_fake_zero()
    test_rescue_keep_above_threshold()
    test_rescue_below_threshold_with_neighbor_is_rescue_candidate()
    test_rescue_global_weight_dominance_bisector_absent_is_merge_candidate()
    test_rescue_drop_degenerate_vector_only_no_raster_analog()
    test_rescue_is_dominant_plate_is_keep_donor()
    test_rescue_threshold_derived_from_raster_want_when_no_explicit()
    test_unclosed_arcs_surface_in_report_no_exception_no_fake_closure()
    test_raster_want_threshold_matches_derived_units()
    test_parity_report_structure_and_synthetic_probe()
    test_parity_report_is_pure_no_board_mutation()
    print("vector_plates_bridge ok")
