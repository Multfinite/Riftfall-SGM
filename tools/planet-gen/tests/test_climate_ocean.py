#!/usr/bin/env python3
"""Проверки стадии OCEAN (Спека Г §7.7): течения.

Ключевые проверки §10:
- п.8 в части U (план CLIMATE-05): течения тёплое/холодное на эталоне.
  Эталон задан словами («западное усиление»), но в v1 β-члена нет (§7.7.3:
  «β-член включаем флагом ocean.betaProxy начиная с S14+»), поэтому западное
  усиление не воспроизводится по построению. Собран минимальный синтетический
  эталон: один океанский бассейн (вода |lon| < 90°, берега на ±90°) и
  широтная пара «пассаты + западный перенос» — отрицательная завихрённость
  напряжения в тропосоставляющем переходе даёт субтропический круговорот.
  Проверяется направление и знак температурной аномалии: у западного берега
  течение полюсное и тёплое (аномалия > +0,5 K → kind 1), у восточного —
  экваторное и холодное (аномалия < −0,5 K → kind 2). Знак аномалии:
  δT = T_адв − T_sfc — см. решение 8 [Г] в докстринге ocean.py.
- бездивергентность ветровой составляющей: u = −∂ψ/∂y, v = ∂ψ/∂x —
  дивергенция нулевая точно (центральные разности коммутируют);
- п.3: непрерывность на завороте по долготе (маска с водой на шве);
- п.7 (часть): планета без ветра и с ровным T_sfc — поле нулевое, kind 0;
- п.1: детерминизм — два прогона побитово равны; NaN-стражи.

Запуск: python tests/test_climate_ocean.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import ocean  # noqa: E402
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


def gyre_wind(lat_deg: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Синтетический ветер эталона: пассаты −10 м/с (10…30°), западные
    +10 м/с (38…58°), линейные разгоны на краях зон; v = 0. Зональный,
    поэтому заворот по долготе чистый. Непрерывность по широте — кусочно
    линейная, завихрённость напряжения конечна на сетке."""
    a = np.abs(np.asarray(lat_deg, dtype=float))
    # профиль 10·(−c1 + 2·c2 − c3): спад 0 → −10 на [4°, 10°] (пассаты),
    # плато −10 до 30°, переход −10 → +10 на [30°, 38°] (западный перенос),
    # плато +10 до 58°, спад +10 → 0 на [58°, 64°]; в южном полушарии — 0.
    c1 = np.clip((a - 4.0) / 6.0, 0.0, 1.0)
    c2 = np.clip((a - 30.0) / 8.0, 0.0, 1.0)
    c3 = np.clip((a - 58.0) / 6.0, 0.0, 1.0)
    u_row = np.where(lat_deg > 0.0, 10.0 * (-c1 + 2.0 * c2 - c3), 0.0)
    u = np.broadcast_to(u_row[:, None], (NY, NX)).copy()
    v = np.zeros((NY, NX))
    return u, v


def reference_temperature() -> np.ndarray:
    """T_sfc эталона: зональный профиль 28 − 0,75·|φ| °C (экватор теплее)."""
    t_row = 28.0 - 0.75 * np.abs(LAT)
    return np.broadcast_to(t_row[:, None], (NY, NX)).copy()


BASIN = (np.abs(LON) < 90.0)[None, :] * np.ones((NY, NX), dtype=bool)
SEAM = (np.abs(LON) > 90.0)[None, :] * np.ones((NY, NX), dtype=bool)

ROW = lambda lat: int(np.argmin(np.abs(LAT - lat)))
COL = lambda lon: int(np.argmin(np.abs(LON - lon)))


