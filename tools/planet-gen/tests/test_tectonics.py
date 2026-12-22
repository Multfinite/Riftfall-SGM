"""Тектоника во времени: шаги вперёд, чекпойнты, возобновление, история плит."""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.plates import build_plates
from planetgen.tectonics import (
    advance_plates, export_plate_history, latest_snapshot, run_steps,
)

WIDTH, HEIGHT = 360.0, 180.0
GRID = (90, 45)


def _plates(seed=11, count=8):
    return build_plates(seed, WIDTH, HEIGHT, count, "pcg32", grid=GRID,
                        points_range=(12, 40))


def test_advance_moves_plates_but_keeps_count():
    plates = _plates()
    moved = advance_plates(plates, 5.0, width=WIDTH, height=HEIGHT)
    assert len(moved) == len(plates)
    changed = sum(1 for a, b in zip(plates, moved) if abs(a.seed_point[0] - b.seed_point[0]) > 1e-9
                  or abs(a.seed_point[1] - b.seed_point[1]) > 1e-9)
    assert changed == len(plates), "все плиты сдвинулись"
    assert all(sum(p.area_value for p in moved) > 0 for _ in [0])
    # покрытие сохраняется: сумма площадей ≈ карта
    total = sum(p.area() for p in moved) / (WIDTH * HEIGHT)
    assert abs(total - 1.0) < 5e-3, total
    print("advance ok")


def test_steps_snapshots_and_resume():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        run = run_steps(_plates(), 3, 5.0, td / "run", grid=GRID, width=WIDTH,
                        height=HEIGHT, points_range=(12, 40))
        assert run["t_my"] == 15.0, run["t_my"]
        files = sorted((td / "run").glob("tectonic-step-*.json"))
        assert len(files) == 4, [f.name for f in files]  # t=0 + 3 шага
        latest = latest_snapshot(td / "run")
        assert latest is not None and latest[1] == 15.0
        # возобновление: продолжаем с 15 до 25
        resumed = run_steps(latest[0], 2, 5.0, td / "run2", resume_dir=td / "run",
                            grid=GRID, width=WIDTH, height=HEIGHT, points_range=(12, 40))
        assert resumed["t_my"] == 25.0, resumed["t_my"]
        assert resumed["summary"]["resumedFrom"], "источник возобновления записан"
        assert latest_snapshot(td / "run2")[1] == 25.0
        # детерминизм: тот же вход и шаги -> те же зёрна
        again = run_steps(_plates(), 3, 5.0, None, grid=GRID, width=WIDTH,
                          height=HEIGHT, points_range=(12, 40), export_history=False)
        first = run_steps(_plates(), 3, 5.0, None, grid=GRID, width=WIDTH,
                          height=HEIGHT, points_range=(12, 40), export_history=False)
        assert [p.seed_point for p in again["plates"]] == [p.seed_point for p in first["plates"]]
    print("steps ok")


def test_plate_history_export_is_valid_resource():
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "ph"
        frames = [
            {"t_my": 0.0, "plates": [{"id": "plate-1", "lon": 0.0, "lat": 0.0}]},
            {"t_my": 5.0, "plates": [{"id": "plate-1", "lon": 1.0, "lat": 0.0}]},
            {"t_my": 10.0, "plates": [{"id": "plate-1", "lon": 2.0, "lat": 0.0}]},
        ]
        report = export_plate_history(out, frames, world_id="test")
        manifest = json.loads((out / "manifest.json").read_text(encoding="utf-8"))
        assert manifest["schema"] == "planet.plate-history/1"
        assert manifest["mode"] == "linear" and report["frameCount"] == 3
        times = [f["t_s"] for f in manifest["frames"]]
        assert times == sorted(times) and len(set(times)) == 3, times
        frame = json.loads((out / manifest["frames"][1]["file"]).read_text(encoding="utf-8"))
        assert frame["t_s"] == times[1] and frame["plates"][0]["lon"] == 1.0
    print("history ok")


def _two_plates(omega_a, omega_b, crust_a="continental", crust_b="continental"):
    from planetgen.plates import Plate
    return [
        Plate(plate_id=1, seed_point=(90.0, 90.0), crust=crust_a, pole_lat=90.0,
              pole_lon=0.0, omega_deg_my=omega_a, radius_deg=40.0, weight=1.0),
        Plate(plate_id=2, seed_point=(270.0, 90.0), crust=crust_b, pole_lat=90.0,
              pole_lon=0.0, omega_deg_my=omega_b, radius_deg=40.0, weight=1.0),
    ]


