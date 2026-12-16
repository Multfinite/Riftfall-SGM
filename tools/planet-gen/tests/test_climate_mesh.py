"""Тесты полигонального меш-слоя климата (`planet.climate-mesh/1`, T02).

Покрывают приёмку T02 (`docs/contracts/climate-mesh-contract.md` §3–§6):
- константы, API, решения контракта T01;
- генератор: N/E/F и Эйлер, Σ площадей = 4πR², соседи/рёбра, ориентация,
  детерминизм, красно-зелёное уточнение (refine_field / refine_scores);
- полигоны-двойники: замкнутость/диапазон, площадь полигона = area_m2,
  разрезка шва ±180°, полярные ячейки;
- поиск cell_index/nearest_center_index: центры, случайные точки, полюса,
  шов ±180°, точки на общих рёбрах (правило min-id), fallback;
- сериализация: to_dict/from_dict (JSON) и save_mesh/load_mesh (npz),
  поля float64/uint8 (save_fields/load_fields), ошибки валидации;
- validate(): ok на корректном меше и ok=False без исключений на дефектном;
- числа N/E/F, размеры и время построения/поиска печатаются информационно
  (жёсткий порог скорости в тесте не зашит; мягкий — только от катастрофы).

Запуск standalone (cwd tools/planet-gen): `python tests/test_climate_mesh.py`.
"""

import json
import math
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh

CONTRACT = ROOT.parents[1] / "docs" / "contracts" / "climate-mesh-contract.md"

_CACHE: dict = {}


def _synthetic_field(xyz: np.ndarray) -> np.ndarray:
    """Детерминированный синтетический скор сгущения (2 «континента» + гора)."""
    p = np.asarray(xyz, dtype=np.float64)

    def unit(lon_deg, lat_deg):
        lon, lat = math.radians(lon_deg), math.radians(lat_deg)
        return np.array([math.cos(lat) * math.cos(lon),
                         math.cos(lat) * math.sin(lon), math.sin(lat)])

    def blob(lon_deg, lat_deg, sigma, amp):
        c = unit(lon_deg, lat_deg)
        d2 = 2.0 * (1.0 - p @ c)
        return amp * np.exp(-d2 / (2.0 * sigma * sigma))

    land = blob(-100.0, 45.0, 0.55, 1.0) + blob(10.0, 20.0, 0.50, 0.95)
    coast = np.exp(-((land - 0.55) / 0.10) ** 2)
    mount = np.clip((blob(80.0, 40.0, 0.10, 1.0) - 0.45) / 0.35, 0.0, 1.0)
    return np.clip(np.maximum(coast, mount), 0.0, 1.0)


def _small():
    if "small" not in _CACHE:
        _CACHE["small"] = mesh.build_mesh(freq=8, refine_levels=0)
    return _CACHE["small"]


def _default():
    if "default" not in _CACHE:
        _CACHE["default"] = mesh.build_mesh(freq=64, refine_levels=2)
    return _CACHE["default"]


def _polygon_area_sr(cell) -> float:
    """Сферическая площадь полигона ячейки (знаковый веер из вершины)."""
    total = 0.0
    for piece in cell.polygon:
        ring = np.asarray(piece[0], dtype=np.float64)
        xyz = mesh._xyz_from_lonlat(ring[:, 0], ring[:, 1])
        if len(xyz) < 4:
            return 0.0
        total += float(mesh._signed_fan_angle(
            xyz[0], xyz[1:-2], xyz[2:-1]).sum())
    return total


def _check_polygon_area(cells, radius_m, *, sample=None):
    max_rel = 0.0
    worst = None
    seq = cells if sample is None else cells[::sample]
    for c in seq:
        pa = _polygon_area_sr(c) * radius_m * radius_m
        rel = abs(pa - c.area_m2) / c.area_m2
        if rel > max_rel:
            max_rel = rel
            worst = c.id
    return max_rel, worst


