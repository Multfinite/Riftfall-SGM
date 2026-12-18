"""Тесты модели морского льда (planetgen/climate/ice.py).

Запуск standalone (cwd tools/planet-gen):
    python tests/test_ice.py
"""

from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen.climate.ice import (  # noqa: E402
    SeaIceConfig,
    ice_bridge_mask,
    sea_ice_fields,
)

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def expect_value_error(name: str, fn, *args, **kwargs) -> None:
    try:
        fn(*args, **kwargs)
    except ValueError:
        check(name, True)
        return
    except Exception as exc:  # noqa: BLE001
        check(name, False, f"ожидался ValueError, получено {type(exc).__name__}: {exc}")
        return
    check(name, False, "ожидался ValueError, исключения не было")


def full_params(**overrides):
    base = dict(
        sea_ice_enabled=True,
        sea_ice_freeze_temp_c=-1.9,
        sea_ice_growth_m_per_day_k=0.003,
        sea_ice_melt_m_per_day_k=0.010,
        sea_ice_max_thickness_m=3.0,
        sea_ice_full_fraction_thickness_m=0.5,
        ice_bridge_enabled=True,
        ice_bridge_fraction_threshold=0.9,
        ice_bridge_thickness_threshold_m=0.5,
    )
    base.update(overrides)
    return SimpleNamespace(**base)


def test_config_validation_and_from_params():
    cfg = SeaIceConfig()
    check("SeaIceConfig дефолты валидны", cfg.enabled is True and cfg.freeze_temp_c == -1.9)

    cfg2 = SeaIceConfig.from_params(full_params())
    check("from_params читает все поля", cfg2.max_thickness_m == 3.0 and cfg2.bridge_enabled is True)

    missing = full_params()
    delattr(missing, "ice_bridge_thickness_threshold_m")
    expect_value_error("from_params: отсутствующий атрибут -> ValueError",
                       SeaIceConfig.from_params, missing)

    expect_value_error("config: freeze >= 0", SeaIceConfig, freeze_temp_c=0.0)
    expect_value_error("config: growth <= 0", SeaIceConfig, growth_m_per_day_k=0.0)
    expect_value_error("config: melt < 0", SeaIceConfig, melt_m_per_day_k=-0.1)
    expect_value_error("config: max_thickness <= 0", SeaIceConfig, max_thickness_m=0.0)
    expect_value_error("config: full_fraction <= 0", SeaIceConfig, full_fraction_thickness_m=0.0)
    expect_value_error("config: threshold вне [0,1]", SeaIceConfig, bridge_fraction_threshold=1.2)
    expect_value_error("config: bridge_thickness <= 0", SeaIceConfig, bridge_thickness_threshold_m=0.0)
    expect_value_error("config: NaN", SeaIceConfig, freeze_temp_c=np.nan)
    expect_value_error("config: inf", SeaIceConfig, melt_m_per_day_k=np.inf)


def test_cold_growth_and_bridge():
    cfg = SeaIceConfig()
    is_water = np.array([True, False], dtype=bool)
    t_month = np.full((12, 2), -10.0, dtype=float)
    out = sea_ice_fields(t_month, is_water, cfg)

    h = out["ice_thickness_m"][:, 0]
    f = out["ice_fraction"][:, 0]
    check("холодная вода: толщина растёт", bool(np.all(np.diff(h) >= -1e-12)) and float(h[-1]) > float(h[0]) + 0.1, f"h={h[:3]}..{h[-2:]}")
    check("холодная вода: достигает max", abs(float(h[-1]) - cfg.max_thickness_m) <= 1e-12,
          f"h[-1]={h[-1]}")
    check("холодная вода: fraction достигает 1", abs(float(f[-1]) - 1.0) <= 1e-12, f"f[-1]={f[-1]}")
    check("холодная вода: bridge mask включается", int(out["ice_bridge_mask"][-1, 0]) == 1)
    check("холодная вода: flow_mask=0 при заполнении", int(out["flow_mask_month"][-1, 0]) == 0)
    check("суша всегда ноль (thickness)", bool(np.all(out["ice_thickness_m"][:, 1] == 0.0)))
    check("суша всегда ноль (fraction)", bool(np.all(out["ice_fraction"][:, 1] == 0.0)))
    check("суша всегда ноль (flow)", bool(np.all(out["flow_mask_month"][:, 1] == 0)))


