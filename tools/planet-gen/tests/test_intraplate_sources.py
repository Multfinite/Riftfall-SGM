"""B4 offline ETL внутриплитных векторных источников (intraplate_sources).

Синтетические маски: point id-коды -> MultiPoint/Point с центрами и provenance,
area -> Polygon/MultiPolygon через offline-конвертеры vector_features, отдельный
basin-вход, честные пропуски тонких линий-дуг, реестр B4 и чистота (без IO/state).
"""
import ast
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import vector_features as vf
from planetgen import intraplate_sources as etl

NY, NX = 16, 32
TOKEN = "etl:mask-vectorize@1.0.0"


# ───────────────────────────── синтетические сетки ─────────────────────────────

def zeros(ny=NY, nx=NX):
    return [[0] * nx for _ in range(ny)]


def ellipse_grid(ny=NY, nx=NX, cy=8, cx=16, ry=4.5, rx=9.0):
    """Крупная связная площадная маска (неровные края уверенно контурятся)."""
    g = zeros(ny, nx)
    for j in range(ny):
        for i in range(nx):
            if ((j - cy) / ry) ** 2 + ((i - cx) / rx) ** 2 <= 1.0:
                g[j][i] = 1
    return g


def point_grid(codes, ny=NY, nx=NX):
    """codes: dict {(j, i): id_code}."""
    g = zeros(ny, nx)
    for (j, i), code in codes.items():
        g[j][i] = code
    return g


def thin_line_grid(ny=NY, nx=NX):
    """1-клеточная горизонтальная линия (прокси slab_edge / island_arc legacy)."""
    g = zeros(ny, nx)
    for i in range(4, 21):
        g[8][i] = 1
    return g


def _assert_provenance(rec):
    assert etl.ETL_PROVENANCE == TOKEN
    assert rec["source"] == TOKEN
    assert rec["producer"] == TOKEN
    assert rec["provenance"] == TOKEN
    assert rec["properties"]["provenance"] == TOKEN
    assert rec["properties"]["etlVersion"] == etl.ETL_VERSION == "1.0.0"
    assert rec["recordSchema"] == vf.VECTOR_RECORD_SCHEMA == "planet.geology/vector-feature/1"
    assert rec["type"] == etl.ETL_RECORD_TYPE == "lithosphere_feature"
    assert rec["properties"]["sourceMask"] == rec["properties"]["fieldId"]


# ───────────────────────────── point ─────────────────────────────

def test_point_id_codes_to_multipoint_centers():
    g = point_grid({(2, 3): 5, (9, 20): 7})
    rec = etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", g, NY, NX,
        litoform="Volcano", mode="point", record_id="feat:volcano_id")

    assert rec is not None
    geom = rec["geometry"]
    assert geom["type"] == "MultiPoint"
    assert len(geom["coordinates"]) == 2
    # центр клетки (j=2,i=3): lon=-180+360*3.5/32=-140.625, lat=90-180*2.5/16=61.875
    assert geom["coordinates"][0] == [-140.625, 61.875]
    assert rec["properties"]["ids"] == [5, 7]          # id-коды по порядку строк
    assert rec["properties"]["litoform"] == "Volcano"
    assert rec["properties"]["geometryKind"] == "point"
    assert rec["recordId"] == "feat:volcano_id"
    _assert_provenance(rec)

    # чистая функция: детерминированный повтор
    again = etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", g, NY, NX,
        litoform="Volcano", mode="point", record_id="feat:volcano_id")
    assert again["geometry"] == geom


def test_single_point_is_point_type():
    g = point_grid({(5, 10): 3})
    rec = etl.vectorize_intraplate_mask(
        "lithosphere.seamount_id", g, NY, NX,
        litoform="Seamount", mode="point", record_id="feat:seamount_id")
    assert rec is not None
    assert rec["geometry"]["type"] == "Point"
    assert rec["properties"]["ids"] == [3]
    _assert_provenance(rec)


# ───────────────────────────── area / basin ─────────────────────────────

