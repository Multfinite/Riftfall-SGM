#!/usr/bin/env python3
"""Тесты масок проходимости течений OCEAN на полигональной сетке Mesh (P6).

Проверяют необязательные маски `flow_mask`/`flow_mask_month` в
`planetgen/climate/ocean.py` (`ocean_circulation_mesh`,
`ocean_circulation_cells`) по дизайну
`docs/design/orbit-seasons-sea-ice/README.md` §5.3 и `01-class.md`:

(а) регресс: без масок (`None`) результат побитово равен прежнему поведению;
    маска из всех единиц также не меняет результат;
(б) годовая маска: заблокированные водные ячейки исключаются из компонент
    воды (метка −1, как суша), их скорости/аномалии/`current_kind`
    нулевые, `t_ocean = t_sfc`; свободные соседние ячейки текут; потоки на
    рёбрах с барьером нулевые; bool- и uint8-маски эквивалентны;
(в) месячная маска: для месяца `m` эффективная вода =
    `is_water & (flow_mask_month[m] != 0)`; месяц 0 перекрыт, месяц 1 открыт
    (поля/потоки различаются); все единицы ≡ без маски; без маски месяцы с
    постоянными входами побитово равны годовому срезу;
(г) суша/озеро: маска не делает сушу водой; озеро как отдельная компонента
    блокируется маской;
(д) формы/валидация: (N−1,), (12,N) для flow_mask, (11,N)/(N,) для
    flow_mask_month, NaN/inf, flow_mask_month без месячных входов → ValueError;
    входы не изменяются; детерминизм;
(е) производительность: 12 месяцев на N=10242 в бюджете.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_ocean_flow_mask.py
"""

from __future__ import annotations

import sys
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate import mesh, ocean, sampling  # noqa: E402

FAILURES = 0

MESH_FREQ = 8
STEPS = 3
MONTHLY_PERF_FREQ = 32
MONTHLY_PERF_BUDGET_S = 60.0   # щедрый бюджет: проверка масштабирования, не бенчмарк

ZERO_CELL_KEYS = ("u", "v", "u_wind", "v_wind", "u_th", "v_th", "t_anomaly")


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}"
          + ("" if ok else f" — {detail}"))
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


def same(a, b) -> bool:
    """Побитовое сравнение вложенных словарей/списков/массивов."""
    if isinstance(a, dict):
        return (isinstance(b, dict) and a.keys() == b.keys()
                and all(same(a[k], b[k]) for k in a))
    if isinstance(a, (list, tuple)):
        return (isinstance(b, (list, tuple)) and len(a) == len(b)
                and all(same(x, y) for x, y in zip(a, b)))
    return np.array_equal(a, b)


# ── синтетические поля ─────────────────────────────────────────────────────
def wind_fields(lat_deg: np.ndarray, lon_deg: np.ndarray
                ) -> tuple[np.ndarray, np.ndarray]:
    rl = np.radians(np.asarray(lat_deg, dtype=float))
    ro = np.radians(np.asarray(lon_deg, dtype=float))
    u = 8.0 * np.cos(rl) * np.sin(3.0 * rl) + 0.5 * np.cos(rl) * np.sin(2.0 * ro)
    v = 2.0 * np.cos(rl) * np.sin(2.0 * ro)
    return u, v


