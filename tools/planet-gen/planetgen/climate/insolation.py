"""Стадия INSOLATION (Спека Г §7.1): поток на верхней границе атмосферы.

Формулы спеки:

```text
S0    = stellarConstantWm2            (по умолчанию 1361 Вт/м²)
ε     = axisTiltDeg                   наклон оси
δ     = asin( sin ε · sin λs )        склонение, λs — орбитальная долгота
H0    = acos( clamp( −tan φ · tan δ, −1, 1 ) )   часовой угол восхода
S̄(φ)  = (S0 / π) · ( H0 · sin φ · sin δ + cos φ · cos δ · sin H0 )
```

Месяц — астрономический сектор 30° солнечной долготы от равноденствия,
конвенция `planetgen.temperature.CLIMATE_MONTHS` [А]; месячное среднее —
среднее по дням месяца, дни равномерны по сектору (по долготе, не по времени —
то же решение, что в `annual_insolation` [А]). Эксцентриситет модулирует
S0 → S0 / (1 − e·cos λs)². Приливный захват заменяет суточное среднее на
постоянную освещённость: S̄ = S0·max(0, cos(φ − φ0)·cos(λ − λ0)).

Все функции чистые: сетка (φ, λ) передаётся явно, глобального состояния нет,
случайные числа не используются (§8). Вычислительная проверка стадии —
годовая средняя по планете равна S0/4 с точностью 0,1 % (`§7.1`, `§10`);
она выполнена в `tests/test_climate_insolation.py`.

Значения без источника в спеке помечены [Г]:
- широта секторов месяцев — 12 равных секторов солнечной долготы, вес
  месяцев равный (у равных секторов круговой орбиты это точное время);
- `samples_per_month = 8` — число точек по дню внутри сектора;
- полюс и экватор при δ = 0°/90°: произведение −tan φ·tan δ может дать
  `inf·0 = NaN` в плавающей точке; NaN заменяется на 0, что даёт H0 = π/2 —
  половину суток освещения, математически верно для δ = 0.
"""

from __future__ import annotations

import numpy as np

S0_DEFAULT = 1361.0  # Вт/м², солнечная постоянная Земли [А]
MONTH_COUNT = 12
SECTOR_DEG = 30.0  # ширина астрономического месяца по солнечной долготе [А]
SAMPLES_PER_MONTH = 8  # точки по дню внутри сектора [Г]


def _daily_mean(lat_rad: np.ndarray, delta_rad: np.ndarray,
                flux: np.ndarray) -> np.ndarray:
    """Суточное среднее освещённости S̄(φ) по формуле §7.1.

    `lat_rad` и `delta_rad` транслируются друг в друга (numpy broadcast);
    `flux` — уже модулированный S0 (включая эксцентриситет).
    """
    cos_h0 = -np.tan(lat_rad) * np.tan(delta_rad)
    # Полюс при δ = 0: inf·0 = NaN; математический ответ H0 = π/2 → cos H0 = 0.
    cos_h0 = np.where(np.isnan(cos_h0), 0.0, cos_h0)
    cos_h0 = np.clip(cos_h0, -1.0, 1.0)
    h0 = np.arccos(cos_h0)
    return (flux / np.pi) * (h0 * np.sin(lat_rad) * np.sin(delta_rad)
                             + np.cos(lat_rad) * np.cos(delta_rad) * np.sin(h0))


def daily_mean_flux(lat_deg: float, solar_lon_deg: float, tilt_deg: float,
                    s0: float = S0_DEFAULT, ecc: float = 0.0) -> float:
    """Суточное среднее освещённости широты φ при солнечной долготе λs, Вт/м²."""
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    delta = np.arcsin(np.sin(np.radians(tilt_deg))
                      * np.sin(np.radians(solar_lon_deg)))
    flux = s0 / (1.0 - ecc * np.cos(np.radians(solar_lon_deg))) ** 2
    result = _daily_mean(lat, delta, np.asarray(flux, dtype=float))
    return float(result)


