"""SVG-просмотрщик карт: маски litoforms, стрелки скоростей плит, автономность."""
import json
import math
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.litoform_view import derive_litoform_masks, plate_motion, render_svg


def _state(ny=6, nx=12):
    def grid(fn):
        return [[fn(j, i) for i in range(nx)] for j in range(ny)]

    return {
        "schema": "planet.state/1", "meta": {"t": 0}, "grid": {"nx": nx, "ny": ny},
        "layers": {
            "static": {
                "elevation_m": {"kind": "scalar", "units": "m",
                                "data": grid(lambda j, i: 2000.0 if i >= nx // 2 else -3000.0)},
                "ocean_mask": {"kind": "mask", "units": "1",
                               "data": grid(lambda j, i: 0 if i >= nx // 2 else 1)},
                "lithosphere.plate_id": {"kind": "mask", "units": "code",
                                         "data": grid(lambda j, i: 1 if (j < ny // 2 and i < nx // 2) else 2)},
                "lithosphere.crust_type": {"kind": "mask", "units": "code",
                                           "data": grid(lambda j, i: 1 if i >= nx // 2 else 0)},
                "lithosphere.province_type": {"kind": "mask", "units": "code",
                                              "data": grid(lambda j, i: 1 if (j, i) == (2, 8) else 0)},
                "lithosphere.fault_id": {"kind": "mask", "units": "code",
                                         "data": grid(lambda j, i: 3 if j == 3 else 0)},
                "lithosphere.plates": {"kind": "table", "units": "1", "data": [
                    {"type": "plate", "plateId": 1, "poleLat": 90.0, "poleLon": 0.0, "omegaDegMy": 0.5},
                    {"type": "plate", "plateId": 2, "poleLat": 90.0, "poleLon": 0.0, "omegaDegMy": 0.1},
                ]},
            },
            "diagnostic": {
                "lithosphere.boundary_type": {"kind": "mask", "units": "code",
                                              "data": grid(lambda j, i: 3 if j == 3 else 0)},
                "lithosphere.crust_age_s": {"kind": "scalar", "units": "s",
                                            "data": grid(lambda j, i: (j + 1) * 31_557_600_000_000_000 // 2)},
            },
        },
        "provenance": {},
    }


def test_masks_come_from_real_fields():
    masks, notes = derive_litoform_masks(_state())
    assert any(any(r) for r in masks["Craton"]), "кратон из province_type"
    assert any(any(r) for r in masks["Fault"]), "разлом из fault_id"
    assert any(any(r) for r in masks["SubductionZone"]), "субдукция из boundary_type"
    assert any(any(r) for r in masks["ContinentalCrust"])
    assert not any(any(r) for r in masks["Volcano"]), "вулканы в state не данных"
    assert notes["Volcano"] == "нет данных в state"
    print("masks ok")


def test_plate_motion_one_million_years():
    arrows = plate_motion(_state(), dt_my=1.0)
    assert len(arrows) == 2, arrows
    by_id = {a["plateId"]: a for a in arrows}
    # Вращение вокруг северного полюса: широта не меняется, смещение по дуге
    # примерно omega * cos(lat). Проверяем это для обеих плит и соотношение.
    for pid, omega in ((1, 0.5), (2, 0.1)):
        a = by_id[pid]
        expected = omega * math.cos(math.radians(a["lat0"]))
        assert abs(a["displacementDeg"] - expected) < 1e-3, (pid, a, expected)
        assert abs(a["lat1"] - a["lat0"]) < 1e-9, "полюс вращения на севере"
    assert by_id[1]["displacementDeg"] > by_id[2]["displacementDeg"], "omega больше — смещение больше"
    print("motion ok")


def test_svg_standalone_with_arrows_and_panels():
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "maps.svg"
        report = render_svg(_state(), out, title="Тест карт")
        svg = out.read_text(encoding="utf-8")
    assert svg.startswith("<svg") and svg.rstrip().endswith("</svg>")
    assert 'marker id="arrow"' in svg and "marker-end" in svg, "стрелки скоростей"
    assert "Рельеф и скорости плит" in svg
    assert "Craton" in svg and "Volcano" in svg, "панель на каждую особенность"
    assert "нет данных в state" in svg
    assert "нет векторной дуги движения" in svg, "граничные/фаултовые панели без векторной дуги не откатываются на растр"
    without_ns = svg.replace('xmlns="http://www.w3.org/2000/svg"', "")
    assert "http://" not in without_ns and "https://" not in without_ns, "файл автономный" 
    assert report["arrows"] == 2, report
    assert "Craton" in report["litoforms_with_data"], report
    assert report["panels"] >= 29, report
    json.dumps(report)
    print("svg ok")


if __name__ == "__main__":
    test_masks_come_from_real_fields()
    test_plate_motion_one_million_years()
    test_svg_standalone_with_arrows_and_panels()
