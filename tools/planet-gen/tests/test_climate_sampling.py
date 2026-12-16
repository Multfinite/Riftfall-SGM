"""Тесты сэмплирования растровых входов климата на ячейки Mesh (T03).

Проверяет модуль `planetgen/climate/sampling.py`:
- конвенция растра (`pipeline.py`: строка 0 — север, долгота замкнута) и
  явные/дефолтные центры сетки;
- прямой перенос рельефа (bilinear/nearest), маски воды/озёр (uint8,
  nearest, опционально `lakes`), широты/долготы и `sample_inputs`;
- замыкание долготы (шов ±180°), кламп полюсов, правило ничьей на
  границах (меньший индекс), точность в центрах растра, константное поле;
- синтетический `Mesh` по контракту `planet.climate-mesh/1` (8 ячеек,
  Σплощадей = 4πR², ≥3 соседа, симметрия, рёбра) — независимо от T02,
  методы-заглушки `Mesh` не вызываются; `centers_xyz=None` и заданный
  дают побитово равный результат; геометрия меша и входы не меняются;
- обратная сверка `inverse_check` на контрольных точках (центры меша,
  явные точки, `cell_lookup`, статистика ошибки, маска) и сверка среднего
  `conservation_report`.

Запуск standalone: `python tests/test_climate_sampling.py` (cwd
`tools/planet-gen`). Числа/допуски — в сообщениях `ok`/`FAIL`.
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import mesh as mesh_mod  # noqa: E402
from planetgen.climate import sampling  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def test_api_and_default_centers():
    check("SAMPLING_VERSION == 1", sampling.SAMPLING_VERSION == 1)
    check("METHODS == ('nearest', 'bilinear')",
          tuple(sampling.METHODS) == ("nearest", "bilinear"))
    check("DEFAULT_METHOD == 'bilinear'",
          sampling.DEFAULT_METHOD == "bilinear")
    for name in (
        "default_lat_centers", "default_lon_centers", "mesh_center_latlon",
        "nearest_cell_indices", "raster_values_at", "sample_raster",
        "sample_nearest", "sample_bilinear", "sample_water_mask",
        "sample_latitude", "sample_longitude", "sample_inputs",
        "inverse_check", "conservation_report",
    ):
        check(f"export {name}", hasattr(sampling, name)
              and name in sampling.__all__)

    lat = sampling.default_lat_centers(12)
    lon = sampling.default_lon_centers(24)
    check("default lat[0] == 82.5", abs(float(lat[0]) - 82.5) < 1e-12,
          f"{lat[0]}")
    check("default lat[-1] == -82.5", abs(float(lat[-1]) + 82.5) < 1e-12,
          f"{lat[-1]}")
    check("default lat строго убывает", bool(np.all(np.diff(lat) < 0.0)))
    check("default lon[0] == -172.5", abs(float(lon[0]) + 172.5) < 1e-12,
          f"{lon[0]}")
    check("default lon[-1] == 172.5", abs(float(lon[-1]) - 172.5) < 1e-12,
          f"{lon[-1]}")
    check("default lon строго возрастает", bool(np.all(np.diff(lon) > 0.0)))
    check("форма лат/лон (72,) 36/72",
          sampling.default_lat_centers(36).shape == (36,)
          and sampling.default_lon_centers(72).shape == (72,))
    for fn in (sampling.default_lat_centers, sampling.default_lon_centers):
        for arg in (1, 0, -2):
            _assert_raises_value_error(
                lambda fn=fn, arg=arg: fn(arg),
                f"default centers отклоняет {arg}")
    print("api/default centers ok")


# ── синтетический Mesh по контракту (8 ячеек: 4 долготы × 2 широты) ────────
RADIUS_KM = 6371.0
RADIUS_M = RADIUS_KM * 1000.0
LON_CELLS = (-135.0, -45.0, 45.0, 135.0)
LAT_CELLS = (45.0, 45.0, 45.0, 45.0, -45.0, -45.0, -45.0, -45.0)

# Рёбра графа: 8 горизонтальных (колесо в каждом широтном поясе) + 4
# вертикальных; список лексикографически отсортирован, a < b.
EDGE_PAIRS = (
    (0, 1), (0, 3), (0, 4), (1, 2), (1, 5), (2, 3),
    (2, 6), (3, 7), (4, 5), (4, 7), (5, 6), (6, 7),
)


def _unit_xyz(lat_deg, lon_deg):
    lat_r = np.radians(np.asarray(lat_deg, dtype=float))
    lon_r = np.radians(np.asarray(lon_deg, dtype=float))
    cl = np.cos(lat_r)
    return np.stack([cl * np.cos(lon_r), cl * np.sin(lon_r),
                     np.sin(lat_r)], axis=-1)


def _cell_polygon(row: int, col: int) -> list:
    lon_c = LON_CELLS[col]
    lon_w, lon_e = lon_c - 45.0, lon_c + 45.0
    lat_s, lat_n = (0.0, 90.0) if row == 0 else (-90.0, 0.0)
    ring = [
        [lon_w, lat_s], [lon_e, lat_s],
        [lon_e, lat_n], [lon_w, lat_n], [lon_w, lat_s],
    ]
    return [[ring]]


def build_synthetic_mesh(*, with_xyz: bool = True,
                         with_polygon: bool = True):
    """8-ячеечный Mesh по контракту: центры, площади, соседи, рёбра.

    Ячейки — 4 долготных сектора × 2 широтных пояса (север/юг); центры
    `(±45°, −135°/−45°/45°/135°)`, площади равны (Σ = 4πR²), у каждой
    ячейки 3 соседа, 12 рёбер `a < b` отсортированы по `(a, b)`.
    Геометрия полигонов здесь — прямоугольные кольца секторов (валидные
    координаты/замкнутость); сэмплирование полигоны не читает.
    """
    total_area = 4.0 * math.pi * RADIUS_M ** 2
    cell_area = total_area / 8.0
    neighbors = {i: set() for i in range(8)}
    for a, b in EDGE_PAIRS:
        neighbors[a].add(b)
        neighbors[b].add(a)
    centers_lat = np.array(LAT_CELLS, dtype=float)
    centers_lon = np.array([LON_CELLS[i % 4] for i in range(8)], dtype=float)
    cells = []
    for idx in range(8):
        row, col = divmod(idx, 4)
        cells.append(mesh_mod.Cell(
            id=idx,
            center_lon=float(centers_lon[idx]),
            center_lat=float(centers_lat[idx]),
            area_m2=cell_area,
            polygon=_cell_polygon(row, col) if with_polygon else [],
            neighbors=sorted(neighbors[idx]),
        ))
    xyz = (_unit_xyz(centers_lat, centers_lon) if with_xyz else None)
    edges = []
    for a, b in EDGE_PAIRS:
        va = _unit_xyz(centers_lat[a], centers_lon[a])
        vb = _unit_xyz(centers_lat[b], centers_lon[b])
        dot = float(np.clip(np.dot(va, vb), -1.0, 1.0))
        angle = math.acos(dot)
        length_m = RADIUS_M * angle
        edges.append(mesh_mod.Edge(
            a=a, b=b, length_m=length_m,
            shared_length_m=0.5 * length_m,
        ))
    return mesh_mod.Mesh(
        radius_m=RADIUS_M,
        strategy=mesh_mod.GRID_STRATEGY,
        params={"freq": 2, "synthetic": "8-cell-sector-mesh"},
        cells=cells,
        edges=edges,
        centers_xyz=xyz,
    )


# ── растровые тестовые входы (дефолтная сетка 12×24, 15°) ───────────────────
GRID_NY, GRID_NX = 12, 24
GRID_LAT = sampling.default_lat_centers(GRID_NY)
GRID_LON = sampling.default_lon_centers(GRID_NX)


def analytic_height(lat, lon):
    """Гладкое периодическое поле рельефа (м), не константа."""
    lat_r = np.radians(np.asarray(lat, dtype=float))
    lon_r = np.radians(np.asarray(lon, dtype=float))
    return (1500.0 + 800.0 * np.sin(lat_r)
            + 600.0 * np.cos(lat_r) * np.cos(lon_r))


def analytic_temperature(lat, lon):
    """Гладкое симметричное поле для сверки среднего (1 + 0.1·sin lat)."""
    return 1.0 + 0.1 * np.sin(np.radians(np.asarray(lat, dtype=float)))


def raster_from_func(func, lat_c=GRID_LAT, lon_c=GRID_LON) -> np.ndarray:
    lat2, lon2 = np.meshgrid(lat_c, lon_c, indexing="ij")
    return np.asarray(func(lat2, lon2), dtype=float)


def make_height_raster() -> np.ndarray:
    return raster_from_func(analytic_height)


def make_water_mask() -> np.ndarray:
    water = np.zeros((GRID_NY, GRID_NX), dtype=bool)
    water[::2, ::3] = True
    return water


def _assert_raises_value_error(fn, label: str) -> None:
    try:
        fn()
    except ValueError:
        return
    except Exception as exc:  # noqa: BLE001
        raise AssertionError(
            f"{label}: ожидался ValueError, получено {type(exc).__name__}: {exc}")
    raise AssertionError(f"{label}: ожидался ValueError, исключения нет")


def test_raster_values_at_direct():
    height = make_height_raster()
    lat2, lon2 = np.meshgrid(GRID_LAT, GRID_LON, indexing="ij")

    # В центрах ячеек растра: nearest — точно, bilinear — с точностью double.
    near_centers = sampling.raster_values_at(
        height, lat2, lon2, method="nearest")
    check("nearest в центрах растра точен",
          bool(np.array_equal(near_centers, height)),
          f"max diff {np.max(np.abs(near_centers - height))}")
    bil_centers = sampling.raster_values_at(
        height, lat2, lon2, method="bilinear")
    err_centers = float(np.max(np.abs(bil_centers - height)))
    check("bilinear в центрах растра совпадает (err <= 1e-9)",
          err_centers <= 1e-9, f"err={err_centers:.3e}")

    # Константное поле: bilinear воспроизводит точно (веса = 1, без выбросов).
    const = np.full((GRID_NY, GRID_NX), 1234.5)
    const_lat = np.array([90.0, 0.0, -45.0, -90.0, 23.7])
    const_lon = np.array([-180.0, -179.999, 0.0, 180.0, 270.0])
    val = sampling.raster_values_at(
        const, const_lat, const_lon, method="bilinear")
    err_const = float(np.max(np.abs(val - 1234.5)))
    check("bilinear: константное поле точно (err <= 1e-12)",
          err_const <= 1e-12, f"err={err_const:.3e}")

    # Замыкание долготы: ±180, 270/-90, 540/180 — одна точка сферы.
    for meth in ("nearest", "bilinear"):
        p1 = sampling.raster_values_at(height, 17.5, 180.0, method=meth)
        p2 = sampling.raster_values_at(height, 17.5, -180.0, method=meth)
        check(f"{meth}: lon 180 == -180", bool(p1 == p2), f"{p1} != {p2}")
        q1 = sampling.raster_values_at(height, -23.0, 270.0, method=meth)
        q2 = sampling.raster_values_at(height, -23.0, -90.0, method=meth)
        check(f"{meth}: lon 270 == -90", bool(q1 == q2), f"{q1} != {q2}")
        r1 = sampling.raster_values_at(height, 5.0, 540.0, method=meth)
        r2 = sampling.raster_values_at(height, 5.0, 180.0, method=meth)
        check(f"{meth}: lon 540 == 180", bool(r1 == r2), f"{r1} != {r2}")

    # Кламп широты к полюсу; выбор столбца полярного ряда по долготе.
    for meth in ("nearest", "bilinear"):
        a = sampling.raster_values_at(height, 90.0, 33.0, method=meth)
        b = sampling.raster_values_at(height, 95.0, 33.0, method=meth)
        check(f"{meth}: lat 90 == 95 (кламп)", bool(a == b), f"{a} != {b}")
        c = sampling.raster_values_at(height, -90.0, 33.0, method=meth)
        d = sampling.raster_values_at(height, -95.0, 33.0, method=meth)
        check(f"{meth}: lat -90 == -95 (кламп)", bool(c == d), f"{c} != {d}")
    n_pole = float(sampling.raster_values_at(
        height, 90.0, GRID_LON[3], method="nearest"))
    s_pole = float(sampling.raster_values_at(
        height, -90.0, GRID_LON[3], method="nearest"))
    check("nearest: полюс С — северный ряд, столбец 3",
          n_pole == float(height[0, 3]), f"{n_pole} != {height[0, 3]}")
    check("nearest: полюс Ю — южный ряд, столбец 3",
          s_pole == float(height[-1, 3]), f"{s_pole} != {height[-1, 3]}")
    # bilinear на полюсе не экстраполирует за пределы полярного ряда.
    b_pole = float(sampling.raster_values_at(
        height, 90.0, GRID_LON[3], method="bilinear"))
    check("bilinear: полюс С == значение северного ряда (столбец 3)",
          abs(b_pole - float(height[0, 3])) <= 1e-9,
          f"{b_pole} vs {height[0, 3]}")

    # Ничья на границе: меньший индекс строки/столбца; на шве — столбец 0.
    lon_field = np.tile(np.arange(GRID_NX, dtype=float), (GRID_NY, 1))
    lat_field = np.repeat(
        np.arange(GRID_NY, dtype=float)[:, None], GRID_NX, axis=1)
    boundary_lon = float(GRID_LON[0] + 7.5)     # между столбцами 0 и 1
    boundary_lon2 = float(GRID_LON[1] + 7.5)    # между столбцами 1 и 2
    v0 = float(sampling.raster_values_at(
        lon_field, float(GRID_LAT[0]), boundary_lon, method="nearest"))
    v1 = float(sampling.raster_values_at(
        lon_field, float(GRID_LAT[0]), boundary_lon2, method="nearest"))
    check("nearest: граница столбцов 0/1 -> столбец 0 (меньший id)",
          v0 == 0.0, f"{v0}")
    check("nearest: граница столбцов 1/2 -> столбец 1 (меньший id)",
          v1 == 1.0, f"{v1}")
    seam = float(sampling.raster_values_at(
        lon_field, float(GRID_LAT[0]), 180.0, method="nearest"))
    check("nearest: шов между столбцами 23/0 -> столбец 0",
          seam == 0.0, f"{seam}")
    boundary_lat = float(GRID_LAT[0] - 7.5)     # между строками 0 и 1
    boundary_lat2 = float(GRID_LAT[1] - 7.5)    # между строками 1 и 2
    r0 = float(sampling.raster_values_at(
        lat_field, boundary_lat, float(GRID_LON[0]), method="nearest"))
    r1 = float(sampling.raster_values_at(
        lat_field, boundary_lat2, float(GRID_LON[0]), method="nearest"))
    check("nearest: граница строк 0/1 -> строка 0 (меньший id)",
          r0 == 0.0, f"{r0}")
    check("nearest: граница строк 1/2 -> строка 1 (меньший id)",
          r1 == 1.0, f"{r1}")

    # Явные центры сетки (2×4): точность и шов.
    c_lat = np.array([45.0, -45.0])
    c_lon = np.array([-135.0, -45.0, 45.0, 135.0])
    small = np.array([[0.0, 1.0, 2.0, 3.0], [4.0, 5.0, 6.0, 7.0]])
    check("custom: nearest в центре (45, -45) == 1",
          float(sampling.raster_values_at(
              small, 45.0, -45.0, method="nearest",
              lat_centers=c_lat, lon_centers=c_lon)) == 1.0)
    check("custom: bilinear в центре (-45, 135) == 7",
          abs(float(sampling.raster_values_at(
              small, -45.0, 135.0, method="bilinear",
              lat_centers=c_lat, lon_centers=c_lon)) - 7.0) <= 1e-12)
    mid_eq = float(sampling.raster_values_at(
        small, 0.0, -90.0, method="bilinear",
        lat_centers=c_lat, lon_centers=c_lon))
    check("custom: bilinear в середине ячейки == 2.5",
          abs(mid_eq - 2.5) <= 1e-12, f"{mid_eq}")
    seam_eq = float(sampling.raster_values_at(
        small, 0.0, 180.0, method="bilinear",
        lat_centers=c_lat, lon_centers=c_lon))
    seam_eq_m = float(sampling.raster_values_at(
        small, 0.0, -180.0, method="bilinear",
        lat_centers=c_lat, lon_centers=c_lon))
    check("custom: bilinear на шве (180 == -180) == 3.5",
          abs(seam_eq - 3.5) <= 1e-12 and seam_eq == seam_eq_m,
          f"{seam_eq} / {seam_eq_m}")

    # Ошибки валидации.
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(np.zeros(5), 0.0, 0.0),
        "1D raster")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(np.zeros((1, 4)), 0.0, 0.0),
        "shape ny=1")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(np.zeros((4, 1)), 0.0, 0.0),
        "shape nx=1")
    bad = height.copy()
    bad[2, 3] = np.nan
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(bad, 0.0, 0.0), "NaN raster")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(height, 0.0, 0.0, method="cubic"),
        "method cubic")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(
            height, 0.0, 0.0, lat_centers=GRID_LAT[:-1]),
        "lat_centers shape")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(
            height, 0.0, 0.0, lat_centers=GRID_LAT[::-1]),
        "lat_centers ascending")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(
            height, 0.0, 0.0, lon_centers=GRID_LON[::-1]),
        "lon_centers descending")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(
            height, 0.0, 0.0,
            lon_centers=np.linspace(-180.0, 180.0, 5)),
        "lon_centers span 360")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(height, np.inf, 0.0),
        "lat inf")
    _assert_raises_value_error(
        lambda: sampling.raster_values_at(height, 0.0, np.nan),
        "lon nan")
    print("raster_values_at direct ok")


def test_synthetic_mesh_and_sampling():
    mesh = build_synthetic_mesh()
    check("synthetic: 8 ячеек", mesh.n_cells == 8)
    check("synthetic: 12 рёбер", mesh.n_edges == 12)
    area_sum = sum(c.area_m2 for c in mesh.cells)
    sphere = 4.0 * math.pi * RADIUS_M ** 2
    rel_area = abs(area_sum - sphere) / sphere
    check("synthetic: Σarea == 4πR² (rel <= 1e-12)", rel_area <= 1e-12,
          f"rel={rel_area:.3e}")
    check("synthetic: id = 0..7",
          all(c.id == i for i, c in enumerate(mesh.cells)))
    check("synthetic: соседей >= 3", all(len(c.neighbors) >= 3
                                         for c in mesh.cells))
    sym = True
    for c in mesh.cells:
        for nb in c.neighbors:
            if c.id not in mesh.cells[nb].neighbors:
                sym = False
    check("synthetic: соседи симметричны", sym)
    pairs = [(e.a, e.b) for e in mesh.edges]
    check("synthetic: рёбра a<b, отсортированы, уникальны",
          pairs == sorted(pairs) and all(a < b for a, b in pairs)
          and len(set(pairs)) == len(pairs))
    edge_set = set(pairs)
    nb_edges = {
        (min(c.id, nb), max(c.id, nb))
        for c in mesh.cells for nb in c.neighbors
    }
    check("synthetic: рёбра ↔ соседи взаимно однозначны",
          edge_set == nb_edges)
    check("synthetic: длины рёбер > 0 и shared > 0",
          all(e.length_m > 0.0 and e.shared_length_m > 0.0
              for e in mesh.edges))
    polys_ok = True
    for c in mesh.cells:
        if not c.polygon:
            polys_ok = False
            continue
        for piece in c.polygon:
            for ring in piece:
                if len(ring) < 4 or ring[0] != ring[-1]:
                    polys_ok = False
                for lon, lat in ring:
                    if not (-180.0 <= lon <= 180.0
                            and -90.0 <= lat <= 90.0):
                        polys_ok = False
    check("synthetic: полигоны непусты/замкнуты/в диапазоне", polys_ok)

    exp_lat = np.array(LAT_CELLS)
    exp_lon = np.array([LON_CELLS[i % 4] for i in range(8)])
    m_lat, m_lon = sampling.mesh_center_latlon(mesh)
    check("mesh_center_latlon: широты центров",
          np.array_equal(m_lat, exp_lat))
    check("mesh_center_latlon: долготы центров",
          np.array_equal(m_lon, exp_lon))
    check("sample_latitude: точные центры (копия)",
          np.array_equal(sampling.sample_latitude(mesh), exp_lat)
          and sampling.sample_latitude(mesh) is not m_lat)
    check("sample_longitude: точные центры (копия)",
          np.array_equal(sampling.sample_longitude(mesh), exp_lon)
          and sampling.sample_longitude(mesh) is not m_lon)

    height = make_height_raster()
    height_before = height.copy()
    cells_before = [
        (c.id, c.center_lon, c.center_lat, c.area_m2,
         [list(r) for piece in c.polygon for ring in piece for r in ring],
         list(c.neighbors))
        for c in mesh.cells
    ]
    edges_before = [(e.a, e.b, e.length_m, e.shared_length_m)
                    for e in mesh.edges]
    xyz_before = mesh.centers_xyz.copy()

    # Прямое сравнение с raster_values_at в центрах меша.
    bil = sampling.sample_raster(mesh, height, method="bilinear")
    near = sampling.sample_raster(mesh, height, method="nearest")
    bil_ref = sampling.raster_values_at(
        height, m_lat, m_lon, method="bilinear")
    near_ref = sampling.raster_values_at(
        height, m_lat, m_lon, method="nearest")
    check("sample bilinear: shape (8,), float64",
          bil.shape == (8,) and bil.dtype == np.float64)
    check("sample bilinear == raster_values_at (<=1e-12)",
          float(np.max(np.abs(bil - bil_ref))) <= 1e-12,
          f"max={np.max(np.abs(bil - bil_ref)):.3e}")
    check("sample nearest: shape (8,), float64, точно",
          near.shape == (8,) and near.dtype == np.float64
          and bool(np.array_equal(near, near_ref)))
    check("sample_bilinear == sample_raster(bilinear)",
          np.array_equal(sampling.sample_bilinear(mesh, height), bil))
    check("sample_nearest == sample_raster(nearest)",
          np.array_equal(sampling.sample_nearest(mesh, height), near))
    check("bilinear: значения конечны", bool(np.all(np.isfinite(bil))))

    # Mesh без centers_xyz даёт побитово тот же результат.
    mesh_noxyz = build_synthetic_mesh(with_xyz=False)
    bil2 = sampling.sample_raster(mesh_noxyz, height, method="bilinear")
    near2 = sampling.sample_raster(mesh_noxyz, height, method="nearest")
    check("centers_xyz=None: bilinear побитово равен",
          bool(np.array_equal(bil, bil2)))
    check("centers_xyz=None: nearest побитово равен",
          bool(np.array_equal(near, near2)))

    # Входной растр и геометрия меша не изменились.
    check("входной растр не изменён", np.array_equal(height, height_before))
    cells_after = [
        (c.id, c.center_lon, c.center_lat, c.area_m2,
         [list(r) for piece in c.polygon for ring in piece for r in ring],
         list(c.neighbors))
        for c in mesh.cells
    ]
    check("геометрия ячеек меша не изменена",
          cells_after == cells_before)
    check("рёбра меша не изменены",
          [(e.a, e.b, e.length_m, e.shared_length_m)
           for e in mesh.edges] == edges_before)
    check("centers_xyz меша не изменён",
          np.array_equal(mesh.centers_xyz, xyz_before))
    check("кэш _index меша не тронут", mesh._index is None)

    # sample_inputs: состав, типы, равенство отдельным функциям, детерминизм.
    water = make_water_mask()
    water_before = water.copy()
    inputs = sampling.sample_inputs(mesh, height, water)
    check("sample_inputs: ключи",
          set(inputs) == {"height_m", "is_water", "lat_deg", "lon_deg"})
    check("sample_inputs: dtypes float64/uint8/float64/float64",
          inputs["height_m"].dtype == np.float64
          and inputs["is_water"].dtype == np.uint8
          and inputs["lat_deg"].dtype == np.float64
          and inputs["lon_deg"].dtype == np.float64)
    check("sample_inputs: shapes (8,)",
          all(arr.shape == (8,) for arr in inputs.values()))
    check("sample_inputs: height_m == sample_bilinear",
          np.array_equal(inputs["height_m"], bil))
    check("sample_inputs: lat/lon == центры",
          np.array_equal(inputs["lat_deg"], exp_lat)
          and np.array_equal(inputs["lon_deg"], exp_lon))
    w_bool = sampling.sample_water_mask(mesh, water)
    w_u8 = sampling.sample_water_mask(mesh, water.astype(np.uint8))
    w_ref = np.asarray(
        sampling.raster_values_at(water, m_lat, m_lon, method="nearest"),
        dtype=np.uint8)
    check("water mask bool: uint8 {0,1} == nearest",
          w_bool.dtype == np.uint8
          and bool(np.all((w_bool == 0) | (w_bool == 1)))
          and bool(np.array_equal(w_bool, w_ref)))
    check("water mask uint8: совпадает с bool",
          np.array_equal(w_bool, w_u8))
    check("sample_inputs: is_water == sample_water_mask",
          np.array_equal(inputs["is_water"], w_bool))
    check("входная маска не изменена", np.array_equal(water, water_before))

    # Детерминизм повторного вызова и при centers_xyz=None.
    inputs_again = sampling.sample_inputs(mesh, height, water)
    check("детерминизм: повтор bitwise равен",
          all(np.array_equal(inputs[k], inputs_again[k]) for k in inputs))
    inputs_noxyz = sampling.sample_inputs(mesh_noxyz, height, water)
    check("детерминизм: centers_xyz=None bitwise равен",
          all(np.array_equal(inputs[k], inputs_noxyz[k]) for k in inputs))

    # Озёра: пары (ci, cj) = (столбец, строка) отмечаются как вода.
    lakes = [{"cells": [(5, 3), (6, 4)]}]
    water_lakes = water.copy()
    water_lakes[3, 5] = True
    water_lakes[4, 6] = True
    w_lake_ref = np.asarray(sampling.raster_values_at(
        water_lakes, m_lat, m_lon, method="nearest"), dtype=np.uint8)
    w_lake = sampling.sample_water_mask(mesh, water, lakes=lakes)
    check("lakes: overlay (ci,cj) применён до сэмплирования",
          bool(np.array_equal(w_lake, w_lake_ref)))
    check("lakes: входная маска не изменена",
          np.array_equal(water, water_before))

    # Ошибки маски/входов.
    _assert_raises_value_error(
        lambda: sampling.sample_water_mask(
            mesh, np.full((GRID_NY, GRID_NX), 0.5)),
        "water float 0.5")
    _assert_raises_value_error(
        lambda: sampling.sample_water_mask(
            mesh, np.full((GRID_NY, GRID_NX), 2, dtype=int)),
        "water int 2")
    _assert_raises_value_error(
        lambda: sampling.sample_water_mask(
            mesh, water, lakes=[{"cells": [(GRID_NX, 0)]}]),
        "lakes col out of range")
    _assert_raises_value_error(
        lambda: sampling.sample_water_mask(
            mesh, water, lakes=[{"cells": [(0, -1)]}]),
        "lakes row out of range")
    _assert_raises_value_error(
        lambda: sampling.sample_water_mask(mesh, water, lakes=["bad"]),
        "lakes not mapping")
    _assert_raises_value_error(
        lambda: sampling.sample_inputs(mesh, height, water[:-1]),
        "sample_inputs shape mismatch")
    _assert_raises_value_error(
        lambda: sampling.sample_inputs(
            mesh, height, water, height_method="cubic"),
        "sample_inputs height_method")
    print("synthetic mesh/sampling ok")


def test_inverse_check_and_conservation():
    mesh = build_synthetic_mesh()
    height = make_height_raster()

    # 1) Контрольные точки по умолчанию = центры меша; nearest точен.
    near_values = sampling.sample_nearest(mesh, height)
    rep_near = sampling.inverse_check(
        mesh, near_values, height, method="nearest")
    check("inverse nearest: n_points == 8 и assignment nearest_center",
          rep_near["n_points"] == 8
          and rep_near["assignment"] == "nearest_center"
          and rep_near["method"] == "nearest"
          and rep_near["reference_method"] == "nearest")
    check("inverse nearest: ошибка ровно 0, все 8 совпадений",
          rep_near["max_abs_error"] == 0.0
          and rep_near["mean_abs_error"] == 0.0
          and rep_near["rms_error"] == 0.0
          and rep_near["relative_max_error"] == 0.0
          and rep_near["exact_match_count"] == 8
          and rep_near["mismatch_count"] == 0
          and rep_near["exact_match_fraction"] == 1.0
          and rep_near["ok"] is True,
          str(rep_near))

    # 2) Контрольные точки по умолчанию = центры меша; bilinear совпадает.
    bil_values = sampling.sample_bilinear(mesh, height)
    rep_bil = sampling.inverse_check(
        mesh, bil_values, height, method="bilinear", tol=1e-12)
    check("inverse bilinear: ошибка <= 1e-12, ok=True",
          rep_bil["max_abs_error"] <= 1e-12
          and rep_bil["exact_match_count"] == 8
          and rep_bil["mismatch_count"] == 0
          and rep_bil["ok"] is True,
          str(rep_bil))

    # 3) Известная ошибка: константный растр 5, у ячейки 0 значение 7.
    const_raster = np.full((GRID_NY, GRID_NX), 5.0)
    vals = np.full(8, 5.0)
    vals[0] = 7.0
    rep = sampling.inverse_check(
        mesh, vals, const_raster, method="nearest", tol=0.0)
    exp_mean = 2.0 / 8.0
    exp_rms = math.sqrt(4.0 / 8.0)
    check("inverse известная ошибка: max=2, mean=0.25, rms=sqrt(0.5)",
          abs(rep["max_abs_error"] - 2.0) <= 1e-12
          and abs(rep["mean_abs_error"] - exp_mean) <= 1e-12
          and abs(rep["rms_error"] - exp_rms) <= 1e-12
          and abs(rep["relative_max_error"] - 0.4) <= 1e-12,
          str(rep))
    check("inverse известная ошибка: 7 совпадений, 1 несовпадение, ok=False",
          rep["exact_match_count"] == 7
          and rep["mismatch_count"] == 1
          and abs(rep["exact_match_fraction"] - 7.0 / 8.0) <= 1e-15
          and rep["ok"] is False)
    rep_tol = sampling.inverse_check(
        mesh, vals, const_raster, method="nearest", tol=2.0)
    check("inverse tol=2.0: ok=True", rep_tol["ok"] is True)

    # 4) Явные контрольные точки и cell_lookup; аргументы передаются как есть.
    calls = []

    def lookup(lat, lon):
        calls.append((lat, lon))
        return 2

    rep_lookup = sampling.inverse_check(
        mesh, np.full(8, 5.0), const_raster, method="nearest",
        lat=[10.0, -20.0], lon=[30.0, 180.0], cell_lookup=lookup, tol=0.0)
    check("inverse cell_lookup: n_points=2, assignment=cell_lookup",
          rep_lookup["n_points"] == 2
          and rep_lookup["assignment"] == "cell_lookup"
          and rep_lookup["ok"] is True
          and abs(rep_lookup["max_abs_error"]) <= 1e-12)
    check("inverse cell_lookup: вызовы (lat, lon) в порядке точек",
          calls == [(10.0, 30.0), (-20.0, 180.0)], str(calls))
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[0.0], lon=[0.0],
            cell_lookup=lambda la, lo: 99),
        "cell_lookup вне диапазона")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[0.0], lon=[0.0],
            cell_lookup=lambda la, lo: 1.5),
        "cell_lookup дробный")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[0.0], lon=[0.0],
            cell_lookup="not-callable"),
        "cell_lookup не callable")

    # 5) Контрольные точки — центры растра: bilinear в них равен растру.
    #    Для ячейки меша берётся nearest-центр; проверяем отчёт и валидацию.
    pts_lat = GRID_LAT[[0, 3, 6, 9]]
    pts_lon = GRID_LON[[0, 5, 11, 23]]
    rep_pts = sampling.inverse_check(
        mesh, bil_values, height, method="bilinear",
        lat=pts_lat, lon=pts_lon, tol=0.0)
    check("inverse явные точки lat/lon: n_points=4, отчёт конечен",
          rep_pts["n_points"] == 4
          and math.isfinite(rep_pts["max_abs_error"])
          and rep_pts["max_abs_error"] >= 0.0
          and rep_pts["exact_match_count"] + rep_pts["mismatch_count"] == 4,
          str(rep_pts))
    # Точная формула mean_abs_error = sum|values[cell]-raster(point)|/K:
    # проверяем через assignment nearest_center напрямую.
    idx = sampling.nearest_cell_indices(mesh, pts_lat, pts_lon)
    ref_pts = sampling.raster_values_at(
        height, pts_lat, pts_lon, method="bilinear")
    expected_abs = np.abs(bil_values[idx] - ref_pts)
    check("inverse явные точки: mean_abs_error == сумме по nearest-центрам",
          abs(rep_pts["mean_abs_error"] - float(np.mean(expected_abs)))
          <= 1e-12 and abs(rep_pts["max_abs_error"]
                           - float(np.max(expected_abs))) <= 1e-12,
          str(rep_pts))

    # 6) Пустой набор контрольных точек.
    rep_empty = sampling.inverse_check(
        mesh, near_values, height, method="nearest", lat=[], lon=[])
    check("inverse пустые точки: n_points=0, ok=True",
          rep_empty["n_points"] == 0 and rep_empty["ok"] is True
          and rep_empty["exact_match_fraction"] == 1.0)

    # 7) Маска воды: nearest даёт точное совпадение на центрах меша.
    water = make_water_mask()
    w_values = sampling.sample_water_mask(mesh, water)
    rep_mask = sampling.inverse_check(
        mesh, w_values, water, method="nearest", tol=0.0)
    check("inverse маска воды: 0 несовпадений, max_abs_error=0",
          rep_mask["max_abs_error"] == 0.0
          and rep_mask["mismatch_count"] == 0
          and rep_mask["exact_match_count"] == 8
          and rep_mask["ok"] is True,
          str(rep_mask))

    # 8) Валидация inverse_check.
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[0.0], lon=None),
        "lat без lon")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[0.0, 1.0], lon=[0.0]),
        "lat/lon разной длины")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, lat=[95.0], lon=[0.0]),
        "lat вне диапазона")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals[:-1], const_raster),
        "values неверной длины")
    bad_vals = vals.copy()
    bad_vals[0] = np.nan
    _assert_raises_value_error(
        lambda: sampling.inverse_check(mesh, bad_vals, const_raster),
        "values NaN")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, tol=-1.0),
        "tol < 0")
    _assert_raises_value_error(
        lambda: sampling.inverse_check(
            mesh, vals, const_raster, method="cubic"),
        "method cubic")

    # 9) conservation_report: константа и симметричное поле — точно.
    const_vals = np.full(8, 1234.0)
    cons_const = sampling.conservation_report(
        mesh, const_vals, np.full((GRID_NY, GRID_NX), 1234.0))
    check("conservation константа: средние 1234, rel_diff <= 1e-15",
          abs(cons_const["mesh_mean"] - 1234.0) <= 1e-12
          and abs(cons_const["raster_mean"] - 1234.0) <= 1e-12
          and cons_const["abs_diff"] <= 1e-12
          and cons_const["rel_diff"] <= 1e-15
          and cons_const["n_cells"] == 8,
          str(cons_const))

    temp_raster = raster_from_func(analytic_temperature)
    temp_vals = analytic_temperature(
        np.array([LAT_CELLS[i] for i in range(8)]),
        np.array([LON_CELLS[i % 4] for i in range(8)]),
    )
    cons_temp = sampling.conservation_report(mesh, temp_vals, temp_raster)
    check("conservation 1+0.1*sin(lat): средние 1.0 (rel <= 1e-9)",
          abs(cons_temp["mesh_mean"] - 1.0) <= 1e-9
          and abs(cons_temp["raster_mean"] - 1.0) <= 1e-9
          and cons_temp["rel_diff"] <= 1e-9,
          str(cons_temp))

    cons_height = sampling.conservation_report(mesh, bil_values, height)
    check("conservation гладкий рельеф: отчёт конечен, rel_diff <= 1e-9",
          all(math.isfinite(cons_height[k])
              for k in ("mesh_mean", "raster_mean", "abs_diff", "rel_diff"))
          and cons_height["rel_diff"] <= 1e-9,
          str(cons_height))

    _assert_raises_value_error(
        lambda: sampling.conservation_report(mesh, vals[:-1], height),
        "conservation values длина")
    bad_cons = const_vals.copy()
    bad_cons[2] = np.inf
    _assert_raises_value_error(
        lambda: sampling.conservation_report(mesh, bad_cons, height),
        "conservation values inf")
    print("inverse_check/conservation ok")


if __name__ == "__main__":
    test_api_and_default_centers()
    test_raster_values_at_direct()
    test_synthetic_mesh_and_sampling()
    test_inverse_check_and_conservation()
    if FAILURES:
        print(f"\nПРОВАЛЕНО проверок: {FAILURES}")
        raise SystemExit(1)
    print("\nвсе проверки sampling пройдены")
