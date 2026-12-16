"""Сэмплирование растровых входов климата на полигональные ячейки (T03).

Зона модуля (карта ПВУ §3, `docs/plans/polygonal-climate-transition-map.md`):
перенос растровых входов (рельеф, маска воды/озёр, широта/долгота) на
центры ячеек `Mesh`; обратная сверка на контрольных точках; билинейная
интерполяция / ближайший сосед с замыканием долготы. Модуль **не меняет
геометрию меша** и **не хранит состояния** — все функции чистые от входов.

Контракт меша: `docs/contracts/climate-mesh-contract.md` (`Mesh`, `Cell`,
`Edge`, `planet.climate-mesh/1`). Модуль читает только `Cell.id`,
`Cell.center_lon`, `Cell.center_lat`, `Cell.area_m2`; методы-заглушки T02
(`cell_index`, `nearest_center_index`, `validate`) не вызываются, поэтому
сэмплирование работает и на каркасе T01, и на произвольном синтетическом
`Mesh`, собранном по контракту.

## Конвенция растрового входа

Растры — регулярные сетки центров ячеек `(ny, nx)`, как в растровом
конвейере (`planetgen/climate/pipeline.py`: `_lat_centers`, `_lon_centers`):

- строка `j = 0` — **север**; широты центров строк строго **убывают**
  (по умолчанию `lat[j] = 90° − (j + 0.5)·180°/ny`);
- столбцы `i = 0..nx−1` — долготы центров строго **возрастают** и
  покрывают меньше 360° (по умолчанию
  `lon[i] = −180° + (i + 0.5)·360°/nx`); долгота замкнута по кругу:
  интерполяция/выбор ячейки на шве `±180°` идёт через соседние крайние
  столбцы, а не через обрыв;
- `lat_centers`/`lon_centers` можно передать явно (например, для сетки
  `72×36` или `1440×720`); требования — те же (форма `(ny,)`/`(nx,)`,
  широты строго убывают в `[−90°, 90°]`, долготы строго возрастают,
  размах `< 360°`);
- значения растра должны быть конечными (`NaN`/`inf` не допускаются,
  контракт §4.3); маска воды — булев/целочисленный растр со значениями
  `{0, 1}` (опционально с наложением озёр `lakes` как в `pipeline.py`).

## Методы сэмплирования

1. **`nearest`** — ближайший сосед/ячейка растра, содержащая точку
   (границы — середины между центрами; ничья на границе → меньший
   индекс строки/столбца; шов замыкается, ничья на шве → столбец `0`).
   Сохраняет точные значения категориальных/дискретных полей (маска
   воды/озёр, коды); возвращает dtype растра.
2. **`bilinear`** — билинейная интерполяция по центрам четырёх соседних
   ячеек с замыканием долготы; в центрах ячеек растра совпадает с
   растром точно (до округления double), веса неотрицательны и суммируются
   в 1 (константное поле воспроизводится точно, выбросов за `[min, max]`
   нет — «консервативность» интерполяции); вне крайних рядов широта
   клампится к полярному ряду (без экстраполяции), долгота замыкается.
   Возвращает `float64`.

## Допущения (документированы явно)

- Растр — сетка **центров** ячеек; узловое поле генератора `(ny+1, nx+1)`
  переводится в клеточное до вызова (`pipeline.cell_heights`) — это
  обязанность вызывающего кода, не сэмплирования.
- Широта точки вне `[−90°, 90°]` клампится к полюсу (как в
  `point.climate_at`); долгота любой величины нормализуется по модулю
  360° относительно первого столбца сетки.
- Полюс `lat = ±90°` — одна физическая точка сферы, но в растровой
  сетке секторов её представляют все долготы полярного ряда; правило
  детерминированное: широта клампится к полярному ряду, а долгота
  выбирается/интерполируется обычным образом (для полной инвариантности
  к долготе на полюсе вызывающий код может усреднить полярный ряд
  растра заранее).
- Центр ячейки меша (`Cell.center_lat`, `Cell.center_lon`) — точка
  сэмплирования; `Mesh.centers_xyz` не требуется и не пересчитывается
  (при необходимости считается из `center_lat/lon` внутри модуля).
- Билинейное сэмплирование применяется к непрерывным полям (рельеф,
  широта/долгота): значения должны быть конечными. Маска воды/озёр —
  дискретное поле: только `nearest`, результат `uint8` `{0, 1}`.
- Обратная сверка `inverse_check` по умолчанию относит контрольную точку
  к ячейке меша по ближайшему центру (максимум скалярного произведения
  единичных векторов, ничья → меньший `id`; без вызова методов-заглушек
  `Mesh`). Для геометрической принадлежности можно передать
  `cell_lookup=mesh.cell_index` (T02/T12) — функция вызывается по одной
  точке `(lat, lon)`.

## Основные функции

- `default_lat_centers(ny)`, `default_lon_centers(nx)` — центры сетки по
  конвенции `pipeline.py`.
- `mesh_center_latlon(mesh)` — широты/долготы центров ячеек `(N,)`.
- `raster_values_at(raster, lat, lon, *, method, lat_centers, lon_centers)`
  — значения растра в произвольных точках `(lat, lon)`.
- `sample_raster(mesh, raster, *, method, lat_centers, lon_centers)` —
  растр → массив по ячейкам `(N,)`; обёртки `sample_nearest`,
  `sample_bilinear`.
- `sample_water_mask(mesh, water, *, lakes, lat_centers, lon_centers)` —
  маска воды/озёр → `uint8 (N,)` `{0, 1}` (ближайший сосед).
- `sample_latitude(mesh)`, `sample_longitude(mesh)` — широта/долгота
  центров ячеек `(N,)` `float64`.
- `sample_inputs(mesh, height, water, *, lakes, height_method, ...)` —
  единый перенос входов: `height_m` (`float64`), `is_water` (`uint8`),
  `lat_deg`, `lon_deg`.
- `nearest_cell_indices(mesh, lat, lon)` — ближайшие ячейки меша.
- `inverse_check(mesh, values, raster, ...)` — обратная сверка на
  контрольных точках: сравнение sampled-значения ячейки с растровым
  значением в точке, отчёт ошибки (max/mean/RMS/relative, число точных
  совпадений, `ok` по `tol`).
- `conservation_report(mesh, values, raster, ...)` — сравнение
  средних значения на меше (веса `Cell.area_m2`) и на растре
  (веса площадей широтно-долготных ячеек) для контроля консервативности
  среднего на гладком поле.

Зависимости — только stdlib + numpy (инвариант проекта, контракт §5).
"""

