"""Стадия SURFACE_CORRECTIONS (Спека Г §7.4): поправки температуры на высоту
и континентальность.

Формулы спеки:

```text
T_sfc = T − Γ · max(0, h)                       Γ = 6,5 K/км (влажно-адиабатический)
d_coast — расстояние до ближайшей воды (в ячейках, преобразуется в км)
f_c = min( 1 ; 0,25 + 0,75 · (d_coast / 1500 км)^0,7 )
A_season = A_ocean + (A_land − A_ocean) · f_c    A_ocean = 1,5 K ; A_land = 18 K
T_month = T_sfc + A_season · cos(2π(m − m0)/12)  со сдвигом фазы по полушарию
```

Океан сглаживает сезонность (теплоинерция), суша усиливает. Стадия —
чистая функция от входов (§8): никаких итераций до сходимости, случайных
чисел и времени процесса; расстояние до воды строится фиксированным числом
проходов.

## Зафиксированные решения [Г] (двусмысленности спеки)

1. **Метрика расстояний.** Сетка — равномерный тор (§7.3), поэтому шаг по
   долготе `dx = 2πa/nx`, по широте `dy = πa/ny` (географический меридиан;
   калибровка `√(2/3)·πa` из ebalance нужна только аналитике Лежандра, к
   расстоянию до берега отношения не имеет).
2. **Расстояние до воды — октаэдрическая метрика (chamfer 3×3) на торе.**
   Точное евклидово расстояние на сетке 720×360 стоит O(n²), итерации до
   сходимости запрещены (§8.4). Фиксированное число проходов
   `K = ceil(1500 км / min(dx, dy)) + 2`: за K проходов волна гарантирует
   достижимые 1500 км (дальше `f_c` насыщается и расстояние неразличимо).
   Отклонение октаэдрической метрики от евклидовой ≤ ~8 %, влияние на
   `f_c` ≤ ~5 %. Результат **обрезается на 1500 км**: при `d ≥ 1500 км`
   `f_c = 1` ровно, а выход стадии остаётся конечным (NaN-страж §8).
3. **Фаза месячного хода.** Месяцы нумеруются как в стадии INSOLATION:
   `m = 0` — сектор солнечной долготы `[0°, 30°)` от равноденствия, то
   есть солнцестояние лежит на границе месяца 3. Северное полушарие:
   максимум температуры отстаёт от солнцестояния примерно на месяц, поэтому
   `m0_north = 4`; южное — в противофазе: `m0_south = m0_north + 6 = 10`.
   Граница полушарий: строка широты ровно 0° относится к южному
   полушарию (на сетках с нечётным ny); на текущей сетке строка
   отсутствует. Спека фазу не уточняет («со сдвигом фазы по полушарию»),
   конвенция зафиксирована здесь и проверяется тестом.
4. **Единицы.** Высота `h` — метры (§5.1, `data-min-m`/`data-max-m`),
   поэтому Γ = 6,5 K/км = 6,5·10⁻³ K/м; отрицательные высоты (впадины,
   §5.1.2) поправки не получают: `max(0, h)`.
5. **Формула f_c применена ко всем ячейкам**, включая воду: у воды
   `d_coast = 0`, `f_c = 0,25` — прибрежная полоса получает четверть
   континентального влияния, как выписано в §7.4.
"""

from __future__ import annotations

from .common import hemisphere_sign

import math

import numpy as np

EARTH_RADIUS_M = 6.371e6     # эталонный радиус для тестов и входов [А]
LAPSE_K_PER_KM = 6.5         # Γ, K/км, влажно-адиабатический (§7.4) [Г]
LAPSE_K_PER_M = LAPSE_K_PER_KM * 1.0e-3
A_OCEAN_K = 1.5              # полуамплитуда сезонного хода над океаном [Г]
A_LAND_K = 18.0              # полуамплитуда сезонного хода над сушей [Г]
COAST_SCALE_KM = 1500.0      # масштаб континентальности (§7.4)
F_C_BASE = 0.25              # f_c на берегу (§7.4)
F_C_SPAN = 0.75              # вес (d/1500)^0,7 (§7.4)
F_C_EXP = 0.7                # показатель (§7.4)
MONTH_COUNT = 12
MONTH0_NORTH = 4.0           # месяц максимума в северном полушарии (решение 3)
MONTH0_SOUTH = 10.0          # противофаза южного полушария (решение 3)


def coast_distance_km(is_water: np.ndarray, dx_km: float, dy_km: float,
                      max_km: float = COAST_SCALE_KM) -> np.ndarray:
    """Расстояние до ближайшей воды, км, форма (ny, nx).

    Октаэдрическая метрика (chamfer 3×3) на торе: шаг по долготе `dx_km`,
    по широте `dy_km`, диагональ `hypot(dx, dy)`; заворот по обеим осям —
    через `np.roll`. Число проходов фиксировано (решение 2 [Г]): волна
    гарантированно покрывает `max_km`. Результат обрезается на `max_km` —
    дальше `f_c` насыщается и различие неразличимо.
    """
    water = np.asarray(is_water, dtype=bool)
    if water.ndim != 2:
        raise ValueError(f"is_water: ожидается поле (ny, nx), "
                         f"получено {water.shape}")
    if dx_km <= 0.0 or dy_km <= 0.0 or max_km <= 0.0:
        raise ValueError("шаги сетки и max_km должны быть положительными")
    dist = np.where(water, 0.0, np.inf)
    steps = int(math.ceil(max_km / min(dx_km, dy_km))) + 2
    diag_km = math.hypot(dx_km, dy_km)
    # (сдвиг ряда, сдвиг столбца, вес): 4 стороны и 4 диагонали.
    offsets = ((0, 1, dx_km), (0, -1, dx_km),
               (1, 0, dy_km), (-1, 0, dy_km),
               (1, 1, diag_km), (1, -1, diag_km),
               (-1, 1, diag_km), (-1, -1, diag_km))
    for _ in range(steps):
        for sj, si, weight in offsets:
            candidate = np.roll(dist, (-sj, -si), axis=(0, 1)) + weight
            dist = np.minimum(dist, candidate)
    return np.minimum(dist, max_km)


