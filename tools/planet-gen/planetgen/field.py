"""Непрерывное поле высот из границ плит (`L1`, Спека Г §5.1).

Поле считается как точная функция координат: база по типу коры, рельеф у границы
по её типу и относительной скорости, плюс шум. Никакой сетки в модели нет —
сетка нужна только чтобы получить пояса, и её разрешение является параметром
генерации, а не свойством планеты.

Рельеф границы асимметричен, и это не косметика: на субдукции океаническая
сторона получает жёлоб, а континентальная — горный пояс; при коллизии горы
встают с обеих сторон. Раньше подъём был симметричным, и горы вырастали прямо
в океане.
"""

from __future__ import annotations

import math

from array import array

from .plates import Plate
from .rng import create

# Один градус по меридиану при R = 1,5 R⊕ (Спека А, §2.5).
KM_PER_DEGREE = 166.8
# База высот по типу коры, ширина поясов и компенсация сходимости раньше были
# константами этого модуля; теперь это поля `PlanetParams` (base_*_m,
# shelf_level_m, transform_ridge_m, convergence_scale) — их можно менять
# через `--set`, не правя код.


def _unit(lat_deg: float, lon_deg: float) -> tuple[float, float, float]:
    lat = math.radians(lat_deg)
    lon = math.radians(lon_deg)
    return (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))


def _cross(a, b):
    return (
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    )


def _dot(a, b) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _normalize(a):
    length = math.sqrt(_dot(a, a))
    if length < 1e-12:
        return (0.0, 0.0, 0.0)
    return (a[0] / length, a[1] / length, a[2] / length)


def _smoothstep(edge0: float, edge1: float, x: float) -> float:
    """Плавный переход 0→1 на отрезке; вне отрезка — константы."""
    if edge1 <= edge0:
        return 1.0 if x >= edge1 else 0.0
    t = (x - edge0) / (edge1 - edge0)
    if t <= 0.0:
        return 0.0
    if t >= 1.0:
        return 1.0
    return t * t * (3.0 - 2.0 * t)


class PlateMotion:
    """Скорость точки на плите в мм/год: `v = omega × r`."""

    def __init__(self, plate: Plate, radius_m: float):
        self.axis = _unit(plate.pole_lat, plate.pole_lon)
        # °/Myr → рад/год → мм/год на единичной сфере, потом умножим на радиус.
        self.omega_rad_per_year = math.radians(plate.omega_deg_my) / 1e6
        self.radius_m = radius_m

    def velocity(self, r):
        v = _cross(self.axis, r)
        scale = self.omega_rad_per_year * self.radius_m * 1000.0
        return (v[0] * scale, v[1] * scale, v[2] * scale)


def _boundary_kind(motion_i: PlateMotion, motion_j: PlateMotion, r, seed_i, seed_j):
    """Тип границы и скорость сближения в точке.

    Нормаль берётся в касательной плоскости из направления «от i к j», поэтому
    положительная нормальная скорость относительного движения — сближение.
    """
    approach_axis = _normalize(tuple(seed_j[k] - seed_i[k] for k in range(3)))
    normal = _normalize(tuple(approach_axis[k] - _dot(approach_axis, r) * r[k] for k in range(3)))
    vi = motion_i.velocity(r)
    vj = motion_j.velocity(r)
    relative = (vi[0] - vj[0], vi[1] - vj[1], vi[2] - vj[2])
    approach = _dot(relative, normal)
    if approach > 5.0:
        return "convergent", approach
    if approach < -5.0:
        return "divergent", approach
    return "transform", approach


def motion_components(motion_i, motion_j, r, seed_i, seed_j):
    """Относительная скорость плит в точке границы r: (сближение, сдвиг), мм/год.

    ``normal_speed`` — проекция v_i-v_j на нормаль границы (положительна при
    сближении); ``strike_speed`` — касательная (сдвиговая) компонента, скорость
    трансформ-фаулта. ``_boundary_kind`` отдаёт только нормаль и для сдвиговых
    границ имеет approach~0, поэтому скольжение фаулта нельзя мерить через
    |approach| — оно берётся из касательной: sqrt(|v_rel|^2 - normal^2).
    """
    approach_axis = _normalize(tuple(seed_j[k] - seed_i[k] for k in range(3)))
    normal = _normalize(tuple(
        approach_axis[k] - _dot(approach_axis, r) * r[k] for k in range(3)))
    vi = motion_i.velocity(r)
    vj = motion_j.velocity(r)
    relative = (vi[0] - vj[0], vi[1] - vj[1], vi[2] - vj[2])
    normal_speed = _dot(relative, normal)
    total_sq = _dot(relative, relative)
    strike_sq = max(0.0, total_sq - normal_speed * normal_speed)
    return normal_speed, math.sqrt(strike_sq)


def make_sphere_noise(rng, cells: int):
    """Значение шума в точке единичной сферы: решётка 3D, интерполяция трёхлинейная.

    Двумерный шум по развёртке неверен: у полюсов ячейка карты физически уже,
    поэтому все пятна вытягиваются вдоль меридианов, а у самого полюса
    схлопываются. Трёхмерная решётка, опрошенная единичным вектором, даёт
    изотропные пятна в любом месте сферы и не имеет шва по долготе.

    Решётка хранится в `array('f')`, а не в списке: куб 160³ — это четыре
    миллиона чисел, и в списке Python они занимают ~150 МБ против 17 МБ.
    """
    size = max(2, cells)
    data = array("f", (rng.uniform() * 2.0 - 1.0 for _ in range(size * size * size)))
    mask = size - 1
    power = size

    def sample(x: float, y: float, z: float) -> float:
        fx = (x * 0.5 + 0.5) * size
        fy = (y * 0.5 + 0.5) * size
        fz = (z * 0.5 + 0.5) * size
        i0 = int(math.floor(fx))
        j0 = int(math.floor(fy))
        k0 = int(math.floor(fz))
        tx = fx - i0
        ty = fy - j0
        tz = fz - k0
        sx = tx * tx * (3.0 - 2.0 * tx)
        sy = ty * ty * (3.0 - 2.0 * ty)
        sz = tz * tz * (3.0 - 2.0 * tz)

        xi0 = i0 & mask
        xi1 = (i0 + 1) & mask
        yi0 = j0 & mask
        yi1 = (j0 + 1) & mask
        zi0 = k0 & mask
        zi1 = (k0 + 1) & mask

        base = yi0 * power
        base1 = yi1 * power
        c000 = data[(xi0 + base + zi0 * power * power)]
        c100 = data[(xi1 + base + zi0 * power * power)]
        c010 = data[(xi0 + base1 + zi0 * power * power)]
        c110 = data[(xi1 + base1 + zi0 * power * power)]
        c001 = data[(xi0 + base + zi1 * power * power)]
        c101 = data[(xi1 + base + zi1 * power * power)]
        c011 = data[(xi0 + base1 + zi1 * power * power)]
        c111 = data[(xi1 + base1 + zi1 * power * power)]

        top = (c000 * (1 - sx) + c100 * sx) * (1 - sy) + (c010 * (1 - sx) + c110 * sx) * sy
        bottom = (c001 * (1 - sx) + c101 * sx) * (1 - sy) + (c011 * (1 - sx) + c111 * sx) * sy
        return top * (1 - sz) + bottom * sz

    return sample


