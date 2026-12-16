#!/usr/bin/env python3
"""Тесты стадии OCEAN на полигональной сетке Mesh (T10).

Проверяют mesh-режим `planetgen/climate/ocean.py` по приёмке T10
(`docs/plans/polygonal-climate-transition-plan.md` §2–§3,
`docs/plans/polygonal-climate-transition-map.md` §3, §6,
`docs/contracts/climate-mesh-contract.md` §2.2, §4.3, §5, решение Q-T06-01):

(а) физические диапазоны и конечность: SST в пределах входного `T_sfc`
    (максимум-принцип upwind + релаксации), солёность по формуле §7.7.5
    (`E−P`, `H_mix`), `current_kind ∈ {0,1,2,3}`, суша — нулевые скорости
    и `kind=0`, скорости в разумных пределах (|V| ≤ 20 м/с, термохалинная
    добавка мала); замкнутость/консервативность: постоянная T — стационар,
    перенос/диффузия при бездивергентном ветровом потоке сохраняют
    `Σ A_i·T_i` (с точностью округления), суммарный поток через берег
    компоненты нулевой; масштаб `H_mix` (×2 к обратному) для ветрового
    течения и аномалии солёности; связные компоненты воды.
(б) бездивергентность ветрового течения: `solver.project_flux` (T06,
    потенциал Гельмгольца `phi` вместо функции тока), `div_ratio ≤ 1e-8`,
    PCG сошёлся (`rel_residual ≤ 1e-8`); `flux` бездивергентен; суммарный
    `flux_total` удовлетворяет Гауссу на каждой замкнутой компоненте воды
    (`Σ_{i∈comp} A_i·div F = 0`) и не имеет потока через береговые рёбра.
(в) сравнение зональных сред (10° пояса, веса — площади ячеек) SST и
    скоростей с растровой версией `ocean.ocean_circulation` на сетке
    72×144: допуск 10 % (`SST_TOL`, `SPEED_TOL`) для SST, модуля скорости
    и `u_wind`; `|Δv_wind| ≤ 0,1 м/с`. Растровая ссылка считается с
    `jacobi_iterations=3000` (шаг 4 §7.7 — итерационный Якоби; замер:
    скорость по поясам при 3000 и 10000 итерациях совпадает < 0,5 %,
    при дефолтных 30 итерациях шаг 4 не сходится и даёт заниженные
    течения — это свойство растровой реализации, не допуск).
(г) детерминизм (два прогона, после `solver.clear_cache()`,
    `ocean_circulation_cells == ocean_circulation_mesh` побитово);
    масштабирование freq=8/16/32 (сходимость PCG, `div_ratio ≤ 1e-8`,
    время в бюджете); месячный режим (12 срезов): формы, конечность,
    сходимость каждого месяца, дивергенция `flux_month ≈ 0`, сезонная
    вариация, детерминизм, при постоянных месячных входах `*_month`
    побитово равны годовому срезу.
(д) валидация входов (формы, NaN/inf, параметры, пустой меш, месячные
    формы) → ValueError; растровый путь `ocean.ocean_circulation` не
    изменён и проверяется отдельно (`tests/test_climate_ocean.py`).

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_climate_ocean_mesh.py
"""

from __future__ import annotations

import math
import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh, ocean, sampling, solver  # noqa: E402
from planetgen.climate.surface import EARTH_RADIUS_M  # noqa: E402

FAILURES = 0