def temperature_field(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    rl = np.radians(np.asarray(lat_deg, dtype=float))
    ro = np.radians(np.asarray(lon_deg, dtype=float))
    return 28.0 - 0.4 * np.abs(np.asarray(lat_deg, dtype=float)) \
        + 2.0 * np.cos(rl) * np.cos(2.0 * ro)


def water_mask(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    return (np.abs(np.asarray(lat_deg, dtype=float)) < 60.0) \
        & (np.abs(np.asarray(lon_deg, dtype=float)) < 100.0)


def edge_pairs(m) -> tuple[np.ndarray, np.ndarray]:
    ea = np.fromiter((int(ed.a) for ed in m.edges), dtype=np.int64,
                     count=m.n_edges)
    eb = np.fromiter((int(ed.b) for ed in m.edges), dtype=np.int64,
                     count=m.n_edges)
    return ea, eb


def zero_at(res: dict, cells: np.ndarray) -> bool:
    if not cells.any():
        return True
    return (all(float(np.abs(res[k][cells]).max()) == 0.0
                for k in ZERO_CELL_KEYS)
            and bool(np.all(res["current_kind"][cells] == 0))
            and bool(np.all(res["t_anomaly"][cells] == 0.0)))


# ── (а) регресс: None и маска из единиц ────────────────────────────────────
def test_regression(m, u, v, t, water) -> dict:
    kw = dict(steps=STEPS)
    base = ocean.ocean_circulation_mesh(m, u, v, t, water, **kw)
    base2 = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=None, flow_mask_month=None, **kw)
    check("(а) flow_mask=None/flow_mask_month=None: побитово как раньше",
          same(base, base2))
    cells = ocean.ocean_circulation_cells(m, u, v, t, water, **kw)
    cells2 = ocean.ocean_circulation_cells(
        m, u, v, t, water, flow_mask=None, **kw)
    check("(а) ocean_circulation_cells: flow_mask=None побитово как раньше",
          same(cells, cells2))
    check("(а) ocean_circulation_cells == ocean_circulation_mesh (побитово)",
          same(cells, base))
    ones = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=np.ones(m.n_cells, dtype=bool), **kw)
    check("(а) flow_mask=все True ≡ без маски (побитово)", same(ones, base))
    return base


# ── (б) годовая маска ─────────────────────────────────────────────────────
def test_annual_mask(m, u, v, t, water, base, barrier) -> dict:
    n = m.n_cells
    kw = dict(steps=STEPS)
    flow = np.ones(n, dtype=np.uint8)
    flow[barrier] = 0
    res = ocean.ocean_circulation_mesh(m, u, v, t, water, flow_mask=flow,
                                       **kw)
    free = water & ~barrier
    labels = res["component_labels"]
    check("(б) барьерные ячейки вне компонент воды (метка −1, как суша)",
          bool(np.all(labels[barrier] == -1))
          and int(np.sum(labels >= 0)) == int(free.sum()),
          f"labels[barrier]={np.unique(labels[barrier])}, "
          f"water_in_comp={int(np.sum(labels >= 0))}, free={int(free.sum())}")
    check("(б) барьер: u=v=u_wind=v_wind=u_th=v_th=0, kind=0, δT=0",
          zero_at(res, barrier))
    check("(б) барьер: t_ocean = t_sfc (как суша)",
          bool(np.all(res["t_ocean"][barrier] == t[barrier])))
    check("(б) свободные ячейки текут (max|V| > 0)",
          float(np.hypot(res["u"][free], res["v"][free]).max()) > 1e-6,
          f"max|V|={np.hypot(res['u'][free], res['v'][free]).max():.3e}")
    ea, eb = edge_pairs(m)
    touch = barrier[ea] | barrier[eb]
    check("(б) рёбра с барьером: flux/flux_th/flux_total = 0",
          bool(np.all(res["flux"][touch] == 0.0))
          and bool(np.all(res["flux_th"][touch] == 0.0))
          and bool(np.all(res["flux_total"][touch] == 0.0)),
          f"рёбер с барьером {int(touch.sum())}")
    check("(б) phi барьерных ячеек 0", bool(np.all(res["phi"][barrier] == 0.0)))
    # соседи барьера, оставшиеся водой, входят в компоненты
    nb_ok = True
    for i in np.where(barrier)[0]:
        for j in m.cells[int(i)].neighbors:
            j = int(j)
            if water[j] and not barrier[j] and labels[j] < 0:
                nb_ok = False
    check("(б) соседние свободные водные ячейки барьера в компонентах",
          nb_ok)
    # bool и uint8 эквивалентны
    res_b = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=flow.astype(bool), **kw)
    check("(б) bool и uint8 маски эквивалентны (побитово)", same(res, res_b))
    # скаляр
    res_sc = ocean.ocean_circulation_mesh(m, u, v, t, water, flow_mask=1,
                                          **kw)
    check("(б) скаляр flow_mask=1 ≡ без маски", same(res_sc, base))
    # различие с базой
    check("(б) маска меняет поле течений относительно базы",
          not np.array_equal(res["u"], base["u"]))
    return res