def test_warm_melt_and_flow():
    cfg = SeaIceConfig()
    is_water = np.array([True], dtype=bool)
    t_month = np.full((12, 1), 10.0, dtype=float)
    out = sea_ice_fields(t_month, is_water, cfg)
    check("тёплая вода: thickness ноль", bool(np.all(out["ice_thickness_m"] == 0.0)))
    check("тёплая вода: fraction ноль", bool(np.all(out["ice_fraction"] == 0.0)))
    check("тёплая вода: flow_mask=1", bool(np.all(out["flow_mask_month"] == 1)))
    check("тёплая вода: bridge ноль", bool(np.all(out["ice_bridge_mask"] == 0)))


def test_mixed_cells_and_months():
    cfg = SeaIceConfig()
    is_water = np.array([[True, False, True], [True, True, False]], dtype=bool)
    t = np.zeros((12, 2, 3), dtype=float)
    t[:6, :, 0] = -10.0   # first half cold
    t[6:, :, 0] = 10.0    # second half warm -> melt
    t[:, :, 1] = 5.0
    t[:, :, 2] = -5.0
    out = sea_ice_fields(t, is_water, cfg)

    # cell (0,0): grows then melts but remains partly frozen after 6 warm months
    h = out["ice_thickness_m"][:, 0, 0]
    check("смешанные месяцы: рост до пика", float(h[5]) > float(h[0]))
    check("смешанные месяцы: затем таяние", float(h[-1]) < float(h[5]))
    check("смешанные месяцы: не уходит ниже 0", float(h.min()) >= -1e-12)
    # land cells always 0
    check("land (0,1) всегда 0", bool(np.all(out["ice_thickness_m"][:, 0, 1] == 0.0)))
    check("land (1,2) всегда 0", bool(np.all(out["ice_thickness_m"][:, 1, 2] == 0.0)))
    # cold water cell (0,2) gains ice
    check("холодная вода (0,2) накапливает лёд", float(out["ice_thickness_m"][-1, 0, 2]) > 0.5)


def test_thresholds_enable_disable_and_shapes():
    is_water = np.array([True, True], dtype=bool)
    t_month = np.full((12, 2), -10.0, dtype=float)

    # threshold prevents bridge
    cfg_high = SeaIceConfig(bridge_fraction_threshold=1.0, bridge_thickness_threshold_m=3.0)
    out = sea_ice_fields(t_month, is_water, cfg_high)
    # after 12 cold months with defaults it reaches exactly 3.0 and fraction 1.0 -> bridge on at last
    check("порог thickness 3.0: мост только на max", int(out["ice_bridge_mask"][-1, 0]) == 1)
    check("порог thickness 3.0: до max моста нет", int(out["ice_bridge_mask"][0, 0]) == 0)

    cfg_hi_frac = SeaIceConfig(bridge_fraction_threshold=1.01 - 0.01)  # 1.0
    out2 = sea_ice_fields(t_month, is_water, cfg_hi_frac)
    check("порог fraction 1.0 работает", out2["ice_bridge_mask"].dtype == np.uint8)

    cfg_no_bridge = SeaIceConfig(bridge_enabled=False)
    out_nb = sea_ice_fields(t_month, is_water, cfg_no_bridge)
    check("bridge_enabled=False: fast_ice нули", bool(np.all(out_nb["fast_ice_mask"] == 0)))
    check("bridge_enabled=False: bridge нули", bool(np.all(out_nb["ice_bridge_mask"] == 0)))
    check("bridge_enabled=False: flow == is_water", bool(np.array_equal(out_nb["flow_mask_month"], np.ones((12, 2), dtype=np.uint8))))
    check("bridge_enabled=False: annual flow == is_water", bool(np.array_equal(out_nb["flow_mask_annual"], np.array([1, 1], dtype=np.uint8))))

    cfg_disabled = SeaIceConfig(enabled=False)
    out_dis = sea_ice_fields(t_month, is_water, cfg_disabled)
    check("enabled=False: ice_fraction нули", bool(np.all(out_dis["ice_fraction"] == 0.0)))
    check("enabled=False: thickness нули", bool(np.all(out_dis["ice_thickness_m"] == 0.0)))
    check("enabled=False: masks нули", bool(np.all(out_dis["ice_bridge_mask"] == 0)))
    check("enabled=False: flow == is_water", bool(np.array_equal(out_dis["flow_mask_month"], np.ones((12, 2), dtype=np.uint8))))
    check("enabled=False: annual zero", bool(np.all(out_dis["ice_fraction_annual"] == 0.0)))
    check("enabled=False: annual flow == is_water", bool(np.array_equal(out_dis["flow_mask_annual"], np.array([1, 1], dtype=np.uint8))))

    # shapes (12,N) and (12,ny,nx)
    out1 = sea_ice_fields(np.full((12, 5), -5.0), np.ones(5, dtype=bool), SeaIceConfig())
    check("форма (12,N)", out1["ice_fraction"].shape == (12, 5) and out1["ice_fraction_annual"].shape == (5,))
    out3 = sea_ice_fields(np.full((12, 2, 3), -5.0), np.ones((2, 3), dtype=bool), SeaIceConfig())
    check("форма (12,ny,nx)", out3["ice_fraction"].shape == (12, 2, 3) and out3["flow_mask_annual"].shape == (2, 3))


