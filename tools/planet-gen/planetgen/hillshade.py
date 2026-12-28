"""Hillshade из поля высот: векторные уровни тени (растра нет).

2D-шейдинг для MapLibre: яркость склона по отношению к источнику света
(дефолт — северо-запад 315°, зенит 45°). Сетка обходится с заворотом по
долготе, поэтому шов ±180° непрерывен. Освещение параметризуется: `light` может
прийти и вектором (viewer.light: x=east, y=north, z=up), и парой азимут/зенит.

Растровых PNG-слоёв сервис не выпускает: тень — только `relief-hillshade.geojson`
(уровни склона строятся в `shade_grid` → `smooth_shade` → маршевые квадраты).
"""
from __future__ import annotations

import math
from pathlib import Path

from . import geojson, vector


def _light_vector(light) -> tuple[float, float, float]:
    """Источник света → единичный вектор (east, north, up).

    Азимут — куда светит источник, от севера против часовой: 0° — север,
    90° — восток, 315° — северо-запад. Вектор из `viewer.light` уже в этой
    системе; знаки широтной оси: north = −y (к меньшей широте).
    """
    if isinstance(light, (tuple, list)) and len(light) == 3:
        length = math.sqrt(sum(float(v) ** 2 for v in light))
        if length > 1e-9:
            return tuple(float(v) / length for v in light)
    azimuth_deg, zenith_deg = light
    az = math.radians(azimuth_deg)
    ze = math.radians(zenith_deg)
    horizontal = math.sin(ze)
    return (horizontal * math.sin(az),      # east
            -horizontal * math.cos(az),     # north: к −y
            math.cos(ze))                   # up


# --- Векторный hillshade ---------------------------------------------------
#
# Яркость склона считается в узлах поля, затем поле тени слегка сглаживается
# и квантуется на уровни. Границы уровней — маршевые квадраты (`vector`),
# поэтому на любом зуме это геометрия, а не пиксели.
#
# Соглашения те же, что у поясов высот:
#
# * шов ±180° — заворот по долготе: склон в узле 0 считается по соседям
#   `nx−1` и `1`, дублирующий столбец поля не участвует;
# * вектор строится под `vector_lat_clamp_deg` (дефолт 90° — полная сфера;
#   обрезка — режим для старых потребителей: Web-Mercator не рисует широты
#   за ±85,05°, и полигоны до полюса давали бы «клинья»);
# * фичи идут «стопкой» от тёмного к светлому: геометрия уровня — область
#   `shade >= shade`, а не узкая полоса. Страница рисует их по возрастанию
#   `level`; следующая фича перекрывает предыдущую.
#
# Сглаживание — картографическая генерализация, а не другой алгоритм: склон
# по-прежнему считается центральной разностью по исходному полю. Без него
# мелкий шум высот рвёт верхние уровни на тысячи пятен.
#
# Контурная сетка не прореживается выбором каждого N-го узла: при шаге, не
# делящем число интервалов, последняя строка сдвигала бы всю геометрию. Вместо
# этого поле равномерно пересчитывается на сетку `step` (билинейно, с заворотом
# по долготе), и все ячейки получаются одинаковыми.

# Набивка вокруг контурной сетки: ниже любой тени. Замыкает изолинии у краёв
# карты, чтобы они не уходили за рамку и не рвали заливку.
MOAT = -1.0e9


def shade_grid(field, nx: int, ny: int, light=(315.0, 45.0),
               planet_radius_km: float = 9556.5):
    """Яркость склона 0..1 в узлах поля: `(ny+1)` строк по `(nx+1)`.

    Центральная разность по соседям, рёбра в метрах по поверхности (без
    вертикального преувеличения), заворот по долготе. Последний столбец —
    копия нулевого: сетка замкнута.
    """
    lx, ly, lz = _light_vector(light)
    rad_km = max(planet_radius_km, 1e-9)
    dx_m = math.radians(360.0 / nx) * rad_km
    dy_m = math.radians(180.0 / ny) * rad_km
    out = []
    for j in range(ny + 1):
        cos_lat = max(math.cos(math.radians(90.0 - 180.0 * j / ny)), 1e-4)
        dx_step = dx_m * cos_lat
        row = field[j]
        row_n = field[max(0, j - 1)]
        row_s = field[min(ny, j + 1)]
        values = [0.0] * (nx + 1)
        for i in range(nx):
            dhdx = (row[(i + 1) % nx] - row[(i - 1) % nx]) / (2.0 * dx_step)
            dhdy = (row_n[i] - row_s[i]) / (2.0 * dy_m)
            dot = (dhdx * lx + dhdy * ly + lz) / math.hypot(dhdx, dhdy, 1.0)
            values[i] = min(1.0, max(0.0, 0.5 + 0.5 * dot))
        values[nx] = values[0]
        out.append(values)
    return out