from __future__ import annotations

import math
from collections.abc import Callable, Iterable, Mapping, Sequence
from typing import Any

import numpy as np

SAMPLING_VERSION = 1
METHODS = ("nearest", "bilinear")
DEFAULT_METHOD = "bilinear"
LON_PERIOD_DEG = 360.0
LAKE_KEY = "cells"

__all__ = [
    "SAMPLING_VERSION", "METHODS", "DEFAULT_METHOD", "LON_PERIOD_DEG",
    "default_lat_centers", "default_lon_centers",
    "mesh_center_latlon", "nearest_cell_indices",
    "raster_values_at", "sample_raster", "sample_nearest",
    "sample_bilinear", "sample_water_mask", "sample_latitude",
    "sample_longitude", "sample_inputs", "inverse_check",
    "conservation_report",
]


# ── конвенция сетки и валидация ─────────────────────────────────────────────
def default_lat_centers(ny: int) -> np.ndarray:
    """Широты центров строк по конвенции `pipeline.py`.

    Строка `0` — север: `90° − (j + 0.5)·180°/ny` (строго убывают).
    """
    if int(ny) < 2:
        raise ValueError(f"ny должен быть >= 2, получено {ny!r}")
    return 90.0 - (np.arange(int(ny), dtype=np.float64) + 0.5) * (
        180.0 / int(ny))


def default_lon_centers(nx: int) -> np.ndarray:
    """Долготы центров столбцов по конвенции `pipeline.py`.

    `−180° + (i + 0.5)·360°/nx` (строго возрастают, размах < 360°).
    """
    if int(nx) < 2:
        raise ValueError(f"nx должен быть >= 2, получено {nx!r}")
    return -180.0 + (np.arange(int(nx), dtype=np.float64) + 0.5) * (
        LON_PERIOD_DEG / int(nx))


def _check_method(method: str) -> str:
    if method not in METHODS:
        raise ValueError(
            f"method={method!r}: допустимые методы {METHODS}")
    return method


def _as_raster(raster: Any, name: str = "raster") -> np.ndarray:
    arr = np.asarray(raster)
    if arr.ndim != 2:
        raise ValueError(
            f"{name}: ожидается 2D-массив (ny, nx), получено ndim={arr.ndim}, "
            f"shape={arr.shape}")
    if arr.shape[0] < 2 or arr.shape[1] < 2:
        raise ValueError(
            f"{name}: сетка должна иметь ny>=2 и nx>=2, получено {arr.shape}")
    if not (np.issubdtype(arr.dtype, np.number) or arr.dtype == np.bool_):
        raise ValueError(f"{name}: неподдерживаемый dtype {arr.dtype!r}")
    if np.issubdtype(arr.dtype, np.complexfloating):
        raise ValueError(f"{name}: комплексный dtype {arr.dtype!r} не поддерживается")
    return arr