def make_sphere_fbm(rng, base_cells: int, octaves: int = 4, gain: float = 0.5,
                    max_cells: int = 128):
    """Многооктавный шум на сфере: крупная форма плюс всё более мелкая деталь.

    Число ячеек удваивается на каждой октаве, а куб трёхмерный: 96 ячеек —
    это восемьсот тысяч чисел, 384 — уже пятьдесят шесть миллионов. Поэтому
    октавы, которые вышли бы за `max_cells`, отбрасываются: без этого
    высокочастотный шум (берег, извилистость) съедал минуты и гигабайты.
    """
    layers = []
    amplitude = 1.0
    total = 0.0
    cells = base_cells
    for _ in range(octaves):
        if layers and cells > max_cells:
            break
        layers.append((make_sphere_noise(rng, cells), amplitude))
        total += amplitude
        amplitude *= gain
        cells *= 2

    def sample(x: float, y: float, z: float) -> float:
        value = 0.0
        for noise, weight in layers:
            value += weight * noise(x, y, z)
        return value / total

    return sample


def _plate_neighbours(seeds, plate_count: int, samples: int = 240, half_w=None,
                      offset_east=None, offset_north=None):
    """Соседи плит по ячейкам Вороного.

    Перебирать все плиты в каждой точке слишком дорого: сорок восемь плит на
    двести шестьдесят тысяч точек — это шесть минут на прогон. Соседство
    считается один раз по грубой сетке: у каждой точки запоминается пара
    «ближайшая плита — плита через границу». Дальше в поле проверяются только
    эти пары.
    """
    neighbours = [set() for _ in range(plate_count)]
    half_w = half_w or [0.0] * plate_count
    rows = samples // 2
    for j in range(rows):
        v = (j + 0.5) / rows
        lat = math.radians(90.0 - 180.0 * v)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        for i in range(samples):
            u = (i + 0.5) / samples
            lon = math.radians(360.0 * u - 180.0)
            px = cos_lat * math.cos(lon)
            py = cos_lat * math.sin(lon)
            # Точка и зёрна обязаны быть в одном базисе: `_unit` возвращает
            # Z-вверх, поэтому здесь тоже (x, y, z) = (cos·cos, cos·sin, sin).
            rx, ry, rz = _displaced(px, py, sin_lat, offset_east, offset_north,
                                    u, (j + 0.5) / rows, samples, rows)
            best, best_s = 0, 2.0
            for index, (sx, sy, sz) in enumerate(seeds):
                value = 1.0 - (rx * sx + ry * sy + rz * sz) - half_w[index]
                if value < best_s:
                    best, best_s = index, value
            # Соседом считается плита, до которой расстояние по сетке мало.
            for offset in ((1, 0), (0, 1)):
                ni = (i + offset[0]) % samples
                nj = j + offset[1]
                if nj >= rows:
                    continue
                v2 = (nj + 0.5) / rows
                lat2 = math.radians(90.0 - 180.0 * v2)
                lon2 = math.radians(360.0 * (ni + 0.5) / samples - 180.0)
                qx = math.cos(lat2) * math.cos(lon2)
                qy = math.cos(lat2) * math.sin(lon2)
                qz = math.sin(lat2)
                qx, qy, qz = _displaced(qx, qy, qz, offset_east, offset_north,
                                        (ni + 0.5) / samples, v2, samples, rows)
                other, other_s = 0, 2.0
                for index, (sx, sy, sz) in enumerate(seeds):
                    value = 1.0 - (qx * sx + qy * sy + qz * sz) - half_w[index]
                    if value < other_s:
                        other, other_s = index, value
                if other != best:
                    neighbours[best].add(other)
                    neighbours[other].add(best)

    # Граф по сетке может пропустить ребро у тонких ячеек, а вместе с ним
    # и настоящую границу — тогда высота у этой точки считается без учёта
    # соседа и получается ступень. Поэтому каждый список дополняется
    # ближайшими зёрнами: у настоящего соседа по Вороному угол между зёрнами
    # мал, значит он заведомо попадает в ближайшие.
    pair = []
    for a in seeds:
        pair.append([
            math.acos(max(-1.0, min(1.0, _dot(a, b)))) for b in seeds
        ])
    for index in range(plate_count):
        nearest = sorted(range(plate_count), key=lambda k: pair[index][k])[:10]
        neighbours[index].update(k for k in nearest if k != index)

    return [sorted(item) for item in neighbours]

    return [sorted(item) for item in neighbours]


def _velocity_field(seeds, motions, cont_values, samples_x: int, samples_y: int,
                    blend_deg: float, blur_passes: int, convergence_scale: float = 3.0):
    """Скорость, сглаженная по плитам, и её сходимость.

    Тип границы нельзя брать «по паре ближайших плит»: при переходе к другой
    паре скаляр `v_rel · n` меняется скачком, и жёлоб субдукции включается сразу
    на целой полосе — на карте это обрыв в 4,4 км. Здесь скорость сначала
    смешивается по окрестным плитам (`v = Σ wₖvₖ / Σ wₖ`), потом по ней
    считается сходимость `−∇·v`. Обе величины — гладкие поля.
    """
    vx = [[0.0] * samples_x for _ in range(samples_y)]
    vy = [[0.0] * samples_x for _ in range(samples_y)]

    for j in range(samples_y):
        lat = math.radians(90.0 - 180.0 * (j + 0.5) / samples_y)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        for i in range(samples_x):
            lon = math.radians(360.0 * (i + 0.5) / samples_x - 180.0)
            r = (cos_lat * math.cos(lon), sin_lat, cos_lat * math.sin(lon))
            east = _normalize(_cross((0.0, 0.0, 1.0), r))
            north = _cross(r, east)

            weight_sum = 0.0
            acc_x = 0.0
            acc_y = 0.0
            for index, seed_vec in enumerate(seeds):
                angle = math.degrees(math.acos(max(-1.0, min(1.0, _dot(r, seed_vec)))))
                weight = 1.0 / (1.0 + (angle / blend_deg) ** 2)
                velocity = motions[index].velocity(r)
                acc_x += weight * _dot(velocity, east)
                acc_y += weight * _dot(velocity, north)
                weight_sum += weight
            vx[j][i] = acc_x / weight_sum
            vy[j][i] = acc_y / weight_sum

    closing = [[0.0] * samples_x for _ in range(samples_y)]
    for j in range(samples_y):
        up = max(0, j - 1)
        down = min(samples_y - 1, j + 1)
        span_y = down - up
        for i in range(samples_x):
            left = (i - 1) % samples_x
            right = (i + 1) % samples_x
            dvx = (vx[j][right] - vx[j][left]) / 2.0
            dvy = (vy[down][i] - vy[up][i]) / span_y if span_y else 0.0
            # Сходимость: положительная там, где поле скоростей сжимается.
            # Множитель `blend_deg` возвращает масштаб: разность скоростей
            # размазана по `blend_deg` клеткам, а нужна разность на границе.
            # `CONVERGENCE_SCALE` компенсирует занижение от сглаживания:
            # 99-й процентиль поля около 14 мм/год, а на реальных границах
            # сближение 20…80 мм/год, то есть сглаживание занижает примерно вдвое.
            closing[j][i] = -(dvx + dvy) * blend_deg * convergence_scale

    for _ in range(max(1, blur_passes)):
        for j in range(samples_y):
            row = closing[j]
            previous = row[-1]
            for i in range(samples_x):
                current = row[i]
                row[i] = 0.25 * previous + 0.5 * current + 0.25 * row[(i + 1) % samples_x]
                previous = current
        for j in range(samples_y):
            above = closing[max(0, j - 1)]
            row = closing[j]
            below = closing[min(samples_y - 1, j + 1)]
            for i in range(samples_x):
                row[i] = 0.25 * above[i] + 0.5 * row[i] + 0.25 * below[i]

    return closing