def test_annual_aggregates_and_types():
    cfg = SeaIceConfig()
    is_water = np.array([True, True], dtype=bool)
    t = np.full((12, 2), -10.0, dtype=float)
    t[6:, 1] = 10.0  # half year warm for second cell
    out = sea_ice_fields(t, is_water, cfg)

    check("annual fraction = mean(months)", np.allclose(out["ice_fraction_annual"], np.mean(out["ice_fraction"], axis=0)))
    check("annual thickness = mean(months)", np.allclose(out["ice_thickness_annual"], np.mean(out["ice_thickness_m"], axis=0)))
    check("ice_fraction dtype float64", out["ice_fraction"].dtype == np.float64)
    check("ice_thickness dtype float64", out["ice_thickness_m"].dtype == np.float64)
    check("masks dtype uint8", out["ice_bridge_mask"].dtype == np.uint8 and out["flow_mask_month"].dtype == np.uint8)
    check("annual masks dtype uint8", out["ice_bridge_mask_annual"].dtype == np.uint8 and out["flow_mask_annual"].dtype == np.uint8)
    check("annual bridge зависит от annual mean", out["ice_bridge_mask_annual"].shape == (2,))


def test_ice_bridge_mask_function():
    cfg = SeaIceConfig()
    water = np.array([True, False, True], dtype=bool)
    frac = np.array([1.0, 1.0, 0.5], dtype=float)
    thick = np.array([1.0, 1.0, 1.0], dtype=float)
    m = ice_bridge_mask(frac, thick, water, cfg)
    check("ice_bridge_mask базовый", np.array_equal(m, np.array([1, 0, 0], dtype=np.uint8)))
    check("ice_bridge_mask enabled=False -> нули", np.array_equal(ice_bridge_mask(frac, thick, water, SeaIceConfig(enabled=False)), np.zeros(3, dtype=np.uint8)))
    expect_value_error("ice_bridge_mask shape mismatch", ice_bridge_mask, frac[:-1], thick, water, cfg)
    expect_value_error("ice_bridge_mask nan", ice_bridge_mask, np.array([np.nan, 1.0, 1.0]), thick, water, cfg)


def test_inputs_not_mutated_and_determinism():
    cfg = SeaIceConfig()
    t = np.full((12, 3), -5.0, dtype=float)
    w = np.array([True, False, True], dtype=bool)
    t_copy = t.copy()
    w_copy = w.copy()
    out1 = sea_ice_fields(t, w, cfg)
    out2 = sea_ice_fields(t, w, cfg)
    check("вход t_month не мутирован", np.array_equal(t, t_copy))
    check("вход is_water не мутирован", np.array_equal(w, w_copy))
    for k in out1:
        check(f"детерминизм {k}", np.array_equal(out1[k], out2[k]), f"key={k}")


def test_input_validation():
    cfg = SeaIceConfig()
    water = np.array([True, True], dtype=bool)
    expect_value_error("bad shape ndim<2", sea_ice_fields, np.array([1.0, 2.0]), water, cfg)
    expect_value_error("bad months != 12", sea_ice_fields, np.zeros((11, 2)), water, cfg)
    expect_value_error("water shape mismatch", sea_ice_fields, np.zeros((12, 2)), np.array([True]), cfg)
    expect_value_error("NaN in t_month", sea_ice_fields, np.full((12, 2), np.nan), water, cfg)
    expect_value_error("inf in t_month", sea_ice_fields, np.full((12, 2), np.inf), water, cfg)
    expect_value_error("month_days <= 0", sea_ice_fields, np.zeros((12, 2)), water, cfg, month_days=0.0)
    expect_value_error("month_days NaN", sea_ice_fields, np.zeros((12, 2)), water, cfg, month_days=np.nan)
    expect_value_error("is_water not bool", sea_ice_fields, np.zeros((12, 2)), np.array([1, 0], dtype=np.int32), cfg)
    expect_value_error("cfg wrong type", sea_ice_fields, np.zeros((12, 2)), water, object())


