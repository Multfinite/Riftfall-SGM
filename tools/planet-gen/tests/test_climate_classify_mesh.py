#!/usr/bin/env python3
"""Тесты CLASSIFY и слияния регионов на полигональных ячейках Mesh (T05).

Покрывает:
- ячеечный режим `classify.py`: `classify_cells`, `classify_mesh`,
  `monthly_precip_climatology_cells`, `thermal_equator_lat_cells`,
  `koppen_legend`, `biome_legend` — точная классификация известных климатов
  (Af/BWh/Aw/BSh/Cfb/Csa/Dfc/ET/EF), порог сухости Peel 2007 по сезонности,
  биомы Уиттекера (ничья → меньший id), аридитет Харгривса, сглаживание по
  графу соседей (аналог 3x3), детерминизм, `uint8`-коды и совместимость
  легенд с растровым путём;
- новый `regions.py`: слияние связных ячеек одного класса в регионы по
  графу соседей `Mesh` (обход, без изополос): детерминированный порядок по
  min cell id, площадь/центр/атрибуты, MultiPolygon из колец меша,
  round-trip регион → множество ячеек (`cells`, `region_labels`),
  идемпотентность, `min_cells`, ошибки входов;
- на реальном меше (`mesh.build_mesh(freq=4, refine_levels=0)`): синтетические
  поля → ожидаемые классы и границы (2 полушария → 2 региона), регионы
  Кёппена/биомов покрывают все ячейки, связны и максимальны.

Растровый путь `classify.classify` не изменён и проверяется отдельным
`tests/test_climate_classify.py` (зелёный прогон — в отчёте T05).

Запуск standalone: `python tests/test_climate_classify_mesh.py` (cwd
`tools/planet-gen`).
"""

from __future__ import annotations

import copy
import json
import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import classify, mesh, regions, sampling  # noqa: E402