def monthly_mean_flux(lat_deg: np.ndarray, tilt_deg: float,
                      s0: float = S0_DEFAULT, ecc: float = 0.0,
                      samples_per_month: int = SAMPLES_PER_MONTH) -> np.ndarray:
    """Месячное среднее освещённости по широтам, форма (12, ny).

    Месяц m — сектор солнечной долготы [m·30°, (m+1)·30°) от равноденствия;
    среднее по `samples_per_month` равным точкам внутри сектора.
    Зонально: от долготы не зависит (долгота входит только в приливный захват).
    """
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    obl = np.sin(np.radians(tilt_deg))
    lon_edges = np.radians(np.arange(MONTH_COUNT + 1) * SECTOR_DEG)
    out = np.empty((MONTH_COUNT, lat.size), dtype=float)
    for m in range(MONTH_COUNT):
        lon = lon_edges[m] + (lon_edges[m + 1] - lon_edges[m]) * (
            (np.arange(samples_per_month) + 0.5) / samples_per_month)
        delta = np.arcsin(obl * np.sin(lon))
        flux = s0 / (1.0 - ecc * np.cos(lon)) ** 2
        # Трансляция (ny,) × (k,) → (k, ny), среднее по точкам месяца.
        out[m] = _daily_mean(lat[None, :], delta[:, None], flux[:, None]).mean(axis=0)
    return out


def annual_mean_flux(lat_deg: np.ndarray, tilt_deg: float,
                     s0: float = S0_DEFAULT, ecc: float = 0.0) -> np.ndarray:
    """Годовое среднее освещённости по широтам, форма (ny,).

    Сектора месяцев равны, поэтому годовое среднее — среднее 12 месячных.
    """
    return monthly_mean_flux(lat_deg, tilt_deg, s0, ecc).mean(axis=0)


def monthly_grid(lat_deg: np.ndarray, lon_deg: np.ndarray, tilt_deg: float,
                 s0: float = S0_DEFAULT, ecc: float = 0.0) -> np.ndarray:
    """Месячная инсоляция на полной сетке, форма (12, ny, nx).

    Вне приливного захвата инсоляция зональна: транслируем (12, ny) по долготе.
    """
    zonal = monthly_mean_flux(lat_deg, tilt_deg, s0, ecc)
    return np.broadcast_to(zonal[:, :, None], (MONTH_COUNT, len(lat_deg),
                                              len(lon_deg))).copy()


def tidal_locked_grid(lat_deg: np.ndarray, lon_deg: np.ndarray,
                      phi0_deg: float, lam0_deg: float,
                      s0: float = S0_DEFAULT) -> np.ndarray:
    """Освещённость при приливном захвате, форма (ny, nx).

    Формула §7.1: S̄ = S0·max(0, cos(φ − φ0)·cos(λ − λ0)), подсветила (φ0, λ0).
    """
    phi = np.radians(np.asarray(lat_deg, dtype=float))[:, None]
    lam = np.radians(np.asarray(lon_deg, dtype=float))[None, :]
    cos_dphi = np.cos(phi - np.radians(phi0_deg))
    cos_dlam = np.cos(lam - np.radians(lam0_deg))
    return s0 * np.maximum(0.0, cos_dphi * cos_dlam)


def area_mean_zonal(zonal: np.ndarray, lat_deg: np.ndarray) -> float:
    """Средневзвешенная по площади средняя зонального поля (вес cos φ)."""
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    weights = np.cos(lat)
    total = float(weights.sum())
    if total <= 0.0:
        raise ValueError("сумма весов cos φ равна нулю: сетка широт вырождена")
    return float((np.asarray(zonal, dtype=float) * weights).sum() / total)


def area_mean_grid(grid: np.ndarray, lat_deg: np.ndarray) -> float:
    """Средневзвешенная по площади средняя полного поля (ny, nx)."""
    grid2d = np.asarray(grid, dtype=float)
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    weights = np.repeat(np.cos(lat)[:, None], grid2d.shape[1], axis=1)
    total = float(weights.sum())
    if total <= 0.0:
        raise ValueError("сумма весов cos φ равна нулю: сетка широт вырождена")
    return float((grid2d * weights).sum() / total)