def _assert_finite(arr: np.ndarray, name: str = "raster") -> None:
    if not np.all(np.isfinite(np.asarray(arr, dtype=np.float64))):
        raise ValueError(
            f"{name}: значения должны быть конечными (NaN/inf не допускаются)")


def _prepare_grid(
    shape: tuple[int, int],
    lat_centers: Any,
    lon_centers: Any,
) -> tuple[np.ndarray, np.ndarray]:
    """Проверяет форму растра и явные/дефолтные центры сетки."""
    ny, nx = int(shape[0]), int(shape[1])
    if lat_centers is None:
        lat = default_lat_centers(ny)
    else:
        lat = np.asarray(lat_centers, dtype=np.float64)
        if lat.ndim != 1 or lat.shape[0] != ny:
            raise ValueError(
                f"lat_centers: ожидается форма ({ny},), получено {lat.shape}")
        if not np.all(np.isfinite(lat)):
            raise ValueError("lat_centers: значения должны быть конечными")
        if not np.all(np.diff(lat) < 0.0):
            raise ValueError(
                "lat_centers: широты должны строго убывать (строка 0 — север)")
        if lat[0] > 90.0 or lat[-1] < -90.0:
            raise ValueError(
                "lat_centers: широты центров должны лежать в [-90, 90]")
    if lon_centers is None:
        lon = default_lon_centers(nx)
    else:
        lon = np.asarray(lon_centers, dtype=np.float64)
        if lon.ndim != 1 or lon.shape[0] != nx:
            raise ValueError(
                f"lon_centers: ожидается форма ({nx},), получено {lon.shape}")
        if not np.all(np.isfinite(lon)):
            raise ValueError("lon_centers: значения должны быть конечными")
        if not np.all(np.diff(lon) > 0.0):
            raise ValueError("lon_centers: долготы должны строго возрастать")
        if float(lon[-1] - lon[0]) >= LON_PERIOD_DEG:
            raise ValueError(
                "lon_centers: размах долгот должен быть < 360° "
                "(без дублирования физической долготы на шве)")
    return lat, lon


def _unit_xyz(lat_deg: np.ndarray, lon_deg: np.ndarray) -> np.ndarray:
    """Единичные векторы сферы: `(cos lat·cos lon, cos lat·sin lon, sin lat)`."""
    lat_r = np.radians(np.asarray(lat_deg, dtype=np.float64))
    lon_r = np.radians(np.asarray(lon_deg, dtype=np.float64))
    cos_lat = np.cos(lat_r)
    return np.stack(
        [cos_lat * np.cos(lon_r), cos_lat * np.sin(lon_r), np.sin(lat_r)],
        axis=-1,
    )


# ── выборка растра по координатам ───────────────────────────────────────────
def _nearest_values(
    arr: np.ndarray,
    lat: np.ndarray,
    lon: np.ndarray,
    lat_c: np.ndarray,
    lon_c: np.ndarray,
) -> np.ndarray:
    """Ближайший сосед/ячейка растра; шов замыкается, ничья → меньший индекс."""
    lat_q = np.clip(lat, -90.0, 90.0)
    neg_lat = -lat_c  # возрастает, т.к. lat_c убывает
    cuts_lat = 0.5 * (neg_lat[:-1] + neg_lat[1:])
    row = np.searchsorted(cuts_lat, -lat_q, side="left")
    row = np.clip(row, 0, arr.shape[0] - 1)

    lon0 = float(lon_c[0])
    x = np.mod(lon - lon0, LON_PERIOD_DEG)
    x = np.where(x >= LON_PERIOD_DEG, 0.0, x)
    cuts_lon = 0.5 * (lon_c[:-1] + lon_c[1:]) - lon0
    wrap_cut = 0.5 * (lon_c[-1] + lon_c[0] + LON_PERIOD_DEG) - lon0
    col = np.searchsorted(cuts_lon, x, side="left")
    # Совет: на шве (между последним и первым столбцом) — меньший индекс 0.
    col = np.where((x < cuts_lon[0]) | (x >= wrap_cut), 0, col)
    col = np.clip(col, 0, arr.shape[1] - 1)
    return np.asarray(arr[row, col])