# ── (в) месячная маска ────────────────────────────────────────────────────
def test_monthly_mask(m, u, v, t, water, base, barrier) -> None:
    n = m.n_cells
    kw = dict(steps=STEPS)
    um = np.tile(u, (12, 1))
    vm = np.tile(v, (12, 1))
    tm = np.tile(t, (12, 1))
    # без маски: месяцы с постоянными входами побитово равны годовому срезу
    res_none = ocean.ocean_circulation_mesh(
        m, u, v, t, water, u_month=um, v_month=vm, t_month=tm, **kw)
    check("(в) без маски: каждый месяц ≡ годовой срез (побитово)",
          all(np.array_equal(res_none[key + "_month"][k], base[key])
              for key in ("u", "v", "flux", "flux_total", "t_ocean",
                          "current_kind")
              for k in range(12)))
    fm_ones = np.ones((12, n), dtype=bool)
    res_ones = ocean.ocean_circulation_mesh(
        m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
        flow_mask_month=fm_ones, **kw)
    check("(в) flow_mask_month=все True ≡ без маски (побитово)",
          same(res_ones, res_none))
    # месяц 0 перекрыт, месяц 1 открыт
    fm = np.ones((12, n), dtype=np.uint8)
    fm[0, barrier] = 0
    res = ocean.ocean_circulation_mesh(
        m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
        flow_mask_month=fm, **kw)
    check("(в) месяц 0: барьер нулевой (u_month=v_month=0, kind=0)",
          float(np.abs(res["u_month"][0][barrier]).max()) == 0.0
          and float(np.abs(res["v_month"][0][barrier]).max()) == 0.0
          and bool(np.all(res["current_kind_month"][0][barrier] == 0)))
    check("(в) месяц 1 открыт: побитово равен годовому срезу",
          all(np.array_equal(res[key + "_month"][1], base[key])
              for key in ("u", "v", "flux", "flux_total", "t_ocean",
                          "current_kind")))
    check("(в) месяцы 0 и 1 различаются (поля/потоки)",
          not np.array_equal(res["u_month"][0], res["u_month"][1])
          and not np.array_equal(res["flux_total_month"][0],
                                 res["flux_total_month"][1]))
    ea, eb = edge_pairs(m)
    touch = barrier[ea] | barrier[eb]
    check("(в) месяц 0: потоки на рёбрах барьера нулевые, месяц 1 — нет",
          bool(np.all(res["flux_total_month"][0][touch] == 0.0))
          and float(np.abs(res["flux_total_month"][1][touch]).max()) > 0.0,
          f"max|flux| м0={np.abs(res['flux_total_month'][0][touch]).max():.3e}, "
          f"м1={np.abs(res['flux_total_month'][1][touch]).max():.3e}")
    # годовая маска задана, месячная нет → месяцы используют годовую
    flow = np.ones(n, dtype=bool)
    flow[barrier] = False
    res_annual_only = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=flow, u_month=um, v_month=vm,
        t_month=tm, **kw)
    check("(в) без flow_mask_month месяцы используют годовую маску",
          float(np.abs(res_annual_only["u_month"][:, barrier]).max()) == 0.0
          and bool(np.all(res_annual_only["current_kind_month"][:, barrier]
                          == 0)))