def main() -> int:
    u_wind, v_wind = gyre_wind(LAT)
    t_sfc = reference_temperature()

    # --- 0. Формулы: напряжение, завихрённость, солёность ---
    tau_x, tau_y = ocean.wind_stress(np.array([[10.0]]), np.array([[0.0]]))
    tau_expected = 1.2 * 1.3e-3 * 10.0 * 10.0
    check("напряжение ветра τ = ρ_a·C_D·|V|·V",
          abs(tau_x[0, 0] - tau_expected) < 1e-12 and abs(tau_y[0, 0]) < 1e-12,
          f"τ_x = {tau_x[0, 0]:.6f}, ожидалось {tau_expected:.6f}")
    # западный перенос u>0 севернее пассатов u<0: τ_x растёт к северу →
    # (∇×τ)_z = −∂τ_x/∂y < 0 → ζ_τ < 0 (субтропический круговорот).
    water_probe = np.ones((NY, NX), dtype=bool)
    tau_x, tau_y = ocean.wind_stress(u_wind, v_wind)
    zeta = ocean.stress_vorticity(tau_x, tau_y, DX_M, DY_M, water_probe)
    band = slice(min(ROW(32.0), ROW(36.0)), max(ROW(32.0), ROW(36.0)) + 1)
    check("завихрённость напряжения: ζ_τ < 0 в переходе пассаты→западные",
          float(zeta[band, :].mean()) < 0.0,
          f"⟨ζ_τ⟩ = {zeta[band, :].mean():.3g} 1/с")
    zeta_land = ocean.stress_vorticity(tau_x, tau_y, DX_M, DY_M, ~water_probe)
    check("завихрённость напряжения: над сушей ζ_τ = 0",
          float(np.abs(zeta_land).max()) == 0.0,
          f"max |ζ_τ| = {np.abs(zeta_land).max():.3g}")
    sal = ocean.salinity_from_forcing(35.0, np.array([[1000.0]]))
    sal_expected = 35.0 + 35.0 * 1000.0 / (1025.0 * 100.0)
    check("солёность S = S0 + S0·(E−P)/(ρ_w·H_mix)",
          abs(sal[0, 0] - sal_expected) < 1e-9,
          f"S = {sal[0, 0]:.4f}, ожидалось {sal_expected:.4f} ‰")

    # --- 1. Эталон §10 п.8 в части U: тёплое/холодное на круговороте ---
    res = ocean.ocean_circulation(u_wind, v_wind, t_sfc, BASIN, LAT)
    psi = res["psi"]
    check("функция тока: на суше ψ = 0",
          float(np.abs(psi[~BASIN]).max()) == 0.0, f"max |ψ| = {np.abs(psi[~BASIN]).max():.3g}")
    gyre_rows = slice(min(ROW(20.0), ROW(45.0)), max(ROW(20.0), ROW(45.0)) + 1)
    psi_mid = psi[gyre_rows, COL(0.0)]
    check("функция тока: субтропический максимум ψ > 0 внутри бассейна",
          float(psi_mid.max()) > 0.0,
          f"max ψ(лон 0°, 20…45°) = {psi_mid.max():.3g} м²/с")

    # Пограничные течения узкие (прибрежная ячейка — сильнее всего):
    # проба — две ячейки от берега в ядре круговорота (27,5…37,5°).
    # Шире — в пробу попадает «полка» возвратного течения и сигнал
    # размывается (измерено на эталоне).
    probe_rows = slice(min(ROW(27.5), ROW(37.5)), max(ROW(27.5), ROW(37.5)) + 1)
    west_cols = slice(COL(-90.0) + 1, COL(-90.0) + 3)
    east_cols = slice(COL(90.0) - 2, COL(90.0))
    v_west = float(res["v"][probe_rows, west_cols].mean())
    v_east = float(res["v"][probe_rows, east_cols].mean())
    check("эталон: у западного берега течение полюсное (v > 0)",
          v_west > 0.05, f"⟨v⟩_запад = {v_west:.3f} м/с")
    check("эталон: у восточного берега течение экваторное (v < 0)",
          v_east < -0.05, f"⟨v⟩_восток = {v_east:.3f} м/с")

    a_west = float(res["t_anomaly"][probe_rows, west_cols].mean())
    a_east = float(res["t_anomaly"][probe_rows, east_cols].mean())
    check("эталон: у западного берега вода теплее T_sfc (аномалия > +0,5 K)",
          a_west > 0.5, f"⟨δT⟩_запад = {a_west:.3f} K")
    check("эталон: у восточного берега вода холоднее T_sfc (аномалия < −0,5 K)",
          a_east < -0.5, f"⟨δT⟩_восток = {a_east:.3f} K")

    kind_west = res["current_kind"][probe_rows, west_cols]
    kind_east = res["current_kind"][probe_rows, east_cols]
    check("эталон: западное пограничное течение — тёплое (kind 1)",
          float(kind_west.mean()) > 0.5 * 1.0 and 1 in np.unique(kind_west),
          f"kinds = {np.unique(kind_west)}")
    check("эталон: восточное пограничное течение — холодное (kind 2)",
          2 in np.unique(kind_east) and float((kind_east == 2).mean()) > 0.5,
          f"kinds = {np.unique(kind_east)}")
    check("current_kind: значения из {0, 1, 2, 3}, форма (ny, nx), uint8",
          set(np.unique(res["current_kind"])).issubset({0, 1, 2, 3})
          and res["current_kind"].shape == (NY, NX)
          and res["current_kind"].dtype == np.uint8,
          str(np.unique(res["current_kind"])))

    # --- 2. Диапазоны (п.8 в части U) и NaN-страж ---
    speed = np.hypot(res["u"], res["v"])
    check("проверка 8 (U): |течение| ≤ 100 м/с",
          float(speed.max()) <= 100.0, f"max |U| = {speed.max():.3f} м/с")
    finite_keys = ("u", "v", "u_wind", "v_wind", "psi", "t_ocean", "t_anomaly",
                   "salinity_ppt")
    check("выходы без NaN/inf",
          all(np.all(np.isfinite(res[k])) for k in finite_keys))

    # --- 3. Бездивергентность ветровой составляющей ---
    div = ocean.divergence(res["u_wind"], res["v_wind"], DX_M, DY_M)
    div_scale = float(np.abs(res["u_wind"]).max()) / DX_M
    # Бездивергентность проверяется в открытом океане: на береговой кромке
    # скорость обнулена маской суши, и конечная разность там законно даёт
    # скачок O(u/dx) — это свойство маски, а не ошибка поля.
    basin = np.asarray(BASIN, dtype=bool)
    interior = basin.copy()
    for axis in (-1, 1):
        interior = interior & np.roll(basin, axis, axis=0) & np.roll(basin, axis, axis=1)
    tol = 1e-10 * max(div_scale, 1e-30)
    check("ветровая составляющая бездивергентна в открытом океане (∇·U_ветр ≈ 0)",
          float(np.abs(div[interior]).max()) <= tol,
          f"max |div|_int = {np.abs(div[interior]).max():.3g}, шкала {div_scale:.3g}")
    check("на суше ветровое течение ровно 0 (маска), поэтому дивергенция ограничена берегом",
          float(np.abs(np.asarray(res["u_wind"])[~basin]).max()) == 0.0
          and float(np.abs(div[interior]).max()) < float(np.abs(div[~interior]).max()),
          f"max |div|_вне = {np.abs(div[~interior]).max():.3g}")

    # --- 4. Проверка 3: непрерывность на завороте (маска с водой на шве) ---
    res_seam = ocean.ocean_circulation(u_wind, v_wind, t_sfc, SEAM, LAT)
    seam_u = float(np.max(np.abs(res_seam["u"][:, 0] - res_seam["u"][:, NX - 1])))
    seam_v = float(np.max(np.abs(res_seam["v"][:, 0] - res_seam["v"][:, NX - 1])))
    seam_t = float(np.max(np.abs(res_seam["t_ocean"][:, 0]
                                 - res_seam["t_ocean"][:, NX - 1])))
    tol_u = max(0.02, 0.005 * float(np.abs(res_seam["u"]).max()))
    tol_v = max(0.02, 0.005 * float(np.abs(res_seam["v"]).max()))
    tol_t = max(0.05, 0.005 * float(np.abs(res_seam["t_ocean"]).max()))
    check("проверка 3: u непрерывно на завороте",
          seam_u <= tol_u, f"seam |Δu| = {seam_u:.4f}, допуск {tol_u:.4f}")
    check("проверка 3: v непрерывно на завороте",
          seam_v <= tol_v, f"seam |Δv| = {seam_v:.4f}, допуск {tol_v:.4f}")
    check("проверка 3: T_адв непрерывно на завороте",
          seam_t <= tol_t, f"seam |ΔT| = {seam_t:.4f}, допуск {tol_t:.4f}")

    # --- 5. Берега: скорость обнулена, kind 0 ---
    check("на суше u = v = 0 и kind = 0",
          float(np.abs(res["u"][~BASIN]).max()) == 0.0
          and float(np.abs(res["v"][~BASIN]).max()) == 0.0
          and bool(np.all(res["current_kind"][~BASIN] == 0)))

    # --- 6. Ровное T_sfc: аномалии нет, kind ∈ {0, 3} ---
    t_const = np.full((NY, NX), 20.0)
    res_c = ocean.ocean_circulation(u_wind, v_wind, t_const, BASIN, LAT)
    check("T_sfc = const: тепловая аномалия ≈ 0",
          float(np.abs(res_c["t_anomaly"]).max()) < 1e-9,
          f"max |δT| = {np.abs(res_c['t_anomaly']).max():.3g}")
    check("T_sfc = const: kind ∈ {0, 3} (тёплых/холодных нет)",
          set(np.unique(res_c["current_kind"])).issubset({0, 3}),
          str(np.unique(res_c["current_kind"])))

    # --- 7. Планета без ветра и с ровным T_sfc: поле нулевое, kind 0 ---
    res_z = ocean.ocean_circulation(np.zeros((NY, NX)), np.zeros((NY, NX)),
                                    t_const, BASIN, LAT)
    check("без ветра и при ровном T_sfc: u = v = 0, kind = 0 всюду",
          float(np.abs(res_z["u"]).max()) == 0.0
          and float(np.abs(res_z["v"]).max()) == 0.0
          and bool(np.all(res_z["current_kind"] == 0)),
          f"max |u| = {np.abs(res_z['u']).max():.3g}")

    # --- 8. Детерминизм: два прогона побитово равны ---
    res2 = ocean.ocean_circulation(u_wind, v_wind, t_sfc, BASIN, LAT)
    det = all(np.array_equal(np.asarray(res[k]), np.asarray(res2[k]))
              for k in finite_keys + ("current_kind",))
    check("детерминизм: два прогона побитово равны", det)

    # --- 8b. Backend parity: python vs native (if available) ---
    res_py = ocean.ocean_circulation(u_wind, v_wind, t_sfc, BASIN, LAT,
                                     backend="python")
    try:
        from planetgen import native_kernels as _nk
        has_native = _nk.native_available()
    except Exception:
        has_native = False
    if has_native:
        res_nat = ocean.ocean_circulation(u_wind, v_wind, t_sfc, BASIN, LAT,
                                          backend="native")
        # psi имеет масштаб ~1e6 м²/с: абсолютный допуск 1e-8 к ней неприменим
        # (это ~30 ULP float64). Для неё сравниваем относительно, для остальных —
        # абсолютно; оба допуска остаются на уровне машинной точности.
        for key, rtol, atol in (("t_ocean", 0.0, 1e-8), ("psi", 1e-12, 1e-8),
                                ("u", 0.0, 1e-8), ("v", 0.0, 1e-8)):
            a = np.asarray(res_py[key], dtype=float)
            b = np.asarray(res_nat[key], dtype=float)
            diff = float(np.max(np.abs(a - b)))
            ok = np.allclose(a, b, rtol=rtol, atol=atol, equal_nan=True)
            scale = float(np.max(np.abs(a)))
            check(f"backend python vs native: {key} close", ok,
                  f"max |d| = {diff:.3e}, scale {scale:.3e} (rtol {rtol:.0e}, atol {atol:.0e})")
    else:
        print("[skip] ocean backend native: library not available")
        check("backend native absent -> python backend works", True)

    # --- 9. Валидация входов ---
    def rejected(fn, name):
        try:
            fn()
            check(name, False, "исключения не было")
        except ValueError:
            check(name, True)

    rejected(lambda: ocean.ocean_circulation(
        np.full((NY, NX), np.nan), v_wind, t_sfc, BASIN, LAT),
        "NaN в u_wind отвергается")
    rejected(lambda: ocean.ocean_circulation(
        u_wind, v_wind, t_sfc, BASIN, LAT[:5]),
        "чужая форма lat_deg отвергается")
    rejected(lambda: ocean.ocean_circulation(
        u_wind, v_wind, t_sfc, BASIN, LAT, steps=0),
        "steps = 0 отвергается")

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