def test_area_mask_to_polygon_record():
    g = ellipse_grid()
    rec = etl.vectorize_intraplate_mask(
        "lithosphere.large_igneous_province_id", g, NY, NX,
        litoform="LargeIgneousProvince", mode="polygon",
        record_id="feat:large_igneous_province_id")

    assert rec is not None
    assert rec["geometry"]["type"] in ("Polygon", "MultiPolygon")
    assert rec["geometry"]["coordinates"]
    assert rec["featureType"] in ("Polygon", "MultiPolygon")
    assert rec["properties"]["litoform"] == "LargeIgneousProvince"
    assert rec["properties"]["fieldId"] == "lithosphere.large_igneous_province_id"
    assert rec["properties"]["geometryKind"] == "polygon"
    assert rec["recordId"] == "feat:large_igneous_province_id"
    _assert_provenance(rec)


def test_basin_separate_hydro_input():
    basin = ellipse_grid()
    rec = etl.vectorize_basin_mask(basin, NY, NX)
    assert rec is not None
    assert rec["properties"]["litoform"] == "Basin"
    assert rec["properties"]["fieldId"] == "lithosphere.basin_id"
    assert rec["recordId"] == "feat:basin"
    assert rec["geometry"]["type"] in ("Polygon", "MultiPolygon")
    _assert_provenance(rec)

    # card-обёртка {"data": [...]} тоже принимается
    rec_card = etl.vectorize_basin_mask({"data": ellipse_grid()}, NY, NX)
    assert rec_card is not None and rec_card["recordId"] == "feat:basin"


# ───────────────────────────── batch report ─────────────────────────────

def test_batch_etl_records_skips_not_supplied_and_provenance():
    features = {
        "lithosphere.volcano_id": {"data": point_grid({(2, 3): 5, (9, 20): 7})},
        "lithosphere.large_igneous_province_id": {"data": ellipse_grid()},
        "lithosphere.seamount_id": point_grid({(5, 10): 3}),   # сырой list, не card
        "lithosphere.ophiolite_id": {"data": zeros()},          # пустая маска
        "lithosphere.slab_edge": {"data": thin_line_grid()},    # тонкая линия -> B4b centerline
    }

    # предусловие: 1-клеточная линия не контурится в площадь, но B4b-конвертер
    # осевых линий mask_grid_to_lines строит по ней LineString (закрытие остатка B4).
    assert vf.mask_grid_to_geometry(thin_line_grid(), NY, NX) is None
    assert vf.mask_grid_to_lines(thin_line_grid(), NY, NX) is not None

    report = etl.run_intraplate_etl(features, NY, NX)

    assert report["provenance"] == TOKEN
    assert report["version"] == "1.0.0"
    assert report["recordSchema"] == vf.VECTOR_RECORD_SCHEMA
    assert report["recordType"] == "lithosphere_feature"
    assert len(report["supported"]) == 17
    assert "lithosphere.transform_boundary" in report["outOfB4Scope"]
    assert "lithosphere.subduction_line" in report["outOfB4Scope"]

    by_field = {r["properties"]["fieldId"]: r for r in report["records"]}
    assert {"lithosphere.volcano_id",
            "lithosphere.large_igneous_province_id",
            "lithosphere.seamount_id",
            "lithosphere.slab_edge"} <= set(by_field)
    # пустая маска не даёт записи; тонкая линия slab_edge теперь векторизуется
    # B4b в осевую LineString (geometryKind line), а не пропускается как остаток.
    assert "lithosphere.ophiolite_id" not in by_field
    assert "lithosphere.slab_edge" in by_field
    slab_rec = by_field["lithosphere.slab_edge"]
    assert slab_rec["geometry"]["type"] in ("LineString", "MultiLineString")
    assert slab_rec["geometry"]["coordinates"]
    assert slab_rec["featureType"] in ("LineString", "MultiLineString")
    assert slab_rec["properties"]["geometryKind"] == "line"
    assert slab_rec["properties"]["litoform"] == "SlabEdge"
    assert slab_rec["properties"]["sourceMask"] == "lithosphere.slab_edge"
    assert slab_rec["recordId"] == "feat:slab_edge"
    _assert_provenance(slab_rec)
    for rec in report["records"]:
        _assert_provenance(rec)

    skipped = {s["fieldId"]: s for s in report["skipped"]}
    assert "lithosphere.ophiolite_id" in skipped
    assert "empty" in skipped["lithosphere.ophiolite_id"]["reason"].lower()
    # slab_edge с непустой тонкой линией больше не в skip: для неё построена ось.
    assert "lithosphere.slab_edge" not in skipped

    not_supplied = {s["fieldId"]: s for s in report["notSupplied"]}
    # basin не передан (отдельный hydro вход) и отсутствующие в features поля — явные notSupplied
    assert "lithosphere.basin_id" in not_supplied
    assert "lithosphere.pluton_id" in not_supplied
    assert "basin_grid" in not_supplied["lithosphere.basin_id"]["reason"] or \
           "hydro" in not_supplied["lithosphere.basin_id"]["reason"].lower()

    # list-обёртка возвращает только records (basin без basin_grid не обрабатывается);
    # записи: volcano, LIP, seamount + B4b-ось slab_edge = 4.
    lst = etl.vectorize_intraplate_features(features, NY, NX)
    assert isinstance(lst, list) and len(lst) == len(report["records"]) == 4
    assert all(isinstance(r, dict) and r.get("geometry") for r in lst)


