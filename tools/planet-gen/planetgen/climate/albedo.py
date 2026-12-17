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

## Ячеечный режим (полигональная сетка, T04)

`surface_albedo`/`effective_albedo`/`ice_weight` элементно работают с любой
формой, включая поля по ячейкам `(N,)`. Для меша добавлены:
- `smooth_cells(field, neighbors)` — сглаживание по замкнутой окрестности
  графа (ячейка + её соседи, равные веса; аналог 3×3 на растре, без
  привязки к регулярной сетке);
- `albedo_cells(temperature_c, is_water, ..., neighbors=...)` — стадия ALBEDO
  по ячейкам `(N,)`: сигмоида льда → сглаживание по графу (если `smooth`) →
  `α_eff` с облачностью;
- `albedo_mesh(mesh, temperature_c, is_water, ...)` — явный mesh-режим:
  соседи берутся из `Cell.neighbors` меша, геометрия меша не меняется.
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
                   ice_albedo: float = ALBEDO_ICE,
                   *, ice_fraction: np.ndarray | None = None) -> np.ndarray:
    """Альбедо поверхности alpha_sfc: вода или суша/лёд — сигмоида.

    `land_albedo` — скаляр (дефолт 0.16) или поле той же формы.
    `ocean_albedo`/`ice_albedo` — конфигурируемые (D0-1).
    `ice_fraction` — необязательная доля морского льда (0…1) той же формы.
    Если задана, для водных ячеек используется она (clip к [0, 1]) вместо
    температурной сигмоиды; для суши сохраняется прежняя T-сигмоида.
    Если None — поведение 1:1 как раньше.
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
    if ice_fraction is not None:
        ice = np.asarray(ice_fraction, dtype=float)
        if ice.shape != temps.shape:
            raise ValueError(f"Форма ice_fraction {ice.shape} не совпадает "
                             f"с формой температуры {temps.shape}")
        if not np.all(np.isfinite(ice)):
            raise ValueError("ice_fraction: содержит NaN/inf")
        ice = np.clip(ice, 0.0, 1.0)
        w = np.where(water, ice, w)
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


def smooth_cells(field: np.ndarray, neighbors: np.ndarray | list) -> np.ndarray:
    """Сглаживание поля по ячейкам (N,) по замкнутой окрестности графа.

    Для ячейки `i` — среднее `field[i]` и `field[j]` по всем `j` из
    `neighbors[i]` (равные веса; замкнутая окрестность `self + соседи` —
    аналог 3×3 на растре). `neighbors` — последовательность длины `N`,
    каждый элемент — последовательность индексов соседей `0..N−1` без
    собственного `i` и без дублей. Чистая функция, вход не изменяется.
    """
    f = np.asarray(field, dtype=float)
    if f.ndim != 1:
        raise ValueError(f"field: ожидается поле по ячейкам (N,), "
                         f"получено {f.shape}")
    n = int(f.shape[0])
    if n == 0:
        raise ValueError("field: пустой массив ячеек")
    if not np.all(np.isfinite(f)):
        raise ValueError("field: содержит NaN/inf")
    try:
        nbr_rows = list(neighbors)
    except TypeError as exc:
        raise ValueError("neighbors: ожидается последовательность длины N") from exc
    if len(nbr_rows) != n:
        raise ValueError(f"neighbors: длина {len(nbr_rows)} != числа ячеек {n}")
    out = np.empty(n, dtype=float)
    for i in range(n):
        total = float(f[i])
        count = 1
        seen: set[int] = set()
        try:
            row = list(nbr_rows[i])
        except TypeError as exc:
            raise ValueError(f"neighbors[{i}]: ожидается список индексов") from exc
        for raw in row:
            try:
                j = int(raw)
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    f"neighbors[{i}]: индекс {raw!r} не целый") from exc
            if j != raw or j < 0 or j >= n:
                raise ValueError(
                    f"neighbors[{i}]: индекс {raw!r} вне [0, {n - 1}]")
            if j == i:
                raise ValueError(f"neighbors[{i}]: содержит собственный id {i}")
            if j in seen:
                raise ValueError(f"neighbors[{i}]: дубль соседа {j}")
            seen.add(j)
            total += float(f[j])
            count += 1
        out[i] = total / count
    if not np.all(np.isfinite(out)):
        raise ValueError("smooth_cells: результат содержит NaN/inf")
    return out


def albedo_cells(temperature_c: np.ndarray, is_water: np.ndarray,
                 *, land_albedo: float | np.ndarray = ALBEDO_LAND_DEFAULT,
                 cloudiness: float | np.ndarray = DEFAULT_CLOUDINESS,
                 smooth: bool = True,
                 neighbors: np.ndarray | list | None = None,
                 ocean_albedo: float = ALBEDO_OCEAN,
                 ice_albedo: float = ALBEDO_ICE,
                 ice_fraction: np.ndarray | None = None) -> np.ndarray:
    """Стадия ALBEDO по ячейкам `(N,)`: α_eff для энергобаланса (§7.2).

    Порядок спеки тот же: `surface_albedo` (сигмоида льда; `land_albedo` —
    скаляр или поле `(N,)`) → сглаживание по графу `smooth_cells` при
    `smooth=True` (тогда `neighbors` обязательны) → `effective_albedo` с
    облачностью (скаляр 0…1 или поле `(N,)`).
    `ice_fraction` — необязательная доля морского льда (0…1) на воде, `(N,)`.
    """
    temps = np.asarray(temperature_c, dtype=float)
    if temps.ndim != 1:
        raise ValueError(f"temperature_c: ожидается поле по ячейкам (N,), "
                         f"получено {temps.shape}")
    if temps.size == 0:
        raise ValueError("temperature_c: пустой массив ячеек")
    if not np.all(np.isfinite(temps)):
        raise ValueError("temperature_c: содержит NaN/inf")
    water = np.asarray(is_water, dtype=bool)
    if water.shape != temps.shape:
        raise ValueError(f"is_water: форма {water.shape} не совпадает с "
                         f"полем температуры {temps.shape}")
    cloud = np.asarray(cloudiness, dtype=float)
    if cloud.ndim > 0 and cloud.shape != temps.shape:
        raise ValueError(f"cloudiness: форма {cloud.shape} не совпадает с "
                         f"полем температуры {temps.shape}")
    if not np.all(np.isfinite(cloud)):
        raise ValueError("cloudiness: содержит NaN/inf")
    if float(cloud.min()) < 0.0 or float(cloud.max()) > 1.0:
        raise ValueError(f"cloudiness вне [0, 1]: "
                         f"[{float(cloud.min())}, {float(cloud.max())}]")
    alpha = surface_albedo(temps, water, land_albedo,
                           ocean_albedo=ocean_albedo, ice_albedo=ice_albedo,
                           ice_fraction=ice_fraction)
    if smooth:
        if neighbors is None:
            raise ValueError("albedo_cells: smooth=True требует neighbors "
                             "(или используйте albedo_mesh)")
        alpha = smooth_cells(alpha, neighbors)
    out = effective_albedo(alpha, cloud)
    if not np.all(np.isfinite(out)):
        raise ValueError("albedo_cells: результат содержит NaN/inf")
    return np.asarray(out, dtype=float)


def albedo_mesh(mesh, temperature_c: np.ndarray, is_water: np.ndarray,
                *, land_albedo: float | np.ndarray = ALBEDO_LAND_DEFAULT,
                cloudiness: float | np.ndarray = DEFAULT_CLOUDINESS,
                smooth: bool = True,
                ocean_albedo: float = ALBEDO_OCEAN,
                ice_albedo: float = ALBEDO_ICE,
                ice_fraction: np.ndarray | None = None) -> np.ndarray:
    """Явный mesh-режим ALBEDO: поля ячеек `(N,)` → `α_eff` `(N,)`.

    Соседи для сглаживания читаются из `Cell.neighbors` меша; геометрия
    меша не изменяется.
    `ice_fraction` — необязательная доля морского льда (0…1) на воде, `(N,)`.
    """
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    temps = np.asarray(temperature_c, dtype=float)
    water = np.asarray(is_water, dtype=bool)
    if temps.ndim != 1 or temps.shape[0] != n:
        raise ValueError(f"temperature_c: ожидается форма ({n},), "
                         f"получено {temps.shape}")
    if water.shape != (n,):
        raise ValueError(f"is_water: ожидается форма ({n},), "
                         f"получено {water.shape}")
    neighbors = [list(cell.neighbors) for cell in cells] if smooth else None
    return albedo_cells(temps, water, land_albedo=land_albedo,
                        cloudiness=cloudiness, smooth=smooth,
                        neighbors=neighbors, ocean_albedo=ocean_albedo,
                        ice_albedo=ice_albedo, ice_fraction=ice_fraction)


def albedo_grid(temperature_c: np.ndarray, is_water: np.ndarray,
                land_albedo: float | np.ndarray = ALBEDO_LAND_DEFAULT,
                cloudiness: float | np.ndarray = DEFAULT_CLOUDINESS,
                smooth: bool = True,
                ocean_albedo: float = ALBEDO_OCEAN,
                ice_albedo: float = ALBEDO_ICE,
                *, ice_fraction: np.ndarray | None = None) -> np.ndarray:
    """Полная стадия ALBEDO: α_eff для энергобаланса (§7.2).

    Порядок спеки: α_sfc (сигмоида льда) → сглаживание 3×3 → α_eff с
    облачностью прошлой итерации (первая — 0,5).
    `ice_fraction` — необязательная доля морского льда (0…1) на воде.
    """
    alpha = surface_albedo(temperature_c, is_water, land_albedo,
                           ocean_albedo=ocean_albedo, ice_albedo=ice_albedo,
                           ice_fraction=ice_fraction)
    if smooth:
        alpha = smooth3x3(alpha)
    return effective_albedo(alpha, cloudiness)
