"""Стадия OCEAN (Спека Г §7.7): поверхностные течения.

Семь шагов спеки:

```text
1. τ = ρ_a·C_D·|V|·V                       ρ_a = 1,2 кг/м³ ; C_D = 1,3·10⁻³
2. ζ_τ = (∇×τ)_z / (ρ_w·H_mix)             ρ_w = 1025 кг/м³ ; H_mix = 100 м
                                           над сушей ζ_τ = 0
3. r·∇²ψ = ζ_τ — Пуассон через FFT на торе; u = −∂ψ/∂y ; v = ∂ψ/∂x
   r = 1/(30 сут) — придонное трение; β-члена в v1 нет (см. решение 4 [Г])
4. берега: ψ обнуляется на суше, затем ровно 30 итераций Якоби с ψ = 0
   на берегу (непротекание) восстанавливают обтекание
5. термохалинная добавка: u_th = −k_th·∇ρ,
   ρ = ρ0·(1 − α_T(T − T0) + β_S(S − S0)), α_T = 2·10⁻⁴ 1/K,
   β_S = 7,6·10⁻⁴ 1/ppt; S = S0 + γ·(E − P)
6. перенос тепла: температура адвектируется суммарным течением,
   диффундирует (κ ≈ 10³ м²/с) и релаксирует к T_sfc — фиксированное
   число шагов (pipeline.steps.ocean, по умолчанию 300)
7. currentKind: δT > +0,5 K — тёплое (1), δT < −0,5 K — холодное (2),
   иначе смешанное (3), |V| < 0,02 м/с — нет (0)
```

Все функции чистые (§8): FFT детерминирован (P-0017), число шагов и итераций
фиксировано, никаких итераций до сходимости, случайных чисел и времени
процесса. Связь «течения → температура атмосферы» (F_ocean в ENERGY_BALANCE)
по §7.10 включается на втором проходе и здесь НЕ замыкается: стадия возвращает
поле течений и адвектированную температуру воды отдельными выходами.

## Зафиксированные решения [Г] (двусмысленности спеки)

1. **Метрика и согласованный оператор Пуассона.** Шаги производных —
   `dx = 2πa/nx`, `dy = πa/ny` (как в wind.py, решение 1); завихрённость
   напряжения считается теми же центральными разностями (`derivatives`
   из wind.py), поэтому оператор `∇²ψ` — их точная композиция
   (широкий шаблон 2dx), собственные числа
   `λ = sin²(2πm/ny)/dy² + sin²(2πn/nx)/dx²`. Тогда `u = −∂ψ/∂y`,
   `v = ∂ψ/∂x` дают нулевую дивергенцию ветровой составляющей по
   построению (центральные разности коммутируют битово).
2. **Нуль-моды оператора.** После умножения ζ_τ на маску воды её
   нуль-моды (и найквист-моды) уже не обязаны быть нулевыми, то есть
   точного решения `r·∇²ψ = ζ_τ` на торе может не существовать. На модах
   с `λ < 10⁻¹⁵·max λ` полагаем ψ̂ = 0 — выбор калибровки функции тока
   (как в wind.py, решение 2): альтернатива — деление шума на λ ≈ 10⁻⁴².
   Остаток гасится шагом 4 (Якоби с Dirichlet-берегом).
3. **Условие на берегу.** Спека пишет «непротекание ∂ψ/∂n = 0», но тут же
   называет корректной постановкой «ψ = const по контуру каждого бассейна».
   Нормальная к берегу компонента скорости есть `v_n = ∂ψ/∂s` (производная
   ψ вдоль берега), поэтому непротекание — это именно `ψ = const` на берегу,
   а `∂ψ/∂n = 0` описывало бы прилипание (no-slip). Реализовано
   Dirichlet ψ = 0 на суше (константа калибруется в нуль — на поле скорости
   не влияет), итерации Якоби 5-точечным шаблоном, ровно 30 проходов
   (§7.7.4); источник ζ_τ/r в воде. Соседи — через np.roll: бассейн,
   огибающий шов, остаётся одним бассейном (тор §2.2).
4. **β-члена в v1 нет** — прямое решение спеки (§7.7.3): бигармоника Мунка
   не решается, `β` включается флагом `ocean.betaProxy` с S14+, когда
   базовое поле проверено. Флаг в этой стадии не вводится; «западное
   усиление» на эталоне §10 п.8 в v1 не воспроизводится по построению —
   тест проверяет направление и знак аномалии пограничных течений.
5. **Термохалинная добавка.** Коэффициент k_th спекой не задан; зафиксирован
   `k_th = 2·10⁴ м⁴/(кг·с)` из условия: типичный меридиональный градиент
   плотности `|∇ρ| ≈ ρ0·α_T·|∇T| ≈ 10⁻⁶ кг/м⁴` даёт `|u_th| ≈ 0,02 м/с` —
   на порядок медленнее ветровых течений, как у реальной термохалинной
   циркуляции верхнего слоя. Опорные точки `T0 = 0 °C` (A и B энергобаланса
   определены при 0 °C) и `ρ0 = ρ_w = 1025 кг/м³`. Солёность: вход
   `e_minus_p_kgm2` (E − P, кг/м² накопленного дисбаланса) по умолчанию 0 —
   по таблице §7.10 OCEAN зависит только от стадий 4–5, MOISTURE подключается
   при интеграции (CLIMATE-07); `γ = S0/(ρ_w·H_mix)` следует из баланса
   массы в слое H_mix.
6. **Схема переноса тепла (шаг 6).** Спека задаёт κ ≈ 10³ м²/с и «слой
   50…100 м», но не схему и шаг времени. Зафиксировано: полулагранжева
   адвекция (разрешена §8.5) с билинейной выборкой и заворотом по обеим
   осям тора, явная диффузия (κ·dt/dx² ≈ 0,03 ≪ 0,25 — устойчива) и
   релаксация, неявная по T: `T = (T_адв + dt·(κ∇²T_адв) + (dt/τ)·T_sfc) /
   (1 + dt/τ)` — безусловно устойчива и не добавляет ограничений CFL.
   `dt = 1 сутки`, `τ = 15 суток`, ровно `steps` шагов (§4,
   pipeline.steps.ocean = 300). τ выбран так, чтобы лаг `|U|·τ` при
   характерных скоростях стадии (0,5…5 м/с) давал 1000…3000 км — масштаб
   реальных термических аномалий течений (Гольфстрим: 2…8 K на ~1000 км).
   Начальное условие `T_ocean = T_sfc` — на стационар (300 сут ≫ τ) не
   влияет, фиксируется ради детерминизма. «Слой 50…100 м» в формулы v1 не
   входит (нужен для F_ocean на втором проходе) — зафиксирован
   `HEAT_LAYER_M = 75` как середина диапазона для будущего подключения.
7. **Классификация тёплое/холодное (шаг 7).** Буквальная формула спеки
   `δT = T(вниз по течению) − T(вверх по течению)` даёт знак, обратный
   океанографической конвенции: у Гольфстрима (эталонного тёплого
   течения) температура вдоль потока падает к полюсу, то есть
   δT_букв < 0. Зафиксировано `δT = T_адв(x) − T_sfc(x)` — аномалия
   адвектированной воды относительно локальной температуры поверхности:
   течение, несущее воду из тёплого в холодный район, даёт δT > 0
   (тёплое), из холодного в тёплый — δT < 0 (холодное); эталон §10 п.8
   выполняется в обе стороны. Пороги ±0,5 K и граница 0,02 м/с — по спеке.
8. **Высота рельефа h во входах.** Таблица §7.10 перечисляет h среди
   входов OCEAN, но ни одна формула §7.7 его не использует (маска воды/
   суши приходит готовой, батиметрия в v1 не задана). Параметр
   `height_m` принимается и валидируется (форма, конечность), но в
   вычисления не входит; реальная маска и батиметрия подключаются при
   интеграции (CLIMATE-07), иначе возник бы второй источник истины.
"""

from __future__ import annotations

import math
import os

import numpy as np

from .surface import EARTH_RADIUS_M
from .wind import cells_velocity, derivatives, divergence, poisson_eigenvalues
from . import solver
from .. import native_kernels as _native_kernels

RHO_AIR = 1.2                   # кг/м³, плотность воздуха (§7.7.1)
DRAG_COEFF = 1.3e-3             # C_D (§7.7.1)
RHO_WATER = 1025.0              # кг/м³, плотность воды (§7.7.2)
MIXED_LAYER_M = 100.0           # H_mix, м (§7.7.2)
FRICTION_RATE_PER_S = 1.0 / (30.0 * 86400.0)   # r = 1/(30 сут) (§7.7.3)
JACOBI_ITERATIONS = 30          # фиксированное число проходов (§7.7.4)
THERMAL_EXPANSION_K = 2.0e-4    # α_T, 1/K (§7.7.5)
HALINE_CONTRACTION_PPT = 7.6e-4  # β_S, 1/ppt (§7.7.5)
SALINITY_REF_PPT = 35.0         # S0 — ocean.salinityPpt по умолчанию (§4)
TEMP_REF_C = 0.0                # T0 (решение 5 [Г])
K_TH_DEFAULT = 2.0e4            # м⁴/(кг·с), термохалинный коэффициент [Г]
DIFFUSIVITY_M2S = 1.0e3         # κ, м²/с (§7.7.6)
HEAT_LAYER_M = 75.0             # середина слоя 50…100 м (§7.7.6; решение 6)
RELAX_SECONDS = 15.0 * 86400.0  # τ релаксации к T_sfc (решение 6 [Г])
DT_SECONDS = 86400.0            # шаг адвекции тепла (решение 6 [Г])
STEPS_DEFAULT = 300             # pipeline.steps.ocean по умолчанию (§4)
WARM_THRESHOLD_K = 0.5          # δT > +0,5 K — тёплое (§7.7.7)
COLD_THRESHOLD_K = -0.5         # δT < −0,5 K — холодное (§7.7.7)
SPEED_NONE_MS = 0.02            # |V| < 0,02 м/с — «нет» (§7.7.7)
CURRENT_KIND_NONE = 0
CURRENT_KIND_WARM = 1
CURRENT_KIND_COLD = 2
CURRENT_KIND_MIXED = 3
_NULL_RELATIVE = 1.0e-15        # порог нуль-мод (решение 2 [Г])

OCEAN_BACKEND = os.getenv("PLANETGEN_OCEAN_BACKEND", os.getenv("PLANETGEN_COMPUTE_BACKEND", "auto"))