def test_batch_includes_basin_when_supplied():
    features = {
        "lithosphere.volcano_id": {"data": point_grid({(2, 3): 5})},
    }
    report = etl.run_intraplate_etl(features, NY, NX, basin_grid=ellipse_grid())
    by_field = {r["properties"]["fieldId"]: r for r in report["records"]}
    assert "lithosphere.basin_id" in by_field
    basin = by_field["lithosphere.basin_id"]
    assert basin["properties"]["litoform"] == "Basin"
    assert basin["recordId"] == "feat:basin"
    _assert_provenance(basin)
    not_supplied = {s["fieldId"] for s in report["notSupplied"]}
    assert "lithosphere.basin_id" not in not_supplied


def test_empty_and_missing_inputs_are_safe():
    # пустой features и не переданный basin -> отчёт без записей, но без ошибок
    report = etl.run_intraplate_etl({}, NY, NX)
    assert report["records"] == []
    assert report["skipped"] == []
    assert len(report["notSupplied"]) == 17  # все 14 источников не получили вход
    assert report["provenance"] == TOKEN

    # None/неизвестный тип сетки -> None (нет геометрии), а не исключение
    assert etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", None, NY, NX,
        litoform="Volcano", mode="point") is None
    assert etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", {"no_data": True}, NY, NX,
        litoform="Volcano", mode="point") is None
    assert etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", zeros(), NY, NX,
        litoform="Volcano", mode="point") is None


# ───────────────────────────── B4b: line/ribbon фринжи ─────────────────────────────

def test_b4b_thin_fringe_line_fallback_records():
    """1-клеточная линейная маска (slab_edge) -> непустой LineString/MultiLineString.

    Та же ETL-миграция с provenance etl:mask-vectorize, geometryKind line,
    sourceMask/fieldId и корректным litoform; работают и batch-фолбэк, и явный
    line-вход, и вертикальная линия.
    """
    g = thin_line_grid()  # горизонтальный ряд True, row 8, cols 4..20
    assert vf.mask_grid_to_geometry(g, NY, NX) is None      # площади нет
    assert vf.mask_grid_to_lines(g, NY, NX) is not None    # ось строится

    # 1) batch ETL: полигонный конвертер вернул None -> centerline-фолбэк
    report = etl.run_intraplate_etl({"lithosphere.slab_edge": {"data": g}}, NY, NX)
    by_field = {r["properties"]["fieldId"]: r for r in report["records"]}
    assert "lithosphere.slab_edge" in by_field
    rec = by_field["lithosphere.slab_edge"]
    assert rec["geometry"]["type"] in ("LineString", "MultiLineString")
    assert rec["geometry"]["coordinates"]
    assert rec["featureType"] in ("LineString", "MultiLineString")
    assert rec["properties"]["geometryKind"] == "line"
    assert rec["properties"]["fieldId"] == "lithosphere.slab_edge"
    assert rec["properties"]["sourceMask"] == "lithosphere.slab_edge"
    assert rec["properties"]["litoform"] == "SlabEdge"
    assert rec["recordId"] == "feat:slab_edge"
    _assert_provenance(rec)
    assert all(s["fieldId"] != "lithosphere.slab_edge" for s in report["skipped"])

    # 2) вертикальный ряд True тоже даёт линию через явный line-вход
    gv = zeros()
    for j in range(3, 12):
        gv[j][15] = 1
    rec_v = etl.vectorize_intraplate_line(
        "lithosphere.slab_edge", gv, NY, NX,
        litoform="SlabEdge", record_id="feat:slab_edge")
    assert rec_v is not None
    assert rec_v["geometry"]["type"] in ("LineString", "MultiLineString")
    assert rec_v["properties"]["geometryKind"] == "line"
    assert rec_v["properties"]["litoform"] == "SlabEdge"
    _assert_provenance(rec_v)

    # 3) явный mode="line" для другой верхнеплитной дуги (island_arc)
    rec_arc = etl.vectorize_intraplate_mask(
        "lithosphere.island_arc_id", thin_line_grid(), NY, NX,
        litoform="IslandArc", mode="line", record_id="feat:island_arc_id")
    assert rec_arc is not None
    assert rec_arc["geometry"]["type"] in ("LineString", "MultiLineString")
    assert rec_arc["properties"]["geometryKind"] == "line"
    assert rec_arc["properties"]["litoform"] == "IslandArc"
    assert rec_arc["recordId"] == "feat:island_arc_id"
    _assert_provenance(rec_arc)