def _all_basic_invariants(m, label):
    n = m.n_cells
    e = m.n_edges
    assert n > 0 and e > 0
    assert all(c.id == i for i, c in enumerate(m.cells))
    assert all(-180.0 <= c.center_lon < 180.0 for c in m.cells)
    assert all(-90.0 <= c.center_lat <= 90.0 for c in m.cells)
    assert all(c.area_m2 > 0.0 and math.isfinite(c.area_m2) for c in m.cells)
    total = float(sum(c.area_m2 for c in m.cells))
    sphere = 4.0 * math.pi * m.radius_m ** 2
    rel = abs(total - sphere) / sphere
    assert rel <= 1e-9, (label, rel)
    assert all(3 <= len(c.neighbors) for c in m.cells)
    assert all(c.neighbors == sorted(set(c.neighbors)) and i not in c.neighbors
               for i, c in enumerate(m.cells))
    for i, c in enumerate(m.cells):
        for j in c.neighbors:
            assert i in m.cells[j].neighbors, (label, i, j)
    prev = None
    pairs = set()
    for ed in m.edges:
        assert 0 <= ed.a < ed.b < n
        pair = (ed.a, ed.b)
        assert pair not in pairs
        pairs.add(pair)
        assert prev is None or pair > prev
        prev = pair
        assert ed.length_m > 0.0 and ed.shared_length_m > 0.0
        assert math.isfinite(ed.length_m) and math.isfinite(ed.shared_length_m)
    assert len(pairs) == e
    pairs_from_cells = set()
    for i, c in enumerate(m.cells):
        for j in c.neighbors:
            pairs_from_cells.add((i, j) if i < j else (j, i))
    assert pairs == pairs_from_cells
    # Эйлер для замкнутой сферы: N − E + F = 2, F = 2N − 4, E = 3N − 6
    f = 2 * n - 4
    assert e == 3 * n - 6, (label, n, e)
    assert n - e + f == 2
    rep = m.validate()
    for key in ("ok", "schema", "n_cells", "n_edges", "n_faces",
                "area_sum_m2", "sphere_area_m2", "area_rel_error",
                "neighbors_min", "neighbors_mean", "neighbors_max",
                "cells_lt3", "ids_ok", "neighbors_symmetric",
                "edge_orientation_ok", "edges_match_cells",
                "polygons_ok", "centers_inside"):
        assert key in rep, key
    assert rep["ok"] is True, (label, rep)
    assert rep["schema"] == mesh.SCHEMA
    assert rep["n_cells"] == n and rep["n_edges"] == e and rep["n_faces"] == f
    assert rep["area_rel_error"] <= 1e-9
    assert rep["cells_lt3"] == 0
    assert rep["neighbors_min"] >= 3
    assert all(rep[k] for k in ("ids_ok", "neighbors_symmetric",
                                "edge_orientation_ok", "edges_match_cells",
                                "polygons_ok", "centers_inside"))
    return rep


def test_mesh_module_constants_and_api():
    assert mesh.SCHEMA == "planet.climate-mesh/1"
    assert mesh.VERSION == 1
    assert mesh.GRID_STRATEGY == "icosahedral_geodesic"
    assert mesh.DEFAULT_RADIUS_KM == 6371.0
    assert mesh.DEFAULT_FREQ == 64
    assert mesh.DEFAULT_REFINE_LEVELS == 2
    assert mesh.DEFAULT_REFINE_THRESHOLD == 0.85
    assert mesh.LOOKUP_METHOD == "spherical-point-in-polygon"
    assert mesh.NEAREST_METHOD == "nearest-center"
    assert mesh.TIE_RULE == "min-cell-id"
    assert mesh.SOLVER_DECISION == "own-cg"
    assert mesh.FIELD_DTYPES == ("float64", "uint8")
    for name in ("Cell", "Edge", "Mesh", "build_mesh", "save_mesh",
                 "load_mesh", "save_fields", "load_fields"):
        assert hasattr(mesh, name), name
    print("constants/api ok")


def test_contract_fixes_t01_decisions():
    assert CONTRACT.is_file(), CONTRACT
    text = CONTRACT.read_text(encoding="utf-8")
    assert "status: draft" in text
    assert "status: approved" not in text
    assert "approved` ставит только владелец" in text
    for needle in (
        "planet.climate-mesh/1",
        "icosahedral_geodesic",
        "own-cg",
        "areaM2",
        "sharedLengthM",
        "cell_index",
        "nearest_center_index",
        "to_dict",
        "save_mesh",
        "fields/",
        "mesh_strategy_spike.py",
        "План реализации T02",
    ):
        assert needle in text, needle
    # слой не тянет scipy/shapely
    src = (ROOT / "planetgen" / "climate" / "mesh.py").read_text(
        encoding="utf-8")
    for line in src.splitlines():
        stripped = line.strip()
        if stripped.startswith(("import ", "from ")):
            assert "scipy" not in stripped and "shapely" not in stripped, line
    print("contract decisions ok")