def wind_stress(u: np.ndarray, v: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Шаг 1 §7.7: напряжение ветра τ = ρ_a·C_D·|V|·V, Н/м²."""
    u_a = np.asarray(u, dtype=float)
    v_a = np.asarray(v, dtype=float)
    if u_a.shape != v_a.shape:
        raise ValueError(f"u/v: формы {u_a.shape} и {v_a.shape} должны "
                         f"совпадать")
    if not (np.all(np.isfinite(u_a)) and np.all(np.isfinite(v_a))):
        raise ValueError("u/v: содержат NaN/inf")
    speed = np.hypot(u_a, v_a)
    scale = RHO_AIR * DRAG_COEFF
    return scale * speed * u_a, scale * speed * v_a


def stress_vorticity(tau_x: np.ndarray, tau_y: np.ndarray, dx_m: float,
                     dy_m: float, is_water: np.ndarray) -> np.ndarray:
    """Шаг 2 §7.7: ζ_τ = (∇×τ)_z / (ρ_w·H_mix), над сушей ζ_τ = 0, 1/с."""
    tau_x_a = np.asarray(tau_x, dtype=float)
    tau_y_a = np.asarray(tau_y, dtype=float)
    if tau_x_a.shape != tau_y_a.shape:
        raise ValueError(f"tau_x/tau_y: формы {tau_x_a.shape} и "
                         f"{tau_y_a.shape} должны совпадать")
    if not (np.all(np.isfinite(tau_x_a)) and np.all(np.isfinite(tau_y_a))):
        raise ValueError("tau_x/tau_y: содержат NaN/inf")
    if dx_m <= 0.0 or dy_m <= 0.0:
        raise ValueError("шаги сетки должны быть положительными")
    dtau_y_dx, _ = derivatives(tau_y_a, dx_m, dy_m)
    _, dtau_x_dy = derivatives(tau_x_a, dx_m, dy_m)
    zeta = (dtau_y_dx - dtau_x_dy) / (RHO_WATER * MIXED_LAYER_M)
    water = np.asarray(is_water, dtype=bool)
    if water.shape != zeta.shape:
        raise ValueError(f"is_water: форма {water.shape} не совпадает с "
                         f"полем напряжения {zeta.shape}")
    return np.where(water, zeta, 0.0)


def salinity_from_forcing(salinity_ref_ppt: float,
                          e_minus_p_kgm2: float | np.ndarray
                          ) -> np.ndarray | float:
    """Шаг 5 §7.7: S = S0 + γ·(E − P), γ = S0/(ρ_w·H_mix); E − P в кг/м².

    Баланс массы слоя H_mix: приход/уход массы (E − P) кг/м² меняет
    солёность на ΔS = S0·(E − P)/(ρ_w·H_mix) — испарение солёнит,
    осадки опресняют.
    """
    if salinity_ref_ppt <= 0.0:
        raise ValueError(f"salinity_ref_ppt {salinity_ref_ppt} <= 0")
    return (salinity_ref_ppt * (1.0 + np.asarray(e_minus_p_kgm2, dtype=float)
                                / (RHO_WATER * MIXED_LAYER_M)))


def density_water(t_c: np.ndarray, salinity_ppt: float | np.ndarray
                  ) -> np.ndarray:
    """Шаг 5 §7.7: ρ = ρ0·(1 − α_T·(T − T0) + β_S·(S − S0)), кг/м³."""
    t = np.asarray(t_c, dtype=float)
    s = np.asarray(salinity_ppt, dtype=float)
    if not np.all(np.isfinite(t)) or not np.all(np.isfinite(s)):
        raise ValueError("t_c/salinity_ppt: содержат NaN/inf")
    return RHO_WATER * (1.0
                        - THERMAL_EXPANSION_K * (t - TEMP_REF_C)
                        + HALINE_CONTRACTION_PPT * (s - SALINITY_REF_PPT))


def _poisson_solve_friction(zeta: np.ndarray, dx_m: float, dy_m: float,
                            friction_rate: float) -> np.ndarray:
    """Решение r·∇²ψ = ζ через FFT на торе (шаг 3 §7.7).

    ψ̂ = ζ̂/(r·λ) на ненулевых модах; ψ̂ = 0 при λ < 10⁻¹⁵·max λ
    (решение 2 [Г]): после умножения на маску воды нуль-моды ζ могут быть
    ненулевыми, точного решения на торе может не существовать — берём
    решение с обнулёнными нуль-модами, остаток гасит шаг Якоби.
    """
    if friction_rate <= 0.0:
        raise ValueError(f"friction_rate {friction_rate} <= 0")
    ny, nx = zeta.shape
    lam = poisson_eigenvalues(ny, nx, dx_m, dy_m)
    null = lam < _NULL_RELATIVE * float(lam.max())
    lam_safe = np.where(null, 1.0, lam)
    psi_hat = np.fft.rfft2(zeta) / (friction_rate * lam_safe)
    psi_hat[null] = 0.0
    return np.fft.irfft2(psi_hat, s=(ny, nx))


def streamfunction(zeta_tau: np.ndarray, dx_m: float, dy_m: float,
                   is_water: np.ndarray,
                   friction_rate: float = FRICTION_RATE_PER_S,
                   jacobi_iterations: int = JACOBI_ITERATIONS
                   ) -> np.ndarray:
    """Шаги 3–4 §7.7: функция тока ψ, м²/с.

    Пуассон `r·∇²ψ = ζ_τ` через FFT, затем ψ = 0 на суше и ровно
    `jacobi_iterations` итераций Якоби 5-точечным шаблоном с Dirichlet
    ψ = 0 на берегу (непротекание, решение 3 [Г]) и источником ζ_τ/r
    в воде. Соседи — через np.roll (тор): бассейн у шва не разрезается.
    Число итераций фиксировано ради детерминизма (§7.7.4); 30 проходов —
    дешёвое приближение постановки «ψ = const по контуру бассейна».
    """
    zeta = np.asarray(zeta_tau, dtype=float)
    if zeta.ndim != 2:
        raise ValueError(f"zeta_tau: ожидается поле (ny, nx), "
                         f"получено {zeta.shape}")
    if not np.all(np.isfinite(zeta)):
        raise ValueError("zeta_tau: содержит NaN/inf")
    water = np.asarray(is_water, dtype=bool)
    if water.shape != zeta.shape:
        raise ValueError(f"is_water: форма {water.shape} не совпадает с "
                         f"полем завихрённости {zeta.shape}")
    if jacobi_iterations < 0:
        raise ValueError(f"jacobi_iterations {jacobi_iterations} < 0")
    psi = _poisson_solve_friction(zeta, dx_m, dy_m, friction_rate)
    psi = np.where(water, psi, 0.0)
    source = zeta / friction_rate
    denom = 2.0 / dx_m ** 2 + 2.0 / dy_m ** 2
    inv_dx2 = 1.0 / dx_m ** 2
    inv_dy2 = 1.0 / dy_m ** 2
    for _ in range(jacobi_iterations):
        # Periodic wrap (torus) with explicit slices (no np.roll copies).
        neighbours = (np.empty_like(psi))
        neighbours[:, 1:-1] = (psi[:, :-2] + psi[:, 2:]) * inv_dx2
        neighbours[:, 0] = (psi[:, -1] + psi[:, 1]) * inv_dx2
        neighbours[:, -1] = (psi[:, -2] + psi[:, 0]) * inv_dx2
        neighbours[1:-1, :] += (psi[:-2, :] + psi[2:, :]) * inv_dy2
        neighbours[0, :] += (psi[-1, :] + psi[1, :]) * inv_dy2
        neighbours[-1, :] += (psi[-2, :] + psi[0, :]) * inv_dy2
        psi_new = (neighbours - source) / denom
        psi = np.where(water, psi_new, 0.0)
    return psi


def thermohaline_current(t_c: np.ndarray, salinity_ppt: float | np.ndarray,
                         dx_m: float, dy_m: float,
                         k_th: float = K_TH_DEFAULT
                         ) -> tuple[np.ndarray, np.ndarray]:
    """Шаг 5 §7.7: термохалинная добавка u_th = −k_th·∇ρ, м/с.

    Плотность — по T поверхности (адвектируемая вода на этот момент ещё
    не посчитана: течение нужно ДО переноса тепла) и S. k_th — решение 5
    [Г]. Течение из низкой плотности в высокую: тёплый столб lighter —
    добавка течёт в сторону плотной воды.
    """
    if k_th <= 0.0:
        raise ValueError(f"k_th {k_th} <= 0")
    rho = density_water(t_c, salinity_ppt)
    drho_dx, drho_dy = derivatives(rho, dx_m, dy_m)
    return -k_th * drho_dx, -k_th * drho_dy


def _shift_bilinear(field: np.ndarray, dj: np.ndarray,
                    di: np.ndarray) -> np.ndarray:
    """Билинейная выборка с заворотом: g(j, i) = f(j − dj, i − di).

    Смещения в ячейках, формы как у field; оба направления замыкаются
    (тор §2.2) — индексы берутся по модулю размера оси.
    """
    ny, nx = field.shape
    rows = np.arange(ny)[:, None]
    cols = np.arange(nx)[None, :]
    sj = rows - dj
    si = cols - di
    j0 = np.floor(sj).astype(np.int64)
    i0 = np.floor(si).astype(np.int64)
    aj = sj - j0
    ai = si - i0
    j0m = j0 % ny
    j1m = (j0 + 1) % ny
    i0m = i0 % nx
    i1m = (i0 + 1) % nx
    f00 = field[j0m, i0m]
    f10 = field[j1m, i0m]
    f01 = field[j0m, i1m]
    f11 = field[j1m, i1m]
    return ((1.0 - aj) * (1.0 - ai) * f00 + aj * (1.0 - ai) * f10
            + (1.0 - aj) * ai * f01 + aj * ai * f11)


def advect_temperature(t_sfc: np.ndarray, u: np.ndarray, v: np.ndarray,
                       dx_m: float, dy_m: float, steps: int,
                       dt_seconds: float = DT_SECONDS,
                       relax_seconds: float = RELAX_SECONDS,
                       diffusivity_m2s: float = DIFFUSIVITY_M2S,
                       checkpoint_every: int = 0,
                       step_callback=None,
                       start_step: int = 0,
                       initial_state: dict | None = None) -> np.ndarray:
    """Шаг 6 §7.7: температура воды после переноса течением, °C.

    Ровно `steps` шагов (§4 pipeline.steps.ocean) полулагранжевой адвекции
    с заворотом, явной диффузии κ∇²T и релаксации к T_sfc, неявной по T
    (решение 6 [Г]). Начальное условие T_ocean = T_sfc. Дивергентное
    поле течений (есть u_th) массу не сохраняет намеренно: релаксация
    возвращает T к T_sfc, накапливаться дрейфу некуда.
    """
    t_sfc_arr = np.asarray(t_sfc, dtype=float)
    t = t_sfc_arr.copy()
    if steps <= 0:
        raise ValueError(f"steps {steps} <= 0")
    if dt_seconds <= 0.0 or relax_seconds <= 0.0 or diffusivity_m2s < 0.0:
        raise ValueError("dt_seconds, relax_seconds должны быть > 0, "
                         "diffusivity_m2s >= 0")
    start_step = int(start_step)
    if start_step < 0 or start_step > steps:
        raise ValueError(f"start_step {start_step} out of range 0..{steps}")

    u_a = np.asarray(u, dtype=float)
    v_a = np.asarray(v, dtype=float)
    if u_a.shape != t.shape or v_a.shape != t.shape:
        raise ValueError(f"u/v: формы {u_a.shape}/{v_a.shape} не совпадают "
                         f"с сеткой {t.shape}")
    if not (np.all(np.isfinite(u_a)) and np.all(np.isfinite(v_a))):
        raise ValueError("u/v: содержат NaN/inf")
    if initial_state is not None and start_step > 0:
        if "t_ocean" not in initial_state:
            raise ValueError("initial_state missing key 't_ocean'")
        t = np.array(initial_state["t_ocean"], dtype=float)
        if t.shape != t_sfc_arr.shape:
            raise ValueError(
                f"initial_state['t_ocean']: shape {t.shape} != grid {t_sfc_arr.shape}")

    dt = dt_seconds
    relax_w = dt / relax_seconds
    diff_w = dt * diffusivity_m2s
    for _step in range(start_step + 1, steps + 1):
        # Обратная траектория: источник севернее цели при v > 0 — это
        # БОЛЬШИЙ индекс строки (строки идут с севера на юг), поэтому
        # dj = −v·dt/dy; по долготе — di = +u·dt/dx.
        t_dep = _shift_bilinear(t, -v_a * dt / dy_m, u_a * dt / dx_m)
        # Periodic Laplacian (torus) without np.roll copies.
        lap = np.empty_like(t_dep)
        lap[:, 1:-1] = (t_dep[:, 2:] - 2.0 * t_dep[:, 1:-1] + t_dep[:, :-2]) / dx_m ** 2
        lap[:, 0] = (t_dep[:, 1] - 2.0 * t_dep[:, 0] + t_dep[:, -1]) / dx_m ** 2
        lap[:, -1] = (t_dep[:, 0] - 2.0 * t_dep[:, -1] + t_dep[:, -2]) / dx_m ** 2
        lap[1:-1, :] += (t_dep[2:, :] - 2.0 * t_dep[1:-1, :] + t_dep[:-2, :]) / dy_m ** 2
        lap[0, :] += (t_dep[1, :] - 2.0 * t_dep[0, :] + t_dep[-1, :]) / dy_m ** 2
        lap[-1, :] += (t_dep[0, :] - 2.0 * t_dep[-1, :] + t_dep[-2, :]) / dy_m ** 2
        t = (t_dep + diff_w * lap + relax_w * t_sfc) / (1.0 + relax_w)
        if checkpoint_every > 0 and step_callback is not None and (_step % checkpoint_every == 0 or _step == steps):
            _state = {"t_ocean": t}
            try:
                step_callback(_step, steps, _state)
            except TypeError:
                step_callback(_step, steps)
    return t


def classify_current_kind(speed_ms: np.ndarray, delta_t_k: np.ndarray,
                          is_water: np.ndarray) -> np.ndarray:
    """Шаг 7 §7.7: ocean.currentKind, uint8 (решение 7 [Г]).

    δT = T_адв − T_sfc: > +0,5 K — тёплое (1), < −0,5 K — холодное (2),
    иначе смешанное (3); |V| < 0,02 м/с или суша — нет (0).
    """
    speed = np.asarray(speed_ms, dtype=float)
    dt_k = np.asarray(delta_t_k, dtype=float)
    if speed.shape != dt_k.shape:
        raise ValueError(f"speed/delta_t: формы {speed.shape} и "
                         f"{dt_k.shape} должны совпадать")
    water = np.asarray(is_water, dtype=bool)
    if water.shape != speed.shape:
        raise ValueError(f"is_water: форма {water.shape} не совпадает с "
                         f"полем скорости {speed.shape}")
    kind = np.where(dt_k > WARM_THRESHOLD_K, CURRENT_KIND_WARM,
                    np.where(dt_k < COLD_THRESHOLD_K, CURRENT_KIND_COLD,
                             CURRENT_KIND_MIXED)).astype(np.uint8)
    kind = np.where((speed < SPEED_NONE_MS) | ~water, CURRENT_KIND_NONE,
                    kind).astype(np.uint8)
    return kind


def _ocean_native_params_compatible(salinity_ppt: float,
                                    e_minus_p_kgm2: float | np.ndarray,
                                    k_th: float) -> bool:
    """Native kernel ABI фиксирует S=S0, E-P=0, k_th=K_TH_DEFAULT."""
    if float(salinity_ppt) != float(SALINITY_REF_PPT):
        return False
    if float(k_th) != float(K_TH_DEFAULT):
        return False
    emp = np.asarray(e_minus_p_kgm2, dtype=float)
    if emp.ndim == 0:
        return float(emp) == 0.0
    return bool(np.all(emp == 0.0))


def _normalize_flow_mask_raster(flow_mask, shape: tuple[int, int]) -> np.ndarray | None:
    """Нормализует маску проходимости для растровой сетки (ny, nx) или None.

    Принимает bool/uint8/числовой массив формы (ny, nx) (или broadcast) или
    скаляр; ``None`` возвращает ``None``. Вход не мутируется. NaN/inf или
    неверная форма/тип -> ``ValueError``.
    """
    if flow_mask is None:
        return None
    arr = np.asarray(flow_mask)
    if arr.dtype.kind not in "biuf":
        raise ValueError(
            f"flow_mask: ожидается bool/uint8 ({shape[0]}, {shape[1]}) "
            f"или скаляр, получен dtype {arr.dtype}")
    if arr.ndim == 0:
        arr = np.full(shape, arr.item())
    else:
        try:
            arr = np.broadcast_to(arr, shape)
        except ValueError as exc:
            raise ValueError(
                f"flow_mask: форма {arr.shape}, ожидается {shape} или скаляр") from exc
    if arr.dtype.kind == "f" and not np.all(np.isfinite(arr)):
        raise ValueError("flow_mask: содержит NaN/inf")
    return np.array(arr != 0, dtype=bool)


def _resolve_ocean_backend(backend: str | None) -> str:
    name = OCEAN_BACKEND if backend is None else backend
    name = str(name).lower().strip()
    aliases = {"cpu": "native", "gpu": "vulkan", "vulkan": "vulkan"}
    name = aliases.get(name, name)
    if name == "vulkan":
        raise RuntimeError("ocean backend gpu/vulkan requested but Vulkan kernel is not implemented (scaffold only); use --compute cpu/auto")
    if name not in {"auto", "native", "python"}:
        raise ValueError(f"unknown ocean backend: {name!r}")
    return name


def ocean_circulation(u_wind: np.ndarray,
                      v_wind: np.ndarray,
                      t_sfc: np.ndarray,
                      is_water: np.ndarray,
                      lat_deg: np.ndarray,
                      height_m: float | np.ndarray = 0.0,
                      radius: float = EARTH_RADIUS_M,
                      steps: int = STEPS_DEFAULT,
                      dt_seconds: float = DT_SECONDS,
                      relax_seconds: float = RELAX_SECONDS,
                      diffusivity_m2s: float = DIFFUSIVITY_M2S,
                      k_th: float = K_TH_DEFAULT,
                      salinity_ppt: float = SALINITY_REF_PPT,
                      e_minus_p_kgm2: float | np.ndarray = 0.0,
                      friction_rate: float = FRICTION_RATE_PER_S,
                      jacobi_iterations: int = JACOBI_ITERATIONS,
                      checkpoint_every: int = 0,
                      step_callback=None,
                      backend: str | None = None,
                      start_step: int = 0,
                      initial_state: dict | None = None,
                      flow_mask=None) -> dict:
    """Стадия OCEAN (§7.7): поверхностные течения и температура воды.

    Входы:
    - `u_wind`, `v_wind` — ветер стадии WIND, м/с, (ny, nx);
    - `t_sfc` — температура поверхности стадии SURFACE_CORRECTIONS, °C,
      (ny, nx);
    - `is_water` — маска воды, bool, (ny, nx); реальная маска подключается
      при интеграции (CLIMATE-07), здесь — параметр;
    - `lat_deg` — широты центров строк, (ny,);
    - `height_m` — высота рельефа, м (§7.10 перечисляет h среди входов, но
      формулы §7.7 его не используют; принимается и проверяется ради
      совместимости конвейера — решение 8 [Г]);
    - `radius` — радиус планеты, м; `steps` — число шагов переноса тепла
      (pipeline.steps.ocean); `dt_seconds`, `relax_seconds`,
      `diffusivity_m2s`, `k_th`, `salinity_ppt`, `e_minus_p_kgm2`,
      `friction_rate`, `jacobi_iterations` — параметры шагов 3–6.

    Выход — словарь:
    - `u`, `v` — суммарное течение, м/с, (ny, nx); на суше нули;
    - `u_wind`, `v_wind` — ветровая составляющая из ψ (бездивергентная),
      `u_th`, `v_th` — термохалинная добавка, м/с;
    - `psi` — функция тока, м²/с (на суше 0);
    - `zeta_tau` — завихрённость напряжения, 1/с;
    - `t_ocean` — температура воды после переноса, °C;
    - `t_anomaly` — тепловая аномалия T_адв − T_sfc, K (второй проход
      §7.10 её направит в F_ocean — здесь не замыкается);
    - `current_kind` — классификация шага 7, uint8;
    - `salinity_ppt` — поле солёности, ‰.
    """
    u_in = np.asarray(u_wind, dtype=float)
    v_in = np.asarray(v_wind, dtype=float)
    t_in = np.asarray(t_sfc, dtype=float)
    if u_in.shape != v_in.shape or u_in.shape != t_in.shape:
        raise ValueError(f"u_wind/v_wind/t_sfc: формы {u_in.shape}, "
                         f"{v_in.shape}, {t_in.shape} должны совпадать")
    if t_in.ndim != 2 or t_in.shape[0] < 2 or t_in.shape[1] < 2:
        raise ValueError(f"t_sfc: ожидается поле (ny, nx), получено "
                         f"{t_in.shape}")
    ny, nx = t_in.shape
    if not (np.all(np.isfinite(u_in)) and np.all(np.isfinite(v_in))
            and np.all(np.isfinite(t_in))):
        raise ValueError("u_wind/v_wind/t_sfc: содержат NaN/inf")
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full((ny, nx), bool(water))
    if water.shape != (ny, nx):
        raise ValueError(f"is_water: форма {water.shape} не совпадает с "
                         f"сеткой ({ny}, {nx})")
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != (ny,):
        raise ValueError(f"lat_deg: форма {lat.shape} не совпадает с высотой "
                         f"сетки {ny}")
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full((ny, nx), float(h))
    if h.shape != (ny, nx):
        raise ValueError(f"height_m: форма {h.shape} не совпадает с сеткой "
                         f"({ny}, {nx})")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")
    if radius <= 0.0:
        raise ValueError(f"radius {radius} <= 0")
    if salinity_ppt <= 0.0:
        raise ValueError(f"salinity_ppt {salinity_ppt} <= 0")
    emp = np.asarray(e_minus_p_kgm2, dtype=float)
    if emp.ndim == 0:
        emp = np.full((ny, nx), float(emp))
    if emp.shape != (ny, nx):
        raise ValueError(f"e_minus_p_kgm2: форма {emp.shape} не совпадает "
                         f"с сеткой ({ny}, {nx})")
    if not np.all(np.isfinite(emp)):
        raise ValueError("e_minus_p_kgm2: содержит NaN/inf")

    flow = _normalize_flow_mask_raster(flow_mask, (ny, nx))
    if flow is not None:
        water = water & flow

    dx_m = 2.0 * math.pi * radius / nx
    dy_m = math.pi * radius / ny

    backend_used = _resolve_ocean_backend(backend)
    use_native = False
    if backend_used != "python" and _ocean_native_params_compatible(salinity_ppt, emp, k_th):
        if backend_used == "native" or _native_kernels.native_available():
            use_native = True
    # Preserve python-side validation semantics for both paths.
    if steps <= 0:
        raise ValueError(f"steps {steps} <= 0")
    if dt_seconds <= 0.0 or relax_seconds <= 0.0 or diffusivity_m2s < 0.0:
        raise ValueError("dt_seconds, relax_seconds должны быть > 0, "
                         "diffusivity_m2s >= 0")

    # Шаги 1–2: напряжение и его завихрённость (над сушей — нуль).

    start_step = int(start_step)
    if start_step < 0 or start_step > steps:
        raise ValueError(f"start_step {start_step} out of range 0..{steps}")
    _resume_t_ocean = None
    if initial_state is not None and start_step > 0:
        if "t_ocean" not in initial_state:
            raise ValueError("initial_state missing key 't_ocean'")
        _resume_t_ocean = np.array(initial_state["t_ocean"], dtype=float)
        if _resume_t_ocean.shape != (ny, nx):
            raise ValueError(
                f"initial_state['t_ocean']: shape {_resume_t_ocean.shape} != grid {(ny, nx)}")

    tau_x, tau_y = wind_stress(u_in, v_in)
    zeta_tau = stress_vorticity(tau_x, tau_y, dx_m, dy_m, water)

    if use_native:
        # Native kernel (D4): psi + temperature advection over step ranges.
        # ABI supports default salinity (S0), e_minus_p==0, k_th default.
        psi = np.zeros((ny, nx), dtype=np.float64)
        if _resume_t_ocean is not None:
            t_ocean = np.array(_resume_t_ocean, dtype=np.float64, copy=True)
        else:
            t_ocean = np.array(t_in, dtype=np.float64, copy=True)
        water_u8 = np.ascontiguousarray(water, dtype=np.uint8)
        s0 = start_step
        while s0 < steps:
            e = min(s0 + checkpoint_every, steps) if (checkpoint_every > 0 and step_callback is not None) else steps
            _native_kernels.ocean_step_range(
                psi, t_ocean, t_in, u_in, v_in, water_u8,
                dx_m=dx_m, dy_m=dy_m, dt_seconds=dt_seconds,
                relax_seconds=relax_seconds, diffusivity_m2s=diffusivity_m2s,
                friction_rate=friction_rate, jacobi_iterations=jacobi_iterations,
                step_from=s0, step_to=e, backend=("native" if backend_used == "native" else "auto"))
            s0 = e
            if checkpoint_every > 0 and step_callback is not None and (s0 % checkpoint_every == 0 or s0 == steps):
                _state = {"t_ocean": t_ocean}
                try:
                    step_callback(s0, steps, _state)
                except TypeError:
                    step_callback(s0, steps)
        # Recompute cheap derived fields for full result dict.
        _, dpsi_dy = derivatives(psi, dx_m, dy_m)
        dpsi_dx, _ = derivatives(psi, dx_m, dy_m)
        u_cur = -dpsi_dy
        v_cur = dpsi_dx
        salinity = salinity_from_forcing(salinity_ppt, emp)
        u_hal, v_hal = thermohaline_current(t_in, salinity, dx_m, dy_m, k_th)
        u_total = u_cur + u_hal
        v_total = v_cur + v_hal
        # Берега: скорость обнуляется (§7.7.4, «поле обнуляется на суше»).
        u_cur = np.where(water, u_cur, 0.0)
        v_cur = np.where(water, v_cur, 0.0)
        u_hal = np.where(water, u_hal, 0.0)
        v_hal = np.where(water, v_hal, 0.0)
        u_total = np.where(water, u_cur + u_hal, 0.0)
        v_total = np.where(water, v_cur + v_hal, 0.0)
        psi = np.where(water, psi, 0.0)
        t_ocean = np.where(water, t_ocean, t_in)
    else:
        # Шаги 3–4: функция тока с трением и обтеканием берегов.
        psi = streamfunction(zeta_tau, dx_m, dy_m, water, friction_rate,
                             jacobi_iterations)
        _, dpsi_dy = derivatives(psi, dx_m, dy_m)
        dpsi_dx, _ = derivatives(psi, dx_m, dy_m)
        u_cur = -dpsi_dy
        v_cur = dpsi_dx
        # Шаг 5: термохалинная добавка (S — из E − P, по умолчанию однородная).
        salinity = salinity_from_forcing(salinity_ppt, emp)
        u_hal, v_hal = thermohaline_current(t_in, salinity, dx_m, dy_m, k_th)
        u_total = u_cur + u_hal
        v_total = v_cur + v_hal
        # Берега/барьер (flow_mask): как суша/вне воды в текущем коде.
        # Маскируем все компоненты (как native-путь): на blocked/не-воде
        # скорости, потоковая функция и аддитивы нулевые.
        u_cur = np.where(water, u_cur, 0.0)
        v_cur = np.where(water, v_cur, 0.0)
        u_hal = np.where(water, u_hal, 0.0)
        v_hal = np.where(water, v_hal, 0.0)
        u_total = np.where(water, u_total, 0.0)
        v_total = np.where(water, v_total, 0.0)
        psi = np.where(water, psi, 0.0)
        # Шаг 6: перенос тепла суммарным течением (фиксированное число шагов).
        t_ocean = advect_temperature(t_in, u_total, v_total, dx_m, dy_m, steps,
                                     dt_seconds, relax_seconds, diffusivity_m2s,
                                     checkpoint_every=checkpoint_every,
                                     step_callback=step_callback,
                                     start_step=start_step,
                                     initial_state=initial_state)
        t_ocean = np.where(water, t_ocean, t_in)
    t_anomaly = t_ocean - t_in
    # Шаг 7: классификация.
    speed = np.hypot(u_total, v_total)
    kind = classify_current_kind(speed, t_anomaly, water)
    if not (np.all(np.isfinite(u_total)) and np.all(np.isfinite(v_total))
            and np.all(np.isfinite(psi)) and np.all(np.isfinite(t_ocean))):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return {"u": u_total, "v": v_total, "u_wind": u_cur, "v_wind": v_cur,
            "u_th": u_hal, "v_th": v_hal, "psi": psi, "zeta_tau": zeta_tau,
            "t_ocean": t_ocean, "t_anomaly": t_anomaly, "current_kind": kind,
            "salinity_ppt": salinity}


# ═══════════════════════════════════════════════════════════════════════════
# Полигональная сетка Mesh (T10): океан по ячейкам (N,) и рёбрам (E,)
# ═══════════════════════════════════════════════════════════════════════════
#
# Решение Q-T06-01: `Mesh` не хранит треугольники/грани, поэтому функция тока
# на рёбрах явно не строится. Ветровое воздействие на воду задаётся как
# касательная скорость вынуждающего дрейфа `w = τ / (ρ_w · H_mix · r)` на
# ячейках воды; затем `solver.project_flux`/`project_velocity` (T06) удаляет
# градиентную часть потока по Гельмгольцу: `F' = F − gradient(phi)`,
# `div F' ≈ 0` (потенциал `phi` — аналог функции тока/потенциала Гельмгольца).
# Проекция выполняется отдельно на каждой связной компоненте воды, поэтому
# берега непротекаемы (рёбра вода–суша исключены), а замкнутые компоненты
# (острова/кольца) имеют собственную калибровку потенциала.
#
# Отличия от растровой версии (зафиксированы для меша):
# 1. Тензор напряжений и завихрённость не считаются центральными разностями
#    на торе: `w` проецируется напрямую на графе воды, что в континууме
#    эквивалентно решению `r·∇²ψ = ζ_τ` с условием непротекания на берегу.
#    На мелкой сетке это совпадает с растровой постановкой тем точнее, чем
#    ближе широта к экватору (растровый оператор — плоский, без cos φ).
# 2. Термохалинная добавка `u_th = −k_th·∇ρ` использует градиент на ячейках
#    через `solver.gradient` + LS-восстановление скорости по рёбрам.
# 3. Перенос тепла — upwind-схема по рёбрам воды в адвективной форме
#    (входящие потоки) с явной диффузией и релаксацией к `T_sfc`, локальный
#    CFL-подшаг (`cfl ≤ 0.9`); сохраняет максимум-принцип. Для бездивергентного
#    ветрового потока (T06) совпадает с консервативной формой конечных
#    объёмов: `Σ A_i·T_i` сохраняется на переносе/диффузии с точностью
#    округления; локально дивергентная термохалинная часть (§7.7.5) не
#    сжимает температуру (аналог полулагранжевой адвекции растра).
# 4. Маска воды/суши — явные связные компоненты графа (`water_components`);
#    суша в полях скоростей и потоках нулевая, `current_kind` на суше 0.
#    Ветровой поток `flux` бездивергентен по T06; суммарный `flux_total`
#    удовлетворяет Гауссу на каждой замкнутой компоненте (поток через
#    береговые рёбра нулевой).

MESH_MONTHS = 12                # месячных срезов в месячном режиме меша


def _tangent_basis(lon_deg: np.ndarray, lat_deg: np.ndarray
                   ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Локальный базис сферы: `(x, east, north)` — единичные 3D-векторы."""
    lon = np.radians(np.asarray(lon_deg, dtype=float))
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    cl = np.cos(lat)
    sl = np.sin(lat)
    co = np.cos(lon)
    so = np.sin(lon)
    zeros = np.zeros_like(cl)
    x = np.stack([cl * co, cl * so, sl], axis=-1)
    east = np.stack([-so, co, zeros], axis=-1)
    north = np.stack([-sl * co, -sl * so, cl], axis=-1)
    return x, east, north


def _unit_xyz_from_lonlat(lon_deg: np.ndarray,
                          lat_deg: np.ndarray) -> np.ndarray:
    lon = np.radians(np.asarray(lon_deg, dtype=float))
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    cl = np.cos(lat)
    return np.column_stack([cl * np.cos(lon), cl * np.sin(lon), np.sin(lat)])


def _mesh_cell_geometry(mesh, lat_deg=None, lon_deg=None
                        ) -> tuple[int, np.ndarray, np.ndarray, np.ndarray]:
    """Ячейки меша: `(N, lat_deg, lon_deg, areas)` с валидацией."""
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    if lat_deg is None or lon_deg is None:
        from .sampling import mesh_center_latlon
        lat0, lon0 = mesh_center_latlon(mesh)
        lat = lat0 if lat_deg is None else np.asarray(lat_deg, dtype=float)
        lon = lon0 if lon_deg is None else np.asarray(lon_deg, dtype=float)
    else:
        lat = np.asarray(lat_deg, dtype=float)
        lon = np.asarray(lon_deg, dtype=float)
    if lat.shape != (n,):
        raise ValueError(f"lat_deg: форма {lat.shape}, ожидается ({n},)")
    if lon.shape != (n,):
        raise ValueError(f"lon_deg: форма {lon.shape}, ожидается ({n},)")
    if not (np.all(np.isfinite(lat)) and np.all(np.isfinite(lon))):
        raise ValueError("lat_deg/lon_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(
            f"lat_deg: широты вне [-90, 90]: "
            f"[{float(lat.min())}, {float(lat.max())}]")
    areas = np.empty(n, dtype=float)
    for i, cell in enumerate(cells):
        try:
            area = float(cell.area_m2)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"mesh.cells[{i}].area_m2 некорректна") from exc
        if not math.isfinite(area) or area <= 0.0:
            raise ValueError(
                f"mesh.cells[{i}].area_m2={area}: ожидается конечное > 0")
        areas[i] = area
    return n, lat, lon, areas


