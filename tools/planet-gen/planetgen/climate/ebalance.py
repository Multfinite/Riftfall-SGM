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

## Ячеечный режим на полигональной сетке (T04)

`energy_balance_cells(annual_flux, alpha, is_water, lat_deg, ...)` сохраняет
зональный поясной расчёт EBM: ячейки `Mesh` группируются в `belts` равных по
широте поясов (по широте центра ячейки; по умолчанию `DEFAULT_BELTS = 36`,
пояса 5° — сетка центров `90° − (i+0.5)·180°/belts`, как у растровых строк).
Для каждого пояса берётся среднее по площади входящих ячеек (веса — площади
ячеек `areas`, по умолчанию равные) от форсинга
`(1−α)·S̄ − A + F_gh + F_ocean`; затем та же спектрально-полунеявная схема
(FFT по поясам, ровно `steps` шагов, меридиональная метрика
`L_y = √(2/3)·π·radius`, `k_y = m·√6/radius`, та же `C_eff` по площади) даёт
поясные температуры `T_belts`, которые раздаются ячейкам по индексу пояса
широты центра: `T_cell = T_belts[belt_index(lat_cell)]`. Долгота в зональный
расчёт не входит (зональное среднее); точная принадлежность/сглаживание по
долготе — в ALBEDO/SURFACE и переносе (T07+). `energy_balance_mesh(mesh, ...)`
— явный mesh-режим: широты центров читаются `sampling.mesh_center_latlon`,
площади — `Cell.area_m2`, радиус по умолчанию `mesh.radius_m`. Геометрия
меша не изменяется, входные поля не мутируются, результат детерминирован.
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
DEFAULT_BELTS = 36          # число широтных поясов меша (5°, как 36 строк растра)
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


# ── ячеечный/зонально-поясной режим на полигональной сетке (T04) ──────────
def _belt_count(belts) -> int:
    """Проверка числа широтных поясов: целое >= 2."""
    try:
        b = int(belts)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"belts: ожидается целое >= 2, получено {belts!r}") from exc
    if b != belts or isinstance(belts, bool) or b < 2:
        raise ValueError(f"belts: ожидается целое >= 2, получено {belts!r}")
    return b


def belt_index(lat_deg: np.ndarray, belts: int = DEFAULT_BELTS) -> np.ndarray:
    """Индекс широтного пояса `0..belts−1` для широт центров ячеек, градусы.

    Пояс 0 — северный (полюс `+90°`), пояс `belts−1` — южный; границы равных
    по широте поясов `180°/belts`; широта ровно на границе попадает в пояс
    с большим номером (севернее → меньший индекс). Вход вне `[−90, 90]` или
    не конечный — `ValueError`.
    """
    b = _belt_count(belts)
    lat = np.asarray(lat_deg, dtype=float)
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if lat.size and (float(lat.min()) < -90.0 or float(lat.max()) > 90.0):
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    idx = np.floor((90.0 - lat) * (float(b) / 180.0)).astype(np.int64)
    return np.clip(idx, 0, b - 1)


def belt_centers_deg(belts: int = DEFAULT_BELTS) -> np.ndarray:
    """Широты центров широтных поясов, градусы `(belts,)` (север → юг).

    Как у растровых строк: `90° − (i + 0.5)·180°/belts`.
    """
    b = _belt_count(belts)
    return 90.0 - (np.arange(b, dtype=float) + 0.5) * (180.0 / b)