def _blurred_crust(seeds, cont_values, samples_x: int, samples_y: int, blur_passes: int,
                   half_w=None, offset_east=None, offset_north=None, labels_out=None):
    """Гладкая доля континентальной коры: карта коры, размытая по сетке.

    Считать долю по соседям в каждой точке оказалось ненадёжно: если граф
    соседства пропускает ребро, доля коры становится дискретной (0 или 1),
    и база высоты прыгает на 4,8 км — обрыв. Здесь карта коры строится один раз
    по грубой сетке и размывается несколько раз, поэтому доля непрерывна
    по построению, независимо от полноты графа.
    """
    grid = [[0.0] * samples_x for _ in range(samples_y)]
    labels = [[0] * samples_x for _ in range(samples_y)] if labels_out else None
    half_w = half_w or [0.0] * len(seeds)
    for j in range(samples_y):
        lat = math.radians(90.0 - 180.0 * (j + 0.5) / samples_y)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        row = grid[j]
        for i in range(samples_x):
            lon = math.radians(360.0 * (i + 0.5) / samples_x - 180.0)
            px = cos_lat * math.cos(lon)
            py = cos_lat * math.sin(lon)
            # Кора считается по той же сдвинутой точке, что и высоты, и в том же
            # базисе, что у зёрен: без этого берег повторял прямой стык плит,
            # а полярные шапки вообще оказывались на чужой территории.
            rx, ry, rz = _displaced(px, py, sin_lat, offset_east, offset_north,
                                    (i + 0.5) / samples_x, (j + 0.5) / samples_y,
                                    samples_x, samples_y)
            best, best_s = 0, 2.0
            for index, (sx, sy, sz) in enumerate(seeds):
                value = 1.0 - (rx * sx + ry * sy + rz * sz) - half_w[index]
                if value < best_s:
                    best, best_s = index, value
            row[i] = cont_values[best]
            if labels is not None:
                labels[j][i] = best

    for _ in range(max(1, blur_passes)):
        # Размытие по долготе с заворотом и по широте с отражением краёв.
        for j in range(samples_y):
            row = grid[j]
            previous = row[-1]
            for i in range(samples_x):
                current = row[i]
                row[i] = 0.25 * previous + 0.5 * current + 0.25 * row[(i + 1) % samples_x]
                previous = current
        for j in range(samples_y):
            above = grid[max(0, j - 1)]
            row = grid[j]
            below = grid[min(samples_y - 1, j + 1)]
            for i in range(samples_x):
                row[i] = 0.25 * above[i] + 0.5 * row[i] + 0.25 * below[i]

    return grid, labels

def _boundary_grids(seeds, motions, cont_values, crust_grid, closing_grid, neighbours,
                    pair_rad, params, samples_x: int, samples_y: int, blur_passes: int,
                    half_w=None, offset_east=None, offset_north=None):
    """Вклад границ плит как гладкие поля.

    Раньше подъём, жёлоб и хребет считались прямо в точке: `доля_коры × скорость
    сходимости × затухание`. Произведение непрерывно, но его градиент там, где
    доля коры меняется быстро, огромен — при снятом потолке это давало обрывы
    в километры. Здесь те же величины считаются на грубой сетке, размываются и
    только потом выбираются билинейно, поэтому масштаб подъёма можно поднимать
    сколько угодно.

    Поля безразмерные (кроме затухания): множители-параметры применяются при
    выборке, чтобы правка параметра не требовала пересчёта.
    """
    keys = ("converge", "trench", "ridge", "rift", "transform")
    grids = {key: [[0.0] * samples_x for _ in range(samples_y)] for key in keys}
    half_w = half_w or [0.0] * len(seeds)
    to_degrees = 57.29577951308232
    blend_speed = max(0.5, params.boundary_blend_mm_yr)
    belt = max(0.2, params.belt_width_deg)

    for j in range(samples_y):
        lat = math.radians(90.0 - 180.0 * (j + 0.5) / samples_y)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        cont_row = crust_grid[j]
        closing_row = closing_grid[j]
        rows = [grids[key][j] for key in keys]
        for i in range(samples_x):
            lon = math.radians(360.0 * (i + 0.5) / samples_x - 180.0)
            px = cos_lat * math.cos(lon)
            py = cos_lat * math.sin(lon)
            rx, ry, rz = _displaced(px, py, sin_lat, offset_east, offset_north,
                                    (i + 0.5) / samples_x, (j + 0.5) / samples_y,
                                    samples_x, samples_y)

            best = 0
            best_spread = 2.0
            for index, (sx, sy, sz) in enumerate(seeds):
                value = 1.0 - (rx * sx + ry * sy + rz * sz) - half_w[index]
                if value < best_spread:
                    best, best_spread = index, value

            edge_deg = 1e9
            neighbour = -1
            pair = pair_rad[best]
            for index in neighbours[best]:
                angle_between = pair[index]
                if angle_between < 1e-9:
                    continue
                sx, sy, sz = seeds[index]
                spread = 1.0 - (rx * sx + ry * sy + rz * sz) - half_w[index]
                distance = (spread - best_spread) / angle_between * to_degrees
                if distance < edge_deg:
                    edge_deg, neighbour = distance, index
            if neighbour < 0:
                edge_deg = 1e6

            falloff = math.exp(-((edge_deg / belt) ** 2))
            if falloff < 1e-6:
                continue

            cont = cont_row[i]
            closing = closing_row[i]
            w_conv = _smoothstep(0.0, blend_speed, closing)
            w_div = _smoothstep(0.0, blend_speed, -closing)
            w_trans = max(0.0, 1.0 - w_conv - w_div)

            rows[0][i] = w_conv * max(closing, 0.0) * falloff
            rows[1][i] = w_conv * (1.0 - cont) * falloff
            rows[2][i] = w_div * (1.0 - cont) * falloff
            rows[3][i] = w_div * cont * falloff
            rows[4][i] = w_trans * falloff

    for key in keys:
        _blur_grid(grids[key], samples_x, samples_y, blur_passes)
    return grids


