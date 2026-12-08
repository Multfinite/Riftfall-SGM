"""Стадия ENERGY_BALANCE (Спека Г §7.3): 2D-модель энергетического баланса.

Уравнение спеки:

```text
C · ∂T/∂t = (1 − α) · S̄ − ( A + B · T ) + D_h · ∇²T + F_gh + F_ocean
```

| Константа | Значение [Г] | Смысл |
| --- | --- | --- |
| `A` | 203,3 Вт/м² | уходящее излучение при T = 0 °C |
| `B` | 2,09 Вт/(м²·К) | чувствительность OLR к температуре |
| `D_h` | 1,1·10¹³ | горизонтальный перенос тепла вихрями |
| `C` | океан 2·10⁸, суша 5·10⁶ Дж/(м²·К) | теплоинерция поверхности |
| `F_gh` | `greenhouseForcingWm2` | отклонение парникового форсинга |

Схема — спектрально-полунеявная, ровно `steps.energyBalance` шагов (600 по
умолчанию), БЕЗ итераций до сходимости (§8.4):

```text
T̂(n+1)(k) = [ (C/dt)·T̂(n)(k) + FFT((1−α)S̄ − A + F_gh)(k) ] / [ C/dt + B + D_h·k² ]
```

Число шагов фиксировано, поэтому детерминизм сохраняется и при неполной
сходимости (§7.3, §8). Все функции чистые: поля передаются явно, глобального
состояния нет, случайные числа и время процесса не используются (§8).

## Зафиксированные решения [Г] (двусмысленности спеки)

1. **Эффективная теплоёмкость C.** Спека даёт C по типу поверхности
   (океан 2·10⁸, суша 5·10⁶ Дж/(м²·К)), а спектральное деление требует
   постоянного знаменателя: диагонализация неявного оператора
   `B·T + D_h·∇²T` через FFT на торе возможна только при постоянных
   коэффициентах — поле C сломало бы собственные функции. Решение:
   `C_eff` — средневзвешенная по площади (вес cos φ) теплоёмкость поля
   `{океан: C_ocean, суша: C_land}` (`effective_heat_capacity`). Обоснование
   корректности: стационарное решение уравнения от C **не зависит**
   (C·∂T/∂t = 0), а стадия возвращает стационарный климат; C влияет только
   на путь релаксации. Тесты подтверждают: прогоны с C_ocean и C_land дают
   одинаковый стационар (±0,01 K).
2. **Шаг по времени dt = 30 суток = 2 592 000 с.** Спека не задаёт dt.
   Выбран так, чтобы 600 шагов давали ≥ 16 e-folds затухания самой медленной
   моды (k = 0) при максимальной теплоинерции спеки C = 2·10⁸:
   за шаг множитель C/dt/(C/dt+B) ≈ 0,974. Стационар достигается с запасом;
   само равновесие от dt не зависит (неявная схема безусловно устойчива,
   знаменатель строго положителен).
3. **Размерность D_h.** Подпись спеки «Вт/(м·К)» не согласуется с её же
   формулой обновления `D_h·k²` и масштабом `L_d = √(D_h/B) ≈ 2300 км`
   (совпадает только если D_h — проводимость колонки, Вт/К: тогда
   `D_h·∇²T` при ∇²T в K/м² даёт Вт/м², и √(Вт·К⁻¹ / Вт·м⁻²·К⁻¹) = м).
   Реализовано ровно по формуле спеки: затухание `D_h·k²` с k в 1/м;
   численно эквивалентно D = D_h/a² ≈ 0,271 Вт/(м²·К) — совпадает с
   D ∈ 0,3…0,5 Вт/(м²·К) из North 1975 по порядку.
4. **Меридиональная метрика тора: L_y = √(2/3)·π·a.** Спека требует
   плоскую равномерную периодическую метрику (§7.3) и одновременно —
   обязательную аналитику Лежандра (§7.3, §10 п.10): T₂ =
   0,482·(S₀/4)(1−α)/(B + 6·D) с 6 = n(n+1) для P₂ на сфере. На торе
   профиль P₂(sin φ) = 1/4 + (3/4)·cos(2π(i+½)/ny) — в точности дискретная
   гармоника m=1, её волновое число k_y = 2π/L_y. При «географическом»
   периоде L_y = πa получилось бы k² = 4/a² (промах 17 % против 6/a²,
   проверка п.10 невыполнима). Калибровка L_y = √(2/3)·π·a даёт
   k_y,m = m·√6/a, т.е. для m=1 ровно 6/a² — собственное число P₂ на сфере.
   Метрика остаётся плоской, равномерной (постоянные коэффициенты) и
   периодической по обеим осям; изотропия §7.3 не требует («равномерной»).
   Долготная метрика — физическая: L_x = 2πa, k_x,n = n/a.
5. **F_ocean входит в форсинг ФФТ.** Формула обновления §7.3 выписана без
   F_ocean, а само уравнение §7.3 его содержит; F_ocean — заданное поле
   (не функция T), поэтому добавление в правую часть ФФТ точно. По умолчанию
   0: связь с течениями включается на втором проходе (§7.10).
6. **Единицы: вход S̄ — Вт/м², α — 0…1, выход T — °C.** A определено при
   T = 0 °C («уходящее излучение при T = 0 °C»), поэтому состояние схемы —
   градусы Цельсия; перевод в К — прибавлением 273,15 вызывающим кодом.
7. **Начальное условие T = 0 °C всюду** (`initial_c`, скаляр). На
   стационарный результат не влияет (600 шагов ≥ 16 e-folds — тест
   сверяет прогон с НУ 0 °C и 30 °C); нужно только для детерминизма.
8. **Следствие плоской метрики — невзвешенное глобальное среднее.** Среднее
   модели по глобусу не взвешивается на cos φ (в §7.3 «1/cos φ в коде нет»),
   поэтому T̄ модели смещено относительно сферического T₀, у которого
   среднее P₂ по сфере равно нулю (на торе среднее P₂(sin φ) = 1/4).
   Проверка п.10 от T₀ не зависит — она только про T₂. Разности (пояса,
   контрасты) корректны.
"""