def test_accessors_on_real_mesh():
    m = _small()
    nb = m.neighbors(0)
    assert nb == m.cells[0].neighbors
    nb.append(-12345)
    assert m.cells[0].neighbors != nb
    # пустой меш: валидация не бросает, ok=False; поиск — ValueError
    empty = mesh.Mesh(radius_m=mesh.DEFAULT_RADIUS_KM * 1000.0)
    rep = empty.validate()
    assert rep["ok"] is False and rep["ids_ok"] is True
    try:
        empty.cell_index(0.0, 0.0)
    except ValueError:
        pass
    else:
        raise AssertionError("cell_index на пустом меше должен бросать ValueError")
    print("accessors ok")


def test_small_mesh_counts_graph_and_polygons():
    m = _small()
    n = m.n_cells
    assert n == 10 * 8 * 8 + 2 == 642
    assert m.n_edges == 3 * n - 6 == 1920
    rep = _all_basic_invariants(m, "freq8")
    assert rep["neighbors_min"] >= 5
    assert abs(rep["neighbors_mean"] - 6.0) < 0.5
    # полигоны: непустые, замкнутые, в диапазоне; площадь = area_m2 (≤1e-9)
    max_rel, worst = _check_polygon_area(m.cells, m.radius_m)
    assert max_rel <= 1e-9, (max_rel, worst)
    for c in m.cells:
        assert c.polygon
        for piece in c.polygon:
            assert len(piece) == 1
            ring = piece[0]
            assert len(ring) >= 4
            assert ring[0] == ring[-1]
            for lon, lat in ring:
                assert -180.0 <= lon <= 180.0
                assert -90.0 <= lat <= 90.0
    # форма контура двойника: 2*valence без разрезки/полюсных вставок
    ordinary = [c for c in m.cells
                if len(c.polygon) == 1
                and abs(abs(c.center_lat) - 90.0) > 1e-9
                and all(abs(abs(p[1]) - 90.0) > 1e-9
                        for p in c.polygon[0][0])]
    assert len(ordinary) > n // 2
    for c in ordinary:
        assert len(c.polygon[0][0]) - 1 == 2 * len(c.neighbors), c.id
    # длина/общая граница рёбер
    for ed in m.edges[:200]:
        ca, cb = m.cells[ed.a], m.cells[ed.b]
        pa = mesh._xyz_scalar(ca.center_lon, ca.center_lat)
        pb = mesh._xyz_scalar(cb.center_lon, cb.center_lat)
        ang = math.atan2(float(np.linalg.norm(np.cross(pa, pb))),
                         float(np.dot(pa, pb)))
        assert abs(ed.length_m - ang * m.radius_m) <= 1e-6 * ed.length_m + 1e-6
    # сумма shared_length по рёбрам ячейки = периметр полигона для обычных
    emap = {(ed.a, ed.b): ed.shared_length_m for ed in m.edges}
    for c in ordinary[:200]:
        sh = sum(emap[(c.id, j) if c.id < j else (j, c.id)]
                 for j in c.neighbors)
        ring = np.asarray(c.polygon[0][0], dtype=np.float64)
        xyz = mesh._xyz_from_lonlat(ring[:, 0], ring[:, 1])
        perim = float(mesh._arc_angle(xyz[:-1], xyz[1:]).sum()) * m.radius_m
        assert abs(sh - perim) <= 1e-9 * perim, (c.id, sh, perim)
    # шов ±180° разрезан на куски, полярные ячейки — с замыканием по полюсу
    split_cells = [c for c in m.cells if len(c.polygon) > 1]
    assert len(split_cells) > 0
    polar = [c for c in m.cells if abs(abs(c.center_lat) - 90.0) < 1e-9]
    assert len(polar) == 2
    for c in polar:
        ring = c.polygon[0][0]
        assert max(abs(p[1]) for p in ring) == 90.0
    print(f"small mesh ok: N={n} E={m.n_edges} F={2*n-4} "
          f"area_rel={rep['area_rel_error']:.2e} poly_rel={max_rel:.2e} "
          f"split={len(split_cells)} polar={len(polar)}")