def _blur_grid(grid, samples_x: int, samples_y: int, passes: int) -> None:
    """Размытие сетки: по долготе с заворотом, по широте с отражением краёв."""
    for _ in range(max(1, passes)):
        for j in range(samples_y):
            row = grid[j]
            previous = row[-1]
            for i in range(samples_x):
                current = row[i]
                row[i] = 0.25 * previous + 0.5 * current + 0.25 * row[(i + 1) % samples_x]
                previous = current
        for j in range(samples_y):
            above = grid[max(0, j - 1)]
            row = grid[j]
            below = grid[min(samples_y - 1, j + 1)]
            for i in range(samples_x):
                row[i] = 0.25 * above[i] + 0.5 * row[i] + 0.25 * below[i]


def _sample_grid(grid, samples_x: int, samples_y: int, u: float, v: float) -> float:
    """Билинейная выборка из сетки с заворотом по долготе."""
    fx = u * samples_x - 0.5
    fy = v * samples_y - 0.5
    i0 = int(math.floor(fx))
    j0 = int(math.floor(fy))
    tx = fx - i0
    ty = fy - j0
    i0 %= samples_x
    i1 = (i0 + 1) % samples_x
    j0 = max(0, min(samples_y - 1, j0))
    j1 = max(0, min(samples_y - 1, j0 + 1))
    top = grid[j0][i0] * (1.0 - tx) + grid[j0][i1] * tx
    bottom = grid[j1][i0] * (1.0 - tx) + grid[j1][i1] * tx
    return top * (1.0 - ty) + bottom * ty


def _sample_nodes(grid, samples_x: int, samples_y: int, u: float, v: float) -> float:
    """Билинейная выборка из сетки, заданной в узлах (0…samples)."""
    fx = u * samples_x
    fy = v * samples_y
    i0 = int(math.floor(fx))
    j0 = int(math.floor(fy))
    tx = fx - i0
    ty = fy - j0
    i0 %= samples_x
    i1 = (i0 + 1) % samples_x
    j0 = max(0, min(samples_y, j0))
    j1 = max(0, min(samples_y, j0 + 1))
    top = grid[j0][i0] * (1.0 - tx) + grid[j0][i1] * tx
    bottom = grid[j1][i0] * (1.0 - tx) + grid[j1][i1] * tx
    return top * (1.0 - ty) + bottom * ty


def _offset_grids(warp_east, warp_north, wiggle_east, wiggle_north,
                  warp_rad: float, wiggle_rad: float,
                  samples_x: int = 360, samples_y: int = 180,
                  polar_taper_deg: float = 25.0):
    """Смещение точки выборки: искажение пространства плюс извилистость границ.

    Считается один раз на грубой сетке и дальше выбирается билинейно, поэтому
    карта коры, поля границ и основное поле видят одну и ту же геометрию. Раньше
    кора и пояса строились по прямым биссектрисам Вороного, а искажение получало
    только поле высот — из-за этого берег был угловатым, а горный пояс уже
    изогнутым.
    """
    east = [[0.0] * (samples_x + 1) for _ in range(samples_y + 1)]
    north = [[0.0] * (samples_x + 1) for _ in range(samples_y + 1)]
    taper_start = max(1e-6, polar_taper_deg)
    for j in range(samples_y + 1):
        lat = 90.0 - 180.0 * j / samples_y
        # Смещение гаснет к полюсу: иначе точка у полюса уезжает на десятки
        # градусов, и полярная плита-шапка остаётся без территории.
        taper = _smoothstep(0.0, taper_start, 90.0 - abs(lat))
        for i in range(samples_x + 1):
            lon = 360.0 * i / samples_x - 180.0
            x, y, z = _unit(lat, lon)
            east[j][i] = taper * (warp_east(x, y, z) * warp_rad
                                  + wiggle_east(x, y, z) * wiggle_rad)
            north[j][i] = taper * (warp_north(x, y, z) * warp_rad
                                   + wiggle_north(x, y, z) * wiggle_rad)
    return east, north


def _displaced(px, py, pz, offset_east, offset_north, u: float, v: float,
               samples_x: int, samples_y: int):
    """Точка на сфере, сдвинутая общим смещением из `_offset_grids`."""
    if offset_east is None:
        return (px, py, pz)
    base = (px, py, pz)
    tangent_e = _normalize(_cross((0.0, 0.0, 1.0), base))
    tangent_n = _cross(base, tangent_e)
    step_e = _sample_nodes(offset_east, samples_x, samples_y, u, v)
    step_n = _sample_nodes(offset_north, samples_x, samples_y, u, v)
    return _normalize(tuple(
        base[k] + tangent_e[k] * step_e + tangent_n[k] * step_n for k in range(3)
    ))