def water_components(mesh, is_water: np.ndarray) -> dict:
    """Связные компоненты маски воды на графе соседей `Mesh`.

    Возвращает словарь:
    - `labels` — `int64 (N,)`, метка компоненты `0..count−1`, суша `−1`;
    - `count` — число компонент воды (0 — вся планета суша);
    - `sizes` — список размеров компонент (число ячеек), порядок — по
      минимальному `id` ячейки компоненты (детерминирован).
    """
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full(n, bool(water), dtype=bool)
    if water.shape != (n,):
        raise ValueError(
            f"is_water: форма {water.shape}, ожидается ({n},)")
    edges = getattr(mesh, "edges", None)
    if edges is None:
        raise ValueError("mesh: отсутствует атрибут edges")
    adj: list[list[int]] = [[] for _ in range(n)]
    for k, ed in enumerate(edges):
        a = int(ed.a)
        b = int(ed.b)
        if not (0 <= a < n and 0 <= b < n) or a == b:
            raise ValueError(f"mesh.edges[{k}]: некорректные концы ({a}, {b})")
        if water[a] and water[b]:
            adj[a].append(b)
            adj[b].append(a)
    labels = np.full(n, -1, dtype=np.int64)
    sizes: list[int] = []
    count = 0
    for start in range(n):
        if water[start] and labels[start] < 0:
            labels[start] = count
            stack = [start]
            size = 0
            while stack:
                v = stack.pop()
                size += 1
                for nb in adj[v]:
                    if labels[nb] < 0:
                        labels[nb] = count
                        stack.append(nb)
            sizes.append(size)
            count += 1
    return {"labels": labels, "count": int(count), "sizes": sizes}


