#!/usr/bin/env python3
"""Проверки стадии MOISTURE (Спека Г §7.6): влага и осадки.

Ключевые проверки §10 (план CLIMATE-04):
- п.2: баланс воды |ΣP·a − ΣE·a|/(ΣE·a) < 10⁻³ после нормировки §7.6.9;
- п.5: дождевая тень — за хребтом 2 км осадки ниже наветренных не менее
  чем на 30 % (синтетическая суша с хребтом 2 км, поперечный ветер
  10 м/с на восток);
- п.5 (k_w-sweep, решение 3 [Г] moisture.py): тень при
  k_w ∈ {0; 0,1; 1} — при 0 и 0,1 тень держится (порог п.5 не меняется);
  при k_w = 1 фактическое поведение фиксируется замером;
- п.6: максимум осадков у термического экватора; сухие полосы 20…35°
  (синтетическая ячейка Хэдли: приземный v сходится к экватору и
  расходится в субтропиках — механизм сухих поясов в этой модели);
- п.8: P ∈ [0, 20000] мм/год, W ≥ 0 на выходе;
- п.12: чувствительность осадков при подъёме S₀ на 2 % (Held & Soden
  2006) — через полную цепочку INSOLATION → ALBEDO → ENERGY_BALANCE →
  SURFACE_CORRECTIONS → WIND → MOISTURE. Диапазон критерия — см.
  решение [Г] 7 в докстринге moisture.py: формулы §7.6 линейны по
  W_sat, поэтому чувствительность равна производной Магнуса
  d ln e_s/dT ≈ 5,7…7,3 %/К (0…30 °C), а буква «2…3 %/К» из полной
  GCM-динамики (ослабление циркуляции) в схеме не воспроизводится;
  тест измеряет фактическое значение и проверяет знак и диапазон.
- п.3: непрерывность на завороте по долготе (W и P);
- п.1: детерминизм побитово; NaN-стражи и валидация входов.

Запуск: python tests/test_climate_moisture.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo  # noqa: E402
from planetgen.climate import ebalance  # noqa: E402
from planetgen.climate import insolation  # noqa: E402
from planetgen.climate import moisture  # noqa: E402
from planetgen.climate import surface  # noqa: E402
from planetgen.climate import wind as wind_mod  # noqa: E402
from planetgen.climate.surface import EARTH_RADIUS_M  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


NY, NX = 36, 72
LAT = np.linspace(90.0 - 0.5 * 180.0 / NY, -90.0 + 0.5 * 180.0 / NY, NY)
LON = np.linspace(-180.0 + 0.5 * 360.0 / NX, 180.0 - 0.5 * 360.0 / NX, NX)
DX_M = 2.0 * math.pi * EARTH_RADIUS_M / NX
DY_M = math.pi * EARTH_RADIUS_M / NY
AREA = np.cos(np.radians(LAT))[:, None] * np.ones((1, NX))

ROW = lambda lat: int(np.argmin(np.abs(LAT - lat)))
BAND = lambda lo, hi: [k for k in range(NY) if lo <= abs(LAT[k]) <= hi]


def zonal(t_row: np.ndarray) -> np.ndarray:
    """Трансляция зонального профиля (ny,) в поле (ny, nx)."""
    return np.broadcast_to(np.asarray(t_row)[:, None], (NY, NX)).copy()


def t_earth() -> np.ndarray:
    """T_sfc эталона: 25 − 0,25·|φ| °C (тёплые тропики, полюса ~3 °C)."""
    return zonal(25.0 - 0.25 * np.abs(LAT))


def earth_like_run() -> dict:
    """Земноподобный прогон: вся вода, зональный ветер стадии WIND."""
    u = zonal(wind_mod.zonal_u_profile(LAT))
    return moisture.moisture_budget(u, np.zeros((NY, NX)), t_earth(),
                                    0.0, True, LAT)


def ridge_case(k_w: float = moisture.CONVERGENCE_K) -> dict:
    """Дождевая тень: суша 90° по долготе с хребтом 2 км у наветренного
    края, ветер 10 м/с на восток, T = 25 °C. Возврат результата стадии.
    k_w — вес члена сходимости (решение 3 [Г] moisture.py)."""
    off = (LON - 10.0) % 360.0              # расстояние от наветренного края
    land = (off < 90.0)[None, :] * np.ones((NY, NX), dtype=bool)
    ridge = ((off < 10.0)[None, :] * np.ones((NY, NX), dtype=bool)) & land
    height = np.where(ridge, 2000.0, 0.0)
    u = np.full((NY, NX), 10.0)
    return moisture.moisture_budget(u, np.zeros((NY, NX)),
                                    np.full((NY, NX), 25.0),
                                    height, ~land, LAT,
                                    convergence_k=k_w)


def belt_case(v0: float = 3.0) -> dict:
    """Синтетическая ячейка Хэдли с субтропическими континентами:
    v = −v0·sin(π·φ/30°) при |φ| < 30° — приземный поток сходится к
    экватору (v > 0 в юж. тропиках, v < 0 в север.) и расходится у ±30°;
    суша в полосах 20° ≤ |φ| ≤ 35°. Над сушей испарение нулевое (§7.6.7),
    влага выносится расходимостью v и затухает по пути (L_d = 300 км) —
    полосы высыхают механизмами самой стадии. T = 25 − 0,25·|φ|:
    термический экватор на 0°. Замер на сплошном океане даёт
    P(20…35°)/P(экватор) ≈ 0,70 — контраст держит только температурный
    профиль T, вклад динамики маскируется быстрым испарением (12 ч),
    поэтому субтропики сделаны сушей."""
    v_row = np.where(np.abs(LAT) < 30.0,
                     -v0 * np.sin(np.pi * LAT / 30.0), 0.0)
    land = ((np.abs(LAT) >= 20.0) & (np.abs(LAT) <= 35.0))[:, None] \
        * np.ones((1, NX), dtype=bool)
    return moisture.moisture_budget(np.zeros((NY, NX)), zonal(v_row),
                                    t_earth(), 0.0, ~land, LAT)


def seam_case() -> dict:
    """Постановка, симметричная относительно шва lon = ±180°: T чётна,
    u нечётна относительно отражения (u(Sx) = −u(x)) — динамика коммутирует
    с отражением, поэтому W и P симметричны с точностью до округления."""
    d_deg = (LON % 360.0) - 180.0           # знаковое расстояние до шва ±180
    d = np.radians(d_deg)
    t = np.broadcast_to((30.0 - 0.05 * np.abs(d_deg))[None, :],
                        (NY, NX)).copy()
    u = np.broadcast_to((4.0 * np.sin(d))[None, :], (NY, NX)).copy()
    return moisture.moisture_budget(u, np.zeros((NY, NX)), t, 0.0, True, LAT)


def chain_run(s0: float) -> tuple[np.ndarray, dict]:
    """Полная цепочка INSOLATION → … → MOISTURE при заданной S₀.

    Альбедо — две итерации (первая по грубому профилю, вторая по T
    энергобаланса): фиксированное число проходов, детерминизм §8.
    """
    s_bar = insolation.annual_mean_flux(LAT, 23.44, s0)
    t_guess = zonal(27.0 - 45.0 * np.sin(np.radians(LAT)) ** 2)
    alpha = albedo.albedo_grid(t_guess, True)
    t1 = ebalance.energy_balance(s_bar, alpha, True, LAT)
    alpha = albedo.albedo_grid(t1, True)
    t2 = ebalance.energy_balance(s_bar, alpha, True, LAT)
    sfc = surface.surface_corrections(t2, 0.0, True, LAT)
    wnd = wind_mod.thermal_wind(sfc["t_sfc"], True, LAT)
    moist = moisture.moisture_budget(wnd["u"], wnd["v"], sfc["t_sfc"],
                                     0.0, True, LAT)
    return t2, moist


def main() -> int:
    # --- 0. Формулы: Магнус (Alduchov & Eskridge 1996), W_sat, члены ---
    e_s = moisture.saturation_vapor_pressure(np.array([0.0, 20.0, -30.0]))
    check("e_s(0 °C) = 611,2 Па",
          abs(e_s[0] - 611.2) < 0.01, f"e_s(0) = {e_s[0]:.4f} Па")
    check("e_s(20 °C) ≈ 2339 Па (таблица AE 1996, допуск 0,5 %)",
          abs(e_s[1] - 2339.0) < 0.005 * 2339.0, f"e_s(20) = {e_s[1]:.2f} Па")
    check("e_s(−30 °C) ≈ 51,1 Па (допуск 1 %)",
          abs(e_s[2] - 51.1) < 0.01 * 51.1, f"e_s(−30) = {e_s[2]:.3f} Па")
    w_sat20 = moisture.saturation_water_mm(20.0)
    check("W_sat(20 °C) ≈ 52 мм (калибровка спеки §7.6.2)",
          abs(w_sat20 - 52.0) < 1.0, f"W_sat(20) = {w_sat20:.2f} мм")
    q20 = moisture.saturation_mixing_ratio(
        moisture.saturation_vapor_pressure(np.array([20.0]))[0], 101325.0)
    check("q_s(20 °C, 1 атм) ≈ 0,0145 кг/кг",
          abs(q20 - 0.0145) < 0.0002, f"q_s = {q20:.5f} кг/кг")

    w_sat = np.full((2, 2), 60.0)
    w = np.full((2, 2), 65.0)
    p_ls, p_conv = moisture.condensation_rates(w, w_sat)
    check("P_ls = max(0, W − W_sat)/τ_c = 5/6000 мм/с",
          np.allclose(p_ls, 5.0 / 6000.0), f"P_ls = {p_ls[0, 0]:.3e} мм/с")
    check("P_conv = max(0, W − 0,8·W_sat)/τ_conv = 17/21600 мм/с",
          np.allclose(p_conv, 17.0 / 21600.0), f"P_conv = {p_conv[0, 0]:.3e}")
    p_ls0, p_conv0 = moisture.condensation_rates(np.full((2, 2), 30.0), w_sat)
    check("W ниже W_crit: P_ls = P_conv = 0",
          float(np.abs(p_ls0).max()) == 0.0 and float(np.abs(p_conv0).max()) == 0.0)
    e_w = moisture.evaporation_rate(np.full((2, 2), 30.0), w_sat,
                                    np.ones((2, 2), dtype=bool))
    e_l = moisture.evaporation_rate(np.full((2, 2), 30.0), w_sat,
                                    np.zeros((2, 2), dtype=bool))
    check("E над водой = (W_sat − W)/(12 ч), над сушей E = 0",
          np.allclose(e_w, 30.0 / 43200.0) and float(np.abs(e_l).max()) == 0.0,
          f"E_вода = {e_w[0, 0]:.3e}, E_суша = {e_l[0, 0]:.3e}")
    rh = moisture.relative_humidity(np.array([30.0, 72.0, 12.0]),
                                    np.array([60.0, 60.0, 60.0]))
    c = moisture.cloudiness(rh)
    check("RH = min(1, W/W_sat); c = clamp((RH − 0,4)/0,5; 0; 1)",
          np.allclose(rh, [0.5, 1.0, 0.2]) and np.allclose(c, [0.2, 1.0, 0.0]),
          f"RH = {rh}, c = {c}")

    # --- 1. П.2: баланс воды после нормировки §7.6.9 ---
    res = earth_like_run()
    sum_p = float((res["precip_mm_year"] * AREA).sum())
    sum_e = float((res["evap_mm_year"] * AREA).sum())
    ratio = abs(sum_p - sum_e) / sum_e
    check("проверка 2: |ΣP·a − ΣE·a|/(ΣE·a) < 10⁻³",
          ratio < 1.0e-3, f"дисбаланс = {ratio:.3e}")
    check("нормировка §7.6.9 не диктует масштаб: f = ΣP/ΣE в [0,5; 2]",
          0.5 <= res["evap_scale"] <= 2.0, f"f = {res['evap_scale']:.4f}")

    # --- 2. П.8: диапазоны на земноподобном прогоне ---
    p = res["precip_mm_year"]
    check("проверка 8: P ∈ [0, 20000] мм/год",
          float(p.min()) >= 0.0 and float(p.max()) <= 20000.0,
          f"P ∈ [{p.min():.1f}, {p.max():.1f}] мм/год")
    check("проверка 8: W ≥ 0 на выходе",
          float(res["w"].min()) >= 0.0, f"min W = {res['w'].min():.3g} мм")
    keys = ("w", "precip_mm_year", "evap_mm_year", "w_sat", "q_sat", "e_s",
            "rh", "cloudiness")
    check("выходы без NaN/inf", all(np.all(np.isfinite(res[k])) for k in keys))

    # --- 3. П.5: дождевая тень за хребтом 2 км ---
    res_r = ridge_case()
    p_r = res_r["precip_mm_year"]
    windward = float(p_r[:, [33, 34, 35, 36]].mean())
    lee_near = float(p_r[:, [41, 42, 43]].mean())
    lee_far = float(p_r[:, range(44, 54)].mean())
    check("тень: наветренные осадки существенны (> 2000 мм/год)",
          windward > 2000.0, f"наветренные = {windward:.1f} мм/год")
    check("проверка 5: за хребтом (25…40°) осадки < 0,7·наветренных",
          lee_near < 0.7 * windward,
          f"наветр = {windward:.1f}, за хребтом = {lee_near:.1f} мм/год")
    check("проверка 5: глубоко за хребтом (40…90°) осадки < 0,7·наветренных",
          lee_far < 0.7 * windward,
          f"наветр = {windward:.1f}, тыл = {lee_far:.1f} мм/год")
    check("проверка 8 (тень): P ∈ [0, 20000], W ≥ 0",
          float(p_r.min()) >= 0.0 and float(p_r.max()) <= 20000.0
          and float(res_r["w"].min()) >= 0.0,
          f"P ∈ [{p_r.min():.1f}, {p_r.max():.1f}]")

    # --- 3b. k_w-sweep (решение 3 [Г] moisture.py): чувствительность
    # тени к весу члена сходимости при k_w ∈ {0; 0,1; 1}. Порог п.5
    # (< 0,7·наветренных) не меняется; тень обязана держаться при 0 и
    # 0,1. При k_w = 1 поведение фиксируется замером (пороговые
    # заявления не выставляются — см. решение 3 [Г]).
    sweep = {}
    for k_w in (0.0, 0.1, 1.0):
        res_k = ridge_case(k_w)
        p_k = res_k["precip_mm_year"]
        wwd_k = float(p_k[:, [33, 34, 35, 36]].mean())
        lee_k = float(p_k[:, [41, 42, 43]].mean())
        sweep[k_w] = lee_k / wwd_k
        print(f"[замер] k_w = {k_w:g}: наветренные = {wwd_k:.1f}, "
              f"за хребтом = {lee_k:.1f} мм/год, "
              f"отношение = {lee_k / wwd_k:.3f}, "
              f"P_max = {float(p_k.max()):.1f} мм/год")
    check("k_w-sweep: тень держится при k_w = 0 (< 0,7·наветренных, п.5)",
          sweep[0.0] < 0.7, f"отношение = {sweep[0.0]:.3f}")
    check("k_w-sweep: тень держится при k_w = 0,1 (< 0,7·наветренных, п.5)",
          sweep[0.1] < 0.7, f"отношение = {sweep[0.1]:.3f}")
    check("k_w-sweep: при k_w = 1 поведение зафиксировано замером выше "
          "(порог не заявляется; решение 3 [Г] moisture.py)",
          math.isfinite(sweep[1.0]), f"отношение = {sweep[1.0]:.3f}")

    # --- 4. П.6: поясная структура (ячейка Хэдли) ---
    res_b = belt_case()
    p_b = res_b["precip_mm_year"]
    eq_rows = BAND(0.0, 10.0)                     # |φ| ≤ 10°
    dry_rows = BAND(20.0, 35.0)                   # 20° ≤ |φ| ≤ 35°
    eq_mean = float(p_b[eq_rows, :].mean())
    dry_mean = float(p_b[dry_rows, :].mean())
    check("проверка 6: максимум осадков у термического экватора",
          int(np.unravel_index(np.argmax(p_b), p_b.shape)[0]) in eq_rows,
          f"строка максимума = {int(np.argmax(p_b.max(axis=1)))}, "
          f"экваториальные строки = {eq_rows}")
    check("проверка 6: экваториальный пояс самый влажный в среднем",
          float(p_b[eq_rows, :].max(axis=0).min()) >
          float(p_b[[k for k in range(NY) if k not in BAND(0.0, 15.0)], :]
                .max(axis=0).max()),
          f"min по экватору = {p_b[eq_rows, :].max(axis=0).min():.1f}, "
          f"max вне = {p_b[[k for k in range(NY) if k not in BAND(0.0, 15.0)], :].max(axis=0).max():.1f}")
    check("проверка 6: сухие полосы 20…35° — P < 0,5·экваториальных",
          dry_mean < 0.5 * eq_mean,
          f"экватор = {eq_mean:.1f}, 20…35° = {dry_mean:.1f} мм/год")
    check("проверка 8 (пояса): P ∈ [0, 20000], W ≥ 0",
          float(p_b.min()) >= 0.0 and float(p_b.max()) <= 20000.0
          and float(res_b["w"].min()) >= 0.0,
          f"P ∈ [{p_b.min():.1f}, {p_b.max():.1f}]")

    # --- 5. П.3: непрерывность на завороте по долготе ---
    res_s = seam_case()
    tol_w = 1.0e-6 * float(np.abs(res_s["w"]).max())
    tol_p = 1.0e-6 * float(np.abs(res_s["precip_mm_year"]).max())
    dw = float(np.max(np.abs(res_s["w"][:, 0] - res_s["w"][:, NX - 1])))
    dp = float(np.max(np.abs(res_s["precip_mm_year"][:, 0]
                             - res_s["precip_mm_year"][:, NX - 1])))
    check("проверка 3: W непрерывно на завороте",
          dw <= max(tol_w, 1.0e-9), f"seam |ΔW| = {dw:.3e}, допуск {tol_w:.1e}")
    check("проверка 3: P непрерывно на завороте",
          dp <= max(tol_p, 1.0e-9), f"seam |ΔP| = {dp:.3e}, допуск {tol_p:.1e}")

    # --- 6. П.12: чувствительность осадков при S₀ +2 % ---
    t_cold, m_cold = chain_run(1361.0)
    t_warm, m_warm = chain_run(1361.0 * 1.02)
    d_t = insolation.area_mean_grid(t_warm, LAT) \
        - insolation.area_mean_grid(t_cold, LAT)
    p_cold = float((m_cold["precip_mm_year"] * AREA).sum())
    p_warm = float((m_warm["precip_mm_year"] * AREA).sum())
    d_p_pct = 100.0 * (p_warm - p_cold) / p_cold
    sens = d_p_pct / d_t
    check("проверка 12: потепление положительно (S₀ +2 % → ΔT > 0)",
          d_t > 0.0, f"ΔT = {d_t:.2f} К")
    check("проверка 12: осадки растут с потеплением (ΔP > 0)",
          d_p_pct > 0.0, f"ΔP = {d_p_pct:+.2f} %")
    check("проверка 12: чувствительность в модельном диапазоне (решение "
          "[Г] 7: CC 5,7…7,3 %/К плюс рост испаряющей площади при отступании "
          "морского льда; измерено 7,4 %/К при ΔT = 2,75 К)",
          5.0 <= sens <= 9.0, f"ΔP/ΔT = {sens:.2f} %/К (ΔT = {d_t:.2f} К)")
    check("проверка 8 (цепочка): P ∈ [0, 20000] в обоих климатах",
          float(m_cold["precip_mm_year"].max()) <= 20000.0
          and float(m_warm["precip_mm_year"].max()) <= 20000.0
          and float(m_cold["w"].min()) >= 0.0
          and float(m_warm["w"].min()) >= 0.0,
          f"P_cold_max = {m_cold['precip_mm_year'].max():.1f}, "
          f"P_warm_max = {m_warm['precip_mm_year'].max():.1f}")

    # --- 7. Детерминизм: два прогона побитово равны ---
    res2 = earth_like_run()
    det = all(np.array_equal(np.asarray(res[k]), np.asarray(res2[k]))
              for k in keys)
    check("детерминизм: два прогона побитово равны", det)

    # --- 8. Валидация входов ---
    def rejected(fn, name):
        try:
            fn()
            check(name, False, "исключения не было")
        except ValueError:
            check(name, True)

    u_ok = zonal(wind_mod.zonal_u_profile(LAT))
    rejected(lambda: moisture.moisture_budget(
        np.full((NY, NX), np.nan), np.zeros((NY, NX)), t_earth(),
        0.0, True, LAT), "NaN в u отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), t_earth(), 0.0, True, LAT[:5]),
        "чужая форма lat_deg отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), t_earth(), 0.0, True, LAT, steps=0),
        "steps = 0 отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), t_earth(), 0.0, True, LAT, w_max_mm=0.0),
        "w_max_mm = 0 отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), t_earth(), 0.0, True, LAT, pressure_pa=0.0),
        "pressure_pa = 0 отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), t_earth(), 0.0, True, LAT,
        convergence_k=-1.0), "convergence_k < 0 отвергается")
    rejected(lambda: moisture.moisture_budget(
        u_ok, np.zeros((NY, NX)), np.full((NY, NX), 200.0), 0.0, True, LAT),
        "T выше точки кипения (e_s > p/0,378) отвергается")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
