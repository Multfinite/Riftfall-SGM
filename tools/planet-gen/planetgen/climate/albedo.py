"""Стадия ALBEDO (Спека Г §7.2): альбедо поверхности с ледяной обратной связью.

Константы спеки:

```text
α_ocean = 0.06 ; α_ice = 0.62 ; α_land = 0.10…0.30 (по биому, по умолчанию 0.16)
α_ice   включается при T < −2 °C (морской лёд) и при T < 0 °C на суше
α_eff   = α_sfc · (1 − c) + 0,50 · c        c — облачность 0…1 из прошлой итерации
```

На первой итерации конвейера c = 0,5 (`DEFAULT_CLOUDINESS`, §7.2 [А]).

Обратная связь «лёд — альбедо» — **не ступенькой** (ступенька даёт гистерезис
и множественные равновесия, Budyko/Sellers): переход — сигмоида вокруг порога
T_f шириной `ICE_SIGMA_K` = 2,5 K, плюс сглаживание α по 3×3 перед подстановкой
в энергобаланс. Решение о смысле «ширины 2,5 K» [Г, зафиксировано]: 2,5 K —
масштабный параметр σ сигмоиды w = 1/(1 + exp((T − T_f)/σ)); при ±σ от порога
вес льда отклоняется на долю e⁻¹, полный переход занимает ≈ ±3σ = ±7,5 K.

Зафиксированное решение [А]: сглаживание α_sfc 3×3 выполняется ДО смешения
с облачностью (спека §7.2 допускает оба порядка; выбор зафиксирован
для воспроизводимости).

Все функции чистые: поля передаются явно, глобального состояния нет,
случайные числа не используются (§8). Сглаживание 3×3 замкнуто по долготе
(мир — тор по x, P-0016) и повторяет крайние строки по широте.
"""

from __future__ import annotations

import numpy as np

ALBEDO_OCEAN = 0.06
ALBEDO_ICE = 0.62
ALBEDO_LAND_DEFAULT = 0.16  # дефолт суши; по биому — 0.10…0.30 (§7.2)
ALBEDO_LAND_MIN = 0.10      # границы биомного диапазона — для проверки входа
ALBEDO_LAND_MAX = 0.30
ICE_SIGMA_K = 2.5           # ширина сигмоиды перехода льда [А спеки, см. docstring]
SEA_ICE_THRESHOLD_C = -2.0  # морской лёд
LAND_ICE_THRESHOLD_C = 0.0  # континентальный лёд
CLOUD_ALBEDO = 0.50         # альбедо облачности в формуле α_eff
DEFAULT_CLOUDINESS = 0.5    # облачность первой итерации конвейера [А]


def ice_weight(temperature_c: np.ndarray, is_water: np.ndarray) -> np.ndarray:
    """Вес льда 0…1: сигмоида вокруг порога T_f (море −2 °C, суша 0 °C).

    w(T) = 1 / (1 + exp((T − T_f)/σ)); w(T_f) = 0,5, отклонение ±σ — на e⁻¹.
    """
    temps = np.asarray(temperature_c, dtype=float)
    water = np.asarray(is_water, dtype=bool)
    threshold = np.where(water, SEA_ICE_THRESHOLD_C, LAND_ICE_THRESHOLD_C)
    return 1.0 / (1.0 + np.exp((temps - threshold) / ICE_SIGMA_K))


def surface_albedo(temperature_c: np.ndarray, is_water: np.ndarray,
                   land_albedo: float | np.ndarray = ALBEDO_LAND_DEFAULT,
                   ocean_albedo: float = ALBEDO_OCEAN,
                   ice_albedo: float = ALBEDO_ICE) -> np.ndarray:
    """Альбедо поверхности alpha_sfc: вода или суша/лёд — сигмоида.

    `land_albedo` — скаляр (дефолт 0.16) или поле той же формы.
    `ocean_albedo`/`ice_albedo` — конфигурируемые (D0-1).
    """
    temps = np.asarray(temperature_c, dtype=float)
    water = np.asarray(is_water, dtype=bool)
    if isinstance(land_albedo, (int, float)):
        land = float(land_albedo)
        if not 0.0 <= land <= 1.0:
            raise ValueError(f"land_albedo {land} вне [0, 1]")
        base = np.where(water, float(ocean_albedo), land)
    else:
        land = np.asarray(land_albedo, dtype=float)
        if land.shape != temps.shape:
            raise ValueError(f"Форма land_albedo {land.shape} не совпадает "
                             f"с формой температуры {temps.shape}")
        base = np.where(water, float(ocean_albedo), land)
    w = ice_weight(temps, water)
    return base + (float(ice_albedo) - base) * w


def effective_albedo(alpha_surface: np.ndarray,
                     cloudiness: float | np.ndarray = DEFAULT_CLOUDINESS
                     ) -> np.ndarray:
    """Эффективное альбедо с облачностью: α_eff = α_sfc·(1 − c) + 0,50·c.

    `cloudiness` — скаляр 0…1 или поле той же формы.
    """
    alpha = np.asarray(alpha_surface, dtype=float)
    cloud = np.asarray(cloudiness, dtype=float)
    return alpha * (1.0 - cloud) + CLOUD_ALBEDO * cloud


def smooth3x3(field: np.ndarray) -> np.ndarray:
    """Сглаживание поля средним по окну 3×3.

    Замкнуто по долготе (заворот x, тор P-0016); по широте крайние строки
    повторяются (нет ячеек за полюсом). Чистая функция, без изменений входа.
    """
    f = np.asarray(field, dtype=float)
    cols = np.concatenate((f[:, -1:], f, f[:, :1]), axis=1)
    rows = np.concatenate((cols[:1], cols, cols[-1:]), axis=0)
    out = np.zeros_like(f)
    for dj in (-1, 0, 1):
        for di in (-1, 0, 1):
            out += rows[1 + dj: 1 + dj + f.shape[0],
                        1 + di: 1 + di + f.shape[1]]
    return out / 9.0


def albedo_grid(temperature_c: np.ndarray, is_water: np.ndarray,
                land_albedo: float | np.ndarray = ALBEDO_LAND_DEFAULT,
                cloudiness: float | np.ndarray = DEFAULT_CLOUDINESS,
                smooth: bool = True,
                ocean_albedo: float = ALBEDO_OCEAN,
                ice_albedo: float = ALBEDO_ICE) -> np.ndarray:
    """Полная стадия ALBEDO: α_eff для энергобаланса (§7.2).

    Порядок спеки: α_sfc (сигмоида льда) → сглаживание 3×3 → α_eff с
    облачностью прошлой итерации (первая — 0,5).
    """
    alpha = surface_albedo(temperature_c, is_water, land_albedo,
                           ocean_albedo=ocean_albedo, ice_albedo=ice_albedo)
    if smooth:
        alpha = smooth3x3(alpha)
    return effective_albedo(alpha, cloudiness)