def test_lookup_centers_random_poles_seam_boundary():
    m = _small()
    for c in m.cells:
        assert m.cell_index(c.center_lat, c.center_lon) == c.id
        assert m.nearest_center_index(c.center_lat, c.center_lon) == c.id
    # полюса: одна точка, любой lon даёт ту же ячейку
    for lat, sign in ((90.0, 1), (-90.0, -1)):
        base = m.cell_index(lat, 0.0)
        for lon in (-180.0, -77.0, 33.0, 180.0, 540.0, -1000.0):
            assert m.cell_index(lat, lon) == base
        polar_ids = [c.id for c in m.cells
                     if abs(c.center_lat - lat) < 1e-9]
        assert base == polar_ids[0]
    # шов ±180°: lon=180 и lon=-180 — одна физическая точка
    for lat in (-70.0, -33.0, 0.0, 12.5, 45.0, 70.0):
        assert m.cell_index(lat, 180.0) == m.cell_index(lat, -180.0), lat
        assert m.cell_index(lat, 180.0) == m.cell_index(lat, 540.0), lat
    for lat in (-30.0, 0.0, 30.0):
        lon = 40.0
        base = m.cell_index(lat, lon)
        assert m.cell_index(lat, lon + 360.0) == base
        assert m.cell_index(lat, lon - 720.0) == base
    # общие рёбра: середина ребра центров лежит на границе двух ячеек;
    # правило min-id → меньший id
    for ed in m.edges:
        ca, cb = m.cells[ed.a], m.cells[ed.b]
        pa = mesh._xyz_scalar(ca.center_lon, ca.center_lat)
        pb = mesh._xyz_scalar(cb.center_lon, cb.center_lat)
        mid = pa + pb
        mid = mid / np.linalg.norm(mid)
        lon, lat = mesh._lonlat_from_xyz(mid)
        got = m.cell_index(float(lat), float(lon))
        assert got == min(ed.a, ed.b), (ed.a, ed.b, got)
    # random points на малом меше: валидные id; сумма попаданий = числу точек
    rng = np.random.default_rng(20261216)
    n_pts = 3000
    lats = np.degrees(np.arcsin(rng.uniform(-1.0, 1.0, n_pts)))
    lons = rng.uniform(-180.0, 180.0, n_pts)
    hits = np.array([m.cell_index(float(a), float(b))
                     for a, b in zip(lats, lons)])
    assert hits.min() >= 0 and hits.max() < m.n_cells
    assert int(np.bincount(hits, minlength=m.n_cells).sum()) == n_pts
    assert len(np.unique(hits)) > m.n_cells // 2
    # fallback/приближение: nearest_center_index возвращает валидный id
    near = [m.nearest_center_index(float(a), float(b))
            for a, b in zip(lats[:200], lons[:200])]
    assert all(0 <= v < m.n_cells for v in near)
    # невалидные координаты — ValueError
    for args in ((91.0, 0.0), (-91.0, 0.0), (float("nan"), 0.0),
                 (0.0, float("inf"))):
        try:
            m.cell_index(*args)
        except ValueError:
            pass
        else:
            raise AssertionError(f"ожидался ValueError для {args}")
    print("lookup small ok")


