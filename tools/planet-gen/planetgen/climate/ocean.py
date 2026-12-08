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
from .wind import derivatives, divergence, poisson_eigenvalues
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
                      initial_state: dict | None = None) -> dict:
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
        u_total = np.where(water, u_total, 0.0)
        v_total = np.where(water, v_total, 0.0)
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
        # Берега: скорость обнуляется (§7.7.4, «поле обнуляется на суше»).
        u_total = np.where(water, u_total, 0.0)
        v_total = np.where(water, v_total, 0.0)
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