from __future__ import annotations

import math

import numpy as np

from .insolation import area_mean_grid

A_CONSTANT = 203.3          # Вт/м², OLR при T = 0 °C (Budyko/North) [Г]
B_CONSTANT = 2.09           # Вт/(м²·К), чувствительность OLR [Г]
D_H = 1.1e13                # Вт/К, проводимость колонки (см. решение 3) [Г]
C_OCEAN = 2.0e8             # Дж/(м²·К), теплоинерция океана [Г]
C_LAND = 5.0e6              # Дж/(м²·К), теплоинерция суши [Г]
DEFAULT_STEPS = 600         # steps.energyBalance по умолчанию (§4)
DEFAULT_DT_S = 30 * 86400   # 2 592 000 с, шаг по времени (решение 2) [Г]
EARTH_RADIUS_M = 6.371e6    # эталонный радиус для тестов [А]
# Отношение меридиональной метрики тора к «географической» (πa): калибровка
# под собственное число P₂ (решение 4). L_y = MERIDIAN_SCALE·π·a.
MERIDIAN_SCALE = math.sqrt(2.0 / 3.0)


def effective_heat_capacity(is_water: np.ndarray, lat_deg: np.ndarray) -> float:
    """Эффективная теплоёмкость C_eff, Дж/(м²·К): среднее по площади поля
    `{океан: C_OCEAN, суша: C_LAND}` с весом cos φ (решение 1 [Г]).
    """
    water = np.asarray(is_water, dtype=bool)
    c_field = np.where(water, C_OCEAN, C_LAND)
    return area_mean_grid(c_field, lat_deg)