def _bilinear_values(
    arr: np.ndarray,
    lat: np.ndarray,
    lon: np.ndarray,
    lat_c: np.ndarray,
    lon_c: np.ndarray,
) -> np.ndarray:
    """Билинейная интерполяция по центрам растра с замыканием долготы."""
    f = np.asarray(arr, dtype=np.float64)
    lat_q = np.clip(lat, -90.0, 90.0)
    neg_lat = -lat_c  # возрастает
    y = -lat_q
    k = np.searchsorted(neg_lat, y, side="right") - 1
    k = np.clip(k, 0, arr.shape[0] - 2)
    denom_lat = neg_lat[k + 1] - neg_lat[k]
    fy = np.clip((y - neg_lat[k]) / denom_lat, 0.0, 1.0)

    lon0 = float(lon_c[0])
    x = np.mod(lon - lon0, LON_PERIOD_DEG)
    x = np.where(x >= LON_PERIOD_DEG, 0.0, x)
    # Центры в системе координат от первого столбца + замыкание на 360°.
    centers_ext = np.concatenate([lon_c - lon0, [LON_PERIOD_DEG]])
    nx = arr.shape[1]
    c = np.searchsorted(centers_ext, x, side="right") - 1
    c = np.clip(c, 0, nx - 1)
    denom_lon = centers_ext[c + 1] - centers_ext[c]
    fx = np.clip((x - centers_ext[c]) / denom_lon, 0.0, 1.0)
    col0 = c % nx
    col1 = (c + 1) % nx

    row_n = k          # севернее (меньший номер строки)
    row_s = k + 1      # южнее
    v0n = f[row_n, col0]
    v1n = f[row_n, col1]
    v0s = f[row_s, col0]
    v1s = f[row_s, col1]
    north = v0n * (1.0 - fx) + v1n * fx
    south = v0s * (1.0 - fx) + v1s * fx
    return north * (1.0 - fy) + south * fy