# ── зафиксированные параметры/допуски ──────────────────────────────────────
MESH_FREQ = 32
MESH_REFINE = 0
RASTER_NY, RASTER_NX = 72, 144
RASTER_STEPS = 300
RASTER_JACOBI = 3000          # сошедшийся шаг 4 §7.7 (см. докстринг)
BAND_DEG = 10.0
N_BANDS = int(round(180.0 / BAND_DEG))
SST_TOL = 0.10                # 10 %: зональные средние SST
SPEED_TOL = 0.10              # 10 %: зональные средние скоростей
U_TOL = 0.10                  # 10 %: зональный u_wind
V_ABS_TOL = 0.10              # м/с: зональный v_wind
DIV_TOL = 1e-8                # порог T06 (относительно исходной дивергенции)
SOLVER_REL_TOL = 1e-8         # порог невязки PCG (tol=1e-10)
MAX_SPEED_TOL = 20.0          # м/с, разумный предел поверхностных течений
MAX_THERMAL_SPEED = 1.0       # м/с, термохалинная добавка мала
MONTHS = 12
HEAT_CONS_TOL = 1e-10         # относительный дрейф Σ A·T на переносе
SCALE_BUDGET_S = {8: 1.0, 16: 2.0, 32: 5.0}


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
        check(name, False,
              f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ValueError не выброшен")


# ── поля и геометрия (гладкие, физические) ─────────────────────────────────
def wind_fields(lat_deg: np.ndarray, lon_deg: np.ndarray
                ) -> tuple[np.ndarray, np.ndarray]:
    """Гладкий ветер: зональный гир (sin 3φ) + меридиональная волна."""
    rl = np.radians(np.asarray(lat_deg, dtype=float))
    ro = np.radians(np.asarray(lon_deg, dtype=float))
    u = 8.0 * np.cos(rl) * np.sin(3.0 * rl) \
        + 0.5 * np.cos(rl) * np.sin(2.0 * ro)
    v = 2.0 * np.cos(rl) * np.sin(2.0 * ro)
    return u, v


def temperature_field(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """T_sfc: 28 − 0,4·|φ| + 2·cos φ·cos 2λ (°C), гладкая на сфере."""
    rl = np.radians(np.asarray(lat_deg, dtype=float))
    ro = np.radians(np.asarray(lon_deg, dtype=float))
    return 28.0 - 0.4 * np.abs(np.asarray(lat_deg, dtype=float)) \
        + 2.0 * np.cos(rl) * np.cos(2.0 * ro)


def e_minus_p_field(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """E − P, кг/м²: 200·cos φ·cos λ (испарение → солёнее)."""
    rl = np.radians(np.asarray(lat_deg, dtype=float))
    ro = np.radians(np.asarray(lon_deg, dtype=float))
    return 200.0 * np.cos(rl) * np.cos(ro)


def water_mask(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """Один замкнутый бассейн: |φ| < 30°, |λ| < 60°."""
    return (np.abs(np.asarray(lat_deg, dtype=float)) < 30.0) \
        & (np.abs(np.asarray(lon_deg, dtype=float)) < 60.0)


def mesh_inputs(m):
    lat, lon = sampling.mesh_center_latlon(m)
    areas = np.fromiter((float(c.area_m2) for c in m.cells),
                        dtype=float, count=m.n_cells)
    u_atm, v_atm = wind_fields(lat, lon)
    t_sfc = temperature_field(lat, lon)
    emp = e_minus_p_field(lat, lon)
    water = water_mask(lat, lon)
    return lat, lon, areas, u_atm, v_atm, t_sfc, emp, water


def raster_reference() -> dict:
    lat_r = sampling.default_lat_centers(RASTER_NY)
    lon_r = sampling.default_lon_centers(RASTER_NX)
    la, lo = np.meshgrid(lat_r, lon_r, indexing="ij")
    u_r, v_r = wind_fields(la, lo)
    t_r = temperature_field(la, lo)
    emp_r = e_minus_p_field(la, lo)
    water_r = water_mask(la, lo)
    res = ocean.ocean_circulation(
        u_r, v_r, t_r, water_r, lat_r, steps=RASTER_STEPS,
        jacobi_iterations=RASTER_JACOBI, backend="python",
        e_minus_p_kgm2=emp_r)
    return {"lat": lat_r, "lon": lon_r, "la": la, "lo": lo,
            "water": water_r, "result": res}


def mesh_band_means(values: np.ndarray, lat: np.ndarray, areas: np.ndarray,
                    water: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    vals = np.asarray(values, dtype=float)
    w = areas * water
    idx = np.clip(np.floor((90.0 - lat) / BAND_DEG).astype(int),
                  0, N_BANDS - 1)
    num = np.bincount(idx, weights=vals * w, minlength=N_BANDS)
    den = np.bincount(idx, weights=w, minlength=N_BANDS)
    means = np.divide(num, den, out=np.full(N_BANDS, np.nan), where=den > 0)
    return means, den > 0


def raster_band_means(values: np.ndarray, la: np.ndarray,
                      water: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    vals = np.asarray(values, dtype=float)
    w = water * np.cos(np.radians(la)) \
        * (180.0 / RASTER_NY) * (360.0 / RASTER_NX)
    idx = np.clip(np.floor((90.0 - la) / BAND_DEG).astype(int),
                  0, N_BANDS - 1)
    num = np.bincount(idx.ravel(), weights=(vals * w).ravel(),
                      minlength=N_BANDS)
    den = np.bincount(idx.ravel(), weights=w.ravel(), minlength=N_BANDS)
    means = np.divide(num, den, out=np.full(N_BANDS, np.nan), where=den > 0)
    return means, den > 0


# ── (0) API, связные компоненты, слой/E−P ──────────────────────────────────
def test_api_and_helpers(m8, lat8, lon8, areas8, u8, v8, t8, emp8,
                         water8) -> None:
    check("константа MESH_MONTHS = 12", ocean.MESH_MONTHS == 12,
          f"{ocean.MESH_MONTHS}")
    for fn in ("water_components", "ocean_circulation_cells",
               "ocean_circulation_mesh"):
        check(f"API: ocean.{fn} есть", callable(getattr(ocean, fn, None)))
    src = (ROOT / "planetgen" / "climate" / "ocean.py").read_text(
        encoding="utf-8")
    check("ocean.py не импортирует scipy",
          "import scipy" not in src and "from scipy" not in src)

    # Связные компоненты: два бассейна + одиночная ячейка + пара ячеек.
    n = m8.n_cells
    mask = np.zeros(n, dtype=bool)
    mask |= (lat8 > 5.0) & (lat8 < 45.0) & (lon8 > -80.0) & (lon8 < -5.0)
    mask |= (lat8 < -5.0) & (lat8 > -45.0) & (lon8 > 10.0) & (lon8 < 80.0)
    far = np.where((np.abs(lat8) < 5.0) & (lon8 > -5.0)
                   & (lon8 < 5.0))[0]
    if far.size:
        mask[int(far[0])] = True
    pair = np.where((np.abs(lat8) < 6.0) & (np.abs(lon8 - 120.0) < 12.0))[0]
    if pair.size:
        c0 = int(pair[0])
        mask[c0] = True
        nbrs = [int(j) for j in m8.cells[c0].neighbors if not mask[j]]
        if nbrs:
            mask[nbrs[0]] = True
    comp = ocean.water_components(m8, mask)
    labels = comp["labels"]
    check("water_components: форма labels (N,), суша −1",
          labels.shape == (n,) and np.all(labels[~mask] == -1)
          and comp["count"] >= 2,
          f"count={comp['count']}, sizes={comp['sizes']}")
    check("water_components: сумма sizes = число ячеек воды",
          int(np.sum(comp["sizes"])) == int(mask.sum())
          and int(comp["count"]) == len(comp["sizes"]),
          f"{comp['sizes']} vs water={int(mask.sum())}")
    check("water_components: метки 0..count−1 без разрывов",
          set(np.unique(labels[mask]).tolist())
          == set(range(comp["count"])), str(np.unique(labels[mask])))
    # соседи вода–вода принадлежат одной компоненте
    ok_same = True
    for ed in m8.edges:
        a, b = int(ed.a), int(ed.b)
        if mask[a] and mask[b] and labels[a] != labels[b]:
            ok_same = False
            break
    check("water_components: соседи вода–вода в одной компоненте", ok_same)
    comp2 = ocean.water_components(m8, mask)
    check("water_components: детерминизм (метки и sizes)",
          np.array_equal(labels, comp2["labels"])
          and comp["sizes"] == comp2["sizes"])
    all_w = ocean.water_components(m8, True)
    no_w = ocean.water_components(m8, False)
    check("water_components: вся вода — 1 компонента, вся суша — 0",
          all_w["count"] == 1 and all_w["sizes"] == [n]
          and no_w["count"] == 0 and no_w["sizes"] == []
          and np.all(no_w["labels"] == -1),
          f"all={all_w['count']}/{all_w['sizes']}, none={no_w['count']}")

    # Солёность §7.7.5 и слой H_mix (масштаб ×2 к обратному).
    res100 = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8, steps=1, e_minus_p_kgm2=1000.0,
        mixed_layer_m=100.0)
    sal_expected = float(ocean.salinity_from_forcing(35.0, 1000.0))
    check("солёность S = S0·(1 + (E−P)/(ρ_w·H_mix))",
          np.allclose(res100["salinity_ppt"], sal_expected,
                      rtol=1e-13, atol=1e-13),
          f"S={res100['salinity_ppt'][0]:.12f}, ожидалось {sal_expected:.12f}")
    check("E−P: поле (N,), H_mix=100, тепловой слой 75 м",
          res100["e_minus_p_kgm2"].shape == (m8.n_cells,)
          and np.all(res100["e_minus_p_kgm2"] == 1000.0)
          and res100["mixed_layer_m"] == 100.0
          and res100["heat_layer_m"] == 75.0,
          f"H_mix={res100['mixed_layer_m']}, H_heat={res100['heat_layer_m']}")
    res50 = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8, steps=1, e_minus_p_kgm2=1000.0,
        mixed_layer_m=50.0)
    check("H_mix ×1/2: ветровое течение ×2 (линейность проекции)",
          np.allclose(res50["u_wind"][water8],
                      2.0 * res100["u_wind"][water8],
                      rtol=1e-8, atol=1e-11)
          and np.allclose(res50["v_wind"][water8],
                          2.0 * res100["v_wind"][water8],
                          rtol=1e-8, atol=1e-11),
          f"max|Δ|={np.max(np.abs(res50['u_wind'][water8] - 2*res100['u_wind'][water8])):.3e}")
    check("H_mix ×1/2: аномалия солёности ×2",
          np.allclose(res50["salinity_ppt"] - 35.0,
                      2.0 * (res100["salinity_ppt"] - 35.0),
                      rtol=1e-12, atol=1e-14),
          f"{res50['salinity_ppt'][0]:.9f} vs {res100['salinity_ppt'][0]:.9f}")
    check("суша: поля течений и потоки нулевые, kind=0",
          float(np.abs(res100["u"][~water8]).max()) == 0.0
          and float(np.abs(res100["v"][~water8]).max()) == 0.0
          and float(np.abs(res100["u_wind"][~water8]).max()) == 0.0
          and float(np.abs(res100["v_wind"][~water8]).max()) == 0.0
          and float(np.abs(res100["u_th"][~water8]).max()) == 0.0
          and float(np.abs(res100["v_th"][~water8]).max()) == 0.0
          and bool(np.all(res100["current_kind"][~water8] == 0))
          and float(np.abs(res100["t_ocean"][~water8]
                           - t8[~water8]).max()) == 0.0,
          f"max|u_land|={np.abs(res100['u'][~water8]).max():.3g}")
    # Вся суша и вся вода.
    res_none = ocean.ocean_circulation_mesh(m8, u8, v8, t8, False, steps=2)
    check("вся суша: компонент нет, нулевые поля, kind=0",
          res_none["component_sizes"] == []
          and float(np.abs(res_none["u"]).max()) == 0.0
          and float(np.abs(res_none["t_ocean"] - t8).max()) == 0.0
          and bool(np.all(res_none["current_kind"] == 0))
          and res_none["solver"]["iterations"] == 0,
          str(res_none["component_sizes"]))
    res_all = ocean.ocean_circulation_mesh(m8, u8, v8, t8, True, steps=2)
    check("вся вода: 1 компонента, поля конечны, PCG сошёлся",
          res_all["component_sizes"] == [m8.n_cells]
          and res_all["solver"]["converged"]
          and bool(np.all(np.isfinite(res_all["u"])))
          and bool(np.all(np.isfinite(res_all["t_ocean"]))),
          str(res_all["solver"]))


# ── (а) физика, диапазоны, замыкание/консервативность ──────────────────────
def test_physical_and_conservation(m, lat, lon, areas, u, v, t, emp,
                                   water, res) -> None:
    n = m.n_cells
    e = m.n_edges
    scalar_keys = ("u", "v", "u_wind", "v_wind", "u_th", "v_th",
                   "t_ocean", "sst", "t_anomaly", "salinity_ppt",
                   "e_minus_p_kgm2")
    edge_keys = ("flux", "flux_th", "flux_total")
    check("формы полей: (N,) — скорости/SST/соль, (E,) — потоки",
          all(res[k].shape == (n,) for k in scalar_keys)
          and all(res[k].shape == (e,) for k in edge_keys)
          and res["phi"].shape == (n,)
          and res["current_kind"].shape == (n,)
          and res["current_kind"].dtype == np.uint8,
          f"{res['u'].shape}, {res['flux'].shape}, {res['current_kind'].dtype}")
    finite_keys = scalar_keys + edge_keys + ("phi",)
    check("все поля конечны (нет NaN/inf)",
          all(bool(np.all(np.isfinite(res[k]))) for k in finite_keys))
    check("sst — синоним t_ocean (побитово)",
          np.array_equal(res["sst"], res["t_ocean"]))
    check("одна связная компонента воды, размер = числу ячеек воды",
          res["component_sizes"] == [int(water.sum())]
          and int(np.sum(res["component_labels"] == 0)) == int(water.sum())
          and bool(np.all(res["component_labels"][~water] == -1)),
          f"{res['component_sizes']}, water={int(water.sum())}")

    tw = res["t_ocean"][water]
    t_min, t_max = float(t[water].min()), float(t[water].max())
    check("SST: максимум-принцип (в пределах входного T_sfc)",
          float(tw.min()) >= t_min - 1e-9
          and float(tw.max()) <= t_max + 1e-9,
          f"SST [{tw.min():.3f}, {tw.max():.3f}], T_sfc [{t_min:.3f}, {t_max:.3f}]")
    anom = res["t_anomaly"][water]
    check("SST: аномалия ненулевая и конечная (адвекция работает)",
          float(np.abs(anom).max()) > 0.5
          and float(np.abs(anom).max()) < 15.0
          and float(np.std(anom)) > 0.1,
          f"max|δT|={np.abs(anom).max():.3f}, std={np.std(anom):.3f}")
    check("суша: T_ocean = T_sfc, аномалия 0",
          bool(np.all(res["t_ocean"][~water] == t[~water]))
          and bool(np.all(res["t_anomaly"][~water] == 0.0)))

    speed = np.hypot(res["u"], res["v"])
    speed_w = np.hypot(res["u_wind"], res["v_wind"])
    speed_th = np.hypot(res["u_th"], res["v_th"])
    check("скорость: конечна, нетривиальна, ≤ 20 м/с (разумный предел)",
          float(speed[water].max()) > 0.5
          and float(speed[water].max()) <= MAX_SPEED_TOL,
          f"max|V|={speed[water].max():.3f} м/с")
    check("ветровое течение — основное, термохалинная добавка мала",
          float(speed_w[water].max()) > 0.5
          and float(speed_th[water].max()) > 1e-4
          and float(speed_th[water].max()) <= MAX_THERMAL_SPEED,
          f"max|V_wind|={speed_w[water].max():.3f}, "
          f"max|V_th|={speed_th[water].max():.5f} м/с")
    check("суша: u=v=0, u_th=v_th=0, kind=0",
          float(np.abs(res["u"][~water]).max()) == 0.0
          and float(np.abs(res["v"][~water]).max()) == 0.0
          and float(np.abs(res["u_th"][~water]).max()) == 0.0
          and float(np.abs(res["v_th"][~water]).max()) == 0.0
          and bool(np.all(res["current_kind"][~water] == 0)))

    kind = res["current_kind"]
    vals = set(np.unique(kind).tolist())
    check("current_kind: uint8, значения из {0,1,2,3}",
          kind.dtype == np.uint8 and vals.issubset({0, 1, 2, 3}),
          str(sorted(vals)))
    check("current_kind: |V| < 0,02 м/с → 0 (на воде тоже)",
          bool(np.all(kind[speed < ocean.SPEED_NONE_MS] == 0))
          and bool(np.all(kind[~water] == 0)))
    check("current_kind: есть тёплые/холодные/смешанные ячейки воды",
          {1, 2, 3}.issubset(vals),
          f"значения {sorted(vals)}, counts="
          f"{dict(zip(*np.unique(kind, return_counts=True)))}")
    dt_k = res["t_anomaly"]
    check("классификация согласована с порогами δT/скорости",
          bool(np.all(kind[(speed >= ocean.SPEED_NONE_MS) & (dt_k > 0.5)
                           & water] == 1))
          and bool(np.all(kind[(speed >= ocean.SPEED_NONE_MS) & (dt_k < -0.5)
                               & water] == 2)))

    sal = res["salinity_ppt"]
    sal_expected = 35.0 * (1.0 + emp / (ocean.RHO_WATER * 100.0))
    check("солёность: формула §7.7.5, положительна, в разумных пределах",
          np.allclose(sal, sal_expected, rtol=1e-13, atol=1e-13)
          and float(sal.min()) > 30.0 and float(sal.max()) < 40.0,
          f"S [{sal.min():.4f}, {sal.max():.4f}] ‰")
    check("E−P поле возвращается в выходе как использовано",
          np.array_equal(res["e_minus_p_kgm2"], emp))

    # Берега: поток через рёбра с сушей нулевой (непротекаемость).
    ea = np.fromiter((int(ed.a) for ed in m.edges), dtype=np.int64,
                     count=e)
    eb = np.fromiter((int(ed.b) for ed in m.edges), dtype=np.int64,
                     count=e)
    coast = water[ea] ^ water[eb]
    check("потоки на рёбрах с сушей нулевые (flux/flux_th/flux_total)",
          float(np.abs(res["flux"][coast]).max()) == 0.0
          and float(np.abs(res["flux_th"][coast]).max()) == 0.0
          and float(np.abs(res["flux_total"][coast]).max()) == 0.0,
          f"coast edges={int(coast.sum())}, max|F_total|="
          f"{np.abs(res['flux_total'][coast]).max():.3g}")
    check("суша: все рёбра-границы суша–суша имеют нулевой поток",
          float(np.abs(res["flux_total"][~water[ea] & ~water[eb]]).max())
          == 0.0)

    # Замыкание: постоянная T — стационар.
    t_const = np.full(n, 20.0)
    res_c = ocean.ocean_circulation_mesh(
        m, u, v, t_const, water, steps=20)
    check("замыкание: T_sfc = const → T_ocean = const, δT ≈ 0, kind ∈ {0,3}",
          float(np.max(np.abs(res_c["t_ocean"] - 20.0))) <= 1e-10
          and float(np.max(np.abs(res_c["t_anomaly"]))) <= 1e-10
          and set(np.unique(res_c["current_kind"]).tolist())
          .issubset({0, 3}),
          f"max|ΔT|={np.max(np.abs(res_c['t_ocean'] - 20.0)):.3e}, "
          f"kinds={np.unique(res_c['current_kind'])}")
    # Консервативность: без релаксации, при пренебрежимой термохалинной
    # добавке (k_th → 0) перенос + диффузия сохраняют Σ A·T.
    res_cons = ocean.ocean_circulation_mesh(
        m, u, v, t, water, steps=10, k_th=1e-12, e_minus_p_kgm2=emp,
        relax_seconds=math.inf, diffusivity_m2s=ocean.DIFFUSIVITY_M2S)
    h0 = float(np.sum(areas[water] * t[water]))
    h1 = float(np.sum(areas[water] * res_cons["t_ocean"][water]))
    rel = abs(h1 - h0) / abs(h0)
    check("консервативность: |ΔΣ A·T| / Σ A·T ≤ 1e-10 на переносе/диффузии",
          rel <= HEAT_CONS_TOL, f"rel={rel:.3e}")
    check("консервативность: CFL ≤ 0.9 и SST в пределах T_sfc",
          float(res_cons["advection"]["cfl"]) <= 0.9
          and float(res_cons["t_ocean"][water].min()) >= t_min - 1e-9
          and float(res_cons["t_ocean"][water].max()) <= t_max + 1e-9,
          f"cfl={res_cons['advection']['cfl']:.3f}")
    print(f"  (а) SST [{tw.min():.2f},{tw.max():.2f}] из "
          f"[{t_min:.2f},{t_max:.2f}]; max|δT|={np.abs(anom).max():.2f} K; "
          f"max|V|={speed[water].max():.3f} (ветер "
          f"{speed_w[water].max():.3f}, термохалин "
          f"{speed_th[water].max():.4f}) м/с; S "
          f"[{sal.min():.3f},{sal.max():.3f}] ‰; "
          f"дрейф тепла {rel:.2e}; cfl={res['advection']['cfl']:.3f}")


# ── (б) дивергенция, PCG, Гаусс на компонентах ─────────────────────────────
def test_divergence_and_gauss(m, areas, water, res) -> None:
    sol = res["solver"]
    check("(б) PCG ветровой проекции сошёлся, rel ≤ 1e-8",
          bool(sol["converged"]) and 0 < sol["iterations"] <= sol["max_iter"]
          and sol["rel_residual"] <= SOLVER_REL_TOL,
          f"it={sol['iterations']} rel={sol['rel_residual']:.3e}")
    check("(б) метод cg-jacobi, tol=1e-10, компонент спроецировано 1",
          sol["method"] == "cg-jacobi" and abs(sol["tol"] - 1e-10) <= 1e-15
          and sol["components_projected"] == 1
          and sol["rhs_mean"] <= 1e-12,
          f"{sol['method']} tol={sol['tol']} rhs={sol['rhs_mean']:.2e}")
    div_before = float(sol["div_before_max"])
    div_after = float(sol["div_after_max"])
    check("(б) div_ratio ≤ 1e-8 (порог T06)",
          div_before > 0.0 and sol["div_ratio"] <= DIV_TOL,
          f"before={div_before:.3e}, after={div_after:.3e}, "
          f"ratio={sol['div_ratio']:.3e}")
    div_w = solver.divergence(m, res["flux"])
    max_w = float(np.max(np.abs(div_w)))
    check("(б) flux: max|div F'| ≤ 1e-8·max|div F| и согласован с solver",
          max_w <= DIV_TOL * div_before
          and abs(max_w - div_after) <= 1e-15 * max(1.0, max_w),
          f"max|div|={max_w:.3e}, diag={div_after:.3e}")
    scale_flux = float(np.sum(np.abs(res["flux"])))
    cons = abs(float(np.sum(areas * div_w)))
    check("(б) консервативность ветрового потока |Σ A·div F'| ≤ 1e-12·Σ|F|",
          cons <= 1e-12 * max(scale_flux, 1e-300),
          f"|sum|={cons:.3e}, sum|F|={scale_flux:.3e}")

    # Гаусс на замкнутых компонентах для суммарного потока тепла.
    div_t = solver.divergence(m, res["flux_total"])
    labels = res["component_labels"]
    scale_t = max(float(np.sum(np.abs(res["flux_total"]))), 1.0)
    gauss_ok = True
    gauss_max = 0.0
    for c in np.unique(labels[water]):
        sel = labels == int(c)
        val = abs(float(np.sum(areas[sel] * div_t[sel])))
        gauss_max = max(gauss_max, val / scale_t)
        if val > 1e-12 * scale_t:
            gauss_ok = False
    check("(б) Гаусс на замкнутой компоненте: Σ A·div F_total = 0",
          gauss_ok, f"max rel={gauss_max:.3e}")
    check("(б) div F_total на суше = 0 (нет потоков через сушу)",
          float(np.max(np.abs(div_t[~water]))) == 0.0,
          f"max={np.max(np.abs(div_t[~water])):.3g}")
    print(f"  (б) it={sol['iterations']} rel={sol['rel_residual']:.2e} "
          f"div_before={div_before:.2e} div_after={div_after:.2e} "
          f"ratio={sol['div_ratio']:.2e}; |Σ A·div wind|={cons:.2e}; "
          f"Гаусс total rel={gauss_max:.2e}; "
          f"max|div total|={np.max(np.abs(div_t)):.2e} (термохалин)")


# ── (в) зональные средние против растровой версии ──────────────────────────
def test_zonal_parity(m, lat, areas, water, res, ref) -> None:
    rr = ref["result"]
    la = ref["la"]
    water_r = ref["water"]
    # Убедимся, что растровое поле непустое.
    check("(в) растровая ссылка: вода есть, поле скоростей ненулевое",
          bool(water_r.any())
          and float(np.hypot(rr["u"], rr["v"])[water_r].max()) > 0.5,
          f"water_r={int(water_r.sum())}")

    def compare_mesh_raster(label: str, field_m: np.ndarray,
                            field_r: np.ndarray, *, floor: float,
                            tol: float, use_sst_floor: bool = False):
        bm, okm = mesh_band_means(field_m, lat, areas, water)
        br, okr = raster_band_means(field_r, la, water_r)
        sel = np.where(okm & okr)[0]
        rel = np.abs(bm[sel] - br[sel]) / np.maximum(
            np.abs(br[sel]), 1.0 if use_sst_floor else floor)
        rel_max = float(rel.max()) if rel.size else 0.0
        check(f"(в) зональные средние {label} vs растр: ≤ {tol:.0%}",
              rel.size > 0 and rel_max <= tol,
              f"max отн {rel_max * 100:.2f} %, поясов {rel.size}")
        return bm, br, sel, rel_max

    sst_bm, sst_br, sst_sel, sst_rel = compare_mesh_raster(
        "SST", res["t_ocean"], rr["t_ocean"], floor=1.0, tol=SST_TOL,
        use_sst_floor=True)
    speed_m = np.hypot(res["u"], res["v"])
    speed_r = np.hypot(rr["u"], rr["v"])
    sp_bm, sp_br, sp_sel, sp_rel = compare_mesh_raster(
        "модуля скорости", speed_m, speed_r, floor=0.1, tol=SPEED_TOL)
    spw_m = np.hypot(res["u_wind"], res["v_wind"])
    spw_r = np.hypot(rr["u_wind"], rr["v_wind"])
    _, _, _, spw_rel = compare_mesh_raster(
        "ветровой скорости", spw_m, spw_r, floor=0.1, tol=SPEED_TOL)
    uw_bm, uw_br, _, uw_rel = compare_mesh_raster(
        "u_wind", res["u_wind"], rr["u_wind"], floor=0.1, tol=U_TOL)
    # v_wind: зональные средние малы (гир симметричен) — абсолютный допуск.
    vw_bm, vw_br, v_sel, _ = compare_mesh_raster(
        "v_wind", res["v_wind"], rr["v_wind"], floor=0.1, tol=10.0)
    v_abs = float(np.max(np.abs(vw_bm[v_sel] - vw_br[v_sel])))
    check(f"(в) зональный v_wind: |Δ| ≤ {V_ABS_TOL} м/с",
          v_abs <= V_ABS_TOL, f"max |Δv| = {v_abs:.4f} м/с")
    print(f"  (в) 10° пояса ({len(sst_sel)}): SST макс {sst_rel * 100:.2f} %, "
          f"|V| макс {sp_rel * 100:.2f} %, |V_wind| макс "
          f"{spw_rel * 100:.2f} %, u_wind макс {uw_rel * 100:.2f} %, "
          f"|Δv| {v_abs:.4f} м/с")
    print("  (в) SST mesh  " + np.array2string(sst_bm[sst_sel], precision=2))
    print("  (в) SST raster" + np.array2string(sst_br[sst_sel], precision=2))
    print("  (в) |V| mesh  " + np.array2string(sp_bm[sp_sel], precision=2))
    print("  (в) |V| raster" + np.array2string(sp_br[sp_sel], precision=2))


# ── (г) детерминизм, масштабирование, месяцы ───────────────────────────────
def test_determinism_scaling_monthly(m, m8, m16, lat, lon, u, v, t, emp,
                                     water, res, lat8, lon8, u8, v8, t8,
                                     emp8, water8) -> None:
    keys = ("u", "v", "u_wind", "v_wind", "u_th", "v_th", "flux",
            "flux_th", "flux_total", "phi", "t_ocean", "t_anomaly",
            "current_kind", "salinity_ppt")
    res2 = ocean.ocean_circulation_mesh(m, u, v, t, water,
                                        e_minus_p_kgm2=emp)
    check("(г) детерминизм: два прогона побитово равны",
          all(np.array_equal(res[k], res2[k]) for k in keys)
          and res["solver"]["iterations"] == res2["solver"]["iterations"]
          and res["solver"]["rel_residual"]
          == res2["solver"]["rel_residual"])
    solver.clear_cache()
    res3 = ocean.ocean_circulation_mesh(m, u, v, t, water,
                                        e_minus_p_kgm2=emp)
    check("(г) детерминизм: после solver.clear_cache() побитово равно",
          all(np.array_equal(res[k], res3[k]) for k in keys))
    res_cells = ocean.ocean_circulation_cells(
        m, u, v, t, water, lat, lon, e_minus_p_kgm2=emp)
    check("(г) ocean_circulation_cells == ocean_circulation_mesh (побитово)",
          all(np.array_equal(res[k], res_cells[k]) for k in keys)
          and res["solver"]["iterations"]
          == res_cells["solver"]["iterations"])

    # Масштабирование freq=8/16/32 (локальный прогон 30 суток).
    meshes = {8: m8, 16: m16, 32: m}
    rows = []
    for freq in (8, 16, 32):
        mm = meshes[freq]
        latm, lonm = sampling.mesh_center_latlon(mm)
        um, vm = wind_fields(latm, lonm)
        tm = temperature_field(latm, lonm)
        em = e_minus_p_field(latm, lonm)
        wm = water_mask(latm, lonm)
        t0 = time.perf_counter()
        r = ocean.ocean_circulation_mesh(
            mm, um, vm, tm, wm, e_minus_p_kgm2=em, steps=30)
        elapsed = time.perf_counter() - t0
        sol = r["solver"]
        speed_max = float(np.hypot(r["u"], r["v"])[wm].max())
        t_lo, t_hi = float(tm[wm].min()), float(tm[wm].max())
        rows.append((freq, mm.n_cells, mm.n_edges, int(wm.sum()),
                     sol["iterations"], elapsed))
        check(f"(г) freq={freq}: N=10·freq²+2, E=3N−6",
              mm.n_cells == 10 * freq ** 2 + 2
              and mm.n_edges == 3 * mm.n_cells - 6,
              f"N={mm.n_cells}, E={mm.n_edges}")
        check(f"(г) freq={freq}: PCG сошёлся, div_ratio ≤ 1e-8",
              bool(sol["converged"])
              and sol["rel_residual"] <= SOLVER_REL_TOL
              and sol["div_ratio"] <= DIV_TOL,
              f"it={sol['iterations']} rel={sol['rel_residual']:.2e} "
              f"div_ratio={sol['div_ratio']:.2e}")
        check(f"(г) freq={freq}: поля конечны, |V| ≤ 20, SST в пределах T_sfc",
              all(bool(np.all(np.isfinite(r[k])))
                  for k in ("u", "v", "flux", "flux_th", "flux_total",
                            "phi", "t_ocean", "salinity_ppt"))
              and speed_max <= MAX_SPEED_TOL
              and float(r["t_ocean"][wm].min()) >= t_lo - 1e-9
              and float(r["t_ocean"][wm].max()) <= t_hi + 1e-9,
              f"max|V|={speed_max:.2f}")
        check(f"(г) freq={freq}: время ≤ {SCALE_BUDGET_S[freq]:.0f} с",
              elapsed <= SCALE_BUDGET_S[freq], f"{elapsed:.3f} с")
    print("  (г) масштабирование (30 сут): "
          + "; ".join(f"freq={f} N={n} E={e} water={w} it={it} t={el:.3f}с"
                      for f, n, e, w, it, el in rows))

    # Месячный режим на freq=8 (12 срезов, 30 суток каждый).
    n8 = m8.n_cells
    e8 = m8.n_edges
    months = np.arange(MONTHS)[:, None]
    phase = np.cos(2.0 * np.pi * (months - 4.0) / MONTHS)
    rl = np.radians(lat8)[None, :]
    ro = np.radians(lon8)[None, :]
    t_month = t8[None, :] + 3.0 * np.cos(rl) * np.cos(ro) * phase
    u_month = u8[None, :] + 1.0 * phase \
        + 0.3 * np.cos(rl) * np.sin(ro) * np.sin(
            2.0 * np.pi * (months - 4.0) / MONTHS)
    v_month = v8[None, :] + 0.5 * np.sin(
        2.0 * np.pi * (months - 4.0) / MONTHS)
    emp_month = emp8[None, :] * phase
    t0 = time.perf_counter()
    res_m = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8, u_month=u_month, v_month=v_month,
        t_month=t_month, e_minus_p_month=emp_month, steps=30)
    elapsed_m = time.perf_counter() - t0
    m_keys = ("u_month", "v_month", "u_wind_month", "v_wind_month",
              "u_th_month", "v_th_month", "t_ocean_month", "sst_month",
              "t_anomaly_month", "salinity_ppt_month")
    check("(г) месяцы: формы (12,N) и (12,E)",
          all(res_m[k].shape == (MONTHS, n8) for k in m_keys)
          and res_m["current_kind_month"].shape == (MONTHS, n8)
          and res_m["current_kind_month"].dtype == np.uint8
          and res_m["flux_month"].shape == (MONTHS, e8)
          and res_m["flux_th_month"].shape == (MONTHS, e8)
          and res_m["flux_total_month"].shape == (MONTHS, e8)
          and res_m["phi_month"].shape == (MONTHS, n8)
          and res_m["solver_iterations_month"].shape == (MONTHS,),
          f"{res_m['u_month'].shape}, {res_m['flux_month'].shape}")
    month_all = m_keys + ("current_kind_month", "flux_month",
                          "flux_th_month", "flux_total_month", "phi_month")
    check("(г) месяцы: все поля конечны",
          all(bool(np.all(np.isfinite(res_m[k]))) for k in month_all))
    check("(г) месяцы: current_kind ∈ {0,1,2,3}",
          set(np.unique(res_m["current_kind_month"]).tolist())
          .issubset({0, 1, 2, 3}))
    check("(г) месяцы: PCG сошёлся в каждом месяце",
          bool(np.all(res_m["solver_converged_month"]))
          and bool(np.all(res_m["solver_iterations_month"] > 0))
          and bool(np.all(res_m["solver_iterations_month"] <= 2000))
          and bool(np.all(res_m["solver_rel_residual_month"]
                          <= SOLVER_REL_TOL)),
          f"iters={res_m['solver_iterations_month'].tolist()}")
    div_ok = bool(np.all(
        res_m["solver_div_after_max_month"]
        <= DIV_TOL * np.maximum(res_m["solver_div_before_max_month"], 1e-300)))
    check("(г) месяцы: div_ratio ≤ 1e-8 в каждом месяце",
          div_ok and bool(np.all(res_m["solver_div_before_max_month"] > 0.0)),
          f"after={res_m['solver_div_after_max_month'].tolist()}")
    check("(г) месяцы: сезонная вариация SST есть (std > 0,1 K)",
          float(res_m["t_ocean_month"].std(axis=0)[water8].max()) > 0.1,
          f"max std={res_m['t_ocean_month'].std(axis=0)[water8].max():.3f} K")
    check("(г) месяцы: E−P по месяцам меняет солёность",
          float(res_m["salinity_ppt_month"].std(axis=0)[water8].max())
          > 1e-4,
          f"max std(S)="
          f"{res_m['salinity_ppt_month'].std(axis=0)[water8].max():.4f} ‰")
    res_m2 = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8, u_month=u_month, v_month=v_month,
        t_month=t_month, e_minus_p_month=emp_month, steps=30)
    check("(г) месяцы: детерминизм (побитово)",
          all(np.array_equal(res_m[k], res_m2[k]) for k in month_all))

    # Постоянные месячные входы: *_month побитово равны годовому срезу.
    res_mat = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8,
        u_month=np.tile(u8, (MONTHS, 1)),
        v_month=np.tile(v8, (MONTHS, 1)),
        t_month=np.tile(t8, (MONTHS, 1)),
        e_minus_p_month=np.tile(emp8, (MONTHS, 1)), steps=30)
    ann = ocean.ocean_circulation_mesh(
        m8, u8, v8, t8, water8, e_minus_p_kgm2=emp8, steps=30)
    ann_ok = True
    for key in ("u", "v", "u_wind", "v_wind", "u_th", "v_th",
                "t_ocean", "t_anomaly", "salinity_ppt", "flux", "flux_th",
                "flux_total", "phi"):
        if not np.array_equal(res_mat[key + "_month"],
                              np.broadcast_to(ann[key],
                                              res_mat[key + "_month"].shape)):
            ann_ok = False
            break
    ann_ok = ann_ok and np.array_equal(
        res_mat["current_kind_month"],
        np.broadcast_to(ann["current_kind"],
                        res_mat["current_kind_month"].shape))
    check("(г) месяцы при постоянных входах побитово равны годовому срезу",
          ann_ok)
    print(f"  (г) месяцы freq=8: 12 срезов за {elapsed_m:.3f} с, "
          f"iters={res_m['solver_iterations_month'].tolist()}, "
          f"std(T)={res_m['t_ocean_month'].std(axis=0)[water8].max():.3f} K, "
          f"div_after max={np.max(res_m['solver_div_after_max_month']):.2e}")


# ── (д) валидация входов ───────────────────────────────────────────────────
def test_validation(m8, lat8, lon8, u8, v8, t8, emp8, water8) -> None:
    n8 = m8.n_cells

    def run(**kw):
        args = dict(u_wind=u8, v_wind=v8, t_sfc=t8, is_water=water8,
                    steps=1)
        args.update(kw)
        return ocean.ocean_circulation_mesh(m8, **args)

    assert_value_error(lambda: run(u_wind=u8[:-1]),
                       "(д) u_wind неверной формы → ValueError")
    assert_value_error(lambda: run(v_wind=v8[:-1]),
                       "(д) v_wind неверной формы → ValueError")
    assert_value_error(lambda: run(t_sfc=t8[:, None]),
                       "(д) t_sfc 2D → ValueError")
    bad = t8.copy()
    bad[0] = np.nan
    assert_value_error(lambda: run(t_sfc=bad),
                       "(д) NaN в t_sfc → ValueError")
    bad = u8.copy()
    bad[0] = np.inf
    assert_value_error(lambda: run(u_wind=bad),
                       "(д) inf в u_wind → ValueError")
    assert_value_error(lambda: run(is_water=water8[:-1]),
                       "(д) is_water неверной формы → ValueError")
    assert_value_error(lambda: run(height_m=np.zeros(n8 - 1)),
                       "(д) height_m неверной формы → ValueError")
    bad = np.zeros(n8)
    bad[0] = np.nan
    assert_value_error(lambda: run(height_m=bad),
                       "(д) NaN в height_m → ValueError")
    assert_value_error(lambda: run(e_minus_p_kgm2=np.zeros(n8 - 1)),
                       "(д) e_minus_p_kgm2 неверной формы → ValueError")
    bad = np.zeros(n8)
    bad[0] = np.inf
    assert_value_error(lambda: run(e_minus_p_kgm2=bad),
                       "(д) inf в e_minus_p_kgm2 → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_cells(
            m8, u8, v8, t8, water8, lat8[:-1], lon8),
        "(д) lat_deg неверной формы → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_cells(
            m8, u8, v8, t8, water8, lat8, lon8[:-1]),
        "(д) lon_deg неверной формы → ValueError")
    bad_lat = lat8.copy()
    bad_lat[0] = 91.0
    assert_value_error(
        lambda: ocean.ocean_circulation_cells(
            m8, u8, v8, t8, water8, bad_lat, lon8),
        "(д) lat_deg вне [-90, 90] → ValueError")

    for name, kw in (
        ("steps=0", {"steps": 0}),
        ("steps=-1", {"steps": -1}),
        ("steps=1.5", {"steps": 1.5}),
        ("dt_seconds=0", {"dt_seconds": 0.0}),
        ("relax_seconds=0", {"relax_seconds": 0.0}),
        ("relax_seconds=nan", {"relax_seconds": float("nan")}),
        ("diffusivity_m2s=-1", {"diffusivity_m2s": -1.0}),
        ("k_th=0", {"k_th": 0.0}),
        ("salinity_ppt=0", {"salinity_ppt": 0.0}),
        ("mixed_layer_m=0", {"mixed_layer_m": 0.0}),
        ("friction_rate=0", {"friction_rate": 0.0}),
        ("radius=0", {"radius": 0.0}),
        ("solver_tol=0", {"solver_tol": 0.0}),
        ("solver_max_iter=-1", {"solver_max_iter": -1}),
        ("solver_preconditioner=bad", {"solver_preconditioner": "bad"}),
        ("solver_max_iter=1.5", {"solver_max_iter": 1.5}),
    ):
        assert_value_error(lambda kw=kw: run(**kw),
                           f"(д) неверный {name} → ValueError")

    # Месячные формы/NaN.
    um = np.tile(u8, (MONTHS, 1))
    vm = np.tile(v8, (MONTHS, 1))
    tm = np.tile(t8, (MONTHS, 1))
    assert_value_error(
        lambda: run(u_month=um),
        "(д) u_month без v_month/t_month → ValueError")
    assert_value_error(
        lambda: run(u_month=um, v_month=vm, t_month=tm[:-1]),
        "(д) t_month (11,N) → ValueError")
    assert_value_error(
        lambda: run(u_month=um, v_month=vm, t_month=tm[:, :-1]),
        "(д) t_month (12,N−1) → ValueError")
    bad_tm = tm.copy()
    bad_tm[3, 0] = np.inf
    assert_value_error(
        lambda: run(u_month=um, v_month=vm, t_month=bad_tm),
        "(д) inf в t_month → ValueError")
    assert_value_error(
        lambda: run(u_month=um, v_month=vm, t_month=tm,
                    e_minus_p_month=np.zeros((MONTHS, n8 - 1))),
        "(д) e_minus_p_month (12,N−1) → ValueError")
    assert_value_error(
        lambda: run(e_minus_p_month=np.zeros((MONTHS, n8))),
        "(д) e_minus_p_month без месячных входов → ValueError")

    empty = mesh.Mesh(radius_m=EARTH_RADIUS_M, cells=[], edges=[])
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            empty, np.zeros(0), np.zeros(0), np.zeros(0), True),
        "(д) пустой меш → ValueError")
    assert_value_error(
        lambda: ocean.water_components(m8, water8[:-1]),
        "(д) water_components: неверная форма маски → ValueError")
    assert_value_error(
        lambda: ocean.water_components(empty, True),
        "(д) water_components: пустой меш → ValueError")