def test_b4b_area_not_degraded_to_line_and_points_stay_points():
    """Площадная маска остаётся полигоном (фолбэк не срабатывает), точечная — точками."""
    area = ellipse_grid()
    poly = etl.vectorize_intraplate_mask(
        "lithosphere.large_igneous_province_id", area, NY, NX,
        litoform="LargeIgneousProvince", mode="polygon",
        record_id="feat:large_igneous_province_id")
    assert poly is not None
    assert poly["geometry"]["type"] in ("Polygon", "MultiPolygon")
    assert poly["properties"]["geometryKind"] == "polygon"
    _assert_provenance(poly)

    pts = etl.vectorize_intraplate_mask(
        "lithosphere.volcano_id", point_grid({(2, 3): 5, (9, 20): 7}), NY, NX,
        litoform="Volcano", mode="point", record_id="feat:volcano_id")
    assert pts is not None
    assert pts["geometry"]["type"] == "MultiPoint"
    assert pts["properties"]["geometryKind"] == "point"
    _assert_provenance(pts)


def test_b4b_motion_arc_names_skipped_euler_engine():
    """Движковые Эйлеровы дуги не дублируются растровой линией: skip с явной причиной.

    И одновременно верхнеплитные фринжи (slab_edge/island_arc/ophiolite/...) НЕ
    считаются движковыми дугами — это разрешённый B4b line-фолбэк.
    """
    motion_features = {
        "lithosphere.subduction_line": {"data": thin_line_grid()},
        "lithosphere.mid_ocean_ridge": {"data": thin_line_grid()},
        "lithosphere.transform_boundary": {"data": thin_line_grid()},
    }
    report = etl.run_intraplate_etl(motion_features, NY, NX)
    by_field = {r["properties"]["fieldId"]: r for r in report["records"]}
    skipped = {s["fieldId"]: s for s in report["skipped"]}
    for fid in motion_features:
        assert fid not in by_field
        assert fid in skipped
        assert "motion arc, use Euler engine" in skipped[fid]["reason"]

    # прямой line-вызов для движковой дуги тоже отказывает (None), без исключения
    assert etl.vectorize_intraplate_line(
        "lithosphere.subduction_line", thin_line_grid(), NY, NX,
        litoform="SubductionZone", record_id="feat:subduction_line") is None

    # верхнеплитные/внутриплитные фринжи НЕ матчатся как движковые дуги
    for fid in ("lithosphere.slab_edge", "lithosphere.island_arc_id",
                "lithosphere.ophiolite_id", "lithosphere.passive_margin",
                "lithosphere.transitional_crust", "lithosphere.pluton_id",
                "lithosphere.terrane_id"):
        assert etl._motion_arc_match(fid) is None, fid

    # а канонические движковые имена — матчатся
    for fid in ("lithosphere.subduction_line", "lithosphere.mid_ocean_ridge",
                "lithosphere.continental_rift", "lithosphere.suture_line",
                "lithosphere.fracture_zone_line", "lithosphere.transform_boundary"):
        assert etl._motion_arc_match(fid) is not None, fid