def _labels(rows=8, cols=16):
    return [[1 if i < cols // 2 else 2 for i in range(cols)] for _ in range(rows)]


def test_crust_budget_by_style_and_closure():
    from planetgen.tectonics import classify_boundaries, crust_budget, to_snapshot
    grid = (16, 8)  # совпадает с _labels(rows=8, cols=16)
    # субдукция (одна плита океаническая) -> площадь изымается
    subd = classify_boundaries(_two_plates(0.5, 0.0, crust_a="oceanic"), _labels())
    budget = crust_budget(subd, grid)
    assert budget["consumedArea"] > 0, budget
    assert budget["createdArea"] == 0 and budget["thickenedArea"] == 0, budget
    assert "subduction" in budget["perStyle"], budget["perStyle"]
    # коллизия (обе континентальные) -> площадь утолщается
    coll = classify_boundaries(_two_plates(0.5, 0.0), _labels())
    assert crust_budget(coll, grid)["thickenedArea"] > 0
    # дивергенция -> площадь создаётся
    div = classify_boundaries(_two_plates(-0.5, 0.0), _labels())
    assert crust_budget(div, grid)["createdArea"] > 0
    # трансформный сдвиг -> площадь не меняется
    same = classify_boundaries(_two_plates(0.5, 0.5), _labels())
    flat = crust_budget(same, grid)
    assert flat["createdArea"] == flat["consumedArea"] == flat["thickenedArea"] == 0.0
    # замыкание: netArea == createdArea - consumedArea - thickenedArea, в т.ч. в снимке
    for rec in (subd, coll, div, same):
        budget = crust_budget(rec, grid)
        expected = budget["createdArea"] - budget["consumedArea"] - budget["thickenedArea"]
        assert abs(budget["netArea"] - expected) < 1e-9, budget
        snap = to_snapshot(_two_plates(0.5, 0.0), 0.0, grid, rec)
        b = snap["crustBudget"]
        assert abs(b["netArea"] - (b["createdArea"] - b["consumedArea"] - b["thickenedArea"])) < 1e-9
        assert b["units"] == "deg2"
    print("crust budget ok")


def test_boundary_pairs_are_0based_attributed():
    """Рёбра покрытия 0-based: plateA/plateB в границах шага - позиции плит."""
    from planetgen.tectonics import classify_boundaries_vector
    plates = _plates()
    recs = classify_boundaries_vector(plates, width=WIDTH, height=HEIGHT, grid=GRID)
    assert recs, "границы есть"
    ids = {r["plateA"] for r in recs} | {r["plateB"] for r in recs}
    # все индексы - позиции существующих плит (0..n-1), без сдвига на plate_id
    assert ids <= set(range(len(plates))), (sorted(ids), len(plates))
    assert min(ids) == 0, "пара с индексом 0 не потеряна"
    assert all(r["plateA"] < r["plateB"] for r in recs)
    print("boundary pairs ok")


def test_checkpoints_after_t0_have_boundaries():
    """B1-регрессия: каждый tectonic-step, включая после t0, имеет границы и бюджет."""
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "run"
        run_steps(_plates(), 2, 5.0, out, grid=GRID, width=WIDTH, height=HEIGHT,
                  export_history=False)
        snaps = sorted(out.glob("tectonic-step-*.json"))
        assert len(snaps) == 3, [s_.name for s_ in snaps]
        for snap_path in snaps:
            doc = json.loads(snap_path.read_text(encoding="utf-8"))
            assert doc["boundaries"], snap_path.name
            assert doc["boundarySummary"]["total"] > 0, snap_path.name
            budget = doc["crustBudget"]
            assert (budget["createdArea"] + budget["consumedArea"]
                    + budget["thickenedArea"]) > 0, snap_path.name
    print("checkpoint boundaries ok")


def test_plate_history_frames_include_boundaries():
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "run"
        run = run_steps(_plates(), 2, 5.0, out, grid=GRID, width=WIDTH, height=HEIGHT,
                        points_range=(12, 40), export_history=True)
        manifest = json.loads((out / "plate-history" / "manifest.json").read_text(encoding="utf-8"))
        assert manifest["frames"], manifest
        total = 0
        for entry in manifest["frames"]:
            frame = json.loads((out / "plate-history" / entry["file"]).read_text(encoding="utf-8"))
            assert "plates" in frame and "boundaries" in frame, entry
            for rec in frame["boundaries"]:
                assert set(rec) == {"plateA", "plateB", "kind", "style", "relativeDegMy"}, rec
            total += len(frame["boundaries"])
        assert total > 0, "при нескольких плитах у кадров есть границы"
        # бюджет последнего шага есть в сводке и замыкается
        budget = run["summary"]["crustBudget"]
        assert abs(budget["netArea"] - (budget["createdArea"] - budget["consumedArea"]
                                        - budget["thickenedArea"])) < 1e-9, budget
    print("history boundaries ok")


def test_boundary_classification():
    from planetgen.tectonics import boundary_summary, classify_boundaries
    # A движется на восток (к B) -> конвергенция; обе континентальные -> коллизия
    converged = classify_boundaries(_two_plates(0.5, 0.0), _labels())
    kinds = {r["kind"] for r in converged}
    assert kinds == {"convergent"}, converged[:2]
    assert all(r["style"] == "collision" for r in converged)
    # одна океаническая -> субдукция
    subd = classify_boundaries(_two_plates(0.5, 0.0, crust_a="oceanic"), _labels())
    assert all(r["style"] == "subduction" for r in subd)
    # A движется на запад (от B) -> дивергенция/спрединг
    diverged = classify_boundaries(_two_plates(-0.5, 0.0), _labels())
    assert {r["kind"] for r in diverged} == {"divergent"}, diverged[:2]
    assert all(r["style"] == "spreading" for r in diverged)
    # одинаковая скорость -> относительного движения нет -> трансформ
    same = classify_boundaries(_two_plates(0.5, 0.5), _labels())
    assert {r["kind"] for r in same} == {"transform"}, same[:2]
    summary = boundary_summary(converged)
    assert summary["kinds"].get("convergent") == len(converged)
    assert summary["total"] == len(converged)
    print("boundaries ok")



if __name__ == "__main__":
    test_advance_moves_plates_but_keeps_count()
    test_steps_snapshots_and_resume()
    test_plate_history_export_is_valid_resource()
    test_crust_budget_by_style_and_closure()
    test_boundary_pairs_are_0based_attributed()
    test_checkpoints_after_t0_have_boundaries()
    test_plate_history_frames_include_boundaries()
    test_boundary_classification()