def wavenumber_squared(ny: int, nx: int, radius: float) -> np.ndarray:
    """Квадрат волнового числа k² для всех мод rfft2, форма (ny, nx//2+1).

    Долгота (последняя ось, rfft): период L_x = 2πa → k_x = n/a.
    Широта (вторая ось, полный FFT): период L_y = √(2/3)·π·a →
    k_y = m·√6/a (калибровка под P₂, решение 4 [Г]).
    """
    dx = 2.0 * math.pi * radius / nx
    dy = MERIDIAN_SCALE * math.pi * radius / ny
    kx = 2.0 * np.pi * np.fft.rfftfreq(nx, d=dx)
    ky = 2.0 * np.pi * np.fft.fftfreq(ny, d=dy)
    return ky[:, None] ** 2 + kx[None, :] ** 2


def _as_grid(value: float | np.ndarray, ny: int, nx: int, name: str
             ) -> np.ndarray:
    """Приведение скаляра или поля к форме (ny, nx) с проверкой на NaN."""
    arr = np.asarray(value, dtype=float)
    if arr.ndim == 0:
        arr = np.full((ny, nx), float(arr))
    if arr.shape != (ny, nx):
        raise ValueError(f"{name}: форма {arr.shape} не совпадает с сеткой "
                         f"({ny}, {nx})")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def energy_balance(annual_flux: np.ndarray,
                   alpha: np.ndarray,
                   is_water: np.ndarray,
                   lat_deg: np.ndarray,
                   radius: float = EARTH_RADIUS_M,
                   greenhouse_forcing: float | np.ndarray = 0.0,
                   ocean_flux: np.ndarray | None = None,
                   steps: int = DEFAULT_STEPS,
                   dt_s: float = DEFAULT_DT_S,
                   initial_c: float = 0.0,
                   checkpoint_every: int = 0,
                   step_callback=None,
                   transport_b_w_m2_k: float | None = None,
                   transport_d_w_m2_k: float | None = None,
                   start_step: int = 0,
                   initial_state: dict | None = None) -> np.ndarray:
    """Стадия ENERGY_BALANCE: стационарная температура T, °C, форма (ny, nx).

    Входы:
    - `annual_flux` — годовое среднее S̄ стадии INSOLATION, Вт/м²; зональное
      (ny,) или полное (ny, nx);
    - `alpha` — эффективное альбедо α стадии ALBEDO, 0…1, форма (ny, nx);
    - `is_water` — маска воды (океан/суша), bool, (ny, nx) или скаляр;
    - `lat_deg` — широты центров строк, форма (ny,) (для веса C_eff);
    - `radius` — радиус планеты, м (метрика тора §7.3);
    - `greenhouse_forcing` — F_gh, Вт/м², скаляр или поле;
    - `ocean_flux` — F_ocean, Вт/м², поле или None (решение 5 [Г]);
    - `steps` — ровно число шагов схемы (без сходимости, §8.4);
    - `dt_s` — шаг по времени, с (решение 2 [Г]);
    - `initial_c` — начальное поле T, °C, скаляр (решение 7 [Г]).

    Сетка предполагается равномерной с центрами ячеек
    lat_i = 90° − (i+0,5)·180°/ny (§2.6): на ней аналитика Лежандра §10 п.10
    точна. Широтная структура создаётся входами, метрика — плоский тор.
    """
    # Размер сетки задаёт альбедо — обязательное полное поле (ny, nx);
    # зональный поток S̄ формы (ny,) транслируется на всю долготу.
    alpha_arr = np.asarray(alpha, dtype=float)
    if alpha_arr.ndim != 2:
        raise ValueError(f"alpha: ожидается полное поле (ny, nx), "
                         f"получено {alpha_arr.shape}")
    ny, nx = alpha_arr.shape
    if ny < 2 or nx < 2:
        raise ValueError(f"сетка слишком мала: ({ny}, {nx})")
    if steps < 1:
        raise ValueError(f"steps {steps} < 1")
    if dt_s <= 0.0:
        raise ValueError(f"dt_s {dt_s} <= 0")

    flux = np.asarray(annual_flux, dtype=float)
    if flux.ndim == 1:
        if flux.shape[0] != ny:
            raise ValueError(f"annual_flux: длина {flux.shape[0]} не совпадает "
                             f"с высотой сетки {ny}")
        flux = np.broadcast_to(flux[:, None], (ny, nx)).copy()
    elif flux.shape != (ny, nx):
        raise ValueError(f"annual_flux: форма {flux.shape} не совпадает с "
                         f"сеткой ({ny}, {nx})")
    if not np.all(np.isfinite(flux)):
        raise ValueError("annual_flux: содержит NaN/inf")
    if float(flux.min()) < 0.0:
        raise ValueError(f"annual_flux: отрицательный поток {float(flux.min())}")

    alpha_grid = _as_grid(alpha_arr, ny, nx, "alpha")
    if float(alpha_grid.min()) < 0.0 or float(alpha_grid.max()) > 1.0:
        raise ValueError(f"alpha вне [0, 1]: "
                         f"[{float(alpha_grid.min())}, {float(alpha_grid.max())}]")

    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full((ny, nx), bool(water))
    if water.shape != (ny, nx):
        raise ValueError(f"is_water: форма {water.shape} не совпадает с сеткой "
                         f"({ny}, {nx})")

    gh = _as_grid(greenhouse_forcing, ny, nx, "greenhouse_forcing")
    oc = np.zeros((ny, nx)) if ocean_flux is None else _as_grid(
        ocean_flux, ny, nx, "ocean_flux")

    # Форсинг правой части, Вт/м²: (1−α)S̄ − A + F_gh + F_ocean (решение 5).
    b_coeff = B_CONSTANT if transport_b_w_m2_k is None else float(transport_b_w_m2_k)
    # D_H в W/K; d_w_m2_k (Budyko D, W/(m2*K)) конвертируется через D_H = D * a^2.
    d_h = D_H if transport_d_w_m2_k is None else float(transport_d_w_m2_k) * radius * radius

    forcing = (1.0 - alpha_grid) * flux - A_CONSTANT + gh + oc
    f_hat = np.fft.rfft2(forcing)

    c_eff = effective_heat_capacity(water, lat_deg)
    c_over_dt = c_eff / dt_s
    k2 = wavenumber_squared(ny, nx, radius)
    denom = c_over_dt + b_coeff + d_h * k2   # > 0 всегда: безусловно устойчиво   # > 0 всегда: безусловно устойчиво

    start_step = int(start_step)
    if start_step < 0 or start_step > steps:
        raise ValueError(f"start_step {start_step} out of range 0..{steps}")
    if initial_state is not None and start_step > 0:
        if "t_hat" not in initial_state:
            raise ValueError("initial_state missing key 't_hat'")
        t_hat = np.array(initial_state["t_hat"], dtype=np.complex128)
        expected_shape = (ny, nx // 2 + 1)
        if t_hat.shape != expected_shape:
            raise ValueError(
                f"initial_state['t_hat']: shape {t_hat.shape} != expected {expected_shape}")
    else:
        t_hat = np.fft.rfft2(np.full((ny, nx), float(initial_c)))
    for _step in range(start_step + 1, steps + 1):        # ровно steps, без сходимости
        t_hat = (c_over_dt * t_hat + f_hat) / denom
        if checkpoint_every > 0 and step_callback is not None and (_step % checkpoint_every == 0 or _step == steps):
            _state = {"t_hat": t_hat}
            try:
                step_callback(_step, steps, _state)
            except TypeError:
                step_callback(_step, steps)

    t_c = np.fft.irfft2(t_hat, s=(ny, nx))
    if not np.all(np.isfinite(t_c)):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return t_c