class _MeshView:
    """Лёгкое представление подмеша (ячейки/рёбра) для `solver.py`."""

    def __init__(self, cells, edges, centers_xyz, radius_m: float):
        self.cells = cells
        self.edges = edges
        self.centers_xyz = centers_xyz
        self.radius_m = radius_m
        self.n_cells = len(cells)
        self.n_edges = len(edges)


class _SubCell:
    __slots__ = ("area_m2",)

    def __init__(self, area_m2: float):
        self.area_m2 = area_m2


class _SubEdge:
    __slots__ = ("a", "b", "length_m", "shared_length_m")

    def __init__(self, a: int, b: int, length_m: float,
                 shared_length_m: float):
        self.a = a
        self.b = b
        self.length_m = length_m
        self.shared_length_m = shared_length_m


class _MeshOceanContext:
    """Подготовленная геометрия меша для всех срезов OCEAN (T10)."""

    def __init__(self, mesh, lat, lon, areas, water):
        self.mesh = mesh
        self.n = len(mesh.cells)
        self.n_edges = len(mesh.edges)
        self.lat = lat
        self.lon = lon
        self.areas = areas
        self.water = water
        self.radius_m = float(getattr(mesh, "radius_m", EARTH_RADIUS_M))

        # centers_xyz: из меша, иначе из lon/lat центров (контракт §2.3)
        xyz = getattr(mesh, "centers_xyz", None)
        if xyz is not None:
            x = np.asarray(xyz, dtype=float)
            if x.shape != (self.n, 3):
                raise ValueError(
                    f"mesh.centers_xyz: форма {x.shape}, ожидается "
                    f"({self.n}, 3)")
            if not np.all(np.isfinite(x)):
                raise ValueError("mesh.centers_xyz: содержит NaN/inf")
            norms = np.sqrt(np.sum(x * x, axis=1))
            if np.any(norms <= 0.0):
                raise ValueError("mesh.centers_xyz: нулевой вектор центра")
            x = x / norms[:, None]
        else:
            x = _unit_xyz_from_lonlat(lon, lat)
        self.x_full = x
        _x, self.east, self.north = _tangent_basis(lon, lat)

        # Связные компоненты и подмеши
        comp = water_components(mesh, water)
        self.labels = comp["labels"]
        self.comp_count = int(comp["count"])
        self.comp_sizes = list(comp["sizes"])
        self.components: list[dict] = []
        comp_cells: list[list[int]] = [[] for _ in range(self.comp_count)]
        water_idx = np.where(water)[0]
        for i in water_idx:
            comp_cells[int(self.labels[i])].append(int(i))
        comp_edges: list[list[int]] = [[] for _ in range(self.comp_count)]
        for k, ed in enumerate(mesh.edges):
            a = int(ed.a)
            b = int(ed.b)
            if water[a] and water[b]:
                comp_edges[int(self.labels[a])].append(k)
        for c in range(self.comp_count):
            cells_g = np.asarray(comp_cells[c], dtype=np.int64)
            edges_g = np.asarray(comp_edges[c], dtype=np.int64)
            local = np.full(self.n, -1, dtype=np.int64)
            local[cells_g] = np.arange(cells_g.size, dtype=np.int64)
            sub_cells = [_SubCell(float(areas[i])) for i in cells_g]
            sub_edges = []
            for k in edges_g:
                ed = mesh.edges[int(k)]
                sub_edges.append(_SubEdge(
                    int(local[int(ed.a)]), int(local[int(ed.b)]),
                    float(ed.length_m), float(ed.shared_length_m)))
            view = _MeshView(sub_cells, sub_edges, x[cells_g], self.radius_m)
            self.components.append({
                "cells": cells_g,
                "edge_global": edges_g,
                "submesh": view,
            })

        # Компактный граф воды для переноса тепла (все компоненты вместе)
        self.water_idx = water_idx
        nw = water_idx.size
        compact = np.full(self.n, -1, dtype=np.int64)
        compact[water_idx] = np.arange(nw, dtype=np.int64)
        self.water_areas = areas[water_idx].copy()
        ea = np.empty(self.n_edges, dtype=np.int64)
        eb = np.empty(self.n_edges, dtype=np.int64)
        elen = np.empty(self.n_edges, dtype=float)
        eshared = np.empty(self.n_edges, dtype=float)
        for k, ed in enumerate(mesh.edges):
            ea[k] = int(ed.a)
            eb[k] = int(ed.b)
            elen[k] = float(ed.length_m)
            eshared[k] = float(ed.shared_length_m)
        self.full_edge_a = ea
        self.full_edge_b = eb
        self.full_edge_len = elen
        self.full_edge_shared = eshared
        mask_edge = water[ea] & water[eb]
        self.water_edge_mask = mask_edge
        self.water_edge_idx = np.where(mask_edge)[0].astype(np.int64)
        self.w_a = compact[ea[self.water_edge_idx]] if self.water_edge_idx.size else np.zeros(0, dtype=np.int64)
        self.w_b = compact[eb[self.water_edge_idx]] if self.water_edge_idx.size else np.zeros(0, dtype=np.int64)
        self.w_k = (eshared[self.water_edge_idx] / elen[self.water_edge_idx]) if self.water_edge_idx.size else np.zeros(0, dtype=float)