def main() -> int:
    t_start = time.perf_counter()

    # Основная фикстура freq=32 (N=10242) и растровая ссылка 72×144.
    m = mesh.build_mesh(freq=MESH_FREQ, refine_levels=MESH_REFINE)
    check("фикстура меша: N=10·freq²+2, E=3N−6",
          m.n_cells == 10 * MESH_FREQ ** 2 + 2
          and m.n_edges == 3 * m.n_cells - 6,
          f"N={m.n_cells}, E={m.n_edges}")
    lat, lon, areas, u, v, t, emp, water = mesh_inputs(m)
    t0 = time.perf_counter()
    res = ocean.ocean_circulation_mesh(
        m, u, v, t, water, e_minus_p_kgm2=emp)
    t_mesh = time.perf_counter() - t0
    t0 = time.perf_counter()
    ref = raster_reference()
    t_raster = time.perf_counter() - t0
    print(f"фикстура: mesh freq={MESH_FREQ} N={m.n_cells} E={m.n_edges} "
          f"water={int(water.sum())} ({t_mesh:.3f} с); растр "
          f"{RASTER_NY}×{RASTER_NX} (jacobi={RASTER_JACOBI}, {t_raster:.3f} с)")

    # Маленькие меши для быстрых проверок API/месяцев/валидации.
    m8 = mesh.build_mesh(freq=8, refine_levels=0)
    m16 = mesh.build_mesh(freq=16, refine_levels=0)
    lat8, lon8, areas8, u8, v8, t8, emp8, water8 = mesh_inputs(m8)

    test_api_and_helpers(m8, lat8, lon8, areas8, u8, v8, t8, emp8, water8)
    test_physical_and_conservation(m, lat, lon, areas, u, v, t, emp,
                                   water, res)
    test_divergence_and_gauss(m, areas, water, res)
    test_zonal_parity(m, lat, areas, water, res, ref)
    test_determinism_scaling_monthly(
        m, m8, m16, lat, lon, u, v, t, emp, water, res,
        lat8, lon8, u8, v8, t8, emp8, water8)
    test_validation(m8, lat8, lon8, u8, v8, t8, emp8, water8)

    elapsed = time.perf_counter() - t_start
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