def test_adaptive_refinement_and_determinism():
    base = mesh.build_mesh(freq=16, refine_levels=0)
    assert base.n_cells == 10 * 16 * 16 + 2 == 2562
    t0 = time.perf_counter()
    adapt = mesh.build_mesh(freq=16, refine_levels=2, refine_threshold=0.85,
                            refine_field=_synthetic_field)
    dt = time.perf_counter() - t0
    assert adapt.n_cells > base.n_cells
    assert adapt.params["refineLevels"] == 2
    assert adapt.params["refineThreshold"] == 0.85
    _all_basic_invariants(adapt, "adapt16")
    max_rel, worst = _check_polygon_area(adapt.cells, adapt.radius_m)
    assert max_rel <= 1e-9, (max_rel, worst)
    # детерминизм: два построения побитово равны
    t0 = time.perf_counter()
    adapt2 = mesh.build_mesh(freq=16, refine_levels=2, refine_threshold=0.85,
                             refine_field=_synthetic_field)
    dt2 = time.perf_counter() - t0
    assert adapt.to_dict() == adapt2.to_dict()
    assert np.array_equal(adapt.centers_xyz, adapt2.centers_xyz)
    assert adapt.centers_xyz.tobytes() == adapt2.centers_xyz.tobytes()
    assert [c.polygon for c in adapt.cells] == [c.polygon for c in adapt2.cells]
    # refine_scores: готовые скоры по вершинам базы (тот же путь уточнения)
    verts_base, _ = mesh._icosa_grid(16)
    scores = _synthetic_field(verts_base)
    t0 = time.perf_counter()
    adapt_s = mesh.build_mesh(freq=16, refine_levels=2,
                              refine_threshold=0.85, refine_scores=scores)
    dts = time.perf_counter() - t0
    _all_basic_invariants(adapt_s, "adapt_scores16")
    assert adapt_s.n_cells > base.n_cells
    # scores-режим интерполирует скоры вершин (линейно по треугольнику),
    # поэтому N может отличаться от field-режима — важен детерминизм и инварианты.
    adapt_s2 = mesh.build_mesh(freq=16, refine_levels=2,
                               refine_threshold=0.85, refine_scores=scores)
    assert adapt_s.to_dict() == adapt_s2.to_dict()
    # параметры-ошибки
    for bad in (dict(freq=0), dict(refine_levels=-1),
                dict(refine_scores=np.zeros(3)),
                dict(refine_scores=scores, refine_field=_synthetic_field)):
        try:
            mesh.build_mesh(**{"freq": 4, "refine_levels": 0, **bad})
        except ValueError:
            pass
        else:
            raise AssertionError(f"ожидался ValueError для {bad.keys()}")
    print(f"adaptive16 ok: baseN={base.n_cells} adaptN={adapt.n_cells} "
          f"build_field={dt:.2f}s build_scores={dts:.2f}s build2={dt2:.2f}s")


def test_default_freq64_mesh_and_determinism():
    t0 = time.perf_counter()
    m = mesh.build_mesh(freq=64, refine_levels=2)
    dt = time.perf_counter() - t0
    n = m.n_cells
    assert n == 10 * 64 * 64 + 2 == 40962
    e = m.n_edges
    f = 2 * n - 4
    assert e == 3 * n - 6 == 122880
    assert f == 81920
    print(f"default uniform freq=64: N={n} E={e} F={f} build={dt:.2f}s")
    rep = _all_basic_invariants(m, "default")
    assert rep["neighbors_min"] >= 5
    assert abs(rep["neighbors_mean"] - 6.0) < 0.1
    # выборочная проверка площадей полигонов
    max_rel, worst = _check_polygon_area(m.cells, m.radius_m, sample=41)
    assert max_rel <= 1e-9, (max_rel, worst)
    # центры (выборка) и 10 тыс. случайных точек: валидные ячейки
    for c in m.cells[::137]:
        assert m.cell_index(c.center_lat, c.center_lon) == c.id
    rng = np.random.default_rng(777)
    n_pts = 10000
    lats = np.degrees(np.arcsin(rng.uniform(-1.0, 1.0, n_pts)))
    lons = rng.uniform(-180.0, 180.0, n_pts)
    t1 = time.perf_counter()
    hits = np.fromiter((m.cell_index(float(a), float(b))
                        for a, b in zip(lats, lons)),
                       dtype=np.int64, count=n_pts)
    dtq = (time.perf_counter() - t1) / n_pts * 1e6
    assert hits.min() >= 0 and hits.max() < n
    assert int(np.bincount(hits, minlength=n).sum()) == n_pts
    assert len(np.unique(hits)) > 1500
    # полюса и шов
    assert m.cell_index(90.0, 0.0) == m.cell_index(90.0, -120.0)
    assert m.cell_index(-90.0, 0.0) == m.cell_index(-90.0, 77.0)
    assert m.cell_index(12.0, 180.0) == m.cell_index(12.0, -180.0)
    # детерминизм полного меша freq=64 (два построения побитово равны)
    m2 = mesh.build_mesh(freq=64, refine_levels=2)
    assert np.array_equal(m.centers_xyz, m2.centers_xyz)
    assert m.to_dict() == m2.to_dict()
    print(f"default lookup: {dtq:.1f} us/query, 10k points ok, "
          f"deterministic rebuild ok")