def build_field(plates: list[Plate], nx: int, ny: int, width: float, height: float,
                seed: int, algorithm: str, params=None,
                radius_m: float = 9556500.0, extras: dict | None = None) -> list[list[float]]:
    """Поле высот относительно уровня моря.

    Уровень моря — ноль по определению, а не подбирается: доля суши задаётся
    количеством континентальной коры (`solve_planet`). Так равнины остаются
    равнинами: их высота не зависит от того, сколько суши захотели.
    """
    if params is None:
        from .params import PlanetParams

        params = PlanetParams(plates_min=len(plates), plates_max=len(plates),
                              noise_m=550.0)

    rng = create(seed, "relief", algorithm)
    noise_broad = make_sphere_fbm(rng, params.noise_broad_cells,
                                  octaves=params.noise_octaves,
                                  gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    noise_hills = make_sphere_fbm(rng, params.noise_hills_cells,
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    warp_east = make_sphere_fbm(rng, params.warp_cells, octaves=params.noise_octaves,
                                gain=params.noise_gain, max_cells=params.max_noise_cells)
    warp_north = make_sphere_fbm(rng, params.warp_cells, octaves=params.noise_octaves,
                                 gain=params.noise_gain, max_cells=params.max_noise_cells)
    warp_rad = math.radians(max(0.0, params.warp_amplitude_deg))
    # Извилистость границ: сдвигает пояс гор и хребет относительно прямой
    # биссектрисы Вороного. Без этого срединные хребты выглядят как царапины,
    # проведённые линейкой через весь океан.
    noise_boundary = make_sphere_fbm(rng, params.boundary_noise_cells,
                                     octaves=params.noise_octaves, gain=params.noise_gain,
                                     max_cells=params.max_noise_cells)
    # Двухмасштабная извилистость границ: крупная октава гнёт границу целиком,
    # мелкая даёт заливы и мысы. Смещение попадает в общую сетку смещений,
    # поэтому им пользуются и кора, и пояса, и сами высоты.
    wiggle_rad = math.radians(max(0.0, params.boundary_wiggle_deg))
    wiggle_east = make_sphere_fbm(rng, params.wiggle_cells, octaves=params.noise_octaves,
                                  gain=params.noise_gain, max_cells=params.max_noise_cells)
    wiggle_north = make_sphere_fbm(rng, params.wiggle_cells, octaves=params.noise_octaves,
                                   gain=params.noise_gain, max_cells=params.max_noise_cells)
    offset_east, offset_north = _offset_grids(
        warp_east, warp_north, wiggle_east, wiggle_north, warp_rad, wiggle_rad,
        polar_taper_deg=params.polar_taper_deg,
    )
    # Мелкая деталь берега: включается только у уровня моря (см. ниже), иначе
    # рябила бы по всему полю.
    noise_coast = make_sphere_fbm(rng, params.coast_noise_cells,
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    # Детали рельефа: частота задана масштабом в градусах, поэтому отдельными
    # параметрами не управляется — масштаб и есть параметр.
    def cells_for(scale_deg: float) -> int:
        return max(3, int(round(180.0 / max(scale_deg, 0.5))))

    noise_plateau = make_sphere_fbm(rng, cells_for(params.land_plateau_scale_deg),
                                    octaves=params.noise_octaves, gain=params.noise_gain,
                                    max_cells=params.max_noise_cells)
    noise_basin = make_sphere_fbm(rng, cells_for(params.land_basin_scale_deg),
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    noise_fault = make_sphere_fbm(rng, cells_for(params.land_fault_scale_deg),
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    noise_mound = make_sphere_fbm(rng, cells_for(params.land_mound_scale_deg),
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    noise_ocean = make_sphere_fbm(rng, params.noise_hills_cells,
                                  octaves=params.noise_octaves, gain=params.noise_gain,
                                  max_cells=params.max_noise_cells)
    # Мелкая деталь рельефа: даёт изрезанность берегу на масштабе десятков
    # километров, которой не хватало при гладкой окраине.
    noise_detail = make_sphere_fbm(rng, params.noise_detail_cells,
                                   octaves=params.noise_octaves, gain=params.noise_gain,
                                   max_cells=params.max_noise_cells)

    motions = [PlateMotion(plate, radius_m) for plate in plates]
    seeds = [_unit(90.0 - plate.seed_point[1], plate.seed_point[0] - 180.0) for plate in plates]
    # «Континентальность» плиты: 1 — континентальная кора, 0 — океаническая,
    # 0,5 — смешанная. Из неё считается непрерывная доля континентальности
    # в точке, поэтому база высоты нигде не переключается скачком.
    cont_values = [
        {"continental": 1.0, "oceanic": 0.0, "mixed": 0.5}[plate.crust] for plate in plates
    ]
    # Веса плит в тех же единицах, что и `dot`: вес задан в квадратных градусах
    # карты, а сравнение идёт по `dot + w/2`, поэтому переводим в радианы.
    # Вес плиты уже в радианах² — в тех же единицах, что и `1 − dot` (≈θ²/2).
    # Раньше здесь стояло лишнее умножение на (π/180)², и поле считало почти
    # невзвешенный Вороной, а карта плит — взвешенный: границы коры и площади
    # расходились вдвое.
    half_w = [plate.weight for plate in plates]
    # Углы между зёрнами — постоянные пары, считаются один раз. Нужны, чтобы
    # перевести разность «1 − cos» в расстояние до биссектрисы без `acos`.
    pair_rad = []
    for a in seeds:
        row = []
        for b in seeds:
            row.append(math.acos(max(-1.0, min(1.0, _dot(a, b)))))
        pair_rad.append(row)

    fine_x, fine_y = params.fine_grid
    crust_blend = max(0.5, params.crust_blend_deg)
    blend_limit = crust_blend * 6.0
    to_degrees = 57.29577951308232
    blend_speed = max(0.5, params.boundary_blend_mm_yr)
    ridge_rise = params.ridge_axis_m - params.base_oceanic_m

    # Соседи каждой плиты по ячейкам Вороного. Нужны, чтобы у точки проверять
    # только реальных соседей, а не все сорок восемь плит: перебор всех давал
    # шесть минут на прогон. Граф считается один раз по грубой сетке.
    neighbours = _plate_neighbours(seeds, plate_count=len(seeds), half_w=half_w,
                                   offset_east=offset_east, offset_north=offset_north)
    crust_grid, plate_labels = _blurred_crust(
        seeds, cont_values, fine_x, fine_y,
        blur_passes=max(2, int(round(crust_blend * 2))),
        half_w=half_w, offset_east=offset_east, offset_north=offset_north,
        labels_out=True,
    )
    # База рельефа у каждой плиты своя: у суши — высота над уровнем моря, у
    # океана — глубина. Размывается так же, как доля коры, поэтому на стыке
    # двух плит высота переходит плавно, а не ступенькой.
    plate_bases = [plate.mean_height_m for plate in plates]
    plate_ages = [plate.age for plate in plates]
    # Базу размываем отдельно и слабо: у ядра коры ширина в градусах, а высота
    # плиты должна остаться своей. Раньше обе сетки размывались одним ядром,
    # и у мелких плит (радиус ~10°) высота стиралась в среднее по океану.
    cell_deg = 180.0 / fine_y
    base_passes = max(1, int(round(max(params.shelf_width_deg, 0.5) / cell_deg)))
    base_grid, _ignored = _blurred_crust(
        seeds, plate_bases, fine_x, fine_y,
        blur_passes=base_passes,
        half_w=half_w, offset_east=offset_east, offset_north=offset_north,
    )
    closing_grid = _velocity_field(seeds, motions, cont_values, fine_x, fine_y,
                                   crust_blend, max(2, int(round(crust_blend))),
                                   convergence_scale=params.convergence_scale)
    boundary = _boundary_grids(
        seeds, motions, cont_values, crust_grid, closing_grid, neighbours, pair_rad,
        params, fine_x, fine_y, blur_passes=max(2, int(round(crust_blend * 2))),
        half_w=half_w, offset_east=offset_east, offset_north=offset_north,
    )
    uplift_cap = params.max_uplift_m

    field: list[list[float]] = []
    coast_grid: list[list[float]] = []
    cont_grid: list[list[float]] = []
    for j in range(ny + 1):
        row = []
        coast_row: list[float] = []
        cont_row: list[float] = []
        y = height * j / ny
        lat0 = 90.0 - y
        for i in range(nx + 1):
            x = width * i / nx
            lon0 = x - 180.0
            base_r = _unit(lat0, lon0)

            # Искажение и извилистость берутся из общей сетки смещений: тогда
            # кора, пояса и высоты живут на одной геометрии границ.
            r = _displaced(base_r[0], base_r[1], base_r[2], offset_east, offset_north,
                           x / width, y / height, fine_x, fine_y)

            # 1 − cos угла до каждого зерна: монотонно по углу, без `acos`.
            rx, ry, rz = r
            best = 0
            best_spread = 2.0
            for index, (sx, sy, sz) in enumerate(seeds):
                value = 1.0 - (rx * sx + ry * sy + rz * sz) - half_w[index]
                if value < best_spread:
                    best, best_spread = index, value

            # Расстояние до ближайшей границы ячейки и сосед через неё.
            # Считается как `(s_k − s_best) / угол_между_зёрнами`: в плоском
            # приближении `s ≈ θ²/2`, поэтому получается расстояние до
            # биссектрисы в радианах. Берётся минимум по всем плитам, а не
            # «вторая ближайшая»: вторая ближайшая меняется скачком в точках
            # равного удаления от двух не-первых плит, и именно это давало
            # обрывы в 4,9 км внутри одной плиты.
            edge_deg = 1e9
            neighbor = -1
            pair = pair_rad[best]
            for index in neighbours[best]:
                angle_between = pair[index]
                if angle_between < 1e-9:
                    continue
                sx2, sy2, sz2 = seeds[index]
                spread = 1.0 - (rx * sx2 + ry * sy2 + rz * sz2) - half_w[index]
                dist_deg = (spread - best_spread) / angle_between * to_degrees
                if dist_deg < edge_deg:
                    edge_deg, neighbor = dist_deg, index

            # Доля континентальной коры берётся из размытой карты: она непрерывна
            # независимо от того, полон ли граф соседства.
            cont = _sample_grid(crust_grid, fine_x, fine_y, x / width, y / height)
            if neighbor < 0:
                neighbor = (best + 1) % len(seeds)
                edge_deg = 1e6

            # Шум извилистости: граница перестаёт быть прямой биссектрисой.
            edge_deg = max(
                0.0, edge_deg + params.boundary_noise_deg * noise_boundary(*r)
            )

            # База — из размытой карты плит: у каждой плиты своя высота или
            # глубина, поэтому океан больше не «размазан» одной константой.
            base_m = _sample_grid(base_grid, fine_x, fine_y, x / width, y / height)
            # Подводная окраина: только там, где коры разного типа. Множитель
            # `4·cont·(1−cont)` равен нулю на однотипной коре и единице на
            # середине перехода, поэтому между двумя океаническими плитами
            # ложного шельфа не возникает.
            shelf_strength = 4.0 * cont * (1.0 - cont)
            if shelf_strength > 1e-4:
                # Профиль окраины: плоская шельфовая полка, затем склон.
                # Раньше была одна гауссова горка, и шельф получался ступенькой.
                shelf_w = max(params.shelf_width_deg, 0.05)
                ratio = max(1.0, float(getattr(params, "shelf_slope_width_ratio", 2.5)))
                t_deg = edge_deg / shelf_w
                if t_deg <= 1.0:
                    shelf = 1.0
                elif t_deg < ratio:
                    shelf = (ratio - t_deg) / (ratio - 1.0)
                else:
                    shelf = 0.0
                shelf = shelf * shelf * (3.0 - 2.0 * shelf)  # smoothstep
                shelf = shelf ** max(0.2, float(getattr(params, "shelf_profile_power", 1.0)))
                base_m += (params.shelf_level_m - base_m) * shelf * shelf_strength

            height_m = base_m

            # Вклад границ берётся из гладких полей: они посчитаны на грубой
            # сетке и размыты, поэтому снятие потолка высоты не даёт обрывов.
            u = x / width
            v = y / height
            uplift = params.uplift_per_mm_yr * _sample_grid(
                boundary["converge"], fine_x, fine_y, u, v
            )
            if uplift_cap is not None:
                uplift = min(uplift, uplift_cap)
            height_m += uplift
            height_m -= params.trench_depth_m * _sample_grid(
                boundary["trench"], fine_x, fine_y, u, v
            )
            height_m += ridge_rise * _sample_grid(boundary["ridge"], fine_x, fine_y, u, v)
            height_m -= params.rift_valley_m * _sample_grid(
                boundary["rift"], fine_x, fine_y, u, v
            )
            height_m += params.transform_ridge_m * _sample_grid(
                boundary["transform"], fine_x, fine_y, u, v
            )

            # Шум считается один раз на точку: раньше `noise_broad` и
            # `noise_hills` вызывались по три раза с теми же аргументами.
            broad = noise_broad(*r)
            hills = noise_hills(*r)
            detail = noise_detail(*r)

            height_m += params.noise_m * (0.60 * broad + 0.40 * hills)
            height_m += params.coast_detail_m * detail

            # --- детали суши: плоскогорья, впадины, изломы, наросты -----------
            land_w = cont
            if land_w > 1e-3:
                plateau_value = noise_plateau(*r)
                basin_value = noise_basin(*r)
                fault_value = noise_fault(*r)
                mound_value = noise_mound(*r)
                # Плоскогорья и впадины — сглаженные площадки: берётся только
                # положительная или только отрицательная половина шума.
                height_m += params.land_plateau_m * land_w * max(0.0, plateau_value) ** 2
                height_m -= params.land_basin_depth_m * land_w * max(0.0, -basin_value) ** 2
                # Изломы — гребни: модуль шума даёт резкие линии вдоль разломов.
                ridge_line = 1.0 - abs(fault_value)
                height_m += (
                    params.land_fault_m * land_w
                    * max(0.0, ridge_line) ** params.land_fault_sharpness
                )
                # Наросты — частые бугры поверх всего.
                height_m += params.land_mound_m * land_w * max(0.0, mound_value) ** 2
                # Равнины: на низменностях крупный рельеф гасится, иначе суша
                # состоит из одних гор и впадин.
                height_m += params.land_roughness_m * land_w * detail
                flatten = params.land_plain_flatness * land_w * max(0.0, -plateau_value)
                if flatten > 0.0:
                    excursion = height_m - base_m
                    height_m -= excursion * min(1.0, flatten)

            # Мелкая деталь берега: шум считается здесь, а применяется ниже, когда
            # станет известен настоящий уровень моря (он подбирается квантилем по
            # готовому полю и вовсе не обязан быть нулём).
            coast_noise_value = 0.0
            if params.coast_roughness_m > 0.0:
                coast_noise_value = noise_coast(*r)

            # Крупный рельеф континентов: низменности, плато, нагорья. Без него
            # вся суша стоит на одной высоте, и доля суши меняется скачком —
            # поднял уровень на 100 м, и исчезла половина материков.
            height_m += params.land_relief_m * cont * broad

            # Абиссальные холмы: только на океанической коре и тем сильнее, чем
            # глубже. Без этого океан — ровное синее поле.
            oceanic = 1.0 - cont
            if oceanic > 1e-4:
                deepness = ((params.base_continental_m - height_m)
                            / (params.base_continental_m - params.base_oceanic_m))
                deepness = max(0.0, min(1.0, deepness))
                height_m += params.abyssal_hills_m * oceanic * deepness * hills
                height_m += params.ocean_roughness_m * oceanic * noise_ocean(*r)
                # Термическая субсиденция: чем дальше от собственной границы
                # плиты (то есть чем «старше» кора), тем глубже. Меряется
                # угловым расстоянием от зерна в долях радиуса плиты.
                radius_rad = math.radians(max(plates[best].radius_deg, 1.0))
                spread = max(0.0, best_spread)
                limit = 1.0 - math.cos(radius_rad)
                if limit > 1e-9:
                    age_fraction = min(1.0, math.sqrt(spread / limit))
                    height_m -= (params.ocean_thermal_depth_m * plate_ages[best]
                                 * age_fraction * oceanic)

            row.append(height_m)
            cont_row.append(cont)
            if params.coast_roughness_m > 0.0:
                coast_row.append(coast_noise_value)
        field.append(row)
        cont_grid.append(cont_row)
        if params.coast_roughness_m > 0.0:
            coast_grid.append(coast_row)

    _flatten_poles(field, ny, blend_rows=params.polar_blend_rows)

    # Мелкая деталь берега применяется после сборки поля: уровень моря — это
    # квантиль по готовым высотам (для этой планеты около −1,4 км), а не ноль.
    if params.coast_roughness_m > 0.0:
        level = _quantile_level(field, params.land_fraction)
        window_m = max(1.0, params.coast_noise_window_m)
        for j, row in enumerate(field):
            noise_row = coast_grid[j]
            for i in range(len(row)):
                window = math.exp(-(((row[i] - level) / window_m) ** 2))
                if window > 1e-4:
                    row[i] += params.coast_roughness_m * window * noise_row[i]

    if extras is not None and plate_labels is not None:
        extras["labels"] = plate_labels
        extras["labelGrid"] = (len(plate_labels[0]), len(plate_labels))
    if extras is not None:
        extras["contGrid"] = cont_grid

    return field


def _flatten_poles(field: list[list[float]], ny: int, blend_rows: int = 8) -> None:
    """Делает полюса точками: на широте ±90° все долготы — одно место.

    Раньше кромки `y = 0` и `y = H` сшивались между собой, как на торе. Для
    развёртки это неверно: `y = 0` — северный полюс, `y = H` — южный, это
    разные точки, и сшивка давала обрыв высот ровно по краям карты — на глобусе
    он виден как ступень у полюсов.

    Правильно — выровнять каждую полюсную строку по среднему и плавно свести
    к обычному рельефу за `blend_rows` строк вглубь.

    Среднее берётся по кольцу в паре строк от полюса, а не по самой полюсной
    строке: шум на сфере у полюса сходится в точку и даёт на самой точке
    всплеск или яму в сотни метров — на глобусе это дырка ровно в полюсе.
    """
    reference_offsets = (2, 3, 4)
    for pole_row, step in ((0, 1), (ny, -1)):
        reference = [field[pole_row + step * offset] for offset in reference_offsets]
        total = sum(sum(row) for row in reference)
        pole_mean = total / sum(len(row) for row in reference)
        for offset in range(blend_rows):
            weight = 1.0 - offset / blend_rows
            row = field[pole_row + step * offset]
            for index in range(len(row)):
                row[index] = row[index] * (1.0 - weight) + pole_mean * weight


def land_fraction_of(field: list[list[float]]) -> float:
    """Доля площади суши с учётом сужения к полюсам.

    Ячейка развёртки у полюса физически уже, чем у экватора: её площадь
    пропорциональна `cos(lat)`. Без веса приполярные области считаются
    «по карте», а не по планете, и доля суши выходит неверной.
    """
    ny = len(field) - 1
    weight_sum = 0.0
    land_sum = 0.0
    for j, row in enumerate(field):
        lat = 90.0 - 180.0 * j / ny
        weight = max(math.cos(math.radians(lat)), 1e-6)
        weight_sum += weight * len(row)
        land_sum += weight * sum(1 for value in row if value > 0.0)
    return land_sum / weight_sum if weight_sum else 0.0


def solve_planet(seed: int, width: float, height: float, params, algorithm: str,
                 extras: dict | None = None):
    """Плиты и поле, у которых доля суши равна параметру.

    База рельефа у каждой плиты своя (суша положительная, океан
    отрицательный), поэтому поле собирается один раз, а доля суши
    выставляется сдвигом датума на квантиль. Сдвиг возвращается в `extras`
    как `seaLevelOffsetM` — он же пишется в отчёт.
    """
    from .plates import build_plates

    target = params.land_fraction
    plates = build_plates(
        seed, width, height, (params.plates_min, params.plates_max), algorithm,
        (params.omega_min, params.omega_max), params.omegas(), target,
        points_range=(params.plate_points_min, params.plate_points_max),
        radius_range=(params.plate_radius_min_deg, params.plate_radius_max_deg),
        radius_weight=params.plate_radius_weight,
        grid=params.plate_radius_grid,
        vector_coverage=params.vector_coverage,
        polar_plates=params.polar_plates,
        cap_min_plates=params.cap_min_plates,
        crust_bonus=params.crust_target_bonus,
        cap_crust=(params.north_cap_crust, params.south_cap_crust),
        cap_radius_deg=params.polar_cap_radius_deg,
        land_elevation=(params.land_elevation_min_m, params.land_elevation_max_m),
        ocean_depth=(params.ocean_depth_min_m, params.ocean_depth_max_m),
    )

    # Тектоника во времени: шаг вперёд (или продолжение с сохранённого момента)
    # выполняется ДО расчёта рельефа, чтобы рельеф строился по сдвинутым плитам.
    _tec_steps = int(getattr(params, "tectonic_steps", 0) or 0)
    _tec_resume = getattr(params, "tectonic_resume", "") or ""
    if _tec_steps > 0 or _tec_resume:
        from .tectonics import run_steps as _run_tectonic_steps
        _tec = _run_tectonic_steps(
            plates, _tec_steps, float(params.tectonic_step_my),
            getattr(params, "tectonic_dir", "") or None,
            resume_dir=_tec_resume or None,
            grid=params.plate_radius_grid,
            width=width, height=height,
            points_range=(params.plate_points_min, params.plate_points_max),
            vector_coverage=params.vector_coverage,
            export_history=True,
        )
        plates = _tec["plates"]
        params_tectonics = _tec["summary"]
        if extras is not None:
            extras["tectonics"] = params_tectonics
    def build(current_plates):
        # Данные сборки (метки плит, маска коры) нужны и здесь, и в отчёте,
        # поэтому собираются в один словарь, а не теряются в локальной копии.
        holder = extras if extras is not None else {}
        built = build_field(current_plates, *params.grid, width, height, seed, algorithm,
                            params, extras=holder)
        return built, holder

    field, info = build(plates)
    labels = info.get("labels")

    # Долю суши задаёт не сдвиг всего поля (он мельчил океан), а «надводный
    # борт» континентов: поднимаются только клетки континентальной коры. Так
    # глубины океана остаются такими, как заданы параметрами, а суша выходит
    # из воды ровно на заказанную долю площади.
    # Маска суши берётся по коре плит из карты меток, а не по размытой доле
    # коры: размытие съедает края мелких плит, и площадь суши выходила вдвое
    # меньше заказанной. Здесь граница суши совпадает с границей плит.
    cont_grid = _land_mask_from_labels(labels, plates, len(field[0]) - 1, len(field) - 1)
    freeboard = 0.0
    if cont_grid is not None:
        freeboard = _land_freeboard(field, cont_grid, target)
        if freeboard:
            for j, row in enumerate(field):
                mask_row = cont_grid[j]
                for i in range(len(row)):
                    if mask_row[i] > 0.5:
                        row[i] += freeboard

    # Плагины рельефа применяются после сборки поля и до извлечения изолиний:
    # поэтому объект ландшафта меняет и высоты, и контуры на карте.
    applied = _run_plugins(field, *params.grid, width, height, params, extras)

    if extras is not None:
        extras["pluginsApplied"] = applied
        if labels is not None:
            extras["labels"] = labels
            extras["labelGrid"] = (len(labels[0]), len(labels))
        extras["landFreeboardM"] = freeboard
    return plates, field


def _land_mask_from_labels(labels, plates, nx: int, ny: int):
    """Маска суши по карте меток: 1 там, где плита континентальная."""
    if not labels:
        return None
    rows = len(labels)
    cols = len(labels[0])
    continental = {index for index, plate in enumerate(plates)
                   if plate.crust == "continental"}
    if not continental:
        return None
    mask = []
    for j in range(ny + 1):
        row_labels = labels[min(rows - 1, int(j * rows / (ny + 1)))]
        mask.append([
            # Столбец `nx` — это тот же меридиан, что и нулевой, поэтому
            # индекс заворачивается: иначе на шве карты маска суши рвалась
            # и высота прыгала на сотни метров.
            1.0 if row_labels[int(round(i * cols / nx)) % cols] in continental else 0.0
            for i in range(nx + 1)
        ])
    return mask


def _run_plugins(field, nx: int, ny: int, width: float, height: float,
                 params, extras: dict | None) -> list[str]:
    """Загружает и применяет плагины рельефа, возвращая имена сработавших."""
    from .plugins import PluginContext, apply_plugins, load_plugins, parse_overrides

    directory = getattr(params, "plugin_dir", None)
    if not directory:
        return []
    overrides = parse_overrides(getattr(params, "plugin_overrides", []) or [])
    try:
        plugins = load_plugins(directory, overrides)
    except Exception as error:                 # noqa: BLE001
        print(f"каталог плагинов недоступен: {error}")
        return []
    if not plugins:
        return []
    context = PluginContext(field=field, nx=nx, ny=ny, width=width, height=height)
    applied = apply_plugins(plugins, context)
    if extras is not None:
        extras["pluginSummaries"] = [plugin.summary() for plugin in plugins]
    return applied


def _land_freeboard(field, cont_grid, target: float) -> float:
    """Подъём континентальных клеток, при котором суши ровно `target`.

    Океан не трогается: его глубины заданы параметрами плит. Поднимается
    только суша, и ровно настолько, чтобы над нулём оказалась заказанная доля
    площади (с весом `cos(lat)`). Решение ищется по отсортированным значениям,
    поэтому пересборка поля не нужна.
    """
    ny = len(field) - 1
    land_values: list[float] = []
    land_weights: list[float] = []
    fixed_above = 0.0
    total = 0.0
    for j, row in enumerate(field):
        lat = 90.0 - 180.0 * j / ny
        weight = max(math.cos(math.radians(lat)), 1e-6)
        mask_row = cont_grid[j]
        for i, value in enumerate(row):
            total += weight
            if mask_row[i] > 0.5:
                land_values.append(value)
                land_weights.append(weight)
            elif value > 0.0:
                fixed_above += weight
    if not land_values or total <= 0.0:
        return 0.0

    order = sorted(range(len(land_values)), key=lambda k: land_values[k])
    sorted_values = [land_values[k] for k in order]
    cumulative = []
    running = 0.0
    for k in order:
        running += land_weights[k]
        cumulative.append(running)

    goal = target * total
    if fixed_above >= goal:
        return 0.0

    land_total = cumulative[-1]
    if fixed_above + land_total < goal:
        # Даже вся суша над водой не даёт заказанной доли: доля ограничена
        # площадью континентальной коры, а не высотой.
        goal = fixed_above + land_total * 0.999

    import bisect

    low, high = -30000.0, 30000.0
    for _ in range(60):
        middle = 0.5 * (low + high)
        cut = bisect.bisect_right(sorted_values, -middle)
        share = fixed_above + (land_total - (cumulative[cut - 1] if cut else 0.0))
        if share < goal:
            low = middle
        else:
            high = middle
    return 0.5 * (low + high)


def _quantile_level(field: list[list[float]], target: float) -> float:
    """Уровень, при котором над водой окажется заданная доля площади.

    Значения взвешиваются по `cos(lat)`: площадь ячейки у полюса меньше, чем
    у экватора, поэтому простой квантиль по карте даёт другую долю на планете.
    """
    ny = len(field) - 1
    pairs = []
    for j, row in enumerate(field):
        lat = 90.0 - 180.0 * j / ny
        weight = max(math.cos(math.radians(lat)), 1e-6)
        for value in row:
            pairs.append((value, weight))
    if not pairs:
        return 0.0

    pairs.sort(key=lambda item: item[0])
    total_weight = sum(weight for _value, weight in pairs)
    goal = (1.0 - target) * total_weight
    accumulated = 0.0
    for value, weight in pairs:
        accumulated += weight
        if accumulated >= goal:
            return value
    return pairs[-1][0]


def _flip_one_plate(plates, to_continental: bool, land_elevation=None,
                    ocean_depth=None):
    """Меняет кору одной плиты: крупнейшей океанической или мельчайшей континентальной.

    Хотя бы по одной плите каждого типа сохраняется: без континентальной нет гор,
    без океанической нет рифтов.
    """
    if to_continental:
        candidates = [plate for plate in plates if plate.crust == "oceanic"]
        if not candidates:
            return None
        chosen = max(candidates, key=lambda plate: plate.area())
        chosen.crust = "continental"
        if land_elevation is not None:
            chosen.mean_height_m = 0.5 * (land_elevation[0] + land_elevation[1])
    else:
        candidates = [plate for plate in plates if plate.crust == "continental"]
        if len(candidates) < 2:
            return None
        chosen = min(candidates, key=lambda plate: plate.area())
        chosen.crust = "oceanic"
        if ocean_depth is not None:
            chosen.mean_height_m = -0.5 * (ocean_depth[0] + ocean_depth[1])
    return chosen

