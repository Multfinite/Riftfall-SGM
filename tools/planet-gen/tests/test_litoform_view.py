"""SVG-просмотрщик карт: маски litoforms, стрелки скоростей плит, автономность."""
import json
import logging
import math
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.litoform_view import LITOFORM_TYPES, _vector_geometry_paths, plate_motion, render_svg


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
    assert "нет векторных записей" in svg
    assert "нет векторной дуги движения" in svg, "граничные/фаултовые панели без векторной дуги не откатываются на растр"
    without_ns = svg.replace('xmlns="http://www.w3.org/2000/svg"', "")
    assert "http://" not in without_ns and "https://" not in without_ns, "файл автономный" 
    assert report["arrows"] == 2, report
    assert report["panels"] >= 29, report
    json.dumps(report)
    print("svg ok")


def test_litoforms_with_data_filters_non_catalog_layers():
    # PlateOutline / внешние helper-слои есть в vectors_by_name, но не в LITOFORM_TYPES
    # и не должны раздувать счётчик панелей.
    assert "PlateOutline" not in LITOFORM_TYPES
    state = _state()
    static = state["layers"]["static"]
    static["lithosphere.vector_features"] = {"kind": "table", "units": "1", "data": [
        {"recordId": "v1", "properties": {"litoform": "Volcano"},
         "geometry": {"type": "Point", "coordinates": [10.0, 10.0]}},
        {"recordId": "h1", "properties": {"litoform": "PlateOutline"},
         "geometry": {"type": "LineString", "coordinates": [[0, 0], [10, 0], [10, 10]]}},
        {"recordId": "h2", "properties": {"litoform": "HelperLayer"},
         "geometry": {"type": "Point", "coordinates": [1.0, 1.0]}},
    ]}
    static["lithosphere.plate_outlines"] = {"kind": "table", "units": "1", "data": [
        {"recordId": "p1", "properties": {"litoform": "PlateOutline"},
         "geometry": {"type": "LineString", "coordinates": [[-10, -10], [0, -10]]}},
    ]}
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "maps.svg"
        report = render_svg(state, out, title="filter")
        svg = out.read_text(encoding="utf-8")
    assert report["litoforms_with_data"] == ["Volcano"]
    assert "PlateOutline" not in report["litoforms_with_data"]
    assert "HelperLayer" not in report["litoforms_with_data"]
    assert report["panels"] >= 29
    # Рендер панели Volcano не затронут; PlateOutline не создаёт отдельной панели каталога.
    assert "Volcano" in svg
    print("litoforms_with_data filter ok")


def test_geometry_collection_recursive_and_unsupported_warning():
    geoms = [
        {"type": "GeometryCollection", "geometries": [
            {"type": "Point", "coordinates": [10.0, 20.0]},
            {"type": "GeometryCollection", "geometries": [
                {"type": "LineString", "coordinates": [[0.0, 0.0], [5.0, 5.0]]},
                {"type": "MadeUpType", "coordinates": [1, 2]},
            ]},
        ]},
    ]
    logger = logging.getLogger("planetgen.litoform_view")
    records = []
    handler = logging.Handler()
    handler.emit = lambda record: records.append(record)
    handler.setLevel(logging.WARNING)
    logger.addHandler(handler)
    old_level = logger.level
    logger.setLevel(logging.WARNING)
    try:
        out = _vector_geometry_paths(geoms, "#123456")
    finally:
        logger.removeHandler(handler)
        logger.setLevel(old_level)
    # Поддерживаемые примитивы раскрыты.
    assert any("<circle" in s for s in out)
    assert any("<path" in s and 'fill="none"' in s for s in out)
    # Неподдерживаемый тип не роняет рендер и логируется warning.
    warnings = [r for r in records if r.levelno >= logging.WARNING]
    assert warnings, "ожидался warning для неподдерживаемого типа"
    assert any("MadeUpType" in r.getMessage() for r in warnings)
    print("geometry collection ok")


class _BrokenAfterFirst:
    """Итератор, который отдаёт одну валидную запись и затем падает."""

    def __iter__(self):
        yield {"recordId": "ok1", "properties": {"litoform": "Volcano"},
               "geometry": {"type": "Point", "coordinates": [10.0, 10.0]}}
        raise RuntimeError("boom in vector_features data")


def test_partial_read_keeps_loaded_vectors_and_warns():
    state = _state()
    static = state["layers"]["static"]
    # Первый источник (vector_features) частично читается, затем ломается.
    static["lithosphere.vector_features"] = {"kind": "table", "units": "1", "data": _BrokenAfterFirst()}
    # Второй источник должен быть прочитан несмотря на ошибку в первом.
    static["lithosphere.plate_outlines"] = {"kind": "table", "units": "1", "data": [
        {"recordId": "p2", "properties": {"litoform": "PlateOutline"},
         "geometry": {"type": "LineString", "coordinates": [[-10, -10], [0, -10]]}},
    ]}

    logger = logging.getLogger("planetgen.litoform_view")
    records = []
    handler = logging.Handler()
    handler.emit = lambda record: records.append(record)
    handler.setLevel(logging.WARNING)
    logger.addHandler(handler)
    old_level = logger.level
    logger.setLevel(logging.WARNING)
    try:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "maps.svg"
            report = render_svg(state, out, title="partial")
            svg = out.read_text(encoding="utf-8")
    finally:
        logger.removeHandler(handler)
        logger.setLevel(old_level)

    # Частичный результат сохранён: Volcano из первого источника попал в отчёт.
    assert "Volcano" in report["litoforms_with_data"]
    # PlateOutline (внешний слой) не в счётчике, но и не должен ломать рендер.
    assert "PlateOutline" not in report["litoforms_with_data"]
    assert report["panels"] >= 29
    assert svg.startswith("<svg")
    warnings = [r for r in records if r.levelno >= logging.WARNING]
    assert warnings
    assert any("retaining partially loaded vector features" in r.getMessage() for r in warnings)
    # exc_info должен быть зафиксирован (не молча).
    assert any(r.exc_info for r in warnings)
    print("partial read ok")


if __name__ == "__main__":
    test_plate_motion_one_million_years()
    test_svg_standalone_with_arrows_and_panels()
    test_litoforms_with_data_filters_non_catalog_layers()
    test_geometry_collection_recursive_and_unsupported_warning()
    test_partial_read_keeps_loaded_vectors_and_warns()