def smooth_shade(grid, nx: int, ny: int, radius: int):
    """Box-фильтр поля тени: убирает одно-клеточный шум перед контурированием.

    По долготе окно заворачивается, у полюсов край повторяется. Радиус 1
    сохраняет контраст (широкие плато остаются ~0,999), радиус 2 сильнее
    генерализует, но срезает яркие гребни.
    """
    if radius <= 0:
        return grid
    radius = min(radius, max(0, nx // 2 - 1))
    if radius <= 0:
        return grid
    span = 2 * radius + 1

    # Горизонталь: тройная копия строки даёт окно с заворотом без ветвлений.
    horizontal = []
    width = 3 * nx
    for j in range(ny + 1):
        row = grid[j]
        extended = row[:nx] * 3
        prefix = [0.0] * (width + 1)
        for k in range(width):
            prefix[k + 1] = prefix[k] + extended[k]
        values = [0.0] * (nx + 1)
        for i in range(nx):
            start = i + nx - radius
            values[i] = (prefix[start + span] - prefix[start]) / span
        values[nx] = values[0]
        horizontal.append(values)

    # Вертикаль: у края окно короче, делим на фактическое число строк.
    vertical = [[0.0] * (nx + 1) for _ in range(ny + 1)]
    for i in range(nx + 1):
        column = [horizontal[j][i] for j in range(ny + 1)]
        for j in range(ny + 1):
            low = max(0, j - radius)
            high = min(ny, j + radius)
            total = 0.0
            for k in range(low, high + 1):
                total += column[k]
            vertical[j][i] = total / (high - low + 1)
    return vertical


def shade_levels(count: int):
    """Пороговые значения уровней: `0, 1/count, …, 1`."""
    if count < 2:
        raise ValueError("уровней тени нужно хотя бы два")
    return [index / count for index in range(count + 1)]


def shade_color(value: float) -> str:
    """Серый цвет `#rrggbb` для яркости 0..1."""
    level = int(round(max(0.0, min(1.0, value)) * 255.0))
    return f"#{level:02x}{level:02x}{level:02x}"


def resample_shade(shade, nx: int, ny: int, lat_limit_deg: float = 85.0,
                   step: int = 3):
    """Равномерная контурная сетка `(sny+1)×(snx+1)` и её широта верха.

    Сетка накрывает ровно `±lat_top`, где `lat_top` — широта строки, ближайшей
    к запрошенному пределу: обрезка округляется до строки поля, как у поясов
    высот. Билинейная выборка идёт из сглаженного поля с заворотом по долготе,
    поэтому все ячейки равны по построению — в отличие от выбора каждого N-го
    узла, где последний интервал короче и сдвигает геометрию.
    """
    drop = int(round((90.0 - lat_limit_deg) / 180.0 * ny))
    drop = max(0, min(ny // 2, drop))
    lat_top = 90.0 - drop * 180.0 / ny
    inner = ny - 2 * drop
    step = max(1, int(step))
    sny = max(1, int(round(inner / step)))
    snx = max(1, int(round(nx / step)))

    grid = []
    for j in range(sny + 1):
        fy = drop + inner * j / sny
        j0 = max(0, min(ny - 1, int(math.floor(fy))))
        ty = fy - j0
        j1 = min(ny, j0 + 1)
        row = []
        for i in range(snx + 1):
            fx = nx * i / snx
            i0 = int(math.floor(fx)) % nx
            tx = fx - math.floor(fx)
            i1 = (i0 + 1) % nx
            top = shade[j0][i0] * (1.0 - tx) + shade[j0][i1] * tx
            bottom = shade[j1][i0] * (1.0 - tx) + shade[j1][i1] * tx
            row.append(top * (1.0 - ty) + bottom * ty)
        row[snx] = row[0]
        grid.append(row)
    return grid, snx, sny, lat_top


def _with_moat(source, nx: int, ny: int):
    """Сетка с полосой `MOAT` по всем четырём краям."""
    row = [MOAT] * (nx + 3)
    return [list(row)] + [[MOAT] + list(values) + [MOAT] for values in source] \
        + [list(row)]


def _bands(grid, nx: int, ny: int, lat_top: float, thresholds,
           tolerance_deg: float):
    """Полосы `[(low, high, polygons)]` по равномерной сетке с набивкой."""
    coarse = _with_moat(grid, nx, ny)
    segments = vector.segments_for_levels(coarse, nx + 2, ny + 2, thresholds)
    step_x = 360.0 / nx
    step_y = (lat_top * 2.0) / ny
    bands = []
    for index in range(len(thresholds) - 1):
        low, high = thresholds[index], thresholds[index + 1]
        polygons = vector.level_polygons(
            coarse, nx + 2, ny + 2, low,
            width=step_x * (nx + 2), height=step_y * (ny + 2),
            tolerance_deg=tolerance_deg, segments=segments[low],
            x_offset=1.0, y_offset=1.0, lat_top=lat_top,
        )
        if not polygons and index == 0:
            # Ниже минимальной тени карта освещена целиком — базовая заливка.
            base = [(-180.0, -lat_top), (180.0, -lat_top),
                    (180.0, lat_top), (-180.0, lat_top), (-180.0, -lat_top)]
            polygons = [[vector.densify_ring(base)]]
        bands.append((low, high, polygons))
    return bands


def build_hillshade_vector(field, nx: int, ny: int, *, levels: int = 12,
                           light=(315.0, 45.0),
                           planet_radius_km: float = 9556.5,
                           lat_limit_deg: float = 85.0,
                           grid_step: int = 3,
                           smoothing_cells: int = 1,
                           tolerance_deg: float = 0.08,
                           shade=None):
    """Строит GeoJSON-коллекцию и возвращает `(collection, bands, shade, range)`.

    `shade` — сглаженное поле полного разрешения: с ним сверяются знак
    освещения и яркость. Готовое поле можно передать аргументом `shade` —
    тогда второй расчёт не нужен.
    `bands` — полосы по равномерной контурной сетке (для площади и числа
    полигонов).
    """
    if shade is None:
        shade = shade_grid(field, nx, ny, light, planet_radius_km)
        shade = smooth_shade(shade, nx, ny, smoothing_cells)
    thresholds = shade_levels(levels)
    grid, snx, sny, lat_top = resample_shade(
        shade, nx, ny, lat_limit_deg, grid_step,
    )
    bands = _bands(grid, snx, sny, lat_top, thresholds, tolerance_deg)
    colors = [shade_color((low + high) * 0.5) for low, high, _ in bands]
    collection = geojson.hillshade_collection(bands, colors)
    shade_min = min(min(row) for row in shade)
    shade_max = max(max(row) for row in shade)
    return collection, bands, shade, (shade_min, shade_max)


def write_hillshade_vector(path, field, nx: int, ny: int, *, levels: int = 12,
                           light=(315.0, 45.0),
                           planet_radius_km: float = 9556.5,
                           lat_limit_deg: float = 85.0,
                           grid_step: int = 3,
                           smoothing_cells: int = 1,
                           tolerance_deg: float = 0.08,
                           shade=None) -> dict:
    """Пишет `relief-hillshade.geojson` и возвращает блок отчёта.

    Контракт отчёта: `{file, bytes, levels}` — ровно эти три ключа, `levels` —
    запрошенное число градаций (в файле столько же фич, если ни одна полоса не
    пуста). Готовое сглаженное поле передаётся через `shade` и считается один
    раз на весь прогон.
    """
    collection, _bands_data, _shade, _range = build_hillshade_vector(
        field, nx, ny, levels=levels, light=light,
        planet_radius_km=planet_radius_km, lat_limit_deg=lat_limit_deg,
        grid_step=grid_step, smoothing_cells=smoothing_cells,
        tolerance_deg=tolerance_deg, shade=shade,
    )
    target = Path(path)
    size = geojson.write_collection(target, collection)
    return {
        "file": str(target),
        "bytes": size,
        "levels": levels,
    }