def _flux_to_velocity_pinv(centers_xyz: np.ndarray,
                           edge_a: np.ndarray, edge_b: np.ndarray,
                           shared_length: np.ndarray,
                           flux: np.ndarray) -> np.ndarray:
    """Устойчивое LS-восстановление скорости по потокам (fallback).

    Используется только если `solver.flux_to_velocity` не может решить
    локальную систему (ячейки с валентностью < 2 на узких компонентах):
    псевдообратная 3×3 на ячейку даёт минимально-норменное решение.
    """
    x = np.asarray(centers_xyz, dtype=float)
    n = x.shape[0]
    f = np.asarray(flux, dtype=float)
    if n == 0:
        return np.zeros((0, 3), dtype=float)
    if edge_a.size == 0:
        return np.zeros((n, 3), dtype=float)
    xa = x[edge_a]
    xb = x[edge_b]
    c = np.sum(xa * xb, axis=1)
    s2 = np.maximum(0.0, 1.0 - c * c)
    good = s2 >= 1.0e-24
    s = np.sqrt(np.where(good, s2, 1.0))
    t_ab = np.where(good[:, None], (xb - c[:, None] * xa) / s[:, None], 0.0)
    t_ba = np.where(good[:, None], (xa - c[:, None] * xb) / s[:, None], 0.0)
    speed = np.where(good, f / shared_length, 0.0)
    idx = np.concatenate([edge_a, edge_b])
    tang = np.concatenate([t_ab, t_ba], axis=0)
    target = np.concatenate([speed, -speed])
    rhs = np.empty((n, 3), dtype=float)
    for k in range(3):
        rhs[:, k] = np.bincount(idx, weights=target * tang[:, k],
                                minlength=n)
    m = np.empty((n, 3, 3), dtype=float)
    for k in range(3):
        for l in range(3):
            m[:, k, l] = np.bincount(idx, weights=tang[:, k] * tang[:, l],
                                     minlength=n)
    m += x[:, :, None] * x[:, None, :]
    pinv = np.linalg.pinv(m)
    v = np.matmul(pinv, rhs[:, :, None])[:, :, 0]
    radial = np.sum(v * x, axis=1)
    return v - radial[:, None] * x


def _resolve_component_velocity(view: _MeshView,
                                flux: np.ndarray) -> np.ndarray:
    """Скорость на центрах подмеша по бездивергентному потоку."""
    try:
        return solver.flux_to_velocity(view, flux)
    except (ValueError, np.linalg.LinAlgError):
        ea = np.fromiter((ed.a for ed in view.edges), dtype=np.int64,
                         count=view.n_edges)
        eb = np.fromiter((ed.b for ed in view.edges), dtype=np.int64,
                         count=view.n_edges)
        sh = np.fromiter((ed.shared_length_m for ed in view.edges),
                         dtype=float, count=view.n_edges)
        return _flux_to_velocity_pinv(view.centers_xyz, ea, eb, sh, flux)


def _project_flux_components(ctx: _MeshOceanContext, flux_in_full: np.ndarray,
                             *, solver_tol: float, solver_max_iter: int,
                             solver_preconditioner: str) -> dict:
    """Бездивергентная проекция потока на рёбрах воды по компонентам T06."""
    n = ctx.n
    e_count = ctx.n_edges
    f_in = np.asarray(flux_in_full, dtype=float)
    if f_in.shape != (e_count,):
        raise ValueError(
            f"flux_in_full: форма {f_in.shape}, ожидается ({e_count},)")
    if not np.all(np.isfinite(f_in)):
        raise ValueError("flux_in_full: содержит NaN/inf")
    flux_full = np.zeros(e_count, dtype=float)
    phi_full = np.zeros(n, dtype=float)
    vel3_full = np.zeros((n, 3), dtype=float)
    iterations = 0
    rel_residual = 0.0
    converged = True
    rhs_mean_abs = 0.0
    method = "cg-jacobi"
    tol_used = float(solver_tol)
    max_iter_used = int(solver_max_iter)
    projected_comps = 0
    for comp in ctx.components:
        cells = comp["cells"]
        view: _MeshView = comp["submesh"]
        edges_g = comp["edge_global"]
        if edges_g.size == 0:
            continue
        proj = solver.project_flux(
            view, f_in[edges_g], tol=solver_tol, max_iter=solver_max_iter,
            preconditioner=solver_preconditioner)
        flux_proj = np.asarray(proj["flux"], dtype=float)
        vel_rec = _resolve_component_velocity(view, flux_proj)
        flux_full[edges_g] = flux_proj
        phi_full[cells] = proj["phi"]
        vel3_full[cells] = vel_rec
        iterations += int(proj["iterations"])
        rel_residual = max(rel_residual, float(proj["rel_residual"]))
        converged = converged and bool(proj["converged"])
        rhs_mean_abs = max(rhs_mean_abs, abs(float(proj["rhs_mean"])))
        method = str(proj["method"])
        tol_used = float(proj["tol"])
        max_iter_used = int(proj["max_iter"])
        projected_comps += 1
    if e_count:
        div_before = solver.divergence(ctx.mesh, f_in)
        div_after = solver.divergence(ctx.mesh, flux_full)
    else:
        div_before = np.zeros(n, dtype=float)
        div_after = np.zeros(n, dtype=float)
    div_before_max = float(np.max(np.abs(div_before))) if n else 0.0
    div_after_max = float(np.max(np.abs(div_after))) if n else 0.0
    div_ratio = (div_after_max / div_before_max
                 if div_before_max > 0.0 else 0.0)
    diag = {
        "iterations": int(iterations),
        "rel_residual": float(rel_residual),
        "converged": bool(converged),
        "rhs_mean": float(rhs_mean_abs),
        "method": method,
        "tol": tol_used,
        "max_iter": max_iter_used,
        "div_before_max": div_before_max,
        "div_after_max": div_after_max,
        "div_ratio": float(div_ratio),
        "components_projected": int(projected_comps),
    }
    return {"flux": flux_full, "phi": phi_full,
            "velocity": vel3_full, "solver": diag}