def seasonality_fraction(d_coast_km: float | np.ndarray) -> np.ndarray | float:
    """Доля континентальности f_c = min(1; 0,25 + 0,75·(d/1500)^0,7).

    Расстояние обрезается на 1500 км: при `d ≥ 1500 км` f_c = 1 ровно
    (насыщение формулы §7.4), значения выше вклада не дают.
    """
    d = np.minimum(np.asarray(d_coast_km, dtype=float), COAST_SCALE_KM)
    return np.minimum(1.0, F_C_BASE
                      + F_C_SPAN * (d / COAST_SCALE_KM) ** F_C_EXP)


def seasonal_amplitude_k(f_c: float | np.ndarray) -> np.ndarray | float:
    """Полуамплитуда сезонного хода A_season = A_ocean + (A_land − A_ocean)·f_c."""
    return A_OCEAN_K + (A_LAND_K - A_OCEAN_K) * np.asarray(f_c, dtype=float)


def monthly_temperatures(t_sfc: np.ndarray, a_season: np.ndarray,
                         lat_deg: np.ndarray) -> np.ndarray:
    """Месячные срезы T_month, °C, форма (12, ny, nx).

    `T_month = T_sfc + A_season·cos(2π(m − m0)/12)`; m0 — 4 в северном
    полушарии и 10 в южном (решение 3 [Г], см. докстринг модуля). Среднее
    по 12 месяцам равно T_sfc (ход симметричен), полуамплитуда равна
    A_season.
    """
    t = np.asarray(t_sfc, dtype=float)
    a = np.asarray(a_season, dtype=float)
    if t.ndim != 2 or a.shape != t.shape:
        raise ValueError(f"t_sfc/a_season: формы {t.shape} и {a.shape} "
                         f"должны совпадать и быть (ny, nx)")
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != (t.shape[0],):
        raise ValueError(f"lat_deg: форма {lat.shape} не совпадает с высотой "
                         f"сетки {t.shape[0]}")
    # D0-3: единая конвенция полушарий; lat==0 -> север (+1).
    m0 = np.where(hemisphere_sign(lat) >= 0.0, MONTH0_NORTH, MONTH0_SOUTH)
    months = np.arange(MONTH_COUNT)[:, None]
    phase = np.cos(2.0 * np.pi * (months - m0[None, :]) / MONTH_COUNT)
    out = t[None, :, :] + a[None, :, :] * phase[:, :, None]
    if not np.all(np.isfinite(out)):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return out


def surface_corrections(temperature_c: np.ndarray,
                        height_m: float | np.ndarray,
                        is_water: np.ndarray,
                        lat_deg: np.ndarray,
                        radius: float = EARTH_RADIUS_M) -> dict:
    """Стадия SURFACE_CORRECTIONS (§7.4): T_sfc, A_season и месячные срезы.

    Входы:
    - `temperature_c` — температура стадии ENERGY_BALANCE, °C, (ny, nx);
    - `height_m` — высота твёрдой поверхности, м (§5.1), скаляр или (ny, nx);
    - `is_water` — маска воды, bool, (ny, nx) или скаляр;
    - `lat_deg` — широты центров строк, (ny,);
    - `radius` — радиус планеты, м (метрика тора, решение 1 [Г]).

    Выход — словарь:
    - `t_sfc` — температура поверхности, °C, (ny, nx);
    - `a_season` — полуамплитуда сезонного хода, K, (ny, nx);
    - `f_c` — доля континентальности 0,25…1, (ny, nx);
    - `d_coast_km` — расстояние до ближайшей воды, км (обрезано на 1500);
    - `t_month` — месячные срезы, °C, (12, ny, nx).
    """
    t = np.asarray(temperature_c, dtype=float)
    if t.ndim != 2 or t.shape[0] < 2 or t.shape[1] < 2:
        raise ValueError(f"temperature_c: ожидается поле (ny, nx), "
                         f"получено {t.shape}")
    ny, nx = t.shape
    if not np.all(np.isfinite(t)):
        raise ValueError("temperature_c: содержит NaN/inf")
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full((ny, nx), float(h))
    if h.shape != (ny, nx):
        raise ValueError(f"height_m: форма {h.shape} не совпадает с сеткой "
                         f"({ny}, {nx})")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")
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
    if radius <= 0.0:
        raise ValueError(f"radius {radius} <= 0")

    dx_km = 2.0 * math.pi * radius / nx / 1000.0
    dy_km = math.pi * radius / ny / 1000.0
    d_coast = coast_distance_km(water, dx_km, dy_km, max_km=COAST_SCALE_KM)
    f_c = seasonality_fraction(d_coast)
    a_season = seasonal_amplitude_k(f_c)
    t_sfc = t - LAPSE_K_PER_M * np.maximum(h, 0.0)
    t_month = monthly_temperatures(t_sfc, a_season, lat)
    return {"t_sfc": t_sfc, "a_season": a_season, "f_c": f_c,
            "d_coast_km": d_coast, "t_month": t_month}