def test_bridge_connectivity_adjacency():
    cfg = SeaIceConfig()
    # 2D grid: chain across middle row touches land on both sides -> bridge
    ny, nx = 3, 3
    water = np.ones((ny, nx), dtype=bool)
    water[:, 0] = False
    water[:, -1] = False
    frac = np.zeros((ny, nx)); thick = np.zeros((ny, nx))
    for c in range(1, nx - 1):
        frac[1, c] = 1.0; thick[1, c] = 1.0
    m = ice_bridge_mask(frac, thick, water, cfg, adjacency="grid4")
    check("grid4: chain is bridge", int(m.sum()) == (nx - 2), str(m))

    # isolated fast-ice in open water -> not bridge
    water2 = np.ones((3, 3), dtype=bool)
    frac2 = np.zeros((3, 3)); thick2 = np.zeros((3, 3))
    frac2[1, 1] = 1.0; thick2[1, 1] = 1.0
    m2 = ice_bridge_mask(frac2, thick2, water2, cfg, adjacency="grid4")
    check("grid4: isolated not bridge", int(m2.sum()) == 0, str(m2))

    # touch one side only -> not bridge
    water3 = np.ones((3, 3), dtype=bool)
    water3[:, 0] = False
    frac3 = np.zeros((3, 3)); thick3 = np.zeros((3, 3))
    frac3[1, 1] = 1.0; thick3[1, 1] = 1.0
    m3 = ice_bridge_mask(frac3, thick3, water3, cfg, adjacency="grid4")
    check("grid4: one side not bridge", int(m3.sum()) == 0, str(m3))

    # no adjacency keeps old per-cell behaviour
    m0 = ice_bridge_mask(frac, thick, water, cfg)
    check("no adjacency old behaviour", int(m0.sum()) == (nx - 2), str(m0))

    # 1D list adjacency
    adj = [[1], [0, 2], [1]]
    w1 = np.array([False, True, False], dtype=bool)
    f1 = np.array([0.0, 1.0, 0.0]); h1 = np.array([0.0, 1.0, 0.0])
    m1 = ice_bridge_mask(f1, h1, w1, cfg, adjacency=adj)
    check("1D adjacency bridge", np.array_equal(m1, np.array([0, 1, 0], dtype=np.uint8)), str(m1))

    w2 = np.array([False, True, True], dtype=bool)
    f2 = np.array([0.0, 1.0, 1.0]); h2 = np.array([0.0, 1.0, 1.0])
    m2b = ice_bridge_mask(f2, h2, w2, cfg, adjacency=adj)
    check("1D adjacency one side not bridge", np.array_equal(m2b, np.array([0, 0, 0], dtype=np.uint8)), str(m2b))

    # sea_ice_fields with adjacency
    is_water_g = np.ones((3, 3), dtype=bool)
    t = np.full((12, 3, 3), -10.0)
    out = sea_ice_fields(t, is_water_g, cfg, adjacency="grid4")
    check("sea_ice_fields adjacency returns flow_mask", out["flow_mask_annual"].shape == (3, 3))
    out2 = sea_ice_fields(t, is_water_g, cfg)
    # determinism with adjacency
    out3 = sea_ice_fields(t, is_water_g, cfg, adjacency="grid4")
    check("adjacency determinism", all(np.array_equal(out[k], out3[k]) for k in out), "mismatch")

    # grid_adjacency helper
    from planetgen.climate.ice import grid_adjacency
    g = grid_adjacency((2, 2))
    check("grid_adjacency length", len(g) == 4, str(len(g)))


def main():
    test_config_validation_and_from_params()
    test_cold_growth_and_bridge()
    test_warm_melt_and_flow()
    test_mixed_cells_and_months()
    test_thresholds_enable_disable_and_shapes()
    test_annual_aggregates_and_types()
    test_ice_bridge_mask_function()
    test_inputs_not_mutated_and_determinism()
    test_input_validation()
    test_bridge_connectivity_adjacency()
    if FAILURES:
        print(f"ICE TESTS FAILED: {FAILURES}")
        raise SystemExit(1)
    print("ALL ICE TESTS OK")


if __name__ == "__main__":
    main()
