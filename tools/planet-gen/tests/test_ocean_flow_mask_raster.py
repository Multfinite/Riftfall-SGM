#!/usr/bin/env python3
"""Тест flow_mask для растровой ocean_circulation (P6r)."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import ocean  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def make_case():
    ny, nx = 12, 16
    lat = np.linspace(55.0, -55.0, ny)
    # простой ветер и температура
    u = np.full((ny, nx), 5.0)
    v = np.full((ny, nx), -1.0)
    t = np.linspace(20.0, 0.0, ny)[:, None] * np.ones((1, nx))
    # бассейн океана с сушей по краям
    water = np.zeros((ny, nx), dtype=bool)
    water[2:10, 3:13] = True
    water[5:7, 7:9] = False  # остров
    return u, v, t, water, lat


def run_case(flow_mask=None, **kw):
    u, v, t, water, lat = make_case()
    return ocean.ocean_circulation(u, v, t, water, lat, steps=3, flow_mask=flow_mask, **kw)


def main() -> int:
    u, v, t, water, lat = make_case()
    base = ocean.ocean_circulation(u.copy(), v.copy(), t.copy(), water.copy(), lat.copy(), steps=3)

    # default None == baseline
    res_none = ocean.ocean_circulation(u.copy(), v.copy(), t.copy(), water.copy(), lat.copy(), steps=3, flow_mask=None)
    for k in ("u", "v", "u_wind", "v_wind", "u_th", "v_th", "psi", "t_ocean", "t_anomaly", "salinity_ppt"):
        check(f"default None == baseline: {k}", np.array_equal(base[k], res_none[k]))
    check("default None == baseline: current_kind", np.array_equal(base["current_kind"], res_none["current_kind"]))

    # flow_mask=1 scalar == baseline
    res_one = run_case(flow_mask=1)
    for k in ("u", "v", "psi", "t_ocean", "current_kind"):
        check(f"flow_mask=1 == baseline: {k}", np.array_equal(base[k], res_one[k]))

    # partial mask blocks part of ocean
    mask = np.ones(water.shape, dtype=np.uint8)
    mask[4:8, 5:8] = 0  # перекрытая часть океана
    u2, v2, t2, water2, lat2 = make_case()
    res_mask = ocean.ocean_circulation(u2, v2, t2, water2, lat2, steps=3, flow_mask=mask.copy())
    blocked = water & (mask == 0)
    free = water & (mask != 0)
    # blocked cells behave like land: zero fields
    check("blocked u==0", np.all(res_mask["u"][blocked] == 0.0))
    check("blocked v==0", np.all(res_mask["v"][blocked] == 0.0))
    check("blocked u_wind==0", np.all(res_mask["u_wind"][blocked] == 0.0))
    check("blocked v_wind==0", np.all(res_mask["v_wind"][blocked] == 0.0))
    check("blocked u_th==0", np.all(res_mask["u_th"][blocked] == 0.0))
    check("blocked v_th==0", np.all(res_mask["v_th"][blocked] == 0.0))
    check("blocked psi==0", np.all(res_mask["psi"][blocked] == 0.0))
    check("blocked kind==0", np.all(res_mask["current_kind"][blocked] == 0))
    # free ocean still has some motion (not all zero)
    check("free ocean has nonzero flow", float(np.max(np.hypot(res_mask["u"][free], res_mask["v"][free]))) > 0.0)
    # differs from baseline somewhere in affected area
    check("masked result differs from baseline",
          (not np.array_equal(base["u"], res_mask["u"])) or (not np.array_equal(base["v"], res_mask["v"])))

    # inputs not mutated
    u0, v0, t0, water0, lat0 = make_case()
    mask0 = np.ones(water0.shape, dtype=np.uint8)
    mask0[4:8, 5:8] = 0
    u_c, v_c, t_c, w_c, lat_c, m_c = u0.copy(), v0.copy(), t0.copy(), water0.copy(), lat0.copy(), mask0.copy()
    ocean.ocean_circulation(u0, v0, t0, water0, lat0, steps=2, flow_mask=mask0)
    check("input u not mutated", np.array_equal(u0, u_c))
    check("input v not mutated", np.array_equal(v0, v_c))
    check("input t not mutated", np.array_equal(t0, t_c))
    check("input is_water not mutated", np.array_equal(water0, w_c))
    check("input lat not mutated", np.array_equal(lat0, lat_c))
    check("input flow_mask not mutated", np.array_equal(mask0, m_c))

    # scalar 0 blocks all water
    res_zero = run_case(flow_mask=0)
    check("scalar 0 blocks all u", np.all(res_zero["u"][water] == 0.0))
    check("scalar 0 blocks all v", np.all(res_zero["v"][water] == 0.0))

    # determinism
    m2 = np.ones(water.shape, dtype=np.uint8)
    m2[3:6, 4:7] = 0
    r1 = ocean.ocean_circulation(u.copy(), v.copy(), t.copy(), water.copy(), lat.copy(), steps=3, flow_mask=m2.copy())
    r2 = ocean.ocean_circulation(u.copy(), v.copy(), t.copy(), water.copy(), lat.copy(), steps=3, flow_mask=m2.copy())
    for k in ("u", "v", "psi", "t_ocean", "current_kind"):
        check(f"determinism: {k}", np.array_equal(r1[k], r2[k]))

    # invalid shape / NaN / bad dtype
    def rejected(fn, name):
        try:
            fn()
            check(name, False, "исключение не было")
        except ValueError:
            check(name, True)

    rejected(lambda: run_case(flow_mask=np.ones((2, 2), dtype=np.uint8)), "bad shape rejected")
    bad = np.ones(water.shape, dtype=float)
    bad[0, 0] = np.nan
    rejected(lambda: run_case(flow_mask=bad), "NaN rejected")
    inf = np.ones(water.shape, dtype=float)
    inf[0, 0] = np.inf
    rejected(lambda: run_case(flow_mask=inf), "inf rejected")
    rejected(lambda: run_case(flow_mask=np.array(["a"] * water.size).reshape(water.shape)), "bad dtype rejected")

    # old fields/keys intact
    expected = {"u","v","u_wind","v_wind","u_th","v_th","psi","zeta_tau","t_ocean","t_anomaly","current_kind","salinity_ppt"}
    check("keys intact", expected.issubset(set(base.keys())), str(set(base.keys())))

    print(f"\nИтог: {'все ок' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