def test_b4b_isolated_cells_and_empty_honest_skip():
    """Одиночные клетки без соседних пар (нет ни полигона, ни линии) и пустая маска.

    Честный skip 'no polygon and no line geometry' / empty, без выдумывания
    геометрии и без исключения.
    """
    isolated = point_grid({(5, 10): 1})  # одна активная клетка, соседей нет
    assert vf.mask_grid_to_geometry(isolated, NY, NX) is None
    assert vf.mask_grid_to_lines(isolated, NY, NX) is None

    # прямой polygon-вызов с разрешённым line-фолбэком: оба конвертера None -> None
    rec = etl.vectorize_intraplate_mask(
        "lithosphere.pluton_id", isolated, NY, NX,
        litoform="Pluton", mode="polygon", record_id="feat:pluton_id")
    assert rec is None

    # batch: честный skip с причиной "no polygon and no line geometry"
    report = etl.run_intraplate_etl(
        {"lithosphere.pluton_id": {"data": isolated}}, NY, NX)
    assert "lithosphere.pluton_id" not in {
        r["properties"]["fieldId"] for r in report["records"]}
    skipped = {s["fieldId"]: s for s in report["skipped"]}
    assert "lithosphere.pluton_id" in skipped
    assert "no polygon and no line geometry" in \
        skipped["lithosphere.pluton_id"]["reason"].lower()

    # пустая фринж-маска -> empty skip, без записей и исключений
    rep0 = etl.run_intraplate_etl(
        {"lithosphere.slab_edge": {"data": zeros()}}, NY, NX)
    assert rep0["records"] == []
    sk0 = {s["fieldId"]: s for s in rep0["skipped"]}
    assert "lithosphere.slab_edge" in sk0
    assert "empty" in sk0["lithosphere.slab_edge"]["reason"].lower()


# ───────────────────────────── реестр B4 ─────────────────────────────

def test_registry_b4_scope_and_spec_consistency():
    srcs = etl.INTRAPLATE_SOURCES
    assert len(srcs) == 17
    fids = [s["fieldId"] for s in srcs]
    expected = {
        "lithosphere.volcano_id",
        "lithosphere.large_igneous_province_id",
        "lithosphere.hot_spot_id",
        "lithosphere.seamount_id",
        "lithosphere.pluton_id",
        "lithosphere.ophiolite_id",
        "lithosphere.island_arc_id",
        "lithosphere.slab_edge",
        "lithosphere.terrane_id",
        "lithosphere.extended_continental_crust",
        "lithosphere.transitional_crust",
        "lithosphere.passive_margin",
        "lithosphere.basin_id",
        "lithosphere.craton_province_id",
        "lithosphere.fault_mask",
        "lithosphere.coastline",
        "lithosphere.isochron",
    }
    assert set(fids) == expected
    assert len(set(fids)) == 17
    rids = [s["recordId"] for s in srcs]
    assert len(set(rids)) == 17

    for s in srcs:
        assert s["mode"] in ("point", "polygon", "line")
        assert s["litoform"]
        if s["source"] == "features":
            assert s["fieldId"] in vf.FEATURE_VECTOR_SPEC
            lito, kind = vf.FEATURE_VECTOR_SPEC[s["fieldId"]]
            assert s["litoform"] == lito
            assert s["mode"] == kind  # point/polygon метод совпадает со спецификацией
        else:
            assert s["fieldId"] == "lithosphere.basin_id"
            assert s["litoform"] == "Basin"
            assert s["mode"] == "polygon"

    # межплитные дуги/фаулты движения и line-типы не в intraplate-реестре B4
    for f in ("lithosphere.transform_boundary", "lithosphere.subduction_line",
              "lithosphere.mid_ocean_ridge", "lithosphere.fracture_zone_line",
              "lithosphere.suture_line", "lithosphere.continental_rift"):
        assert f not in fids
    assert "lithosphere.transform_boundary" in etl.OUT_OF_B4_SCOPE
    assert "lithosphere.subduction_line" in etl.OUT_OF_B4_SCOPE