def raster_values_at(
    raster: np.ndarray,
    lat: Any,
    lon: Any,
    *,
    method: str = DEFAULT_METHOD,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> np.ndarray:
    """Значения растра `(ny, nx)` в точках `(lat, lon)`, градусы.

    Параметры:
    - `raster` — 2D-массив `(ny, nx)` центров ячеек растра (строка 0 —
      север; значения конечные);
    - `lat`, `lon` — скаляры или массивы (транслируются друг на друга);
      широта вне `[−90, 90]` клампится к полюсу, долгота нормализуется;
    - `method` — `"nearest"` (точные значения, dtype растра) или
      `"bilinear"` (`float64`, замыкание долготы, кламп широты);
    - `lat_centers`, `lon_centers` — явные центры сетки (None — конвенция
      `default_lat_centers`/`default_lon_centers`).

    Возврат: массив формы `broadcast(lat, lon)` (0-мерный для скаляров).
    """
    _check_method(method)
    arr = _as_raster(raster, "raster")
    _assert_finite(arr, "raster")
    lat_c, lon_c = _prepare_grid(arr.shape, lat_centers, lon_centers)
    lat_a, lon_a = np.broadcast_arrays(
        np.asarray(lat, dtype=np.float64),
        np.asarray(lon, dtype=np.float64),
    )
    if not (np.all(np.isfinite(lat_a)) and np.all(np.isfinite(lon_a))):
        raise ValueError("lat/lon: координаты должны быть конечными")
    if method == "nearest":
        return _nearest_values(arr, lat_a, lon_a, lat_c, lon_c)
    return _bilinear_values(arr, lat_a, lon_a, lat_c, lon_c)


# ── чтение центров Mesh (только поля Cell, без методов T02) ─────────────────
def _mesh_cells(mesh: Any) -> list:
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    return list(cells)


def mesh_center_latlon(mesh: Any) -> tuple[np.ndarray, np.ndarray]:
    """Широты и долготы центров ячеек `Mesh` как массивы `(N,)` `float64`.

    Читает `Cell.center_lat`/`Cell.center_lon` (контракт §2.1); проверяет
    `Cell.id == i`, конечность и диапазон широты. Геометрию меша не меняет.
    """
    cells = _mesh_cells(mesh)
    n = len(cells)
    lat = np.empty(n, dtype=np.float64)
    lon = np.empty(n, dtype=np.float64)
    for i, cell in enumerate(cells):
        cid = getattr(cell, "id", None)
        if cid != i:
            raise ValueError(
                f"mesh.cells[{i}].id={cid!r} != {i} "
                "(контракт: id = индекс ячейки)")
        try:
            la = float(cell.center_lat)
            lo = float(cell.center_lon)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(
                f"mesh.cells[{i}]: некорректные center_lat/center_lon") from exc
        if not (math.isfinite(la) and math.isfinite(lo)):
            raise ValueError(
                f"mesh.cells[{i}]: center_lat/center_lon не конечны")
        if la < -90.0 or la > 90.0:
            raise ValueError(
                f"mesh.cells[{i}].center_lat={la} вне [-90, 90]")
        lat[i] = la
        lon[i] = lo
    return lat, lon


def nearest_cell_indices(
    mesh: Any,
    lat: Any,
    lon: Any,
    *,
    chunk_elements: int = 4_000_000,
) -> np.ndarray:
    """Индексы ячеек с ближайшим центром для точек `(lat, lon)`.

    Скалярное произведение единичных векторов (максимум), ничья → меньший
    `id` (`np.argmax` по центрам в порядке `id`). Считается по центрам
    `Cell.center_lon/lat`; `Mesh.centers_xyz` не требуется. Матрица
    «точки × центры» считается блоками (`chunk_elements` double-элементов),
    чтобы не выделять память квадрата `N×K` целиком.

    Возврат: `int64`-массив формы `broadcast(lat, lon)`.
    """
    m_lat, m_lon = mesh_center_latlon(mesh)
    lat_a, lon_a = np.broadcast_arrays(
        np.asarray(lat, dtype=np.float64),
        np.asarray(lon, dtype=np.float64),
    )
    if not (np.all(np.isfinite(lat_a)) and np.all(np.isfinite(lon_a))):
        raise ValueError("lat/lon: координаты должны быть конечными")
    shape = lat_a.shape
    flat_lat = lat_a.ravel()
    flat_lon = lon_a.ravel()
    k = flat_lat.size
    if k == 0:
        return np.empty(shape, dtype=np.int64)
    n = m_lat.size
    centers_xyz = _unit_xyz(m_lat, m_lon)          # (N, 3)
    pts_xyz = _unit_xyz(flat_lat, flat_lon)        # (K, 3)
    chunk = max(1, int(chunk_elements) // max(1, n))
    out = np.empty(k, dtype=np.int64)
    for start in range(0, k, chunk):
        stop = min(k, start + chunk)
        dots = pts_xyz[start:stop] @ centers_xyz.T
        out[start:stop] = np.argmax(dots, axis=1)
    return out.reshape(shape)


# ── сэмплирование на ячейки Mesh ────────────────────────────────────────────
def sample_raster(
    mesh: Any,
    raster: np.ndarray,
    *,
    method: str = DEFAULT_METHOD,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> np.ndarray:
    """Растр `(ny, nx)` → значения в центрах ячеек `Mesh` `(N,)`.

    `method="nearest"` возвращает dtype растра (точные дискретные значения);
    `method="bilinear"` — `float64` (непрерывные поля). Входной растр и
    `Mesh` не изменяются.
    """
    _check_method(method)
    m_lat, m_lon = mesh_center_latlon(mesh)
    return raster_values_at(
        raster, m_lat, m_lon, method=method,
        lat_centers=lat_centers, lon_centers=lon_centers,
    )


def sample_nearest(
    mesh: Any,
    raster: np.ndarray,
    *,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> np.ndarray:
    """Ближайший сосед растра в центрах ячеек `Mesh` `(N,)` (dtype растра)."""
    return sample_raster(
        mesh, raster, method="nearest",
        lat_centers=lat_centers, lon_centers=lon_centers,
    )


def sample_bilinear(
    mesh: Any,
    raster: np.ndarray,
    *,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> np.ndarray:
    """Билинейная выборка растра в центрах ячеек `Mesh` `(N,)` `float64`."""
    return sample_raster(
        mesh, raster, method="bilinear",
        lat_centers=lat_centers, lon_centers=lon_centers,
    )


def sample_water_mask(
    mesh: Any,
    water: np.ndarray,
    *,
    lakes: Iterable[Mapping[str, Any]] | None = None,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> np.ndarray:
    """Маска воды/озёр `(ny, nx)` → `uint8 (N,)` `{0, 1}` (ближайший сосед).

    Вход:
    - `water` — булев/числовой растр той же конвенции, значения только `0`
      или `1` (иное — `ValueError`); комбинированная маска океана + озёр
      (как результат `pipeline.water_mask`);
    - `lakes` — опционально список озёр гидрологии, как в `pipeline.py`:
      каждый элемент — отображение с ключом `"cells"` — списком пар
      `(ci, cj)` (столбец, строка), которые отмечаются как вода `1` до
      сэмплирования; выход за границы сетки — `ValueError`.
    """
    arr = _as_raster(water, "water")
    if not np.all((arr == 0) | (arr == 1)):
        raise ValueError("water: маска должна содержать только значения 0/1")
    mask = (arr != 0).astype(np.uint8)
    ny, nx = mask.shape
    if lakes is not None:
        for li, lake in enumerate(lakes):
            if not isinstance(lake, Mapping):
                raise ValueError(
                    f"lakes[{li}]: ожидается отображение с ключом 'cells'")
            cells = lake.get(LAKE_KEY, [])
            for item in cells:
                try:
                    ci_raw, cj_raw = item
                except (TypeError, ValueError) as exc:
                    raise ValueError(
                        f"lakes[{li}].cells: ожидается пара (ci, cj), "
                        f"получено {item!r}") from exc
                ci = int(ci_raw)
                cj = int(cj_raw)
                if ci != ci_raw or cj != cj_raw:
                    raise ValueError(
                        f"lakes[{li}].cells: индексы должны быть целыми, "
                        f"получено {item!r}")
                if not (0 <= ci < nx and 0 <= cj < ny):
                    raise ValueError(
                        f"lakes[{li}].cells: индекс ({ci}, {cj}) вне сетки "
                        f"({ny}, {nx})")
                mask[cj, ci] = 1
    m_lat, m_lon = mesh_center_latlon(mesh)
    lat_c, lon_c = _prepare_grid(mask.shape, lat_centers, lon_centers)
    values = _nearest_values(mask, m_lat, m_lon, lat_c, lon_c)
    return np.asarray(values, dtype=np.uint8)


def sample_latitude(mesh: Any) -> np.ndarray:
    """Широты центров ячеек `Mesh`, градусы: `float64 (N,)`."""
    lat, _lon = mesh_center_latlon(mesh)
    return lat.copy()


def sample_longitude(mesh: Any) -> np.ndarray:
    """Долготы центров ячеек `Mesh`, градусы: `float64 (N,)`."""
    _lat, lon = mesh_center_latlon(mesh)
    return lon.copy()


def sample_inputs(
    mesh: Any,
    height: np.ndarray,
    water: np.ndarray,
    *,
    lakes: Iterable[Mapping[str, Any]] | None = None,
    height_method: str = DEFAULT_METHOD,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> dict[str, np.ndarray]:
    """Единый перенос растровых входов климата на ячейки `Mesh`.

    Вход: `height` (рельеф/высота, `(ny, nx)`), `water` (маска воды/озёр,
    `(ny, nx)` `{0, 1}`), опционально `lakes`; сетка у полей общая.

    Выход — словарь массивов длины `N` (индекс = `cell_id`):
    - `height_m` — `float64`, рельеф по центрам ячеек (`height_method`:
      `"bilinear"` по умолчанию — непрерывное поле; `"nearest"` — если
      нужен шаговый/точный перенос);
    - `is_water` — `uint8` `{0, 1}`, маска воды/озёр (ближайший сосед,
      без интерполяции категориального признака);
    - `lat_deg`, `lon_deg` — `float64`, широта/долгота центров ячеек
      (точные значения `Cell.center_lat/center_lon`).
    """
    _check_method(height_method)
    h_arr = _as_raster(height, "height_m")
    w_arr = _as_raster(water, "water")
    if h_arr.shape != w_arr.shape:
        raise ValueError(
            f"height_m {h_arr.shape} и water {w_arr.shape} должны совпадать")
    height_out = sample_raster(
        mesh, h_arr, method=height_method,
        lat_centers=lat_centers, lon_centers=lon_centers,
    )
    water_out = sample_water_mask(
        mesh, w_arr, lakes=lakes,
        lat_centers=lat_centers, lon_centers=lon_centers,
    )
    return {
        "height_m": np.asarray(height_out, dtype=np.float64),
        "is_water": water_out,
        "lat_deg": sample_latitude(mesh),
        "lon_deg": sample_longitude(mesh),
    }


# ── обратная сверка и контроль среднего ─────────────────────────────────────
def inverse_check(
    mesh: Any,
    values: np.ndarray,
    raster: np.ndarray,
    *,
    method: str = "nearest",
    lat: Any = None,
    lon: Any = None,
    cell_lookup: Callable[[float, float], int] | None = None,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
    reference_method: str | None = None,
    tol: float = 0.0,
) -> dict[str, Any]:
    """Обратная сверка сэмплированных значений на контрольных точках.

    Для каждой контрольной точки `(lat, lon)`:
    1. определяется ячейка меша: `cell_lookup(lat, lon)` (если задан,
       например `mesh.cell_index`), иначе — ближайший центр меша
       (`nearest_cell_indices`, без методов-заглушек `Mesh`);
    2. берётся `values[cell]` (сэмплированное значение ячейки) и
       растровое значение `raster_values_at(raster, lat, lon,
       method=reference_method)` в этой же точке;
    3. считается ошибка `values[cell] − raster_value`.

    Контрольные точки: по умолчанию — центры всех ячеек меша; либо
    переданные `lat`/`lon` (одинаковой длины, `lat ∈ [−90, 90]`).
    `method` — имя проверяемого метода сэмплирования (`nearest`/
    `bilinear`), `reference_method` по умолчанию совпадает с `method`;
    можно, например, сверять `values` nearest-сэмплирования с растром
    по nearest (`reference_method="nearest"`).

    Возврат — словарь отчёта ошибки:
    `n_points`, `assignment` (`"cell_lookup"`/`"nearest_center"`),
    `method`, `reference_method`, `max_abs_error`, `mean_abs_error`,
    `rms_error`, `relative_max_error` (к `max|reference|`),
    `exact_match_count`, `mismatch_count`, `exact_match_fraction`,
    `tol`, `ok` (`max_abs_error <= tol`). Для совпадающих точек/центров
    меша ошибка ровно 0 при одинаковом методе.
    """
    _check_method(method)
    ref_method = method if reference_method is None else reference_method
    _check_method(ref_method)
    if tol < 0.0:
        raise ValueError("tol должен быть >= 0")
    values_arr = np.asarray(values)
    if values_arr.ndim != 1:
        raise ValueError(
            f"values: ожидается 1D-массив (N,), получено shape={values_arr.shape}")
    _assert_finite(values_arr, "values")
    cells = _mesh_cells(mesh)
    n_cells = len(cells)
    if values_arr.shape[0] != n_cells:
        raise ValueError(
            f"values: длина {values_arr.shape[0]} != числа ячеек {n_cells}")
    m_lat, m_lon = mesh_center_latlon(mesh)

    if lat is None and lon is None:
        pts_lat = m_lat.copy()
        pts_lon = m_lon.copy()
    else:
        if lat is None or lon is None:
            raise ValueError("lat и lon должны задаваться вместе")
        pts_lat = np.atleast_1d(np.asarray(lat, dtype=np.float64)).ravel().copy()
        pts_lon = np.atleast_1d(np.asarray(lon, dtype=np.float64)).ravel().copy()
        if pts_lat.shape != pts_lon.shape:
            raise ValueError(
                f"lat {pts_lat.shape} и lon {pts_lon.shape} должны совпадать")
        if not (np.all(np.isfinite(pts_lat)) and np.all(np.isfinite(pts_lon))):
            raise ValueError("lat/lon контрольных точек должны быть конечными")
        if np.any(pts_lat < -90.0) or np.any(pts_lat > 90.0):
            raise ValueError("lat контрольных точек вне [-90, 90]")
    k = int(pts_lat.size)

    if cell_lookup is not None:
        if not callable(cell_lookup):
            raise ValueError("cell_lookup должен быть callable(lat, lon) -> int")
        idx = np.empty(k, dtype=np.int64)
        for t in range(k):
            raw = cell_lookup(float(pts_lat[t]), float(pts_lon[t]))
            try:
                iv = int(raw)
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    f"cell_lookup вернул нецелое значение {raw!r}") from exc
            if iv != raw or not (0 <= iv < n_cells):
                raise ValueError(
                    f"cell_lookup вернул {raw!r}: ожидается id в "
                    f"[0, {n_cells - 1}]")
            idx[t] = iv
        assignment = "cell_lookup"
    else:
        idx = np.asarray(
            nearest_cell_indices(mesh, pts_lat, pts_lon), dtype=np.int64)
        assignment = "nearest_center"

    ref = raster_values_at(
        raster, pts_lat, pts_lon, method=ref_method,
        lat_centers=lat_centers, lon_centers=lon_centers,
    )
    ref64 = np.asarray(ref, dtype=np.float64).reshape(-1)
    if ref64.shape[0] != k:
        raise ValueError("внутренняя ошибка: форма растровых значений != n_points")
    sampled = values_arr[idx].astype(np.float64)
    if k == 0:
        max_abs = mean_abs = rms = rel_max = 0.0
        exact = 0
    else:
        diff = sampled - ref64
        abs_diff = np.abs(diff)
        max_abs = float(np.max(abs_diff))
        mean_abs = float(np.mean(abs_diff))
        rms = float(np.sqrt(np.mean(diff * diff)))
        scale = float(np.max(np.abs(ref64)))
        rel_max = float(max_abs / scale) if scale > 0.0 else 0.0
        exact = int(np.count_nonzero(diff == 0.0))
    mismatch = int(k - exact)
    return {
        "n_points": k,
        "assignment": assignment,
        "method": method,
        "reference_method": ref_method,
        "max_abs_error": max_abs,
        "mean_abs_error": mean_abs,
        "rms_error": rms,
        "relative_max_error": rel_max,
        "exact_match_count": exact,
        "mismatch_count": mismatch,
        "exact_match_fraction": float(exact / k) if k else 1.0,
        "tol": float(tol),
        "ok": bool(max_abs <= float(tol)),
    }


def _raster_area_weights(
    shape: tuple[int, int],
    lat_c: np.ndarray,
    lon_c: np.ndarray,
) -> np.ndarray:
    """Площади широтно-долготных ячеек растра (относительные веса).

    Широтные границы — середины между центрами (внешние — до ±90°,
    с клампом), вес ряда `sin(lat_N) − sin(lat_S)`; долготные границы —
    середины между центрами с замыканием на 360°, вес столбца — ширина
    в радианах. Такой вес точен для равномерной глобальной сетки и
    корректен для регулярной сетки центров.
    """
    ny, nx = int(shape[0]), int(shape[1])
    lat_e = np.empty(ny + 1, dtype=np.float64)  # границы с севера на юг
    lat_e[0] = min(90.0, lat_c[0] + 0.5 * (lat_c[0] - lat_c[1]))
    lat_e[1:ny] = 0.5 * (lat_c[:-1] + lat_c[1:])
    lat_e[ny] = max(-90.0, lat_c[-1] - 0.5 * (lat_c[-2] - lat_c[-1]))
    w_row = np.sin(np.radians(lat_e[:-1])) - np.sin(np.radians(lat_e[1:]))
    if np.any(w_row <= 0.0):
        raise ValueError(
            "lat_centers: не удалось построить положительные широтные веса "
            "(проверьте порядок/диапазон центров)")

    lon_off = lon_c - lon_c[0]
    w_col = np.empty(nx, dtype=np.float64)
    for i in range(nx):
        prev_c = lon_off[i - 1] - (LON_PERIOD_DEG if i == 0 else 0.0)
        next_c = lon_off[(i + 1) % nx] + (
            LON_PERIOD_DEG if i == nx - 1 else 0.0)
        right_edge = 0.5 * (lon_off[i] + next_c)
        left_edge = 0.5 * (prev_c + lon_off[i])
        w_col[i] = right_edge - left_edge
    if np.any(w_col <= 0.0):
        raise ValueError("lon_centers: не удалось построить ширины столбцов")
    w_col = np.radians(w_col)
    return np.outer(w_row, w_col)


def conservation_report(
    mesh: Any,
    values: np.ndarray,
    raster: np.ndarray,
    *,
    lat_centers: Sequence[float] | None = None,
    lon_centers: Sequence[float] | None = None,
) -> dict[str, float | int]:
    """Сверка среднего значения на меше и на растре.

    Среднее на меше — взвешенное по `Cell.area_m2`; среднее на растре —
    взвешенное по площадям широтно-долготных ячеек сетки центров
    (веса `_raster_area_weights`). Для гладких полей относительное
    расхождение мало; константное поле воспроизводится точно.

    Возврат: `mesh_mean`, `raster_mean`, `abs_diff` (`mesh_mean −
    raster_mean` по модулю), `rel_diff` (`abs_diff / max(|raster_mean|,
    1e−12)`), `n_cells`.
    """
    cells = _mesh_cells(mesh)
    n = len(cells)
    vals = np.asarray(values, dtype=np.float64)
    if vals.ndim != 1 or vals.shape[0] != n:
        raise ValueError(
            f"values: ожидается форма ({n},), получено {vals.shape}")
    if not np.all(np.isfinite(vals)):
        raise ValueError("values: значения должны быть конечными")
    areas = np.empty(n, dtype=np.float64)
    for i, cell in enumerate(cells):
        try:
            area = float(cell.area_m2)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"mesh.cells[{i}].area_m2 некорректна") from exc
        if not math.isfinite(area) or area <= 0.0:
            raise ValueError(
                f"mesh.cells[{i}].area_m2={area}: ожидается конечное > 0")
        areas[i] = area
    arr = _as_raster(raster, "raster")
    _assert_finite(arr, "raster")
    lat_c, lon_c = _prepare_grid(arr.shape, lat_centers, lon_centers)
    mesh_mean = float(np.sum(vals * areas) / np.sum(areas))
    weights = _raster_area_weights(arr.shape, lat_c, lon_c)
    wsum = float(np.sum(weights))
    if not math.isfinite(wsum) or wsum <= 0.0:
        raise ValueError("conservation_report: сумма весов растра <= 0")
    raster_mean = float(
        np.sum(np.asarray(arr, dtype=np.float64) * weights) / wsum)
    abs_diff = abs(mesh_mean - raster_mean)
    rel_diff = abs_diff / max(abs(raster_mean), 1e-12)
    return {
        "mesh_mean": mesh_mean,
        "raster_mean": raster_mean,
        "abs_diff": float(abs_diff),
        "rel_diff": float(rel_diff),
        "n_cells": int(n),
    }