def test_full_adaptive_freq64_budget():
    t0 = time.perf_counter()
    m = mesh.build_mesh(freq=64, refine_levels=2, refine_threshold=0.85,
                        refine_field=_synthetic_field)
    dt = time.perf_counter() - t0
    n = m.n_cells
    print(f"adaptive freq=64 (synthetic field): N={n} E={m.n_edges} "
          f"F={2*n-4} build={dt:.2f}s")
    assert 40000 <= n <= 160000, n
    assert n > 40962
    rep = _all_basic_invariants(m, "adaptive64")
    max_rel, worst = _check_polygon_area(m.cells, m.radius_m, sample=53)
    assert max_rel <= 1e-9, (max_rel, worst)
    # выборка центров и случайных точек на адаптивном меше
    for c in m.cells[::173]:
        assert m.cell_index(c.center_lat, c.center_lon) == c.id
    rng = np.random.default_rng(4242)
    for _ in range(1500):
        lat = float(np.degrees(np.arcsin(rng.uniform(-1.0, 1.0))))
        lon = float(rng.uniform(-180.0, 180.0))
        idx = m.cell_index(lat, lon)
        assert 0 <= idx < n
    print(f"adaptive64 sampler area_rel={rep['area_rel_error']:.2e} "
          f"poly_rel={max_rel:.2e}")


def test_serialization_json_roundtrip():
    m = _small()
    d = m.to_dict()
    assert d["schema"] == mesh.SCHEMA and d["version"] == mesh.VERSION
    assert d["body"]["radiusKm"] == m.radius_m / 1000.0
    assert d["body"]["strategy"] == mesh.GRID_STRATEGY
    assert d["counts"]["cells"] == m.n_cells
    assert d["counts"]["edges"] == m.n_edges
    assert d["counts"]["faces"] == 2 * m.n_cells - 4
    assert d["index"]["method"] == mesh.LOOKUP_METHOD
    assert d["index"]["binDeg"] == 5.0
    assert d["fields"] == {}
    c0 = d["cells"][0]
    for key in ("id", "center", "areaM2", "polygon", "neighbors"):
        assert key in c0
    assert "lon" in c0["center"] and "lat" in c0["center"]
    e0 = d["edges"][0]
    for key in ("a", "b", "lengthM", "sharedLengthM"):
        assert key in e0
    # JSON-текст (проверка сериализуемости)
    text = json.dumps(d, ensure_ascii=False)
    loaded = json.loads(text)
    m2 = mesh.Mesh.from_dict(loaded)
    assert m2.to_dict() == d
    assert m2.validate()["ok"] is True
    for c in m2.cells[::37]:
        assert m2.cell_index(c.center_lat, c.center_lon) == c.id
    # from_dict проверяет обязательные поля
    bad_cases = [
        {"schema": "other/1", "version": 1, "body": {"radiusKm": 6371.0},
         "cells": [], "edges": []},
        {"schema": mesh.SCHEMA, "version": 1, "cells": [], "edges": []},
    ]
    # F01/V01: polygon опционален (round-trip include_polygons=False) — НЕ ошибка.
    no_poly = json.loads(text)
    del no_poly["cells"][0]["polygon"]
    m_no_poly = mesh.Mesh.from_dict(no_poly)
    assert m_no_poly.n_cells == m.n_cells
    assert m_no_poly.cells[0].polygon == []
    no_nb = json.loads(text)
    del no_nb["cells"][0]["neighbors"]
    bad_cases.append(no_nb)
    for bad in bad_cases:
        try:
            mesh.Mesh.from_dict(bad)
        except ValueError:
            pass
        else:
            raise AssertionError("from_dict должен бросать ValueError")
    # include_polygons=False опускает ключ polygon
    compact = m.to_dict(include_polygons=False)
    assert "polygon" not in compact["cells"][0]
    assert compact["counts"] == d["counts"]
    # поля в to_dict (логический JSON, §4.3)
    n = m.n_cells
    temp_f = np.linspace(250.0, 300.0, n, dtype=np.float64)
    code = np.arange(n, dtype=np.int64).astype(np.uint8) % 7
    df = m.to_dict(fields={"temp": temp_f, "koppen": code})
    assert df["fields"]["temp"]["dtype"] == "float64"
    assert df["fields"]["koppen"]["dtype"] == "uint8"
    assert len(df["fields"]["temp"]["values"]) == n
    assert df["fields"]["temp"]["values"][0] == float(temp_f[0])
    assert df["fields"]["koppen"]["values"][0] == int(code[0])
    for bad_fields in (
        {"temp": np.zeros(n - 1)},
        {"temp": np.zeros(n, dtype=np.float32)},
        {"Bad-Name": np.zeros(n)},
        {"temp": np.full(n, np.nan)},
    ):
        try:
            m.to_dict(fields=bad_fields)
        except ValueError:
            pass
        else:
            raise AssertionError(f"ожидался ValueError для полей {bad_fields}")
    print("json roundtrip ok")


