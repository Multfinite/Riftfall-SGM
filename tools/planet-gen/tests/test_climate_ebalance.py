#!/usr/bin/env python3
"""Проверки стадии ENERGY_BALANCE (Спека Г §7.3): аналитика, баланс, тор, детерминизм.

Ключевые проверки §10:
- п.10: аналитика Лежандра — численная T₂ совпадает с 0,482·(S₀/4)(1−α)/(B+6D)
  в пределах 5 %; санити: разница экватор—полюс десятки кельвин (спека: ≈40 K);
- п.11: баланс энергии Σ(S(1−α) − OLR − ∇·F)·cos φ = 0 с точностью 1 %
  (лапласиан для контроля считается независимым конечными разностями);
- п.3: непрерывность на завороте по долготе max|T(0,·) − T(width−1,·)| < 0,5 K
  (и по широте — тор периодичен по обеим осям);
- детерминизм: два прогона побитово равны, NaN-стражи;
- равновесие не зависит от C и начального условия (обоснование выбора
  эффективной C в докстринге ebalance.py).

Запуск: python tests/test_climate_ebalance.py
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

# Консоль Windows может быть cp1251: греческие и математические символы
# не входят в неё, поэтому stdout переводим на UTF-8 с заменой.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import albedo, ebalance, insolation  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


# Сетка 72×36 (шаг 5°, отношение 2:1, §2.6). Центры ячеек с севера на юг,
# как в test_climate_insolation.py: lat_i = 90 − (i+0,5)·Δ — при такой сетке
# профиль P₂(sin φ) — в точности дискретная гармоника m=1 тора (см. ниже).
NY, NX = 36, 72
LAT = np.linspace(90.0 - 0.5 * 180.0 / NY, -90.0 + 0.5 * 180.0 / NY, NY)
LON = np.linspace(-180.0 + 0.5 * 360.0 / NX, 180.0 - 0.5 * 360.0 / NX, NX)

S0 = insolation.S0_DEFAULT
ALPHA_EARTH = 0.31
R_EARTH = ebalance.EARTH_RADIUS_M


def p2_of_sin_lat() -> np.ndarray:
    """P₂(sin φ) по широтам сетки, форма (ny,)."""
    x = np.sin(np.radians(LAT))
    return 0.5 * (3.0 * x * x - 1.0)


def legendre_flux() -> np.ndarray:
    """Поток S̄ аналитического теста, Вт/м², форма (ny,).

    S(x) = (S₀/4)(1 − 0,482·P₂(x)) — формула §7.3; множитель (1−α)
    применяется внутри стадии, поэтому сюда не входит.
    """
    return (S0 / 4.0) * (1.0 - 0.482 * p2_of_sin_lat())


def fd_laplacian(field: np.ndarray, radius: float) -> np.ndarray:
    """Независимый (вне-спектральный) лапласиан в метрике модели.

    Шаги сетки — те же, что внутри ebalance (§7.3): Δx = 2πa/nx по долготе,
    Δy = L_y/ny с L_y = √(2/3)·πa — калибровка меридиональной метрики под
    аналитику P₂ (обоснование в докстринге модуля). Периодичность по обеим
    осям — через np.roll (тор).
    """
    dx = 2.0 * np.pi * radius / NX
    dy = ebalance.MERIDIAN_SCALE * np.pi * radius / NY
    f = np.asarray(field, dtype=float)
    d2x = (np.roll(f, 1, axis=1) - 2.0 * f + np.roll(f, -1, axis=1)) / (dx * dx)
    d2y = (np.roll(f, 1, axis=0) - 2.0 * f + np.roll(f, -1, axis=0)) / (dy * dy)
    return d2x + d2y


def zonal_mean(field: np.ndarray) -> np.ndarray:
    return np.asarray(field, dtype=float).mean(axis=1)


def fit_legendre(t_zonal: np.ndarray) -> tuple[float, float]:
    """МНК-проекция зонального профиля на span{1, P₂(sin φ)} → (T₀, T₂)."""
    basis = np.column_stack((np.ones(NY), p2_of_sin_lat()))
    coeffs, *_ = np.linalg.lstsq(basis, t_zonal, rcond=None)
    return float(coeffs[0]), float(coeffs[1])


def main() -> int:
    # --- 0. Тождество профиля: P₂(sin φ) — дискретная гармоника m=1 тора ---
    # На равномерной сетке центров ячеек: P₂(sin φᵢ) = 1/4 + (3/4)·cos(2π(i+½)/ny).
    # Именно это делает аналитический тест §10 п.10 точным на торе (§7.3).
    harmonic = np.cos(2.0 * np.pi * (np.arange(NY) + 0.5) / NY)
    ident = np.max(np.abs(p2_of_sin_lat() - (0.25 + 0.75 * harmonic)))
    check("тождество P₂(sinφ) = 1/4 + (3/4)·cos(2π(i+½)/ny)", ident < 1e-12,
          f"max |Δ| = {ident:.3g}")

    flux = legendre_flux()
    alpha = np.full((NY, NX), ALPHA_EARTH)
    water = np.ones((NY, NX), dtype=bool)

    # --- 1. Проверка 10: аналитика Лежандра, численная T₂ ±5 % ---
    # Все ячейки — океан: C_eff = 2·10⁸, самый медленный вариант сходимости.
    t = ebalance.energy_balance(flux, alpha, water, LAT)
    check("проверка 10: сетка без NaN/inf", bool(np.all(np.isfinite(t))))
    check("проверка 10: форма выхода (ny, nx)", t.shape == (NY, NX), str(t.shape))

    t0_num, t2_num = fit_legendre(zonal_mean(t))
    d_coeff = ebalance.D_H / (R_EARTH * R_EARTH)      # D = D_h/a², Вт/(м²·К)
    t2_exact = 0.482 * (S0 / 4.0) * (1.0 - ALPHA_EARTH) / (
        ebalance.B_CONSTANT + 6.0 * d_coeff)
    rel = abs(abs(t2_num) - t2_exact) / t2_exact
    check("проверка 10: численная |T₂| = 0,482·(S₀/4)(1−α)/(B+6D) ±5 %",
          rel <= 0.05, f"|T₂| = {abs(t2_num):.3f} К, эталон {t2_exact:.3f} К, "
                       f"отклонение {rel * 100:.2f} %")

    # Санити спеки: разница экватор—полюс — десятки кельвин (спека: ≈40 K
    # для земных значений; допуски широкие, значение зависит от α [Г]).
    t_eq = float(zonal_mean(t)[NY // 2])
    t_pole = float(0.5 * (zonal_mean(t)[0] + zonal_mean(t)[-1]))
    delta_ep = abs(t_eq - t_pole)
    check("проверка 10-санити: экватор теплее полюса на 25…60 K",
          25.0 <= delta_ep <= 60.0, f"Δ = {delta_ep:.2f} К")

    # Точное тороидальное решение (обоснование метрики в докстринге модуля):
    # T = T̄ + τ·cos(2π(i+½)/ny), T̄ = (0,8795·F − A)/B, τ = −0,3615·F/(B+6D),
    # где F = (S₀/4)(1−α). Коэффициенты 0,8795 = 1 − 0,482/4 и 0,3615 = 0,482·3/4
    # следуют из тождества P₂(sinφ) = 1/4 + (3/4)·cos(2π(i+½)/ny).
    f_amp = (S0 / 4.0) * (1.0 - ALPHA_EARTH)
    tau = -0.3615 * f_amp / (ebalance.B_CONSTANT + 6.0 * d_coeff)
    t_bar = (0.8795 * f_amp - ebalance.A_CONSTANT) / ebalance.B_CONSTANT
    t_exact_grid = t_bar + tau * harmonic[:, None]
    exact_err = float(np.max(np.abs(t - t_exact_grid)))
    check("проверка 10: стационар совпадает с замкнутой формой тора ±0,05 K",
          exact_err < 0.05, f"max |Δ| = {exact_err:.4f} К")

    # --- 2. Проверка 11: баланс энергии Σ(S(1−α) − OLR − ∇·F)·cos φ = 0 ±1 % ---
    # Лапласиан — конечными разностями (независимо от спектрального оператора
    # модели), метрика та же. OLR = A + B·T; в уравнении §7.3 диффузия стоит
    # со знаком +D_h·∇²T, т.е. −∇·F = +D_h·∇²T.
    olr = ebalance.A_CONSTANT + ebalance.B_CONSTANT * t
    diffusion = ebalance.D_H * fd_laplacian(t, R_EARTH)
    residual = (1.0 - ALPHA_EARTH) * flux[:, None] - olr + diffusion
    weights = np.repeat(np.cos(np.radians(LAT))[:, None], NX, axis=1)
    num = float((residual * weights).sum())
    denom = float(((1.0 - ALPHA_EARTH) * flux[:, None] * weights).sum())
    imbalance = abs(num) / abs(denom)
    check("проверка 11: |Σ(S(1−α) − OLR + D_h∇²T)·cosφ| / Σ S(1−α)cosφ < 1 %",
          imbalance < 0.01, f"дисбаланс {imbalance * 100:.4f} %")

    # --- 3. Проверка 3: непрерывность на завороте по долготе < 0,5 K ---
    # Зональный случай: решение строго зонально, заворот точный.
    wrap_x_zonal = float(np.max(np.abs(t[:, 0] - t[:, NX - 1])))
    check("проверка 3: зональный случай, заворот по долготе < 0,5 K",
          wrap_x_zonal < 0.5, f"max |Δ| = {wrap_x_zonal:.3g} К")

    # Незональный случай: гауссов бугор альбедо на экваторе (λ₀ = 90°),
    # гладкий и периодический по обеим осям тора (σ = 15° против шага 5°).
    phi = np.radians(LAT)[:, None]
    lam = np.radians(LON)[None, :]
    dlam = (lam - np.radians(90.0) + np.pi) % (2.0 * np.pi) - np.pi
    bump = np.exp(-(np.degrees(dlam) ** 2 + np.degrees(phi) ** 2)
                  / (2.0 * 15.0 ** 2))
    alpha_bump = np.clip(0.16 + 0.4 * bump, 0.0, 1.0)
    t_bump = ebalance.energy_balance(flux, alpha_bump, water, LAT)
    wrap_x = float(np.max(np.abs(t_bump[:, 0] - t_bump[:, NX - 1])))
    wrap_y = float(np.max(np.abs(t_bump[0, :] - t_bump[NY - 1, :])))
    check("проверка 3: незональный случай, заворот по долготе < 0,5 K",
          wrap_x < 0.5, f"max |Δ| = {wrap_x:.3g} К")
    check("проверка 3-тор: заворот по широте < 0,5 K",
          wrap_y < 0.5, f"max |Δ| = {wrap_y:.3g} К")
    check("проверка 3: незональный прогон без NaN/inf",
          bool(np.all(np.isfinite(t_bump))))

    # --- 4. Детерминизм: два прогона побитово равны; NaN-стражи ---
    t_again = ebalance.energy_balance(flux, alpha, water, LAT)
    check("детерминизм: два прогона побитово равны", np.array_equal(t, t_again))
    check("детерминизм: все значения конечны", bool(np.all(np.isfinite(t_again))))

    # Крайние параметры: F_gh = +4 Вт/м² (отклонение парникового форсинга)
    # и S₀ = 0,4·S₀ — без NaN, разумный диапазон (по духу §10 п.7).
    t_gh = ebalance.energy_balance(flux, alpha, water, LAT,
                                   greenhouse_forcing=4.0)
    check("F_gh = +4: без NaN/inf", bool(np.all(np.isfinite(t_gh))))
    check("F_gh = +4: теплее базового ровно на F_gh/B",
          abs(float(t_gh.mean() - t.mean()) - 4.0 / ebalance.B_CONSTANT) < 0.05,
          f"ΔT̄ = {t_gh.mean() - t.mean():.3f} К, ожидание "
          f"{4.0 / ebalance.B_CONSTANT:.3f} К")
    t_dim = ebalance.energy_balance(0.4 * flux, alpha, water, LAT)
    check("S₀ = 0,4·S₀: без NaN/inf", bool(np.all(np.isfinite(t_dim))))
    check("S₀ = 0,4·S₀: средняя смещается линейно по форсингу",
          abs(float(t_dim.mean() - t.mean()) - (0.4 - 1.0) * 0.8795 * f_amp
              / ebalance.B_CONSTANT) < 0.05,
          f"ΔT̄ = {t_dim.mean() - t.mean():.3f} К")

    # Число шагов — вход схемы: ровно steps, без скрытых итераций до
    # сходимости (§8.4). Меньше шагов — другой (менее сошедшийся) результат.
    t_fast = ebalance.energy_balance(flux, alpha, water, LAT, steps=5)
    check("шаги: steps=5 даёт иной результат, чем steps=600 (нет скрытой "
          "сходимости)", not np.array_equal(t_fast, t))

    # --- 5. Равновесие не зависит от C и начального условия [Г] ---
    t_land = ebalance.energy_balance(flux, alpha,
                                     np.zeros((NY, NX), dtype=bool), LAT)
    c_indep = float(np.max(np.abs(t - t_land)))
    check("равновесие: C_ocean против C_land — результат совпадает ±0,01 K",
          c_indep < 0.01, f"max |Δ| = {c_indep:.2e} К")

    t_hot = ebalance.energy_balance(flux, alpha, water, LAT, initial_c=30.0)
    init_indep = float(np.max(np.abs(t - t_hot)))
    check("равновесие: начальное условие 0 °C против 30 °C — совпадает ±0,01 K",
          init_indep < 0.01, f"max |Δ| = {init_indep:.2e} К")

    c_eff_ocean = ebalance.effective_heat_capacity(
        np.ones((NY, NX), dtype=bool), LAT)
    c_eff_land = ebalance.effective_heat_capacity(
        np.zeros((NY, NX), dtype=bool), LAT)
    check("эффективная C: весь океан = 2·10⁸",
          abs(c_eff_ocean - 2.0e8) < 1e-6, f"{c_eff_ocean:.6g}")
    check("эффективная C: вся суша = 5·10⁶",
          abs(c_eff_land - 5.0e6) < 1e-6, f"{c_eff_land:.6g}")

    # --- 6. Интеграция с реальными входами INSOLATION и ALBEDO ---
    # S̄ — годовое среднее стадии INSOLATION (§7.1); α — стадия ALBEDO (§7.2)
    # с детерминированной стартовой температурой и облачностью 0,5.
    annual = insolation.annual_mean_flux(LAT, 23.44, S0)
    t_seed = 15.0 - 40.0 * p2_of_sin_lat()
    alpha_real = albedo.albedo_grid(
        t_seed[:, None] + np.zeros((NY, NX)),
        np.zeros((NY, NX), dtype=bool))
    forcing_real = annual[:, None] + np.zeros((NY, NX))
    t_real = ebalance.energy_balance(forcing_real, alpha_real, water, LAT)
    check("интеграция: без NaN/inf", bool(np.all(np.isfinite(t_real))))
    check("интеграция: T в диапазоне [−70, +50] °C",
          float(t_real.min()) >= -70.0 and float(t_real.max()) <= 50.0,
          f"[{t_real.min():.1f}, {t_real.max():.1f}]")
    t_eq_real = float(zonal_mean(t_real)[NY // 2])
    t_pole_real = float(0.5 * (zonal_mean(t_real)[0] + zonal_mean(t_real)[-1]))
    check("интеграция: экватор теплее полюсов",
          t_eq_real > t_pole_real + 10.0,
          f"Δ = {t_eq_real - t_pole_real:.1f} К")
    wrap_real = float(np.max(np.abs(t_real[:, 0] - t_real[:, NX - 1])))
    check("интеграция: заворот по долготе < 0,5 K", wrap_real < 0.5,
          f"max |Δ| = {wrap_real:.3g} К")
    check("интеграция: детерминизм (повтор побитово равен)",
          np.array_equal(t_real, ebalance.energy_balance(
              forcing_real, alpha_real, water, LAT)))

    print(f"\nитого: {'всё прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