def _wind_forcing_flux(ctx: _MeshOceanContext, u_atm: np.ndarray,
                       v_atm: np.ndarray, *, friction_rate: float,
                       mixed_layer_m: float) -> np.ndarray:
    """Поток вынуждающего дрейфа `w = τ/(ρ_w·H_mix·r)` на рёбрах воды."""
    flux_pre_full = np.zeros(ctx.n_edges, dtype=float)
    coef = 1.0 / (RHO_WATER * mixed_layer_m * friction_rate)
    for comp in ctx.components:
        cells = comp["cells"]
        view: _MeshView = comp["submesh"]
        edges_g = comp["edge_global"]
        if edges_g.size == 0:
            continue
        speed = np.hypot(u_atm[cells], v_atm[cells])
        scale = RHO_AIR * DRAG_COEFF * speed
        we = scale * u_atm[cells] * coef
        wn = scale * v_atm[cells] * coef
        vel_w = cells_velocity(ctx.lon[cells], ctx.lat[cells], we, wn)
        flux_pre = solver.velocity_to_flux(view, vel_w)
        flux_pre_full[edges_g] = flux_pre
    return flux_pre_full


def _project_wind_currents(ctx: _MeshOceanContext,
                           u_atm: np.ndarray, v_atm: np.ndarray, *,
                           friction_rate: float, mixed_layer_m: float,
                           solver_tol: float, solver_max_iter: int,
                           solver_preconditioner: str):
    """Ветровой дрейф: `w = τ/(ρ_w·H_mix·r)` → проекция Гельмгольца T06."""
    flux_pre_full = _wind_forcing_flux(
        ctx, u_atm, v_atm, friction_rate=friction_rate,
        mixed_layer_m=mixed_layer_m)
    res = _project_flux_components(
        ctx, flux_pre_full, solver_tol=solver_tol,
        solver_max_iter=solver_max_iter,
        solver_preconditioner=solver_preconditioner)
    vel3_full = res["velocity"]
    u_cur = np.where(ctx.water, np.sum(vel3_full * ctx.east, axis=1), 0.0)
    v_cur = np.where(ctx.water, np.sum(vel3_full * ctx.north, axis=1), 0.0)
    return (u_cur, v_cur, res["flux"], flux_pre_full, res["phi"],
            vel3_full, res["solver"])


