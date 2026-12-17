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

## Ячеечный режим на полигональной сетке (T04)

Для полигонального меша (`Mesh`) стадия SURFACE_CORRECTIONS работает по
полям ячеек `(N,)`:
- `coast_distance_cells(is_water, edges_ab, edge_length_m, max_km=...)` —
  расстояние до ближайшей воды, км, по графу меша: многократный источник —
  ячейки воды (`d = 0`), затем детерминированный Дейкстра по рёбрам графа с
  весами `Edge.length_m` (расстояние центров по большой окружности, м);
  результат обрезается на `max_km = 1500 км` (как у растрового chamfer);
  нет воды/путь длиннее — `1500 км`; ячейки без пути — `max_km`;
- `monthly_temperatures_cells(t_sfc, a_season, lat_deg)` — месячные срезы
  `(12, N)` с той же конвенцией фазы (север/юг по `hemisphere_sign(lat)`);
- `surface_corrections_cells(...)` и `surface_corrections_mesh(mesh, ...)` —
  полная стадия (T_sfc = T − Γ·max(0, h), f_c, A_season, t_month) по ячейкам
  или явному мешу (широты центров — `sampling.mesh_center_latlon`, рёбра —
  `Mesh.edges`); радиус/метрика тора не нужны — длины рёбер уже в метрах.