def test_save_load_npz_and_fields():
    m = _small()
    n = m.n_cells
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        p = mesh.save_mesh(m, td / "mesh.npz")
        p_un = mesh.save_mesh(m, td / "mesh_uncompressed.npz",
                              compressed=False)
        assert p.is_file() and p_un.is_file()
        with np.load(p, allow_pickle=False) as z:
            for key in ("meta", "centers_lonlat", "centers_xyz", "areas_m2",
                        "neighbors_offsets", "neighbors_ids", "edges_ab",
                        "edges_length_m", "edges_shared_length_m",
                        "polygon_offsets", "polygon_piece_offsets",
                        "polygon_ring_sizes", "polygon_lonlat"):
                assert key in z.files, key
            meta = json.loads(str(z["meta"].item()))
            assert meta["schema"] == mesh.SCHEMA
            assert meta["counts"]["cells"] == n
            assert meta["counts"]["faces"] == 2 * n - 4
        m2 = mesh.load_mesh(p)
        # побитовое равенство геометрии: to_dict точен и идемпотентен
        assert m2.to_dict() == m.to_dict()
        assert m2.validate()["ok"] is True
        assert m2.radius_m == m.radius_m
        assert m2.strategy == m.strategy
        assert m2.params == m.params
        for c in m2.cells[::29]:
            assert m2.cell_index(c.center_lat, c.center_lon) == c.id
        # разные compressed-режимы читаются одинаково
        m3 = mesh.load_mesh(p_un)
        assert m3.to_dict() == m.to_dict()
        # поля: float64 + uint8 (save_fields/load_fields standalone)
        f_temp = np.linspace(200.0, 310.0, n, dtype=np.float64)
        f_code = (np.arange(n, dtype=np.int64) % 5).astype(np.uint8)
        pf = mesh.save_fields(td / "fields.npz",
                              {"temp": f_temp, "koppen": f_code},
                              meta={"temp": {"units": "K", "stage": "T04"}})
        loaded = mesh.load_fields(pf)
        assert set(loaded) == {"temp", "koppen"}
        assert loaded["temp"].dtype == np.float64
        assert loaded["koppen"].dtype == np.uint8
        assert np.array_equal(loaded["temp"], f_temp)
        assert np.array_equal(loaded["koppen"], f_code)
        # поля, записанные вместе с мешем, читаются load_fields
        pm = mesh.save_mesh(m, td / "mesh_fields.npz",
                            fields={"temp": f_temp, "is_water": f_code})
        loaded_m = mesh.load_fields(pm)
        assert np.array_equal(loaded_m["temp"], f_temp)
        assert np.array_equal(loaded_m["is_water"], f_code)
        assert mesh.load_mesh(pm).to_dict() == m.to_dict()
        # ошибки save_fields (несовпадение длин между полями, dtype, имя, NaN)
        for bad_fields in (
            {"temp": np.zeros(n, dtype=np.float32)},
            {"temp": np.full(n, np.inf, dtype=np.float64)},
            {"Bad": np.zeros(n, dtype=np.float64)},
            {"t": np.zeros(n, dtype=np.float64),
             "c": np.zeros(n - 1, dtype=np.uint8)},
        ):
            try:
                mesh.save_fields(td / "bad.npz", bad_fields)
            except ValueError:
                pass
            else:
                raise AssertionError("save_fields должен бросать ValueError")
        # ошибки load_fields: неверная длина относительно meta.counts.cells
        bad_path = td / "bad_fields.npz"
        np.savez(bad_path,
                 **{"fields/temp": np.zeros(3, dtype=np.float64),
                    "meta": np.array(json.dumps(
                        {"counts": {"cells": 5}}))})
        try:
            mesh.load_fields(bad_path)
        except ValueError:
            pass
        else:
            raise AssertionError("load_fields должен бросать ValueError")
        # ошибка dtype
        bad_dtype = td / "bad_dtype.npz"
        np.savez(bad_dtype,
                 **{"fields/temp": np.zeros(5, dtype=np.float32),
                    "meta": np.array(json.dumps(
                        {"counts": {"cells": 5}}))})
        try:
            mesh.load_fields(bad_dtype)
        except ValueError:
            pass
        else:
            raise AssertionError("load_fields должен бросать ValueError (dtype)")
        # ошибка schema в load_mesh
        bad_mesh = td / "bad_mesh.npz"
        np.savez(bad_mesh, meta=np.array(json.dumps(
            {"schema": "planet.climate-mesh/0", "version": 1,
             "counts": {"cells": 0, "edges": 0}})))
        try:
            mesh.load_mesh(bad_mesh)
        except ValueError:
            pass
        else:
            raise AssertionError("load_mesh должен бросать ValueError (schema)")
        size_c = p.stat().st_size
        size_u = p_un.stat().st_size
        assert size_c < size_u
        print(f"npz ok: compressed={size_c} B uncompressed={size_u} B "
              f"(freq=8 mesh N={n})")