# ── (г) суша/озеро ────────────────────────────────────────────────────────
def test_land_and_lake(m, lat, u, v, t, water) -> None:
    n = m.n_cells
    kw = dict(steps=STEPS)
    land = ~water
    res = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=np.ones(n, dtype=bool), **kw)
    check("(г) маска не делает сушу водой: суша нулевая",
          zero_at(res, land)
          and bool(np.all(res["component_labels"][land] == -1)))
    # Вся вода заблокирована: компонент нет, поля нулевые (как вся суша).
    none_w = ocean.ocean_circulation_mesh(m, u, v, t, water, flow_mask=0,
                                          **kw)
    check("(г) вся вода заблокирована: нет компонент, поля нулевые, kind=0",
          none_w["component_sizes"] == [] and zero_at(none_w, water)
          and bool(np.all(none_w["t_ocean"] == t)),
          str(none_w["component_sizes"]))
    # Барьер-полоса разделяет единую компоненту на две.
    water_all = np.ones(n, dtype=bool)
    band = np.abs(lat) < 15.0
    open_all = ocean.ocean_circulation_mesh(m, u, v, t, water_all, **kw)
    cut = ocean.ocean_circulation_mesh(m, u, v, t, water_all,
                                      flow_mask=~band, **kw)
    check("(г) барьер-полоса разделяет единую компоненту на две",
          len(open_all["component_sizes"]) == 1
          and len(cut["component_sizes"]) == 2
          and int(np.sum(cut["component_sizes"])) == int((~band).sum()),
          f"{open_all['component_sizes']} → {cut['component_sizes']}")
    # Изолированная озерная ячейка: вода-одиночка вне основного бассейна.
    water2 = water.copy()
    lake = -1
    for i in np.where(~water)[0]:
        i = int(i)
        if not any(water2[int(j)] for j in m.cells[i].neighbors):
            lake = i
            water2[i] = True
            break
    if lake < 0:
        check("(г) озеро: найдена изолированная водная ячейка", False,
              "нет изолированной ячейки в фикстуре")
        return
    open_res = ocean.ocean_circulation_mesh(m, u, v, t, water2, **kw)
    lake_mask = np.zeros(n, dtype=bool)
    lake_mask[lake] = True
    blocked = ocean.ocean_circulation_mesh(
        m, u, v, t, water2, flow_mask=~lake_mask, **kw)
    check("(г) озеро: без маски — отдельная компонента (≥ 2)",
          len(open_res["component_sizes"]) >= 2
          and open_res["component_labels"][lake] >= 0,
          str(open_res["component_sizes"]))
    check("(г) озеро: маска блокирует ячейку (метка −1, поля нулевые)",
          blocked["component_labels"][lake] == -1
          and zero_at(blocked, lake_mask)
          and len(blocked["component_sizes"])
          == len(open_res["component_sizes"]) - 1,
          f"{open_res['component_sizes']} → "
          f"{blocked['component_sizes']}")


# ── (д) валидация, неизменность входов, детерминизм ───────────────────────
def test_validation_and_determinism(m, u, v, t, water) -> None:
    n = m.n_cells
    kw = dict(steps=STEPS)
    um = np.tile(u, (12, 1))
    vm = np.tile(v, (12, 1))
    tm = np.tile(t, (12, 1))
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, flow_mask=np.ones(n - 1), **kw),
        "(д) flow_mask (N−1,) → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, flow_mask=np.ones((12, n)), **kw),
        "(д) flow_mask (12, N) → ValueError")
    bad = np.ones(n)
    bad[0] = np.nan
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, flow_mask=bad, **kw),
        "(д) flow_mask NaN → ValueError")
    bad_inf = np.ones(n)
    bad_inf[0] = np.inf
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, flow_mask=bad_inf, **kw),
        "(д) flow_mask inf → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
            flow_mask_month=np.ones((11, n)), **kw),
        "(д) flow_mask_month (11, N) → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
            flow_mask_month=np.ones(n), **kw),
        "(д) flow_mask_month (N,) → ValueError")
    badm = np.ones((12, n))
    badm[3, 5] = np.nan
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
            flow_mask_month=badm, **kw),
        "(д) flow_mask_month NaN → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_mesh(
            m, u, v, t, water, flow_mask_month=np.ones((12, n)), **kw),
        "(д) flow_mask_month без месячных входов → ValueError")
    assert_value_error(
        lambda: ocean.ocean_circulation_cells(
            m, u, v, t, water, flow_mask=np.ones(n - 1)),
        "(д) cells: flow_mask (N−1,) → ValueError")

    # Входы не изменяются.
    barrier = water & (np.abs(np.asarray(sampling.mesh_center_latlon(m)[0]))
                       < 10.0)
    flow = np.ones(n, dtype=np.uint8)
    flow[barrier] = 0
    fm = np.ones((12, n), dtype=np.uint8)
    fm[0, barrier] = 0
    copies = {k: a.copy() for k, a in
              (("flow", flow), ("fm", fm), ("water", water), ("u", u),
               ("v", v), ("t", t), ("um", um), ("vm", vm), ("tm", tm))}
    ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=flow, u_month=um, v_month=vm,
        t_month=tm, flow_mask_month=fm, **kw)
    check("(д) входы (маски, is_water, поля) не изменены",
          all(np.array_equal(a, copies[k])
              for k, a in (("flow", flow), ("fm", fm), ("water", water),
                           ("u", u), ("v", v), ("t", t), ("um", um),
                           ("vm", vm), ("tm", tm)))
          and fm.dtype == copies["fm"].dtype)
    # Детерминизм.
    r1 = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=flow, u_month=um, v_month=vm,
        t_month=tm, flow_mask_month=fm, **kw)
    r2 = ocean.ocean_circulation_mesh(
        m, u, v, t, water, flow_mask=flow, u_month=um, v_month=vm,
        t_month=tm, flow_mask_month=fm, **kw)
    check("(д) детерминизм: два прогона с масками побитово равны",
          same(r1, r2))