Зависимости — stdlib (`heapq`) + numpy. Геометрия меша и входы не изменяются.
"""

from __future__ import annotations

from .common import hemisphere_sign

import math
import heapq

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


# ── ячеечный/mesh-режим (полигональная сетка, T04) ────────────────────────
def coast_distance_cells(is_water: np.ndarray, edges_ab: np.ndarray,
                         edge_length_m: np.ndarray, *,
                         max_km: float = COAST_SCALE_KM) -> np.ndarray:
    """Расстояние до ближайшей воды по графу меша, км, форма `(N,)`.

    Вход: `is_water` — булева маска воды `(N,)`; `edges_ab` — рёбра графа
    `(E, 2)` целые (`a`, `b` — индексы ячеек `0..N−1`, `a != b`);
    `edge_length_m` — длины рёбер (расстояние центров по большой окружности),
    м, `(E,)`, > 0. Вода — источники `d = 0`; расстояния — кратчайший путь по
    рёбрам (Дейкстра с `heapq`), детерминированный; результат обрезается на
    `max_km` (по умолчанию 1500 км): нет воды или путь длиннее → `max_km`.
    """
    water = np.asarray(is_water, dtype=bool)
    if water.ndim != 1:
        raise ValueError(f"is_water: ожидается поле (N,), получено {water.shape}")
    n = int(water.size)
    if n == 0:
        raise ValueError("is_water: пустой массив ячеек")
    if not (np.isfinite(max_km) and float(max_km) > 0.0):
        raise ValueError(f"max_km {max_km} должен быть конечным > 0")

    edges = np.asarray(edges_ab)
    if edges.size == 0:
        edges = np.zeros((0, 2), dtype=np.int64)
    if edges.ndim != 2 or edges.shape[1] != 2:
        raise ValueError(f"edges_ab: ожидается форма (E, 2), получено "
                         f"{edges.shape}")
    e_count = int(edges.shape[0])
    if e_count > 0 and not np.issubdtype(edges.dtype, np.integer):
        raise ValueError(f"edges_ab: ожидается целочисленный dtype, "
                         f"получено {edges.dtype}")
    lens = np.asarray(edge_length_m, dtype=float)
    if lens.ndim != 1 or lens.shape[0] != e_count:
        raise ValueError(f"edge_length_m: ожидается форма ({e_count},), "
                         f"получено {lens.shape}")
    if not np.all(np.isfinite(lens)):
        raise ValueError("edge_length_m: содержит NaN/inf")
    if e_count and float(lens.min()) <= 0.0:
        raise ValueError(f"edge_length_m: длины должны быть > 0 "
                         f"(min={float(lens.min())})")

    adj: list[list[tuple[int, float]]] = [[] for _ in range(n)]
    if e_count:
        aa = edges[:, 0].astype(np.int64, copy=False)
        bb = edges[:, 1].astype(np.int64, copy=False)
        if int(aa.min()) < 0 or int(bb.min()) < 0 \
                or int(aa.max()) >= n or int(bb.max()) >= n:
            raise ValueError(f"edges_ab: индексы ячеек вне [0, {n - 1}]")
        if np.any(aa == bb):
            raise ValueError("edges_ab: ребро-петля (a == b) не допускается")
        for a_i, b_i, l_i in zip(aa.tolist(), bb.tolist(), lens.tolist()):
            adj[a_i].append((b_i, float(l_i)))
            adj[b_i].append((a_i, float(l_i)))

    limit_m = float(max_km) * 1000.0
    dist = np.full(n, np.inf, dtype=float)
    heap: list[tuple[float, int]] = []
    for i in np.nonzero(water)[0].tolist():
        dist[i] = 0.0
        heap.append((0.0, i))
    heapq.heapify(heap)
    while heap:
        d_u, u = heapq.heappop(heap)
        if d_u > dist[u]:
            continue
        if d_u > limit_m:
            break
        for v, w in adj[u]:
            nd = d_u + w
            if nd <= limit_m and nd < dist[v]:
                dist[v] = nd
                heapq.heappush(heap, (nd, v))

    dist_km = np.minimum(dist / 1000.0, float(max_km))
    dist_km = np.where(np.isfinite(dist_km), dist_km, float(max_km))
    return np.asarray(dist_km, dtype=float)


def _mesh_edges_arrays(mesh, n_cells: int) -> tuple[np.ndarray, np.ndarray]:
    """Рёбра `Mesh` → (`edges_ab (E,2) int64`, `length_m (E,) float64`)."""
    edges = getattr(mesh, "edges", None)
    if edges is None:
        raise ValueError("mesh: отсутствует атрибут edges")
    edges = list(edges)
    e_count = len(edges)
    ab = np.empty((e_count, 2), dtype=np.int64)
    lens = np.empty(e_count, dtype=float)
    for i, e in enumerate(edges):
        try:
            a = int(e.a)
            b = int(e.b)
            length_m = float(e.length_m)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"mesh.edges[{i}]: некорректные a/b/length_m") from exc
        if not (0 <= a < n_cells and 0 <= b < n_cells):
            raise ValueError(f"mesh.edges[{i}]: индексы ({a}, {b}) вне "
                             f"[0, {n_cells - 1}]")
        ab[i, 0] = a
        ab[i, 1] = b
        lens[i] = length_m
    return ab, lens


def coast_distance_mesh(mesh, is_water: np.ndarray, *,
                        max_km: float = COAST_SCALE_KM) -> np.ndarray:
    """Явный mesh-режим: расстояние до воды по `Mesh.edges`, км, `(N,)`.

    Рёбра и длины берутся из `Mesh.edges` (`a`, `b`, `length_m`); широты не
    нужны. Геометрия меша не изменяется.
    """
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    water = np.asarray(is_water, dtype=bool)
    if water.shape != (n,):
        raise ValueError(f"is_water: ожидается форма ({n},), получено "
                         f"{water.shape}")
    ab, lens = _mesh_edges_arrays(mesh, n)
    return coast_distance_cells(water, ab, lens, max_km=max_km)


def monthly_temperatures_cells(t_sfc: np.ndarray, a_season: np.ndarray,
                               lat_deg: np.ndarray) -> np.ndarray:
    """Месячные срезы T_month по ячейкам, °C, форма `(12, N)`.

    `T_month = T_sfc + A_season·cos(2π(m − m0)/12)`; `m0 = 4` в северном
    полушарии и `10` в южном (решение 3 [Г], `hemisphere_sign`: lat == 0 →
    север). Среднее 12 месяцев равно `T_sfc`, полуамплитуда — `A_season`.
    """
    t = np.asarray(t_sfc, dtype=float)
    a = np.asarray(a_season, dtype=float)
    lat = np.asarray(lat_deg, dtype=float)
    if t.ndim != 1 or t.size == 0:
        raise ValueError(f"t_sfc: ожидается поле по ячейкам (N,), получено "
                         f"{t.shape}")
    if a.shape != t.shape:
        raise ValueError(f"t_sfc/a_season: формы {t.shape} и {a.shape} "
                         f"должны совпадать")
    if lat.shape != t.shape:
        raise ValueError(f"lat_deg: форма {lat.shape} не совпадает с полем "
                         f"ячеек {t.shape}")
    if not (np.all(np.isfinite(t)) and np.all(np.isfinite(a))
            and np.all(np.isfinite(lat))):
        raise ValueError("t_sfc/a_season/lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    m0 = np.where(hemisphere_sign(lat) >= 0.0, MONTH0_NORTH, MONTH0_SOUTH)
    months = np.arange(MONTH_COUNT)[:, None]
    phase = np.cos(2.0 * np.pi * (months - m0[None, :]) / MONTH_COUNT)
    out = t[None, :] + a[None, :] * phase
    if not np.all(np.isfinite(out)):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return out


def _cell_field(value, n: int, name: str) -> np.ndarray:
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


def _cell_water(value, n: int, name: str = "is_water") -> np.ndarray:
    """Скаляр или поле `(N,)` → `bool (N,)`."""
    arr = np.asarray(value, dtype=bool)
    if arr.ndim == 0:
        arr = np.full(n, bool(arr), dtype=bool)
    if arr.shape != (n,):
        raise ValueError(f"{name}: ожидается форма ({n},) или скаляр, "
                         f"получено {arr.shape}")
    return arr


def surface_corrections_cells(temperature_c: np.ndarray,
                              height_m: float | np.ndarray,
                              is_water: np.ndarray,
                              lat_deg: np.ndarray, *,
                              d_coast_km: np.ndarray | None = None,
                              edges_ab: np.ndarray | None = None,
                              edge_length_m: np.ndarray | None = None,
                              max_km: float = COAST_SCALE_KM) -> dict:
    """Стадия SURFACE_CORRECTIONS по ячейкам `(N,)`: T_sfc, A_season, t_month.

    Входы:
    - `temperature_c` — T стадии ENERGY_BALANCE, °C, `(N,)`;
    - `height_m` — высота, м, скаляр или `(N,)`;
    - `is_water` — маска воды, bool, скаляр или `(N,)`;
    - `lat_deg` — широты центров ячеек, градусы `(N,)`, `[−90, 90]`;
    - `d_coast_km` — готовое расстояние до воды, км, `(N,)` (опционально);
      иначе задаются `edges_ab`/`edge_length_m` графа меша для
      `coast_distance_cells`;
    - `max_km` — обрезка расстояния (по умолчанию 1500 км).

    Выход — словарь как у растровой `surface_corrections`:
    `t_sfc (N,)`, `a_season (N,)`, `f_c (N,)`, `d_coast_km (N,)`,
    `t_month (12, N)`.
    """
    t = np.asarray(temperature_c, dtype=float)
    if t.ndim != 1 or t.size == 0:
        raise ValueError(f"temperature_c: ожидается поле (N,), получено {t.shape}")
    if not np.all(np.isfinite(t)):
        raise ValueError("temperature_c: содержит NaN/inf")
    n = int(t.size)
    h = _cell_field(height_m, n, "height_m")
    water = _cell_water(is_water, n)
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != (n,):
        raise ValueError(f"lat_deg: ожидается форма ({n},), получено {lat.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    if not (np.isfinite(max_km) and float(max_km) > 0.0):
        raise ValueError(f"max_km {max_km} должен быть конечным > 0")

    if d_coast_km is not None:
        d_coast = np.asarray(d_coast_km, dtype=float)
        if d_coast.shape != (n,):
            raise ValueError(f"d_coast_km: ожидается форма ({n},), получено "
                             f"{d_coast.shape}")
        if not np.all(np.isfinite(d_coast)):
            raise ValueError("d_coast_km: содержит NaN/inf")
        if float(d_coast.min()) < 0.0:
            raise ValueError(f"d_coast_km: отрицательное расстояние "
                             f"{float(d_coast.min())}")
        d_coast = np.minimum(d_coast, float(max_km))
    elif edges_ab is not None and edge_length_m is not None:
        d_coast = coast_distance_cells(water, edges_ab, edge_length_m,
                                       max_km=max_km)
    else:
        raise ValueError("surface_corrections_cells: нужно задать d_coast_km "
                         "либо edges_ab и edge_length_m")

    f_c = seasonality_fraction(d_coast)
    a_season = seasonal_amplitude_k(f_c)
    t_sfc = t - LAPSE_K_PER_M * np.maximum(h, 0.0)
    t_month = monthly_temperatures_cells(t_sfc, a_season, lat)
    out = {"t_sfc": t_sfc, "a_season": a_season, "f_c": f_c,
           "d_coast_km": d_coast, "t_month": t_month}
    if not all(np.all(np.isfinite(v)) for v in out.values()):
        raise ValueError("surface_corrections_cells: результат содержит NaN/inf")
    return out


def surface_corrections_mesh(mesh, temperature_c: np.ndarray,
                             height_m: float | np.ndarray,
                             is_water: np.ndarray, *,
                             d_coast_km: np.ndarray | None = None,
                             max_km: float = COAST_SCALE_KM) -> dict:
    """Явный mesh-режим SURFACE_CORRECTIONS: поля ячеек `Mesh` → °C.

    Широты центров читаются `sampling.mesh_center_latlon`; если `d_coast_km`
    не задано, расстояние до воды считается по графу `Mesh.edges`
    (`coast_distance_mesh`). Иначе передаются готовые км `(N,)`. Геометрия
    меша и входные поля не изменяются.
    """
    from .sampling import mesh_center_latlon
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    lat, _lon = mesh_center_latlon(mesh)
    if d_coast_km is not None:
        return surface_corrections_cells(
            temperature_c, height_m, is_water, lat, d_coast_km=d_coast_km,
            max_km=max_km)
    ab, lens = _mesh_edges_arrays(mesh, n)
    return surface_corrections_cells(
        temperature_c, height_m, is_water, lat, edges_ab=ab,
        edge_length_m=lens, max_km=max_km)


# ── сезонная поверхность без эвристики f_c/m0 (P7) ────────────────────────
# T_month приходит из EBM/орбиты; здесь только поправка на высоту и
# диагностика a_season = (max_m T_month − min_m T_month)/2.
def surface_corrections_monthly_cells(t_annual, t_month, height_m, *,
                                     lapse_k_per_km: float = 6.5) -> dict:
    """Поправка сезонной поверхности по ячейкам `(N,)`.

    Входы:
    - `t_annual` — годовая температура, °C, форма `(N,)`;
    - `t_month` — месячные температуры из EBM, °C, форма `(12, N)`;
    - `height_m` — высота, м, скаляр или `(N,)`;
    - `lapse_k_per_km` — градиент, K/км (по умолчанию 6,5).

    Сезонный ход (фаза/амплитуда) определяется входом `t_month` (EBM/орбита);
    здесь только высотная поправка `Γ·max(0, h)` применяется к `t_annual` и
    ко всем 12 месяцам одинаково. `a_season` — диагностика, не вход.

    Выход: `{"t_sfc": (N,), "t_month": (12, N), "a_season": (N,)}` float64.
    """
    try:
        lapse = float(lapse_k_per_km)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"lapse_k_per_km: ожидается число, "
                         f"получено {lapse_k_per_km!r}") from exc
    if not np.isfinite(lapse) or lapse <= 0.0:
        raise ValueError(f"lapse_k_per_km {lapse_k_per_km} должно быть "
                         f"конечным > 0")

    t = np.asarray(t_annual, dtype=float)
    if t.ndim != 1 or t.size == 0:
        raise ValueError(f"t_annual: ожидается поле (N,), получено {t.shape}")
    if not np.all(np.isfinite(t)):
        raise ValueError("t_annual: содержит NaN/inf")
    n = int(t.size)

    tm = np.asarray(t_month, dtype=float)
    if tm.ndim != 2 or tm.shape != (12, n):
        raise ValueError(f"t_month: ожидается форма (12, {n}), "
                         f"получено {tm.shape}")
    if not np.all(np.isfinite(tm)):
        raise ValueError("t_month: содержит NaN/inf")

    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full(n, float(h), dtype=float)
    if h.shape != (n,):
        raise ValueError(f"height_m: ожидается форма ({n},) или скаляр, "
                         f"получено {h.shape}")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")

    corr = (lapse * 1.0e-3) * np.maximum(h, 0.0)  # (N,)
    t_sfc = t - corr
    t_month_out = tm - corr[None, :]
    a_season = 0.5 * (t_month_out.max(axis=0) - t_month_out.min(axis=0))

    return {
        "t_sfc": np.asarray(t_sfc, dtype=np.float64),
        "t_month": np.asarray(t_month_out, dtype=np.float64),
        "a_season": np.asarray(a_season, dtype=np.float64),
    }


def surface_corrections_monthly_mesh(mesh, t_annual, t_month, height_m, *,
                                     lapse_k_per_km: float = 6.5) -> dict:
    """Mesh-обёртка: проверяет размеры по `mesh`, делегирует cells-версии."""
    n_cells = getattr(mesh, "n_cells", None)
    if n_cells is None:
        cells = getattr(mesh, "cells", None)
        if cells is None:
            raise ValueError("mesh: отсутствует атрибут n_cells/cells")
        try:
            n_cells = len(cells)
        except TypeError as exc:
            raise ValueError("mesh: некорректный атрибут cells") from exc
    try:
        n = int(n_cells)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"mesh: n_cells должно быть целым, "
                         f"получено {n_cells!r}") from exc
    if n <= 0:
        raise ValueError(f"mesh: n_cells {n} <= 0")

    try:
        la = len(t_annual)
    except TypeError as exc:
        raise ValueError("t_annual: ожидается последовательность (N,)") from exc
    if la != n:
        raise ValueError(f"t_annual: len={la} != mesh.n_cells={n}")

    tm = np.asarray(t_month)
    if tm.shape != (12, n):
        raise ValueError(f"t_month: ожидается форма (12, {n}), "
                         f"получено {tm.shape}")

    return surface_corrections_monthly_cells(
        t_annual, t_month, height_m, lapse_k_per_km=lapse_k_per_km)