def test_validate_reports_invalid_mesh_without_raising():
    m = _small()
    # несимметричные соседи
    c0 = m.cells[0]
    bad_cells = list(m.cells)
    bad_cells[0] = mesh.Cell(
        id=c0.id, center_lon=c0.center_lon, center_lat=c0.center_lat,
        area_m2=c0.area_m2, polygon=c0.polygon,
        neighbors=[j for j in c0.neighbors[:-1]])
    bad = mesh.Mesh(radius_m=m.radius_m, strategy=m.strategy,
                    params=dict(m.params), cells=bad_cells,
                    edges=list(m.edges))
    rep = bad.validate()
    assert rep["ok"] is False
    assert rep["neighbors_symmetric"] is False or rep["edges_match_cells"] is False
    # неверная площадь (сумма не 4πR²)
    bad2_cells = list(m.cells)
    bad2_cells[0] = mesh.Cell(
        id=c0.id, center_lon=c0.center_lon, center_lat=c0.center_lat,
        area_m2=c0.area_m2 * 1.01, polygon=c0.polygon,
        neighbors=list(c0.neighbors))
    bad2 = mesh.Mesh(radius_m=m.radius_m, strategy=m.strategy,
                     params=dict(m.params), cells=bad2_cells,
                     edges=list(m.edges))
    rep2 = bad2.validate()
    assert rep2["ok"] is False and rep2["area_rel_error"] > 1e-9
    # пустой/некорректный полигон
    bad3_cells = list(m.cells)
    bad3_cells[0] = mesh.Cell(
        id=c0.id, center_lon=c0.center_lon, center_lat=c0.center_lat,
        area_m2=c0.area_m2, polygon=[], neighbors=list(c0.neighbors))
    bad3 = mesh.Mesh(radius_m=m.radius_m, strategy=m.strategy,
                     params=dict(m.params), cells=bad3_cells,
                     edges=list(m.edges))
    rep3 = bad3.validate()
    assert rep3["ok"] is False and rep3["polygons_ok"] is False
    # неверная ориентация рёбер (b<a)
    bad4_edges = list(m.edges)
    ed0 = bad4_edges[0]
    bad4_edges[0] = mesh.Edge(a=ed0.b, b=ed0.a,
                              length_m=ed0.length_m,
                              shared_length_m=ed0.shared_length_m)
    bad4 = mesh.Mesh(radius_m=m.radius_m, strategy=m.strategy,
                     params=dict(m.params), cells=list(m.cells),
                     edges=bad4_edges)
    rep4 = bad4.validate()
    assert rep4["ok"] is False and rep4["edge_orientation_ok"] is False
    print("validate invalid mesh ok")


if __name__ == "__main__":
    test_mesh_module_constants_and_api()
    test_contract_fixes_t01_decisions()
    test_accessors_on_real_mesh()
    test_small_mesh_counts_graph_and_polygons()
    test_lookup_centers_random_poles_seam_boundary()
    test_adaptive_refinement_and_determinism()
    test_default_freq64_mesh_and_determinism()
    test_full_adaptive_freq64_budget()
    test_serialization_json_roundtrip()
    test_save_load_npz_and_fields()
    test_validate_reports_invalid_mesh_without_raising()
    print("ALL CLIMATE MESH TESTS OK")