FAILURES = 0
MESH_FREQ = 4          # N = 162, равномерная база без сгущения
MESH_REFINE_LEVELS = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def assert_value_error(fn, name: str) -> None:
    try:
        fn()
    except ValueError:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001
        check(name, False, f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не выброшен")


def even(total: float) -> list[float]:
    return [total / 12.0] * 12


def single_cell_profile(t_by_month, p_by_month, p_year, lat_deg):
    """Одноячеечные поля для `classify_cells` и растрового `classify`."""
    t = np.asarray(t_by_month, dtype=float)
    p_m = np.asarray(p_by_month, dtype=float)
    sbar = np.full(12, 340.0)
    cells = classify.classify_cells(
        t.reshape(12, 1), np.array([float(p_year)]),
        np.array([float(lat_deg)]), sbar.reshape(12, 1),
        precip_month=p_m.reshape(12, 1),
    )
    raster = classify.classify(
        t.reshape(12, 1, 1), np.array([[float(p_year)]]),
        np.array([float(lat_deg)]), sbar.reshape(12, 1, 1),
        precip_month=p_m.reshape(12, 1, 1),
    )
    return cells, raster


def make_grid_mesh(cells_spec):
    """Синтетический Mesh из ячеек `(neighbors, lon, lat, area, class)`.

    Квадратный полигон 1°×1° вокруг центра; используется только для проверки
    графа/слияния (глобальная геометрия сферы не требуется).
    """
    cells = []
    for i, (neighbors, lon, lat, area) in enumerate(cells_spec):
        h = 0.5
        ring = [[lon - h, lat - h], [lon + h, lat - h],
                [lon + h, lat + h], [lon - h, lat + h],
                [lon - h, lat - h]]
        cells.append(mesh.Cell(
            id=i, center_lon=float(lon), center_lat=float(lat),
            area_m2=float(area), polygon=[[ring]],
            neighbors=[int(j) for j in neighbors],
        ))
    return mesh.Mesh(radius_m=6371000.0, cells=cells, edges=[])


def ring_graph_mesh(n: int):
    """Циклический граф из n ячеек (каждая соединена с двумя соседями)."""
    spec = []
    for i in range(n):
        lon = -40.0 + 10.0 * i
        spec.append(([(i - 1) % n, (i + 1) % n], lon, 0.0, 1.0))
    return make_grid_mesh(spec)


def connected_within(mesh_obj, members: set[int]) -> bool:
    if not members:
        return False
    start = next(iter(members))
    seen = {start}
    stack = [start]
    while stack:
        u = stack.pop()
        for v in mesh_obj.cells[u].neighbors:
            if v in members and v not in seen:
                seen.add(v)
                stack.append(v)
    return seen == members


def main() -> int:
    # ── 0. API ─────────────────────────────────────────────────────────────
    for name in ("classify_cells", "classify_mesh",
                 "monthly_precip_climatology_cells",
                 "thermal_equator_lat_cells", "koppen_legend", "biome_legend",
                 "classify", "koppen_str", "biome_name"):
        check(f"classify: экспорт {name}", hasattr(classify, name))
    for name in ("build_regions", "merge_regions", "region_labels"):
        check(f"regions: экспорт {name}", hasattr(regions, name))
    check("regions: merge_regions == build_regions",
          regions.merge_regions is regions.build_regions)

    # ── 1. Точная классификация известных климатов (ячейки == растр) ───────
    m = list(range(12))
    cases = [
        ("Af", [27.0] * 12, even(2500.0), 2500.0, 5.0,
         (1 << 5) | 1, 1, "TropicalRainForest"),
        ("BWh", [30.0] * 12, even(20.0), 20.0, 20.0,
         (2 << 5) | 4, 4, "SubtropicalDesert"),
        ("Aw", [27.0] * 12, [30.0] + [1470.0 / 11.0] * 11, 1500.0, 5.0,
         (1 << 5) | 3, 2, None),
        ("BSh", [20.0] * 12, even(40.0), 40.0, 20.0,
         (2 << 5) | 6, None, None),
        ("Cfb", [10.0 + 7.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0)
                 for k in m], even(900.0), 900.0, 45.0,
         (3 << 5) | 9, 7, "TemperateDeciduousForest"),
        ("Csa", [14.0 + 9.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0)
                 for k in m],
         [50.0 if k in (7, 8, 9, 10, 11, 0) else 0.0 for k in m],
         300.0, 40.0, (3 << 5) | 12, None, None),
        ("Dfc", [-12.0, -10.0, -5.0, 2.0, 9.0, 15.0, 18.0, 16.0, 10.0,
                 3.0, -4.0, -10.0], even(500.0), 500.0, 60.0,
         (4 << 5) | 10, None, None),
        ("ET", [4.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0)
                for k in m], even(150.0), 150.0, 80.0,
         (5 << 5) | 20, 11, "Tundra"),
        ("EF", [-8.0 + 4.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0)
                for k in m], even(100.0), 100.0, 85.0,
         (5 << 5) | 21, None, None),
    ]
    for name, t_m, p_m, p_year, lat, exp_code, exp_biome, exp_biome_name in cases:
        cells, raster = single_cell_profile(t_m, p_m, p_year, lat)
        code = int(cells["koppen"][0])
        got = classify.koppen_str(code)
        check(f"{name}: classify_cells → {name} (код {exp_code})",
              got == name and code == exp_code,
              f"code={code} str={got} ожидалось {name}/{exp_code}")
        check(f"{name}: совпадение ячеечного и растрового кодов/биома/сухости",
              int(raster["koppen"][0, 0]) == code
              and int(raster["biome_id"][0, 0]) == int(cells["biome_id"][0])
              and int(raster["aridity"][0, 0]) == int(cells["aridity"][0]),
              f"cell=({code},{int(cells['biome_id'][0])},{int(cells['aridity'][0])}) "
              f"raster=({int(raster['koppen'][0, 0])},{int(raster['biome_id'][0, 0])},"
              f"{int(raster['aridity'][0, 0])})")
        if exp_biome is not None:
            check(f"{name}: биом id={exp_biome} ({exp_biome_name})",
                  int(cells["biome_id"][0]) == exp_biome,
                  f"biome={int(cells['biome_id'][0])}")
        if exp_biome_name is not None:
            check(f"{name}: имя биома {exp_biome_name}",
                  classify.biome_name(int(cells["biome_id"][0])) == exp_biome_name)

    # Биом: равенство расстояний → меньший biomeId (как в растровом тесте)
    tie_biomes = [
        {"id": 5, "name": "Later", "points": [(10.0, 1000.0)]},
        {"id": 2, "name": "Earlier", "points": [(10.0, 1000.0)]},
    ]
    res_tie = classify.classify_cells(
        np.full((12, 2), 10.0), np.full(2, 1000.0),
        np.array([45.0, -45.0]), np.full((12, 2), 340.0),
        precip_month=np.full((12, 2), 1000.0 / 12.0), biomes=tie_biomes,
    )
    check("Биом: равенство расстояний → меньший biomeId (ячейки)",
          {int(v) for v in res_tie["biome_id"]} == {2},
          str(res_tie["biome_id"].tolist()))

    # Порог сухости Peel 2007 по сезонности (зима/лето)
    p_winter = [50.0 if k in (7, 8, 9, 10, 11, 0) else 0.0 for k in m]
    cells_w, _ = single_cell_profile([10.0] * 12, p_winter, 300.0, 40.0)
    check("Порог сухости: >= 2/3 зимой → P_th = 2·MAT = 20",
          abs(float(cells_w["p_th"][0]) - 20.0) < 1e-9,
          f"p_th={float(cells_w['p_th'][0])}")
    p_summer = [50.0 if k in (2, 3, 4, 5, 6) else 0.0 for k in m]
    cells_s, _ = single_cell_profile([10.0] * 12, p_summer, 250.0, 40.0)
    # сумма 5*50=250, 100% летом (>=2/3) → P_th = 2·MAT + 28 = 48
    check("Порог сухости: >= 2/3 летом → P_th = 2·MAT + 28 = 48",
          abs(float(cells_s["p_th"][0]) - 48.0) < 1e-9,
          f"p_th={float(cells_s['p_th'][0])}")

    # Аридитет по Харгривсу: точная формула PET
    cells_a, _ = single_cell_profile([10.0] * 12, even(300.0), 300.0, 45.0)
    ra = 340.0 * 86400.0e-6
    dt_h = min(max((10.0 - 10.0) / 3.0, 2.0), 20.0)
    pet_day = 0.0023 * ra * (10.0 + 17.8) * math.sqrt(dt_h)
    pet_year = pet_day * 12.0 * (365.25 / 12.0)
    exp_arid = int(np.clip(100.0 * 300.0 / pet_year, 0.0, 255.0))
    check("Аридитет: 100·P/PET по Харгривсу (точное значение)",
          int(cells_a["aridity"][0]) == exp_arid,
          f"получено {int(cells_a['aridity'][0])}, ожидалось {exp_arid}")
    res_zero = classify.classify_cells(
        np.full((12, 1), 10.0), np.array([300.0]), np.array([45.0]),
        np.zeros((12, 1)), precip_month=np.full((12, 1), 25.0))
    check("Аридитет: Ra=0 (PET=0) → 255", int(res_zero["aridity"][0]) == 255)

    # Месячные осадки по ячейкам: сумма = годовая, совпадение с растром
    p_year_cells = np.array([300.0, 1500.0])
    t_for_p = np.stack([np.linspace(-10.0, 20.0, 12),
                        np.linspace(25.0, 27.0, 12)], axis=1)
    pm_cells = classify.monthly_precip_climatology_cells(p_year_cells, t_for_p)
    check("monthly_precip_climatology_cells: сумма по месяцам = P_год",
          np.allclose(pm_cells.sum(axis=0), p_year_cells, rtol=0, atol=1e-9))
    check("monthly_precip_climatology_cells: тёплый месяц влажнее холодного",
          float(pm_cells[6, 0]) > float(pm_cells[0, 0]))
    pm_raster = classify.monthly_precip_climatology(
        p_year_cells.reshape(1, 2), t_for_p.reshape(12, 1, 2))
    check("monthly_precip_climatology_cells == растровый вариант",
          np.allclose(pm_cells, pm_raster.reshape(12, 2), rtol=0, atol=1e-12))

    # Детерминизм, формы, uint8
    lat_probe = np.linspace(80.0, -80.0, 5)
    t_probe = np.stack([
        (30.0 - 60.0 * np.abs(lat_probe) / 90.0)
        + 6.0 * np.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m
    ])
    p_probe = 2000.0 * np.exp(-(lat_probe / 25.0) ** 2) + 30.0
    s_probe = np.full((12, 5), 340.0)
    r1 = classify.classify_cells(t_probe, p_probe, lat_probe, s_probe)
    r2 = classify.classify_cells(t_probe, p_probe, lat_probe, s_probe)
    det = (all(np.array_equal(r1[k], r2[k]) for k in r1
               if isinstance(r1[k], np.ndarray))
           and r1["thermal_equator_lat"] == r2["thermal_equator_lat"])
    check("classify_cells: детерминизм (два прогона равны)", det)
    check("classify_cells: формы выходов (N,) и uint8 коды",
          r1["koppen"].shape == (5,) and r1["biome_id"].shape == (5,)
          and r1["aridity"].shape == (5,)
          and r1["koppen"].dtype == np.uint8
          and r1["biome_id"].dtype == np.uint8
          and r1["aridity"].dtype == np.uint8
          and r1["mat"].shape == (5,))
    check("classify_cells: aridity в [0, 255]",
          int(r1["aridity"].min()) >= 0 and int(r1["aridity"].max()) <= 255)

    # Легенды совместимы с растровым форматом polygons/climate-points
    leg_k = classify.koppen_legend(r1["koppen"])
    check("koppen_legend: ключи-строки кодов → koppen_str",
          set(leg_k) == {str(int(c)) for c in np.unique(r1["koppen"])}
          and all(leg_k[str(int(c))] == classify.koppen_str(int(c))
                  for c in np.unique(r1["koppen"])))
    leg_b = classify.biome_legend(r1["biome_id"])
    check("biome_legend: ключи-строки id → имена биомов",
          set(leg_b) == {str(int(v)) for v in np.unique(r1["biome_id"])}
          and all(leg_b[str(int(v))] == classify.biome_name(int(v))
                  for v in np.unique(r1["biome_id"])))
    custom_leg = classify.biome_legend(np.array([2, 5, 9]), biomes=tie_biomes)
    check("biome_legend: пользовательская таблица + неизвестный id → '?'",
          custom_leg == {"2": "Earlier", "5": "Later", "9": "?"})

    # Термический экватор: пояс с максимумом зонального T
    lat_te = np.array([-60.0, -30.0, 0.0, 30.0, 60.0])
    mat_te = np.array([0.0, 30.0, 10.0, 0.0, -20.0])
    t_te = np.stack([mat_te] * 12, axis=0)
    got_te = classify.thermal_equator_lat_cells(t_te, lat_te)
    check("thermal_equator_lat_cells: максимум T на −30° → центр пояса −32.5°",
          abs(got_te - (-32.5)) < 1e-12, f"lat_te={got_te}")
    check("thermal_equator_lat_cells: плоский профиль → 0°",
          classify.thermal_equator_lat_cells(
              np.full((12, 3), 12.0), np.array([-50.0, 0.0, 50.0])) == 0.0)
    # Веса площадей: два пояса, внутри пояса 2.5° вес перевешивает
    lat_w = np.array([1.0, 4.0, -20.0])
    mat_w = np.array([0.0, 40.0, 25.0])
    t_w = np.stack([mat_w] * 12, axis=0)
    te_unw = classify.thermal_equator_lat_cells(t_w, lat_w)
    te_w = classify.thermal_equator_lat_cells(
        t_w, lat_w, areas=np.array([1.0, 1000.0, 1.0]))
    check("thermal_equator_lat_cells: веса площадей меняют победивший пояс",
          abs(te_unw - (-22.5)) < 1e-12 and abs(te_w - 2.5) < 1e-12,
          f"без весов {te_unw}, с весами {te_w}")

    # Сглаживание по графу (аналог 3x3): выброс гаснет, вход не меняется
    small = ring_graph_mesh(5)
    t_spike = np.full((12, 5), 27.0)
    p_spike = np.full(5, 2500.0)
    p_spike[0] = 10.0  # точечный «пустынный» выброс
    pm_spike = np.stack([p_spike / 12.0] * 12)
    t_copy = t_spike.copy()
    p_copy = p_spike.copy()
    pm_copy = pm_spike.copy()
    nb_small = [list(c.neighbors) for c in small.cells]
    raw_res = classify.classify_cells(
        t_spike, p_spike, np.zeros(5), np.full((12, 5), 340.0),
        precip_month=pm_spike)
    check("сглаживание: без neighbors выброс даёт BWh в ячейке 0",
          classify.koppen_str(int(raw_res["koppen"][0])) == "BWh")
    sm_res = classify.classify_cells(
        t_spike, p_spike, np.zeros(5), np.full((12, 5), 340.0),
        precip_month=pm_spike, neighbors=nb_small)
    check("сглаживание по графу: выброс одной ячейки не рвёт пояс (все Af)",
          {classify.koppen_str(int(c)) for c in sm_res["koppen"]} == {"Af"},
          str([classify.koppen_str(int(c)) for c in sm_res["koppen"]]))
    check("сглаживание: входные массивы не изменены",
          np.array_equal(t_spike, t_copy) and np.array_equal(p_spike, p_copy)
          and np.array_equal(pm_spike, pm_copy))

    # classifymesh: совпадение с classify_cells на реальном меше, меш не меняется
    m_small = mesh.build_mesh(freq=MESH_FREQ, refine_levels=MESH_REFINE_LEVELS)
    n = m_small.n_cells
    lat_m, lon_m = sampling.mesh_center_latlon(m_small)
    t_y = 30.0 - 60.0 * np.abs(lat_m) / 90.0
    t_month_m = np.stack([
        t_y + 5.0 * np.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m
    ])
    p_ann_m = 2000.0 * np.exp(-((lat_m / 20.0) ** 2)) + 50.0
    sbar_m = np.full((12, n), 340.0)
    before = copy.deepcopy(m_small.cells)
    res_mesh_ns = classify.classify_mesh(
        m_small, t_month_m, p_ann_m, sbar_m, smooth=False)
    res_cells_ns = classify.classify_cells(
        t_month_m, p_ann_m, lat_m, sbar_m,
        areas=np.array([c.area_m2 for c in m_small.cells]))
    check("classify_mesh (smooth=False) == classify_cells (побитово)",
          all(np.array_equal(res_mesh_ns[k], res_cells_ns[k])
              for k in res_cells_ns if isinstance(res_cells_ns[k], np.ndarray))
          and res_mesh_ns["thermal_equator_lat"]
          == res_cells_ns["thermal_equator_lat"])
    res_mesh_s = classify.classify_mesh(m_small, t_month_m, p_ann_m, sbar_m)
    res_cells_s = classify.classify_cells(
        t_month_m, p_ann_m, lat_m, sbar_m,
        neighbors=[list(c.neighbors) for c in m_small.cells],
        areas=np.array([c.area_m2 for c in m_small.cells]))
    check("classify_mesh (smooth=True) == classify_cells с графом (побитово)",
          all(np.array_equal(res_mesh_s[k], res_cells_s[k])
              for k in res_cells_s if isinstance(res_cells_s[k], np.ndarray))
          and res_mesh_s["thermal_equator_lat"]
          == res_cells_s["thermal_equator_lat"])
    check("classify_mesh: геометрия меша не изменена",
          all(m_small.cells[i].id == before[i].id
              and m_small.cells[i].neighbors == before[i].neighbors
              and m_small.cells[i].area_m2 == before[i].area_m2
              and m_small.cells[i].center_lon == before[i].center_lon
              and m_small.cells[i].center_lat == before[i].center_lat
              and m_small.cells[i].polygon == before[i].polygon
              for i in range(n)))

    # Ошибки входов classify_cells / classify_mesh
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m[:-1], p_ann_m, lat_m, sbar_m),
        "classify_cells: t_month не (12, N) → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m, p_ann_m[:-1], lat_m, sbar_m),
        "classify_cells: несовпадение длины precip_mm_year → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m, p_ann_m, lat_m + 95.0, sbar_m),
        "classify_cells: широта вне [-90, 90] → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m, p_ann_m, lat_m, sbar_m[:-1]),
        "classify_cells: sbar_month не (12, N) → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            np.where(np.arange(12 * n).reshape(12, n) == 0, np.nan, t_month_m),
            p_ann_m, lat_m, sbar_m),
        "classify_cells: NaN в t_month → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m, p_ann_m, lat_m, sbar_m, neighbors=nb_small),
        "classify_cells: неверная длина neighbors → ValueError")
    assert_value_error(
        lambda: classify.classify_cells(
            t_month_m, p_ann_m, lat_m, sbar_m, precip_month=pm_spike),
        "classify_cells: несовпадение формы precip_month → ValueError")
    assert_value_error(
        lambda: classify.classify_mesh(object(), t_month_m, p_ann_m, sbar_m),
        "classify_mesh: объект без cells → ValueError")

    # ── 2. regions.py: синтетический граф, порядок, идемпотентность ────────
    chain_spec = [
        ([1], 0.0, 0.0, 1.0),
        ([0, 2], 10.0, 0.0, 2.0),
        ([1, 3], 20.0, 0.0, 3.0),
        ([2, 4], 30.0, 0.0, 4.0),
        ([3, 5], 40.0, 0.0, 5.0),
        ([4], 50.0, 0.0, 6.0),
    ]
    chain = make_grid_mesh(chain_spec)
    chain_codes = np.array([5, 5, 7, 5, 7, 7], dtype=np.uint8)
    ch_regs = regions.build_regions(chain, chain_codes)
    check("регионы (цепочка): число и порядок по min cell id",
          [(r["id"], r["class_code"], r["cells"]) for r in ch_regs]
          == [(0, 5, [0, 1]), (1, 7, [2]), (2, 5, [3]), (3, 7, [4, 5])],
          str([(r["id"], r["class_code"], r["cells"]) for r in ch_regs]))
    check("регионы (цепочка): атрибуты min_cell_id/n_cells/area",
          [(r["min_cell_id"], r["n_cells"]) for r in ch_regs]
          == [(0, 2), (2, 1), (3, 1), (4, 2)]
          and [r["area_m2"] for r in ch_regs] == [3.0, 3.0, 4.0, 11.0],
          str([(r["min_cell_id"], r["n_cells"], r["area_m2"]) for r in ch_regs]))
    # Сферический центроид: среднее единичных векторов с весами площадей
    # (ячейка 0: lon=0°, вес 1; ячейка 1: lon=10°, вес 2).
    exp_lon = math.degrees(math.atan2(
        2.0 * math.sin(math.radians(10.0)),
        1.0 + 2.0 * math.cos(math.radians(10.0))))
    check("регионы (цепочка): центр — сферический центроид по площадям",
          abs(ch_regs[0]["center"]["lon"] - exp_lon) < 1e-12
          and abs(ch_regs[0]["center"]["lat"]) < 1e-12,
          str(ch_regs[0]["center"]))
    check("регионы (цепочка): polygon = куски ячеек в порядке cells",
          ch_regs[0]["polygon"]
          == (chain.cells[0].polygon + chain.cells[1].polygon))
    check("регионы (цепочка): cells отсортированы и без дублей",
          all(r["cells"] == sorted(set(r["cells"])) for r in ch_regs))
    check("регионы (цепочка): детерминизм (два вызова равны)",
          ch_regs == regions.build_regions(chain, chain_codes))
    check("регионы (цепочка): JSON round-trip",
          json.loads(json.dumps(ch_regs)) == ch_regs)

    # Идемпотентность: развернуть class_code регионов → снова те же регионы
    ch_back = np.empty(6, dtype=np.uint8)
    for r in ch_regs:
        ch_back[r["cells"]] = r["class_code"]
    check("регионы (цепочка): идемпотентность (expand class_code → rebuild)",
          ch_back.tolist() == chain_codes.tolist()
          and regions.build_regions(chain, ch_back) == ch_regs)

    # Round-trip регион → множество ячеек
    labs = regions.region_labels(ch_regs, 6)
    check("region_labels: обратное разворачивание id регионов по ячейкам",
          labs.tolist() == [0, 0, 1, 2, 3, 3], str(labs.tolist()))
    rt_ok = all(
        set(np.nonzero(labs == r["id"])[0].tolist()) == set(r["cells"])
        for r in ch_regs)
    check("round-trip: region_labels(region) == множество cells региона", rt_ok)
    check("round-trip: объединение cells регионов = все ячейки ровно раз",
          sorted(c for r in ch_regs for c in r["cells"]) == list(range(6)))

    # include_polygons=False
    ch_np = regions.build_regions(chain, chain_codes, include_polygons=False)
    check("регионы: include_polygons=False опускает polygon, прочее совпадает",
          all("polygon" not in r for r in ch_np)
          and [{k: v for k, v in r.items() if k != "polygon"} for r in ch_regs]
          == ch_np)
    assert_value_error(
        lambda: regions.build_regions(chain, chain_codes[:-1]),
        "регионы: несовпадение длины codes → ValueError")
    assert_value_error(
        lambda: regions.build_regions(chain, chain_codes.astype(float)),
        "регионы: дробные коды → ValueError")

    # min_cells: одиночные компоненты отбрасываются, id перенумерованы
    ch_min = regions.build_regions(chain, chain_codes, min_cells=2)
    check("регионы: min_cells=2 отбрасывает одиночки и перенумеровывает id",
          [(r["id"], r["class_code"], r["cells"]) for r in ch_min]
          == [(0, 5, [0, 1]), (1, 7, [4, 5])],
          str([(r["id"], r["class_code"], r["cells"]) for r in ch_min]))
    labs_min = regions.region_labels(ch_min, 6)
    check("region_labels: непокрытые ячейки (min_cells) → −1",
          labs_min.tolist() == [0, 0, -1, -1, 1, 1],
          str(labs_min.tolist()))

    # Ошибки графа/меша в regions
    bad_asym = make_grid_mesh([
        ([1], 0.0, 0.0, 1.0),
        ([], 10.0, 0.0, 1.0),
    ])
    assert_value_error(
        lambda: regions.build_regions(bad_asym, np.array([1, 1], np.uint8)),
        "регионы: несимметричный граф → ValueError")
    bad_self = make_grid_mesh([([0], 0.0, 0.0, 1.0)])
    assert_value_error(
        lambda: regions.build_regions(bad_self, np.array([1], np.uint8)),
        "регионы: сосед == собственный id → ValueError")
    bad_range = make_grid_mesh([([5], 0.0, 0.0, 1.0)])
    assert_value_error(
        lambda: regions.build_regions(bad_range, np.array([1], np.uint8)),
        "регионы: сосед вне [0, N−1] → ValueError")
    bad_area_mesh = make_grid_mesh([([], 0.0, 0.0, 0.0)])
    assert_value_error(
        lambda: regions.build_regions(bad_area_mesh, np.array([1], np.uint8)),
        "регионы: площадь ячейки <= 0 → ValueError")
    assert_value_error(
        lambda: regions.build_regions(mesh.Mesh(radius_m=1.0, cells=[]),
                                      np.array([], np.uint8)),
        "регионы: пустой меш → ValueError")
    assert_value_error(
        lambda: regions.region_labels([{"id": 0, "cells": [0, 0]}], 2),
        "region_labels: дубль ячейки → ValueError")
    assert_value_error(
        lambda: regions.region_labels([{"id": 0, "cells": [3]}], 2),
        "region_labels: ячейка вне [0, N−1] → ValueError")

    # ── 3. Реальный меш: синтетические поля → классы и границы ─────────────
    # Единый климат (жарко-влажно) на всех ячейках → все Af, 1 регион.
    t_hot = np.full((12, n), 27.0)
    p_hot = np.full(n, 2500.0)
    res_hot = classify.classify_cells(t_hot, p_hot, lat_m, np.full((12, n), 340.0))
    codes_hot = {classify.koppen_str(int(c)) for c in res_hot["koppen"]}
    regs_hot = regions.build_regions(m_small, res_hot["koppen"])
    check("меш: единый жарко-влажный климат → все Af, 1 регион",
          codes_hot == {"Af"} and len(regs_hot) == 1
          and regs_hot[0]["cells"] == list(range(n))
          and regs_hot[0]["n_cells"] == n,
          f"коды={codes_hot}, регионов={len(regs_hot)}")

    # Два полушария: запад (lon<0) Af, восток (lon>=0) BWh без сглаживания
    p_split = np.where(lon_m < 0.0, 2500.0, 20.0)
    res_split = classify.classify_cells(
        t_hot, p_split, lat_m, np.full((12, n), 340.0))
    regs_split = regions.build_regions(m_small, res_split["koppen"])
    by_class = {r["class_code"]: r for r in regs_split}
    af_code = (1 << 5) | 1
    bwh_code = (2 << 5) | 4
    west = {i for i in range(n) if lon_m[i] < 0.0}
    east = set(range(n)) - west
    check("меш: граница запад/восток → ровно 2 региона Af и BWh",
          len(regs_split) == 2 and set(by_class) == {af_code, bwh_code}
          and set(by_class[af_code]["cells"]) == west
          and set(by_class[bwh_code]["cells"]) == east,
          f"регионов={len(regs_split)}, классы={sorted(by_class)}")
    check("меш: оба региона связны и максимальны",
          connected_within(m_small, set(by_class[af_code]["cells"]))
          and connected_within(m_small, set(by_class[bwh_code]["cells"]))
          and all(
              all(c in set(by_class[af_code]["cells"])
                  for c in m_small.cells[i].neighbors
                  if int(res_split["koppen"][c]) == af_code)
              for i in by_class[af_code]["cells"]))

    # ── 4. Регионы Кёппена/биомов на климатических полях реального меша ───
    res_clim = classify.classify_mesh(m_small, t_month_m, p_ann_m, sbar_m)
    for field_name in ("koppen", "biome_id"):
        codes = res_clim[field_name]
        regs = regions.build_regions(m_small, codes)
        all_cells = sorted(c for r in regs for c in r["cells"])
        check(f"регионы {field_name}: покрытие всех ячеек ровно один раз",
              all_cells == list(range(n)))
        check(f"регионы {field_name}: id/порядок по min cell id, cells отсортированы",
              all(r["id"] == idx and r["cells"][0] == r["min_cell_id"]
                  and r["cells"] == sorted(set(r["cells"]))
                  and r["n_cells"] == len(r["cells"])
                  for idx, r in enumerate(regs))
              and all(regs[k]["min_cell_id"] < regs[k + 1]["min_cell_id"]
                      for k in range(len(regs) - 1)))
        check(f"регионы {field_name}: однородность класса и связность",
              all(all(int(codes[c]) == r["class_code"] for c in r["cells"])
                  and connected_within(m_small, set(r["cells"]))
                  for r in regs))
        # Максимальность: одноимённые соседи не могут быть в другом регионе
        label_of = regions.region_labels(regs, n)
        maximal = True
        for i in range(n):
            for j in m_small.cells[i].neighbors:
                if int(codes[j]) == int(codes[i]) and label_of[j] != label_of[i]:
                    maximal = False
                    break
            if not maximal:
                break
        check(f"регионы {field_name}: максимальность (слияние связных)", maximal)
        total_area = sum(float(c.area_m2) for c in m_small.cells)
        reg_area = sum(r["area_m2"] for r in regs)
        check(f"регионы {field_name}: сумма площадей = сумме площадей ячеек",
              abs(reg_area - total_area) <= 1e-9 * total_area,
              f"{reg_area} vs {total_area}")
        check(f"регионы {field_name}: площадь/центр/полигон согласованы",
              all(
                  abs(r["area_m2"] - math.fsum(
                      float(m_small.cells[c].area_m2) for c in r["cells"]))
                  <= 1e-9 * r["area_m2"]
                  and -90.0 <= r["center"]["lat"] <= 90.0
                  and -180.0 <= r["center"]["lon"] < 180.0
                  and r["polygon"] == [
                      piece for c in r["cells"]
                      for piece in m_small.cells[c].polygon]
                  for r in regs))
        check(f"регионы {field_name}: детерминизм (два вызова равны)",
              regs == regions.build_regions(m_small, codes))
        # Идемпотентность через разворачивание class_code
        back = np.empty(n, dtype=np.uint8)
        for r in regs:
            back[r["cells"]] = r["class_code"]
        check(f"регионы {field_name}: round-trip class_code → rebuild равен",
              np.array_equal(back, codes)
              and regions.build_regions(m_small, back) == regs)
        labs = regions.region_labels(regs, n)
        check(f"регионы {field_name}: round-trip region_labels → cells",
              all(set(np.nonzero(labs == r["id"])[0].tolist())
                  == set(r["cells"]) for r in regs))

    # Сводка по климатическим регионам (числа — в отчёт T05)
    regs_k = regions.build_regions(m_small, res_clim["koppen"])
    regs_b = regions.build_regions(m_small, res_clim["biome_id"])
    print(f"\nмеш N={n}, E={m_small.n_edges}: регионов Кёппена={len(regs_k)}, "
          f"биомов={len(regs_b)}; классы Кёппена: "
          + ", ".join(sorted({classify.koppen_str(int(c))
                              for c in res_clim["koppen"]})))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