def _cell_vector(value, n: int, name: str) -> np.ndarray:
    """Скаляр или поле `(N,)` → `float64 (N,)` с проверкой конечности."""
    arr = np.asarray(value, dtype=float)
    if arr.ndim == 0:
        arr = np.full(n, float(arr), dtype=float)
    if arr.shape != (n,):
        raise ValueError(f"{name}: ожидается форма ({n},) или скаляр, "
                         f"получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _cell_bool(value, n: int, name: str) -> np.ndarray:
    """Скаляр или поле `(N,)` → `bool (N,)`."""
    arr = np.asarray(value, dtype=bool)
    if arr.ndim == 0:
        arr = np.full(n, bool(arr), dtype=bool)
    if arr.shape != (n,):
        raise ValueError(f"{name}: ожидается форма ({n},) или скаляр, "
                         f"получено {arr.shape}")
    return arr


def energy_balance_cells(annual_flux, alpha, is_water, lat_deg, *,
                         radius: float = EARTH_RADIUS_M,
                         greenhouse_forcing=0.0,
                         ocean_flux=None,
                         steps: int = DEFAULT_STEPS,
                         dt_s: float = DEFAULT_DT_S,
                         initial_c=0.0,
                         belts: int = DEFAULT_BELTS,
                         areas=None,
                         transport_b_w_m2_k: float | None = None,
                         transport_d_w_m2_k: float | None = None,
                         checkpoint_every: int = 0,
                         step_callback=None,
                         start_step: int = 0,
                         initial_state: dict | None = None) -> np.ndarray:
    """Стадия ENERGY_BALANCE на ячейках `Mesh`: зональный поясной расчёт → °C.

    Входы по ячейкам `(N,)` (скаляр допустим для однородных полей):
    - `annual_flux` — годовое среднее `S̄` (INSOLATION), Вт/м², ≥ 0;
    - `alpha` — эффективное альбедо α, 0…1;
    - `is_water` — маска воды, bool;
    - `lat_deg` — широты центров ячеек, градусы `(N,)`, `[−90, 90]`;
    - `areas` — площади ячеек, м², опционально (`None` — равные веса);
    - `belts` — число равных широтных поясов (`DEFAULT_BELTS = 36`, 5°);
    - `greenhouse_forcing`, `ocean_flux` — Вт/м², скаляр или поле `(N,)`;
    - `initial_c` — начальная T, °C, скаляр или поле `(N,)`;
    - `radius`, `steps`, `dt_s`, `transport_b_w_m2_k`, `transport_d_w_m2_k`,
      `checkpoint_every`, `step_callback`, `start_step`, `initial_state` — как у
      растрового `energy_balance`; состояние чекпоинта — `{"t_hat": (belts//2+1,)}`.

    Расчёт: взвешенные по площади средние форсинга и `C_eff` по поясам →
    та же 1D-спектральная схема по поясам (FFT, ровно `steps` шагов) →
    раздача поясной температуры ячейкам по широте центра (`belt_index`).
    Возврат — температура `T` °C, `float64 (N,)`; входы не изменяются.
    """
    lat = np.asarray(lat_deg, dtype=float)
    if lat.ndim != 1 or lat.size == 0:
        raise ValueError(f"lat_deg: ожидается непустой одномерный массив (N,), "
                         f"получено {lat.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    n = int(lat.size)
    b = _belt_count(belts)
    try:
        steps_i = int(steps)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"steps: ожидается целое >= 1, получено {steps!r}") from exc
    if steps_i != steps or isinstance(steps, bool) or steps_i < 1:
        raise ValueError(f"steps: ожидается целое >= 1, получено {steps!r}")
    if not (np.isfinite(radius) and float(radius) > 0.0):
        raise ValueError(f"radius {radius} должен быть конечным > 0")
    if not (np.isfinite(dt_s) and float(dt_s) > 0.0):
        raise ValueError(f"dt_s {dt_s} <= 0")
    radius = float(radius)
    dt_s = float(dt_s)

    flux = _cell_vector(annual_flux, n, "annual_flux")
    if float(flux.min()) < 0.0:
        raise ValueError(f"annual_flux: отрицательный поток {float(flux.min())}")
    alpha_arr = _cell_vector(alpha, n, "alpha")
    if float(alpha_arr.min()) < 0.0 or float(alpha_arr.max()) > 1.0:
        raise ValueError(f"alpha вне [0, 1]: "
                         f"[{float(alpha_arr.min())}, {float(alpha_arr.max())}]")
    water = _cell_bool(is_water, n, "is_water")
    gh = _cell_vector(greenhouse_forcing, n, "greenhouse_forcing")
    oc = (np.zeros(n, dtype=float) if ocean_flux is None
          else _cell_vector(ocean_flux, n, "ocean_flux"))
    init = _cell_vector(initial_c, n, "initial_c")

    if areas is None:
        weights = np.ones(n, dtype=float)
    else:
        weights = np.asarray(areas, dtype=float)
        if weights.shape != (n,):
            raise ValueError(f"areas: ожидается форма ({n},), получено "
                             f"{weights.shape}")
        if not np.all(np.isfinite(weights)):
            raise ValueError("areas: содержит NaN/inf")
        if float(weights.min()) <= 0.0:
            raise ValueError(f"areas: площади должны быть > 0 "
                             f"(min={float(weights.min())})")

    idx = belt_index(lat, b)
    counts = np.bincount(idx, minlength=b)
    if np.any(counts == 0):
        empty = np.nonzero(counts == 0)[0]
        raise ValueError(
            f"широтные пояса без ячеек (belts={b}): индексы "
            f"{empty[:10].astype(int).tolist()}; уменьшите belts")
    wsums = np.bincount(idx, weights=weights, minlength=b)

    # Средние по поясам (взвешенные по площади ячеек): форсинг и начальная T.
    forcing_cells = (1.0 - alpha_arr) * flux - A_CONSTANT + gh + oc
    forcing_belt = (np.bincount(idx, weights=weights * forcing_cells,
                                minlength=b) / wsums)
    init_belt = np.bincount(idx, weights=weights * init, minlength=b) / wsums
    c_eff = float(np.sum(weights * np.where(water, C_OCEAN, C_LAND))
                  / np.sum(weights))

    b_coeff = (B_CONSTANT if transport_b_w_m2_k is None
               else float(transport_b_w_m2_k))
    d_h = (D_H if transport_d_w_m2_k is None
           else float(transport_d_w_m2_k) * radius * radius)

    f_hat = np.fft.rfft(forcing_belt)
    c_over_dt = c_eff / dt_s
    dy = MERIDIAN_SCALE * math.pi * radius / b
    ky = 2.0 * np.pi * np.fft.rfftfreq(b, d=dy)
    denom = c_over_dt + b_coeff + d_h * (ky * ky)   # > 0 всегда

    try:
        start_step_i = int(start_step)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"start_step: ожидается целое, получено {start_step!r}") from exc
    if start_step_i != start_step or start_step_i < 0 or start_step_i > steps_i:
        raise ValueError(f"start_step {start_step} out of range 0..{steps_i}")
    if initial_state is not None and start_step_i > 0:
        if "t_hat" not in initial_state:
            raise ValueError("initial_state missing key 't_hat'")
        t_hat = np.array(initial_state["t_hat"], dtype=np.complex128)
        expected_shape = (b // 2 + 1,)
        if t_hat.shape != expected_shape:
            raise ValueError(
                f"initial_state['t_hat']: shape {t_hat.shape} != "
                f"expected {expected_shape}")
    else:
        t_hat = np.fft.rfft(init_belt)

    for _step in range(start_step_i + 1, steps_i + 1):   # ровно steps, без сходимости
        t_hat = (c_over_dt * t_hat + f_hat) / denom
        if (checkpoint_every > 0 and step_callback is not None
                and (_step % checkpoint_every == 0 or _step == steps_i)):
            _state = {"t_hat": t_hat}
            try:
                step_callback(_step, steps_i, _state)
            except TypeError:
                step_callback(_step, steps_i)

    t_belts = np.fft.irfft(t_hat, n=b)
    if not np.all(np.isfinite(t_belts)):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    out = np.asarray(t_belts[idx], dtype=float)
    if not np.all(np.isfinite(out)):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return out


def energy_balance_mesh(mesh, annual_flux, alpha, is_water, *,
                        radius: float | None = None,
                        greenhouse_forcing=0.0,
                        ocean_flux=None,
                        steps: int = DEFAULT_STEPS,
                        dt_s: float = DEFAULT_DT_S,
                        initial_c=0.0,
                        belts: int = DEFAULT_BELTS,
                        transport_b_w_m2_k: float | None = None,
                        transport_d_w_m2_k: float | None = None,
                        checkpoint_every: int = 0,
                        step_callback=None,
                        start_step: int = 0,
                        initial_state: dict | None = None) -> np.ndarray:
    """Явный mesh-режим ENERGY_BALANCE: поля ячеек `(N,)` → `T` °C `(N,)`.

    Широты центров читаются `sampling.mesh_center_latlon` (контракт §2.1),
    площади — `Cell.area_m2`; `radius=None` → `mesh.radius_m`. Остальные
    параметры и семантика — как у `energy_balance_cells`. Геометрия меша и
    входные поля не изменяются.
    """
    from .sampling import mesh_center_latlon
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    lat, _lon = mesh_center_latlon(mesh)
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
    r = float(mesh.radius_m) if radius is None else float(radius)
    return energy_balance_cells(
        annual_flux, alpha, is_water, lat, radius=r,
        greenhouse_forcing=greenhouse_forcing, ocean_flux=ocean_flux,
        steps=steps, dt_s=dt_s, initial_c=initial_c, belts=belts,
        areas=areas, transport_b_w_m2_k=transport_b_w_m2_k,
        transport_d_w_m2_k=transport_d_w_m2_k,
        checkpoint_every=checkpoint_every, step_callback=step_callback,
        start_step=start_step, initial_state=initial_state)


# ── сезонная линейная надстройка EBM (P8, §5.2 дизайна) ─────────────────────
# V06/M1: линейная сезонная аномалия (без меридионального переноса D)
# может давать нефизичные сотни градусов при больших S0/наклоне. Для пути без
# D (legacy) амплитуда аномалии ограничена именованной константой
# (диагностический/численный предел), фаза и детерминизм сохранены;
# t_month остаётся t_annual + anomaly. При заданном D (A5/M1/M7) клэмп
# аномалии не применяется: амплитуду определяет меридиональный перенос.
SEASONAL_ANOMALY_LIMIT_C = 120.0
# Абсолютный предел месячной T для численной безопасности downstream
# (насыщение/классификация) при экстремальных параметрах (V06/M1,m4);
# применяется и при заданном D как предохранитель нижнего слоя.
SEASONAL_T_MONTH_ABS_LIMIT_C = 200.0


def _seasonal_vector(value, n: int, name: str) -> np.ndarray:
    """Скаляр или поле `(N,)` → `float64 (N,)` с проверкой конечности."""
    arr = np.asarray(value, dtype=float)
    if arr.ndim == 0:
        arr = np.full(n, float(arr), dtype=float)
    if arr.shape != (n,):
        raise ValueError(f"{name}: ожидается форма ({n},) или скаляр, "
                         f"получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _seasonal_bool(value, n: int, name: str) -> np.ndarray:
    """Скаляр или поле `(N,)` → `bool (N,)`."""
    arr = np.asarray(value, dtype=bool)
    if arr.ndim == 0:
        arr = np.full(n, bool(arr), dtype=bool)
    if arr.shape != (n,):
        raise ValueError(f"{name}: ожидается форма ({n},) или скаляр, "
                         f"получено {arr.shape}")
    return arr


def _seasonal_alpha(value, n: int) -> np.ndarray:
    """Альбедо: скаляр, `(N,)` или `(12, N)` → `float64 (12, N)`."""
    arr = np.asarray(value, dtype=float)
    if arr.ndim == 0:
        arr = np.full((12, n), float(arr), dtype=float)
    elif arr.shape == (n,):
        arr = np.broadcast_to(arr[None, :], (12, n)).copy()
    elif arr.shape == (12, n):
        arr = np.array(arr, dtype=float)
    else:
        raise ValueError(
            f"alpha_month: ожидается скаляр, ({n},) или (12, {n}), "
            f"получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError("alpha_month: содержит NaN/inf")
    return arr


def _effective_seasonal_belts(lat: np.ndarray, belts: int) -> int:
    """Допустимое число широтных поясов для D-транспорта: не больше `belts`.

    Пояса должны быть непустыми (как в `energy_balance_cells`). Если на
    запрошенном числе поясов есть пустые, берётся наибольшее из
    `(DEFAULT_BELTS, 24, 18, 12, 6, 4)`, меньшее запрошенного, при котором все
    пояса заняты; иначе `ValueError` с понятным текстом.
    """
    requested = _belt_count(belts)
    candidates = [requested]
    candidates += [c for c in (int(DEFAULT_BELTS), 24, 18, 12, 6, 4)
                   if 2 <= c < requested]
    for b in candidates:
        idx = belt_index(lat, b)
        if bool(np.all(np.bincount(idx, minlength=b) > 0)):
            return int(b)
    raise ValueError(
        f"широтные пояса без ячеек: сетка из {lat.size} ячеек не покрывает "
        f"ни один вариант belts из {candidates}; уменьшите belts или "
        f"передайте более равномерную по широте сетку")


def _pseudo_spectral_laplacian(belts: int, k2: np.ndarray) -> np.ndarray:
    """Плотный оператор Лапласа на поясах с собственными числами `−k²`.

    Это тот же оператор, что диагонализует FFT в формуле шага EBM: при
    постоянном коэффициенте решение системы совпадает с `rfft/irfft`-схемой,
    при переменной по поясам теплоёмкости `C_belt` даёт точное решение
    неявного шага `(C_belt/dt + B + D_h·k²)·T = rhs`.
    """
    eye = np.eye(belts, dtype=float)
    return np.fft.irfft(np.fft.rfft(eye, axis=0) * (-k2)[:, None],
                       n=belts, axis=0)


def seasonal_energy_balance_cells(t_annual, flux_month, alpha_month, is_water,
                                  lat_deg, *, c_ocean, c_land,
                                  transport_b_w_m2_k,
                                  transport_d_w_m2_k: float | None = None,
                                  month_days=365.25 / 12.0,
                                  cycles: int = 2,
                                  belts: int = DEFAULT_BELTS,
                                  areas=None,
                                  radius: float = EARTH_RADIUS_M) -> dict:
    """Сезонная линейная надстройка EBM по ячейкам `(N,)`.

    Входы:
    - `t_annual` — годовая температура, °C, `(N,)`;
    - `flux_month` — месячный форсинг инсоляции, Вт/м², `(12, N)`;
    - `alpha_month` — альбедо: скаляр, `(N,)` или `(12, N)`, 0…1;
    - `is_water` — маска воды, bool, скаляр или `(N,)`;
    - `lat_deg` — широты центров ячеек, градусы `(N,)`, `[-90, 90]`;
    - `c_ocean`, `c_land` — теплоёмкости, Дж/(м²·К), > 0;
    - `transport_b_w_m2_k` — чувствительность OLR/релаксации, Вт/(м²·К), > 0;
    - `transport_d_w_m2_k` — меридиональный транспорт D, Вт/(м²·К):
      конечное > 0 или None. None — прежняя схема без D (с численным
      клэмпом аномалии `SEASONAL_ANOMALY_LIMIT_C`); заданное D включает
      поясной перенос и снимает клэмп аномалии (остаётся абсолютный
      предохранитель `SEASONAL_T_MONTH_ABS_LIMIT_C` на `t_month`);
    - `month_days` — длина месяца в сутках, > 0;
    - `cycles` — число годовых циклов релаксации, целое >= 1;
    - `belts` — число широтных поясов для D-переноса, целое >= 2
      (`DEFAULT_BELTS = 36`); если пояса пусты, число уменьшается до
      наибольшего допустимого из `(36, 24, 18, 12, 6, 4)` (как
      `_effective_belts` в legacy mesh pipeline), иначе `ValueError`;
    - `areas` — площади ячеек, м², `(N,)`, для взвешивания поясных средних
      (None — равные веса);
    - `radius` — радиус планеты, м, для метрики меридионального переноса.

    Расчёт без D (None; прежнее поведение, 1:1):
    `F_abs = max(0, flux_month * (1 - clip(alpha_month,0,1)))`,
    `dF = F_abs - mean(F_abs, axis=0)`,
    `C = where(is_water, c_ocean, c_land)`,
    неявный Эйлер `T_new = (C/dt * T_prev + dF[m]) / (C/dt + B)` с
    `dt = month_days*86400`, повтор `cycles` циклов (старт с 0),
    берутся последние 12 месяцев, затем клэмп аномалии.

    Расчёт с D: пояс `belt_index(lat, belts)`; на поясе
    площадь-взвешенные средние `dF_belt` и `C_belt` (по `is_water`);
    в поясном пространстве неявный шаг
    `(C_belt/dt + B + D_h·k²)·T̂ = (C_belt/dt)·T̂_prev + rfft(dF_belt)`,
    `D_h = D·radius²`, `k = 2π·rfftfreq(belts, d=dy)`,
    `dy = √(2/3)·π·radius/belts` (метрика годового EBM). При постоянной
    `C_belt` это ровно FFT-схема; при разной `C_belt` по поясам тот же шаг
    решается линейной системой с FFT-оператором D. Аномалия раздаётся
    ячейкам по `belt_index`.

    Возврат dict: `t_month` (12,N), `t_anomaly_month` (12,N), `a_season` (N,).
    Входы не мутируются.
    """
    lat = np.asarray(lat_deg, dtype=float)
    if lat.ndim != 1 or lat.size == 0:
        raise ValueError(f"lat_deg: ожидается непустой одномерный массив (N,), "
                         f"получено {lat.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    n = int(lat.size)
    b_req = _belt_count(belts)

    t_ann = _seasonal_vector(t_annual, n, "t_annual")
    flux = np.asarray(flux_month, dtype=float)
    if flux.shape != (12, n):
        raise ValueError(f"flux_month: ожидается форма (12, {n}), получено {flux.shape}")
    if not np.all(np.isfinite(flux)):
        raise ValueError("flux_month: содержит NaN/inf")

    alpha = _seasonal_alpha(alpha_month, n)
    water = _seasonal_bool(is_water, n, "is_water")

    for name, val in (("c_ocean", c_ocean), ("c_land", c_land),
                      ("transport_b_w_m2_k", transport_b_w_m2_k),
                      ("month_days", month_days)):
        if not (np.isfinite(val) and float(val) > 0.0):
            raise ValueError(f"{name}: ожидается конечное > 0, получено {val!r}")
    c_ocean = float(c_ocean)
    c_land = float(c_land)
    b_coeff = float(transport_b_w_m2_k)
    month_days = float(month_days)

    try:
        cycles_i = int(cycles)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"cycles: ожидается целое >= 1, получено {cycles!r}") from exc
    if cycles_i != cycles or isinstance(cycles, bool) or cycles_i < 1:
        raise ValueError(f"cycles: ожидается целое >= 1, получено {cycles!r}")

    # Форсинг: поглощённый поток, неотрицательный.
    alpha_clipped = np.clip(alpha, 0.0, 1.0)
    f_abs = np.maximum(0.0, flux * (1.0 - alpha_clipped))
    f_mean = np.mean(f_abs, axis=0)
    d_f = f_abs - f_mean[None, :]

    if transport_d_w_m2_k is None:
        # ── legacy-путь без D: прежнее поведение 1:1 ────────────────────
        c = np.where(water, c_ocean, c_land).astype(float)
        dt_s = month_days * 86400.0
        c_over_dt = c / dt_s
        denom = c_over_dt + b_coeff

        t_prev = np.zeros(n, dtype=float)
        t_anom = np.zeros((12, n), dtype=float)
        for _cycle in range(cycles_i):
            for m in range(12):
                t_prev = (c_over_dt * t_prev + d_f[m]) / denom
                if _cycle == cycles_i - 1:
                    t_anom[m] = t_prev

        # M1: численный предел сезонной аномалии (см. константу выше).
        t_anom = np.clip(t_anom, -SEASONAL_ANOMALY_LIMIT_C, SEASONAL_ANOMALY_LIMIT_C)
        t_month = t_ann[None, :] + t_anom
        a_season = 0.5 * (np.max(t_month, axis=0) - np.min(t_month, axis=0))
        return {
            "t_month": np.asarray(t_month, dtype=float),
            "t_anomaly_month": np.asarray(t_anom, dtype=float),
            "a_season": np.asarray(a_season, dtype=float),
        }

    # ── D-транспорт: поясная схема EBM с неявным шагом ──────────────────
    try:
        d_wm2k = float(transport_d_w_m2_k)
    except (TypeError, ValueError) as exc:
        raise ValueError(
            f"transport_d_w_m2_k: ожидается конечное > 0 или None, "
            f"получено {transport_d_w_m2_k!r}") from exc
    if not (np.isfinite(d_wm2k) and d_wm2k > 0.0):
        raise ValueError(
            f"transport_d_w_m2_k: ожидается конечное > 0, "
            f"получено {transport_d_w_m2_k!r}")
    r = float(radius)
    if not (np.isfinite(r) and r > 0.0):
        raise ValueError(f"radius {radius} должен быть конечным > 0")

    if areas is None:
        weights = np.ones(n, dtype=float)
    else:
        weights = np.asarray(areas, dtype=float)
        if weights.shape != (n,):
            raise ValueError(f"areas: ожидается форма ({n},), получено "
                             f"{weights.shape}")
        if not np.all(np.isfinite(weights)):
            raise ValueError("areas: содержит NaN/inf")
        if float(weights.min()) <= 0.0:
            raise ValueError(f"areas: площади должны быть > 0 "
                             f"(min={float(weights.min())})")

    b = _effective_seasonal_belts(lat, b_req)
    idx = belt_index(lat, b)
    wsums = np.bincount(idx, weights=weights, minlength=b)
    c_belt = (np.bincount(idx, weights=weights * np.where(water, c_ocean, c_land),
                          minlength=b) / wsums)
    d_f_belt = np.empty((12, b), dtype=float)
    for m in range(12):
        d_f_belt[m] = (np.bincount(idx, weights=weights * d_f[m],
                                  minlength=b) / wsums)

    dt_s = month_days * 86400.0
    d_h = d_wm2k * r * r
    dy = MERIDIAN_SCALE * math.pi * r / b
    k2 = (2.0 * np.pi * np.fft.rfftfreq(b, d=dy)) ** 2
    t_anom_belt = np.zeros((12, b), dtype=float)
    if np.allclose(c_belt, c_belt[0], rtol=1e-12, atol=0.0):
        # Постоянная C по поясам: ровно формула шага EBM в Фурье-пространстве.
        c_over_dt = float(c_belt[0]) / dt_s
        denom = c_over_dt + b_coeff + d_h * k2   # > 0 всегда
        t_hat = np.zeros(b // 2 + 1, dtype=np.complex128)
        for _cycle in range(cycles_i):
            for m in range(12):
                t_hat = (c_over_dt * t_hat + np.fft.rfft(d_f_belt[m])) / denom
                if _cycle == cycles_i - 1:
                    t_anom_belt[m] = np.fft.irfft(t_hat, n=b)
    else:
        # C_belt различается по поясам: тот же неявный шаг точно решается
        # линейной системой (FFT-оператор D + диагональ C_belt/dt + B).
        lap = _pseudo_spectral_laplacian(b, k2)
        # lap имеет собственные числа −k², поэтому знак перед D_h обратный.
        mat = np.diag(c_belt / dt_s + b_coeff) - d_h * lap
        t_prev = np.zeros(b, dtype=float)
        for _cycle in range(cycles_i):
            for m in range(12):
                t_prev = np.linalg.solve(
                    mat, (c_belt / dt_s) * t_prev + d_f_belt[m])
                if _cycle == cycles_i - 1:
                    t_anom_belt[m] = t_prev

    t_anom = t_anom_belt[:, idx]
    t_month = t_ann[None, :] + t_anom
    # При заданном D клэмп аномалии не применяется: амплитуду определяет D.
    # Остаётся абсолютный предохранитель нижнего слоя на t_month.
    t_month = np.clip(t_month, -SEASONAL_T_MONTH_ABS_LIMIT_C,
                      SEASONAL_T_MONTH_ABS_LIMIT_C)
    t_anom = t_month - t_ann[None, :]
    a_season = 0.5 * (np.max(t_month, axis=0) - np.min(t_month, axis=0))
    return {
        "t_month": np.asarray(t_month, dtype=float),
        "t_anomaly_month": np.asarray(t_anom, dtype=float),
        "a_season": np.asarray(a_season, dtype=float),
    }


def seasonal_energy_balance_mesh(mesh, t_annual, flux_month, alpha_month,
                                 is_water, *, c_ocean, c_land,
                                 transport_b_w_m2_k,
                                 transport_d_w_m2_k: float | None = None,
                                 month_days=365.25 / 12.0,
                                 cycles: int = 2,
                                 belts: int = DEFAULT_BELTS) -> dict:
    """Mesh-обёртка сезонной линейной надстройки EBM.

    Широты центров читаются `sampling.mesh_center_latlon(mesh)`, площади
    ячеек (`Cell.area_m2`) и радиус (`mesh.radius_m`) передаются в
    `seasonal_energy_balance_cells` только при заданном
    `transport_d_w_m2_k` (D-транспорт). Проверяет соответствие числа ячеек
    `N` и форм входов; возвращает тот же dict, что
    `seasonal_energy_balance_cells`.
    """
    from .sampling import mesh_center_latlon
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    lat, _lon = mesh_center_latlon(mesh)
    lat = np.asarray(lat, dtype=float)
    if lat.shape != (n,):
        raise ValueError(f"mesh: широты центров имеют форму {lat.shape}, ожидается ({n},)")
    # Базовая проверка форм входов относительно N меша (до вызова cells).
    t_arr = np.asarray(t_annual, dtype=float)
    if t_arr.shape != (n,):
        raise ValueError(f"t_annual: ожидается форма ({n},), получено {t_arr.shape}")
    flux = np.asarray(flux_month, dtype=float)
    if flux.shape != (12, n):
        raise ValueError(f"flux_month: ожидается форма (12, {n}), получено {flux.shape}")
    areas = None
    radius = EARTH_RADIUS_M
    if transport_d_w_m2_k is not None:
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
        radius = float(mesh.radius_m)
    return seasonal_energy_balance_cells(
        t_annual, flux_month, alpha_month, is_water, lat,
        c_ocean=c_ocean, c_land=c_land,
        transport_b_w_m2_k=transport_b_w_m2_k,
        transport_d_w_m2_k=transport_d_w_m2_k,
        month_days=month_days, cycles=cycles, belts=belts,
        areas=areas, radius=radius)