def test_fault_mask_record_identity_intentional_link():
    """Аудит #4: fault_mask (ETL-вход) намеренно мапится на recordId feat:fault_id.

    fieldId = lithosphere.fault_mask — маска offline ETL (переименована из
    lithosphere.fault_id, коммит 19e08b5), чтобы spread features в
    state_export.build_geology_scaffold не затирал каноническое поле
    lithosphere.fault_id (cache=derived-regenerable,
    derivedFrom=lithosphere.vector_features, state_export.py:1160-1163).
    recordId = feat:fault_id — идентичность Fault-записи привязана к каноническому
    fault-полю (litoform Fault target = lithosphere.fault_id, dedup vector_features).
    Это НЕ смена id и НЕ feat:fault_mask.
    """
    srcs = etl.INTRAPLATE_SOURCES
    by_field = {s["fieldId"]: s for s in srcs}
    assert "lithosphere.fault_mask" in by_field
    fm = by_field["lithosphere.fault_mask"]
    assert fm["fieldId"] == "lithosphere.fault_mask"
    assert fm["recordId"] == "feat:fault_id"
    assert fm["recordId"] != "feat:fault_mask"
    assert fm["litoform"] == "Fault"
    assert fm["mode"] == "line"
    assert fm["source"] == "features"

    # Явное отсутствие ошибочного recordId и сохранение уникальности (17).
    rids = [s["recordId"] for s in srcs]
    assert "feat:fault_mask" not in rids
    assert len(rids) == 17
    assert len(set(rids)) == 17

    # Каноническое fault_id остаётся derived-regenerable из vector_features
    # (state_export.py), а не затирается маской.
    se_path = Path(__file__).resolve().parents[1] / "planetgen" / "state_export.py"
    se_src = se_path.read_text(encoding="utf-8")
    assert "derived-regenerable" in se_src
    assert "lithosphere.vector_features" in se_src
    assert "lithosphere.fault_id" in se_src
    # Явная связка: fault_id выводится из vector_features как derived-regenerable.
    assert "fault_id" in se_src and "derivedFrom" in se_src


# ───────────────────────────── чистота / зона ─────────────────────────────

def test_module_is_pure_offline_no_io_no_forbidden_imports():
    src_path = Path(__file__).resolve().parents[1] / "planetgen" / "intraplate_sources.py"
    tree = ast.parse(src_path.read_text(encoding="utf-8"))

    allowed_roots = {"__future__", "vector_features"}
    forbidden_zone = {
        "state_export", "vector_voronoi", "litoform_view", "tectonics",
        "plates", "field", "world_sim", "subprocess", "socket", "requests",
        "urllib", "http", "pathlib", "os", "sys",
    }
    imported = set()

    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for a in node.names:
                root = a.name.split(".")[0]
                imported.add(root)
                assert root not in forbidden_zone, f"forbidden import: {a.name}"
        elif isinstance(node, ast.ImportFrom):
            if node.level and node.level > 0:
                if node.module:
                    imported.add(node.module.split(".")[0])
                for a in node.names:
                    imported.add(a.name.split(".")[0])
            else:
                root = (node.module or "").split(".")[0]
                imported.add(root)
                assert root not in forbidden_zone, f"forbidden import from: {node.module}"

    # единственная реальная зависимость ETL-модуля — vector_features (оффлайн-конвертеры)
    assert imported <= allowed_roots, imported

    forbidden_calls = {"open", "exec", "eval", "compile", "__import__", "input"}
    forbidden_attrs = {
        "write_text", "read_text", "write_bytes", "read_bytes", "mkdir",
        "request", "urlopen", "urlretrieve", "connect", "system", "popen",
        "remove", "unlink", "rmdir", "startfile",
    }
    for node in ast.walk(tree):
        if not isinstance(node, ast.Call):
            continue
        f = node.func
        if isinstance(f, ast.Name):
            assert f.id not in forbidden_calls, f"forbidden call: {f.id}"
        elif isinstance(f, ast.Attribute):
            assert f.attr not in forbidden_attrs, f"forbidden method: .{f.attr}"


if __name__ == "__main__":
    test_point_id_codes_to_multipoint_centers()
    test_single_point_is_point_type()
    test_area_mask_to_polygon_record()
    test_basin_separate_hydro_input()
    test_batch_etl_records_skips_not_supplied_and_provenance()
    test_batch_includes_basin_when_supplied()
    test_empty_and_missing_inputs_are_safe()
    test_b4b_thin_fringe_line_fallback_records()
    test_b4b_area_not_degraded_to_line_and_points_stay_points()
    test_b4b_motion_arc_names_skipped_euler_engine()
    test_b4b_isolated_cells_and_empty_honest_skip()
    test_registry_b4_scope_and_spec_consistency()
    test_fault_mask_record_identity_intentional_link()
    test_module_is_pure_offline_no_io_no_forbidden_imports()
    print("intraplate_sources ok")