# ── (е) производительность месячного режима на N=10242 ───────────────────
def test_monthly_performance() -> None:
    m = mesh.build_mesh(freq=MONTHLY_PERF_FREQ, refine_levels=0)
    n = m.n_cells
    lat, lon = sampling.mesh_center_latlon(m)
    u, v = wind_fields(lat, lon)
    t = temperature_field(lat, lon)
    water = water_mask(lat, lon)
    um = np.tile(u, (12, 1))
    vm = np.tile(v, (12, 1))
    tm = np.tile(t, (12, 1))
    fm = np.ones((12, n), dtype=np.uint8)
    fm[0::2, np.abs(lat) < 10.0] = 0     # чётные месяцы: экваториальная полоса
    t0 = time.perf_counter()
    res = ocean.ocean_circulation_mesh(
        m, u, v, t, water, u_month=um, v_month=vm, t_month=tm,
        flow_mask_month=fm, steps=1)
    elapsed = time.perf_counter() - t0
    finite = all(bool(np.all(np.isfinite(res[k]))) for k in
                 ("u_month", "v_month", "flux_total_month", "t_ocean_month"))
    check(f"(е) 12 месяцев на N={n} (steps=1): зелёно и < "
          f"{MONTHLY_PERF_BUDGET_S:.0f} с ({elapsed:.2f} с)",
          finite and elapsed < MONTHLY_PERF_BUDGET_S,
          f"finite={finite}, elapsed={elapsed:.2f} с")


def main() -> int:
    t_start = time.perf_counter()
    m = mesh.build_mesh(freq=MESH_FREQ, refine_levels=0)
    n = m.n_cells
    lat, lon = sampling.mesh_center_latlon(m)
    u, v = wind_fields(lat, lon)
    t = temperature_field(lat, lon)
    water = water_mask(lat, lon)
    barrier = water & (np.abs(lat) < 10.0) & (np.abs(lon) < 40.0)
    if int(barrier.sum()) < 3:
        check("фикстура: барьер из ≥ 3 водных ячеек", False,
              f"barrier={int(barrier.sum())}")
        return 1
    print(f"фикстура: mesh freq={MESH_FREQ} N={n} E={m.n_edges} "
          f"water={int(water.sum())} barrier={int(barrier.sum())}")

    base = test_regression(m, u, v, t, water)
    test_annual_mask(m, u, v, t, water, base, barrier)
    test_monthly_mask(m, u, v, t, water, base, barrier)
    test_land_and_lake(m, lat, u, v, t, water)
    test_validation_and_determinism(m, u, v, t, water)
    test_monthly_performance()

    elapsed = time.perf_counter() - t_start
    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