def _thermohaline_mesh(ctx: _MeshOceanContext, t_sfc: np.ndarray,
                       salinity: np.ndarray, k_th: float
                       ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Термохалинная добавка `u_th = −k_th·∇ρ` и её поток на рёбрах.

    Возвращает `(u_th, v_th, flux_th)`:
    - `u_th`, `v_th` — градиент плотности по ячейкам (`solver.gradient` +
      LS-восстановление скорости на рёбрах), умноженный на `−k_th`, м/с;
    - `flux_th` — поток на рёбрах вода–вода `−k_th·gradient(ρ)` (единицы,
      согласованные с `velocity_to_flux`), на рёбрах с сушей 0.
    """
    rho = density_water(t_sfc, salinity)
    grad_flux = solver.gradient(ctx.mesh, rho)
    try:
        grad3 = solver.flux_to_velocity(ctx.mesh, grad_flux)
    except (ValueError, np.linalg.LinAlgError):
        grad3 = _flux_to_velocity_pinv(
            ctx.x_full, ctx.full_edge_a, ctx.full_edge_b,
            ctx.full_edge_shared, grad_flux)
    drho_dx = np.sum(grad3 * ctx.east, axis=1)
    drho_dy = np.sum(grad3 * ctx.north, axis=1)
    flux_th = np.zeros(ctx.n_edges, dtype=float)
    if ctx.water_edge_idx.size:
        flux_th[ctx.water_edge_idx] = (
            -k_th * grad_flux[ctx.water_edge_idx])
    if not np.all(np.isfinite(flux_th)):
        raise ValueError("термохалинный поток: содержит NaN/inf")
    u_th = np.where(ctx.water, -k_th * drho_dx, 0.0)
    v_th = np.where(ctx.water, -k_th * drho_dy, 0.0)
    return u_th, v_th, flux_th


def _advect_temperature_mesh(ctx: _MeshOceanContext, t_sfc: np.ndarray,
                             flux_water: np.ndarray, *,
                             steps: int, dt_seconds: float,
                             relax_seconds: float,
                             diffusivity_m2s: float
                             ) -> tuple[np.ndarray, dict]:
    """Перенос тепла по рёбрам воды: upwind (адвективная форма) + диффузия.

    Схема сохраняет максимум-принцип (выпуклая комбинация соседей при
    локальном CFL ≤ 0.9) и при бездивергентном потоке (ветровая часть после
    проекции T06) совпадает с консервативной формой конечных объёмов:
    `Σ A_i·T_i` сохраняется на шаге переноса/диффузии с точностью
    округления. Локально дивергентная термохалинная часть (§7.7.5) входит
    адвективной формой (как полулагранжева адвекция растра), без
    искусственного сжатия температуры.
    """
    nw = ctx.water_idx.size
    if nw == 0:
        return np.zeros(0, dtype=float), {
            "substeps": 0, "rate_per_s": 0.0, "cfl": 0.0,
            "relax_weight": 0.0,
        }
    t_ref = np.asarray(t_sfc, dtype=float)[ctx.water_idx]
    temp = t_ref.copy()
    a = ctx.w_a
    b = ctx.w_b
    kedge = ctx.w_k
    area = ctx.water_areas
    flux = np.asarray(flux_water, dtype=float)
    if flux.size != a.size:
        raise ValueError(
            f"flux_water: форма {flux.shape}, ожидается ({a.size},)")
    if not np.all(np.isfinite(flux)):
        raise ValueError("flux_water: содержит NaN/inf")
    pos = flux > 0.0
    f_in_b = np.where(pos, flux, 0.0)
    f_in_a = np.where(pos, 0.0, -flux)
    incoming = (np.bincount(b, weights=f_in_b, minlength=nw)
                + np.bincount(a, weights=f_in_a, minlength=nw))
    if a.size:
        diag_k = (np.bincount(a, weights=kedge, minlength=nw)
                  + np.bincount(b, weights=kedge, minlength=nw))
    else:
        diag_k = np.zeros(nw, dtype=float)
    rate_per_cell = (incoming + diffusivity_m2s * diag_k) / area
    rate = float(np.max(rate_per_cell)) if nw else 0.0
    if rate > 0.0:
        n_sub = max(1, int(math.ceil(dt_seconds * rate / 0.9)))
    else:
        n_sub = 1
    dt_sub = dt_seconds / n_sub
    relax_w = dt_seconds / relax_seconds if math.isfinite(relax_seconds) else 0.0
    if relax_seconds == math.inf:
        relax_w = 0.0
    kd = diffusivity_m2s * kedge if diffusivity_m2s > 0.0 else None
    inv_area_dt = dt_sub / area
    for _step in range(int(steps)):
        for _s in range(n_sub):
            incoming_t = (
                np.bincount(b, weights=f_in_b * temp[a], minlength=nw)
                + np.bincount(a, weights=f_in_a * temp[b], minlength=nw))
            adv = incoming_t - incoming * temp
            if kd is not None and kd.size:
                df = kd * (temp[a] - temp[b])
                diff = (np.bincount(b, weights=df, minlength=nw)
                        - np.bincount(a, weights=df, minlength=nw))
                temp = temp + inv_area_dt * (adv + diff)
            else:
                temp = temp + inv_area_dt * adv
        if relax_w > 0.0:
            temp = (temp + relax_w * t_ref) / (1.0 + relax_w)
    return temp, {
        "substeps": int(n_sub),
        "rate_per_s": float(rate),
        "cfl": float(dt_sub * rate),
        "relax_weight": float(relax_w),
    }


def _validate_mesh_ocean_params(*, steps: int, dt_seconds: float,
                                relax_seconds: float,
                                diffusivity_m2s: float, k_th: float,
                                salinity_ppt: float, mixed_layer_m: float,
                                friction_rate: float, radius: float,
                                solver_tol: float, solver_max_iter: int,
                                solver_preconditioner: str) -> None:
    if int(steps) != steps or int(steps) <= 0:
        raise ValueError(f"steps {steps} <= 0 или не целое")
    if not math.isfinite(dt_seconds) or dt_seconds <= 0.0:
        raise ValueError(f"dt_seconds {dt_seconds} <= 0")
    if math.isnan(relax_seconds) or relax_seconds <= 0.0:
        raise ValueError(f"relax_seconds {relax_seconds} <= 0")
    if not math.isfinite(diffusivity_m2s) or diffusivity_m2s < 0.0:
        raise ValueError("diffusivity_m2s должен быть >= 0 и конечным")
    if not math.isfinite(k_th) or k_th <= 0.0:
        raise ValueError(f"k_th {k_th} <= 0")
    if not math.isfinite(salinity_ppt) or salinity_ppt <= 0.0:
        raise ValueError(f"salinity_ppt {salinity_ppt} <= 0")
    if not math.isfinite(mixed_layer_m) or mixed_layer_m <= 0.0:
        raise ValueError(f"mixed_layer_m {mixed_layer_m} <= 0")
    if not math.isfinite(friction_rate) or friction_rate <= 0.0:
        raise ValueError(f"friction_rate {friction_rate} <= 0")
    if not math.isfinite(radius) or radius <= 0.0:
        raise ValueError(f"radius {radius} <= 0")
    if not math.isfinite(solver_tol) or solver_tol <= 0.0:
        raise ValueError(f"solver_tol {solver_tol} <= 0")
    if int(solver_max_iter) != solver_max_iter or int(solver_max_iter) < 0:
        raise ValueError(
            f"solver_max_iter должен быть целым >= 0: {solver_max_iter}")
    if str(solver_preconditioner) not in solver.PRECONDITIONERS:
        raise ValueError(
            f"solver_preconditioner {solver_preconditioner!r}: ожидается "
            f"одно из {solver.PRECONDITIONERS}")


def _prepare_mesh_ocean_context(mesh, is_water, lat_deg=None,
                                lon_deg=None) -> _MeshOceanContext:
    n, lat, lon, areas = _mesh_cell_geometry(mesh, lat_deg, lon_deg)
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full(n, bool(water), dtype=bool)
    if water.shape != (n,):
        raise ValueError(
            f"is_water: форма {water.shape}, не совпадает с сеткой ({n},)")
    return _MeshOceanContext(mesh, lat, lon, areas, water)


def _normalize_flow_mask(flow_mask, n: int) -> np.ndarray | None:
    """Годовая маска проходимости течений → новый bool-массив `(N,)` или None.

    Принимает bool/uint8/числовой массив `(N,)` или скаляр (broadcast);
    ``None`` возвращается как ``None`` (прежнее поведение). Вход не
    изменяется. NaN/inf и неверные формы → ``ValueError``.
    """
    if flow_mask is None:
        return None
    arr = np.asarray(flow_mask)
    if arr.dtype.kind not in "biuf":
        raise ValueError(
            f"flow_mask: ожидается bool/uint8 (N,) или скаляр, "
            f"получен dtype {arr.dtype}")
    if arr.ndim == 0:
        arr = np.full(n, arr.item())
    if arr.shape != (n,):
        raise ValueError(
            f"flow_mask: форма {arr.shape}, ожидается ({n},) или скаляр")
    if arr.dtype.kind == "f" and not np.all(np.isfinite(arr)):
        raise ValueError("flow_mask: содержит NaN/inf")
    return arr != 0


def _normalize_flow_mask_month(flow_mask_month,
                               n: int) -> np.ndarray | None:
    """Месячная маска проходимости → новый bool-массив `(12, N)` или None.

    ``None`` возвращается как ``None``; вход не изменяется. Неверная форма
    (не ``(12, N)``), нечисловой dtype или NaN/inf → ``ValueError``.
    """
    if flow_mask_month is None:
        return None
    arr = np.asarray(flow_mask_month)
    if arr.dtype.kind not in "biuf":
        raise ValueError(
            f"flow_mask_month: ожидается bool/uint8 (12, N), "
            f"получен dtype {arr.dtype}")
    if arr.shape != (MESH_MONTHS, n):
        raise ValueError(
            f"flow_mask_month: форма {arr.shape}, ожидается "
            f"({MESH_MONTHS}, {n})")
    if arr.dtype.kind == "f" and not np.all(np.isfinite(arr)):
        raise ValueError("flow_mask_month: содержит NaN/inf")
    return arr != 0


def _mesh_ocean_core(ctx: _MeshOceanContext, u_wind: np.ndarray,
                     v_wind: np.ndarray, t_sfc: np.ndarray, *,
                     height_m=0.0, radius: float, steps: int,
                     dt_seconds: float, relax_seconds: float,
                     diffusivity_m2s: float, k_th: float,
                     salinity_ppt: float, e_minus_p_kgm2,
                     friction_rate: float, mixed_layer_m: float,
                     solver_tol: float, solver_max_iter: int,
                     solver_preconditioner: str) -> dict:
    n = ctx.n
    u_in = np.asarray(u_wind, dtype=float)
    v_in = np.asarray(v_wind, dtype=float)
    t_in = np.asarray(t_sfc, dtype=float)
    if u_in.shape != (n,) or v_in.shape != (n,) or t_in.shape != (n,):
        raise ValueError(
            f"u_wind/v_wind/t_sfc: формы {u_in.shape}, {v_in.shape}, "
            f"{t_in.shape} должны совпадать с (N,) = ({n},)")
    if not (np.all(np.isfinite(u_in)) and np.all(np.isfinite(v_in))
            and np.all(np.isfinite(t_in))):
        raise ValueError("u_wind/v_wind/t_sfc: содержат NaN/inf")
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full(n, float(h), dtype=float)
    if h.shape != (n,):
        raise ValueError(
            f"height_m: форма {h.shape}, ожидается ({n},)")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")
    emp = np.asarray(e_minus_p_kgm2, dtype=float)
    if emp.ndim == 0:
        emp = np.full(n, float(emp), dtype=float)
    if emp.shape != (n,):
        raise ValueError(
            f"e_minus_p_kgm2: форма {emp.shape}, ожидается ({n},)")
    if not np.all(np.isfinite(emp)):
        raise ValueError("e_minus_p_kgm2: содержит NaN/inf")
    water = ctx.water

    u_cur, v_cur, flux_wind, flux_pre, phi, vel_wind3, solver_diag = (
        _project_wind_currents(
            ctx, u_in, v_in, friction_rate=friction_rate,
            mixed_layer_m=mixed_layer_m, solver_tol=solver_tol,
            solver_max_iter=solver_max_iter,
            solver_preconditioner=solver_preconditioner))
    del flux_pre, vel_wind3

    # Шаг 5 §7.7: солёность из E−P и плотностная добавка течений.
    # Ветровой поток бездивергентен (проекция T06); термохалинный поток —
    # градиент плотности (§7.7.5) и может иметь локальную дивергенцию, как в
    # растровой версии; на замкнутой компоненте его суммарный поток через
    # берег равен нулю (рёбра с сушей исключены, Гаусс на компоненте).
    salinity = salinity_ppt * (1.0 + emp / (RHO_WATER * mixed_layer_m))
    u_th, v_th, flux_th = _thermohaline_mesh(ctx, t_in, salinity, k_th)
    u_total = np.where(water, u_cur + u_th, 0.0)
    v_total = np.where(water, v_cur + v_th, 0.0)

    # Полный поток для переноса тепла: ветровой бездивергентный +
    # термохалинный, только через рёбра вода–вода (берега непротекаемы).
    flux_total = flux_wind + flux_th

    temp_water, adv_diag = _advect_temperature_mesh(
        ctx, t_in, flux_total[ctx.water_edge_idx], steps=steps,
        dt_seconds=dt_seconds, relax_seconds=relax_seconds,
        diffusivity_m2s=diffusivity_m2s)
    t_ocean = t_in.copy()
    if ctx.water_idx.size:
        t_ocean[ctx.water_idx] = temp_water
    t_ocean = np.where(water, t_ocean, t_in)
    t_anomaly = t_ocean - t_in
    speed = np.hypot(u_total, v_total)
    kind = classify_current_kind(speed, t_anomaly, water)

    finite_keys = ("u", "v", "u_wind", "v_wind", "u_th", "v_th",
                   "t_ocean", "t_anomaly", "salinity_ppt")
    out_arrays = {"u": u_total, "v": v_total, "u_wind": u_cur,
                  "v_wind": v_cur, "u_th": u_th, "v_th": v_th,
                  "t_ocean": t_ocean, "t_anomaly": t_anomaly,
                  "salinity_ppt": salinity}
    for key in finite_keys:
        if not np.all(np.isfinite(out_arrays[key])):
            raise ValueError(f"{key}: результат содержит NaN/inf")
    if not (np.all(np.isfinite(flux_wind))
            and np.all(np.isfinite(flux_th))
            and np.all(np.isfinite(flux_total))
            and np.all(np.isfinite(phi))):
        raise ValueError("flux/phi: результат содержит NaN/inf")
    return {
        "u": u_total,
        "v": v_total,
        "u_wind": u_cur,
        "v_wind": v_cur,
        "u_th": u_th,
        "v_th": v_th,
        "flux": flux_wind,
        "flux_th": flux_th,
        "flux_total": flux_total,
        "phi": phi,
        "t_ocean": t_ocean,
        "sst": t_ocean,
        "t_anomaly": t_anomaly,
        "current_kind": kind,
        "salinity_ppt": salinity,
        "e_minus_p_kgm2": emp,
        "mixed_layer_m": float(mixed_layer_m),
        "heat_layer_m": float(HEAT_LAYER_M),
        "component_labels": ctx.labels.copy(),
        "component_sizes": list(ctx.comp_sizes),
        "solver": solver_diag,
        "advection": adv_diag,
        # R-1/F01: psi/zeta_tau на меше не вычисляются и не подменяются
        # (phi — нативный потенциал Гельмгольца, solver=helmholtz-phi).
        # `currents.psi_annual`/`currents.zetaTau_annual` в field/1 для
        # mesh-источника отсутствуют (null+provenance по решению КВУ d).
    }


def _mesh_ocean_core_checked(ctx: _MeshOceanContext, u_wind, v_wind, t_sfc,
                             *, height_m=0.0, radius=None,
                             steps: int = STEPS_DEFAULT,
                             dt_seconds: float = DT_SECONDS,
                             relax_seconds: float = RELAX_SECONDS,
                             diffusivity_m2s: float = DIFFUSIVITY_M2S,
                             k_th: float = K_TH_DEFAULT,
                             salinity_ppt: float = SALINITY_REF_PPT,
                             e_minus_p_kgm2=0.0,
                             friction_rate: float = FRICTION_RATE_PER_S,
                             mixed_layer_m: float = MIXED_LAYER_M,
                             solver_tol: float = 1e-10,
                             solver_max_iter: int = 2000,
                             solver_preconditioner: str = "jacobi") -> dict:
    rad = ctx.radius_m if radius is None else float(radius)
    _validate_mesh_ocean_params(
        steps=steps, dt_seconds=float(dt_seconds),
        relax_seconds=float(relax_seconds),
        diffusivity_m2s=float(diffusivity_m2s), k_th=float(k_th),
        salinity_ppt=float(salinity_ppt),
        mixed_layer_m=float(mixed_layer_m),
        friction_rate=float(friction_rate), radius=rad,
        solver_tol=float(solver_tol), solver_max_iter=solver_max_iter,
        solver_preconditioner=str(solver_preconditioner))
    return _mesh_ocean_core(
        ctx, u_wind, v_wind, t_sfc, height_m=height_m,
        radius=rad, steps=int(steps), dt_seconds=float(dt_seconds),
        relax_seconds=float(relax_seconds),
        diffusivity_m2s=float(diffusivity_m2s), k_th=float(k_th),
        salinity_ppt=float(salinity_ppt),
        e_minus_p_kgm2=e_minus_p_kgm2,
        friction_rate=float(friction_rate),
        mixed_layer_m=float(mixed_layer_m),
        solver_tol=float(solver_tol), solver_max_iter=int(solver_max_iter),
        solver_preconditioner=str(solver_preconditioner))


def ocean_circulation_cells(mesh, u_wind: np.ndarray, v_wind: np.ndarray,
                            t_sfc: np.ndarray,
                            is_water: np.ndarray,
                            lat_deg: np.ndarray | None = None,
                            lon_deg: np.ndarray | None = None, *,
                            flow_mask: np.ndarray | bool | int | None = None,
                            height_m: float | np.ndarray = 0.0,
                            radius: float | None = None,
                            steps: int = STEPS_DEFAULT,
                            dt_seconds: float = DT_SECONDS,
                            relax_seconds: float = RELAX_SECONDS,
                            diffusivity_m2s: float = DIFFUSIVITY_M2S,
                            k_th: float = K_TH_DEFAULT,
                            salinity_ppt: float = SALINITY_REF_PPT,
                            e_minus_p_kgm2: float | np.ndarray = 0.0,
                            friction_rate: float = FRICTION_RATE_PER_S,
                            mixed_layer_m: float = MIXED_LAYER_M,
                            solver_tol: float = 1e-10,
                            solver_max_iter: int = 2000,
                            solver_preconditioner: str = "jacobi"
                            ) -> dict:
    """Стадия OCEAN на ячейках `Mesh` (T10): один срез (годовой).

    Входы:
    - `mesh` — `Mesh` контракта `planet.climate-mesh/1`;
    - `u_wind`, `v_wind` — атмосферный ветер стадии WIND, м/с, `(N,)`;
    - `t_sfc` — температура поверхности (SURFACE_CORRECTIONS), °C, `(N,)`;
    - `is_water` — маска воды, bool, скаляр или `(N,)`;
    - `flow_mask` — необязательная маска проходимости для течений
      (bool/uint8 `(N,)` или скаляр): эффективная вода =
      `is_water & (flow_mask != 0)`; заблокированные ячейки обрабатываются
      как суша (вне компонент воды, нулевые течения, `current_kind = 0`),
      `None` — прежнее поведение;
    - `lat_deg`, `lon_deg` — необязательные широта/долгота центров `(N,)`
      (по умолчанию из `sampling.mesh_center_latlon(mesh)`);
    - `height_m` — рельеф, м (совместимость с растровым API; в формулы
      §7.7 не входит, валидируется как конечный);
    - `radius` — радиус планеты, м (по умолчанию `mesh.radius_m`);
    - `steps`, `dt_seconds`, `relax_seconds`, `diffusivity_m2s` — перенос
      тепла (как у растровой `ocean_circulation`);
    - `k_th`, `salinity_ppt`, `e_minus_p_kgm2` — термохалинный блок §7.7.5;
    - `friction_rate` — придонное трение `r`, 1/с (§7.7.3);
    - `mixed_layer_m` — глубина слоя `H_mix`, м (§7.7.2, по умолчанию 100);
    - `solver_tol`, `solver_max_iter`, `solver_preconditioner` — параметры
      PCG `solver.project_flux` (T06).

    Выход — словарь полей `(N,)`/`(E,)`:
    - `u`, `v` — суммарное поверхностное течение (ветровое + термохалинное),
      м/с; на суше 0;
    - `u_wind`, `v_wind` — ветровая составляющая после бездивергентной
      проекции Гельмгольца (T06), м/с; на суше 0;
    - `u_th`, `v_th` — термохалинная добавка, м/с;
    - `flux` — бездивергентный ветровой поток на рёбрах `(E,)` (знак `a→b`);
      `div F' ≈ 0`; на рёбрах с сушей 0;
    - `flux_th` — термохалинный поток `−k_th·gradient(ρ)` на рёбрах `(E,)`
      (только рёбра вода–вода);
    - `phi` — потенциал Гельмгольца `(N,)`, м²/с (решение Q-T06-01 вместо
      функции тока);
    - `flux_total` — поток для переноса тепла `(E,)` (`flux + flux_th`,
      только рёбра вода–вода; суммарный поток через берег компоненты 0);
    - `t_ocean` (синоним `sst`) — SST после переноса/релаксации, °C;
    - `t_anomaly` — `t_ocean − t_sfc`, K;
    - `current_kind` — классификация тёплое/холодное, uint8 (§7.7.7);
    - `salinity_ppt` — солёность, ‰; `e_minus_p_kgm2` — поле E−P, кг/м²;
    - `mixed_layer_m`, `heat_layer_m` — параметры слоя;
    - `component_labels`, `component_sizes` — связные компоненты воды;
    - `solver` — диагностика PCG и дивергенции;
    - `advection` — диагностика шагов/CFL переноса тепла.
    """
    n, lat, lon, areas = _mesh_cell_geometry(mesh, lat_deg, lon_deg)
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full(n, bool(water), dtype=bool)
    if water.shape != (n,):
        raise ValueError(
            f"is_water: форма {water.shape}, не совпадает с сеткой ({n},)")
    flow = _normalize_flow_mask(flow_mask, n)
    if flow is not None:
        water = water & flow
    ctx = _MeshOceanContext(mesh, lat, lon, areas, water)
    return _mesh_ocean_core_checked(
        ctx, u_wind, v_wind, t_sfc, height_m=height_m,
        radius=radius, steps=steps, dt_seconds=dt_seconds,
        relax_seconds=relax_seconds, diffusivity_m2s=diffusivity_m2s,
        k_th=k_th, salinity_ppt=salinity_ppt,
        e_minus_p_kgm2=e_minus_p_kgm2, friction_rate=friction_rate,
        mixed_layer_m=mixed_layer_m, solver_tol=solver_tol,
        solver_max_iter=solver_max_iter,
        solver_preconditioner=solver_preconditioner)


def ocean_circulation_mesh(mesh, u_wind: np.ndarray, v_wind: np.ndarray,
                           t_sfc: np.ndarray,
                           is_water: np.ndarray, *,
                           flow_mask: np.ndarray | bool | int | None = None,
                           flow_mask_month: np.ndarray | None = None,
                           u_month: np.ndarray | None = None,
                           v_month: np.ndarray | None = None,
                           t_month: np.ndarray | None = None,
                           e_minus_p_month: np.ndarray | None = None,
                           height_m: float | np.ndarray = 0.0,
                           radius: float | None = None,
                           steps: int = STEPS_DEFAULT,
                           dt_seconds: float = DT_SECONDS,
                           relax_seconds: float = RELAX_SECONDS,
                           diffusivity_m2s: float = DIFFUSIVITY_M2S,
                           k_th: float = K_TH_DEFAULT,
                           salinity_ppt: float = SALINITY_REF_PPT,
                           e_minus_p_kgm2: float | np.ndarray = 0.0,
                           friction_rate: float = FRICTION_RATE_PER_S,
                           mixed_layer_m: float = MIXED_LAYER_M,
                           solver_tol: float = 1e-10,
                           solver_max_iter: int = 2000,
                           solver_preconditioner: str = "jacobi"
                           ) -> dict:
    """Явный mesh-режим OCEAN (T10): годовой срез и 12 месяцев.

    Как `thermal_wind_mesh`: центры/площади читаются из `Mesh`, маска воды
    разбивается на связные компоненты один раз; годовой срез считается по
    `u_wind`,`v_wind`,`t_sfc`, а при заданных `u_month`,`v_month`,`t_month`
    (все три, форма `(12, N)`) дополнительно считаются 12 месячных срезов.

    Возвращает словарь годового среза (см. `ocean_circulation_cells`) и при
    заданных месячных входах — формы `(12, N)`/`(12, E)`:
    `u_month`, `v_month`, `u_wind_month`, `v_wind_month`, `u_th_month`,
    `v_th_month`, `t_ocean_month`, `sst_month`, `t_anomaly_month`,
    `current_kind_month` (uint8), `salinity_ppt_month`, `flux_month`,
    `flux_th_month`, `flux_total_month`, `phi_month`,
    `solver_iterations_month`, `solver_converged_month`,
    `solver_rel_residual_month`, `solver_div_before_max_month`,
    `solver_div_after_max_month`.
    `e_minus_p_month` — необязательное `(12, N)` поле E−P по месяцам.

    Необязательные маски проходимости (например, `flow_mask_annual`/
    `flow_mask_month` из ледовой стадии):
    - `flow_mask` — bool/uint8 `(N,)` или скаляр: эффективная вода годового
      среза = `is_water & (flow_mask != 0)`; `None` — прежнее поведение;
    - `flow_mask_month` — `(12, N)` bool/uint8: для месяца `m` эффективная
      вода = `is_water & (flow_mask_month[m] != 0)`; если маска не задана,
      месяцы используют эффективную воду годового среза. Требует задания
      `u_month`/`v_month`/`t_month`.

    Заблокированные маской ячейки обрабатываются как суша: не входят в
    компоненты воды, их скорости/аномалии/`current_kind` нулевые,
    `t_ocean = t_sfc`, рёбра вода–барьер не проводят поток. Входы-маски не
    изменяются. При `flow_mask=None` и `flow_mask_month=None` результат
    побитово совпадает с прежним поведением.
    """
    n, lat, lon, areas = _mesh_cell_geometry(mesh)
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full(n, bool(water), dtype=bool)
    if water.shape != (n,):
        raise ValueError(
            f"is_water: форма {water.shape}, не совпадает с сеткой ({n},)")
    flow = _normalize_flow_mask(flow_mask, n)
    flow_months = _normalize_flow_mask_month(flow_mask_month, n)
    water_eff = water if flow is None else (water & flow)
    ctx = _MeshOceanContext(mesh, lat, lon, areas, water_eff)
    kw = dict(
        height_m=height_m, radius=radius, steps=steps,
        dt_seconds=dt_seconds, relax_seconds=relax_seconds,
        diffusivity_m2s=diffusivity_m2s, k_th=k_th,
        salinity_ppt=salinity_ppt, friction_rate=friction_rate,
        mixed_layer_m=mixed_layer_m, solver_tol=solver_tol,
        solver_max_iter=solver_max_iter,
        solver_preconditioner=solver_preconditioner)
    out = _mesh_ocean_core_checked(
        ctx, u_wind, v_wind, t_sfc, e_minus_p_kgm2=e_minus_p_kgm2, **kw)
    if u_month is None and v_month is None and t_month is None:
        if e_minus_p_month is not None:
            raise ValueError(
                "e_minus_p_month задан без u_month/v_month/t_month")
        if flow_mask_month is not None:
            raise ValueError(
                "flow_mask_month задан без u_month/v_month/t_month")
        return out
    if u_month is None or v_month is None or t_month is None:
        raise ValueError(
            "месячный режим требует одновременно u_month, v_month и t_month")
    um = np.asarray(u_month, dtype=float)
    vm = np.asarray(v_month, dtype=float)
    tm = np.asarray(t_month, dtype=float)
    expected = (MESH_MONTHS, n)
    for name, arr in (("u_month", um), ("v_month", vm), ("t_month", tm)):
        if arr.shape != expected:
            raise ValueError(
                f"{name}: ожидается форма {expected}, получено {arr.shape}")
        if not np.all(np.isfinite(arr)):
            raise ValueError(f"{name}: содержит NaN/inf")
    emp_months = None
    if e_minus_p_month is not None:
        emp_months = np.asarray(e_minus_p_month, dtype=float)
        if emp_months.shape != expected:
            raise ValueError(
                f"e_minus_p_month: ожидается форма {expected}, получено "
                f"{emp_months.shape}")
        if not np.all(np.isfinite(emp_months)):
            raise ValueError("e_minus_p_month: содержит NaN/inf")
    e_count = ctx.n_edges
    u_m = np.empty((MESH_MONTHS, n), dtype=float)
    v_m = np.empty((MESH_MONTHS, n), dtype=float)
    uw_m = np.empty((MESH_MONTHS, n), dtype=float)
    vw_m = np.empty((MESH_MONTHS, n), dtype=float)
    uth_m = np.empty((MESH_MONTHS, n), dtype=float)
    vth_m = np.empty((MESH_MONTHS, n), dtype=float)
    to_m = np.empty((MESH_MONTHS, n), dtype=float)
    ta_m = np.empty((MESH_MONTHS, n), dtype=float)
    kind_m = np.empty((MESH_MONTHS, n), dtype=np.uint8)
    sal_m = np.empty((MESH_MONTHS, n), dtype=float)
    flux_m = np.empty((MESH_MONTHS, e_count), dtype=float)
    flux_th_m = np.empty((MESH_MONTHS, e_count), dtype=float)
    flux_tot_m = np.empty((MESH_MONTHS, e_count), dtype=float)
    phi_m = np.empty((MESH_MONTHS, n), dtype=float)
    iters_m = np.empty(MESH_MONTHS, dtype=np.int64)
    conv_m = np.empty(MESH_MONTHS, dtype=bool)
    rel_m = np.empty(MESH_MONTHS, dtype=float)
    div_before_m = np.empty(MESH_MONTHS, dtype=float)
    div_after_m = np.empty(MESH_MONTHS, dtype=float)
    for k in range(MESH_MONTHS):
        emp_k = (emp_months[k] if emp_months is not None
                 else e_minus_p_kgm2)
        if flow_months is None:
            ctx_k = ctx
        else:
            water_k = water & flow_months[k]
            # Переиспользуем годовой контекст, если маска месяца совпала.
            ctx_k = (ctx if np.array_equal(water_k, ctx.water)
                     else _MeshOceanContext(mesh, lat, lon, areas, water_k))
        r = _mesh_ocean_core_checked(
            ctx_k, um[k], vm[k], tm[k], e_minus_p_kgm2=emp_k, **kw)
        u_m[k] = r["u"]
        v_m[k] = r["v"]
        uw_m[k] = r["u_wind"]
        vw_m[k] = r["v_wind"]
        uth_m[k] = r["u_th"]
        vth_m[k] = r["v_th"]
        to_m[k] = r["t_ocean"]
        ta_m[k] = r["t_anomaly"]
        kind_m[k] = r["current_kind"]
        sal_m[k] = r["salinity_ppt"]
        flux_m[k] = r["flux"]
        flux_th_m[k] = r["flux_th"]
        flux_tot_m[k] = r["flux_total"]
        phi_m[k] = r["phi"]
        iters_m[k] = r["solver"]["iterations"]
        conv_m[k] = r["solver"]["converged"]
        rel_m[k] = r["solver"]["rel_residual"]
        div_before_m[k] = r["solver"]["div_before_max"]
        div_after_m[k] = r["solver"]["div_after_max"]
    out.update({
        "u_month": u_m, "v_month": v_m,
        "u_wind_month": uw_m, "v_wind_month": vw_m,
        "u_th_month": uth_m, "v_th_month": vth_m,
        "t_ocean_month": to_m, "sst_month": to_m,
        "t_anomaly_month": ta_m, "current_kind_month": kind_m,
        "salinity_ppt_month": sal_m,
        "flux_month": flux_m, "flux_th_month": flux_th_m,
        "flux_total_month": flux_tot_m,
        "phi_month": phi_m,
        "solver_iterations_month": iters_m,
        "solver_converged_month": conv_m,
        "solver_rel_residual_month": rel_m,
        "solver_div_before_max_month": div_before_m,
        "solver_div_after_max_month": div_after_m,
    })
    return out
