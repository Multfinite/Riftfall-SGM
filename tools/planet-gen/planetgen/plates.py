"""Сборка карты тектоники: плиты на сфере, их свойства и контуры.

Плита задаётся зерном (единичным вектором на сфере), радиусом, типом коры и
эйлеровым полюсом. Геометрия считается **на сфере**: каждой точке сетки
достаётся ближайшая плита по угловому расстоянию (диаграмма степеней, где вес
задаёт целевой радиус), площади суммируются с весом `cos(lat)`, а контуры
трассируются по этой же карте меток.

Раньше ячейки строились Вороным в координатах карты — у полюсов они вытягивались
вдоль меридианов, и рельеф там «стягивался». Теперь карта меток сферическая,
поэтому плиты у полюсов такие же, как везде, и полярная шапка — настоящая шапка.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field

from .params import POLAR_PLATE_MODES
from .rng import DEFAULT_ALGORITHM, create

CRUST_TYPES = ("continental", "oceanic", "mixed")

# Скорости взяты из диапазона, в котором существует реальная тектоника:
# при R = 1,5 R⊕ это примерно 8…100 мм/год на «экваторе» полюса.
OMEGA_RANGE = (0.05, 0.60)

# Площадь считается в «нормированных квадратных градусах»: сумма по сетке
# взвешена `cos(lat)` и умножена на π/2, поэтому сумма площадей всех плит
# ровно равна `width × height`. Так доля суши остаётся долей карты, а не
# искажается сжатием к полюсам.
AREA_NORMALISATION = math.pi / 2.0


@dataclass
class Plate:
    plate_id: int
    seed_point: tuple[float, float]
    crust: str
    pole_lat: float
    pole_lon: float
    omega_deg_my: float
    cells: list[list[tuple[float, float]]] = field(default_factory=list)
    outline: list[list[tuple[float, float]]] = field(default_factory=list)
    # Вес диаграммы степеней в радианах²: поле высот ищет ближайшую плиту по
    # `dot + w`, поэтому вес обязан быть и там.
    weight: float = 0.0
    target_points: int = 0
    radius_deg: float = 0.0
    area_value: float = 0.0
    # База рельефа этой плиты: положительная у суши, отрицательная у океана.
    mean_height_m: float = 0.0
    # Псевдовозраст океанической коры (0…1): от него зависит термическая
    # субсиденция, то есть глубина растёт не одинаково у всех плит.
    age: float = 0.0

    def area(self) -> float:
        return self.area_value


def _unit_of(x: float, y: float, width: float, height: float):
    """Точка карты → единичный вектор; Z-вверх, как в поле высот."""
    lat = math.radians(90.0 - 180.0 * y / height)
    lon = math.radians(x - 180.0)
    return (
        math.cos(lat) * math.cos(lon),
        math.cos(lat) * math.sin(lon),
        math.sin(lat),
    )


def _map_of(unit, width: float, height: float):
    """Единичный вектор → точка карты (обратное к `_unit_of`)."""
    x, y, z = unit
    lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
    lon = math.degrees(math.atan2(y, x))
    return ((lon + 180.0) % 360.0, (90.0 - lat) * height / 180.0)


def _angle(a, b) -> float:
    dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
    return math.acos(max(-1.0, min(1.0, dot)))


def build_plates(
    seed: int, width: float, height: float, count: int | tuple[int, int],
    algorithm: str = DEFAULT_ALGORITHM,
    omega_range: tuple[float, float] = OMEGA_RANGE,
    omega_explicit: list[float] | None = None,
    land_fraction: float = 0.30,
    points_range: tuple[int, int] = (24, 160),
    radius_range: tuple[float, float] = (6.0, 24.0),
    radius_weight: float = 1.0,
    grid: tuple[int, int] = (720, 360),
    vector_coverage: bool = True,
    polar_plates: str = "random",
    cap_min_plates: int = 2,
    crust_bonus: float = 0.03,
    cap_crust: tuple[str, str] = ("land", "land"),
    cap_radius_deg: float = 6.0,
    land_elevation: tuple[float, float] = (200.0, 900.0),
    ocean_depth: tuple[float, float] = (3800.0, 5600.0),
) -> list[Plate]:
    """Раскладывает плиты по сфере и выдаёт им геометрию, кору и базовые высоты.

    `count` — либо точное число плит, либо пара границ: число берётся из потока
    сида, и карта остаётся воспроизводимой.

    Размер плиты задаётся её радиусом (`radius_range`, градусы), форму даёт
    сферический Вороной: вес `w = r²/2` делает плиту с большим радиусом
    крупнее, но границы остаются произвольными, а не круговыми.
    """
    rng = create(seed, "plates", algorithm)
    low, high = (count, count) if isinstance(count, int) else (count[0], count[1])
    plate_count = max(1, rng.randint(low, high))

    # Одно решение на оба полюса [А]: must - обе шапки, never - ни одной,
    # random - жеребьёвка по сиду (детерминированная).
    cap_signs: list[int] = []
    if polar_plates not in POLAR_PLATE_MODES:
        raise ValueError(f"polar_plates must be one of {sorted(POLAR_PLATE_MODES)}, got {polar_plates!r}")
    if polar_plates == "must":
        if plate_count < cap_min_plates + 1:
            raise ValueError("polar_plates=must needs at least 3 plates (two caps plus one)")
        cap_signs = [+1, -1]
    elif polar_plates == "random":
        if plate_count >= cap_min_plates and rng.uniform_range(0.0, 1.0) < 0.5:
            cap_signs.append(+1)
        if plate_count > len(cap_signs) + 1 and rng.uniform_range(0.0, 1.0) < 0.5:
            cap_signs.append(-1)
    cap_index = set(range(len(cap_signs)))

    # --- радиусы: сначала шапки, затем остальные из диапазона -----------------
    radius_deg = [0.0] * plate_count
    for index, _sign in enumerate(cap_signs):
        radius_deg[index] = cap_radius_deg
    for index in range(len(cap_signs), plate_count):
        radius_deg[index] = rng.uniform_range(radius_range[0], radius_range[1])

    # --- зёрна: шапки в полюсах, остальные — «дротиками» на сфере --------------
    units: list[tuple[float, float, float] | None] = [None] * plate_count
    for index, sign in enumerate(cap_signs):
        units[index] = (0.0, 0.0, 1.0 if sign > 0 else -1.0)

    order = list(range(len(cap_signs), plate_count))
    order = rng.shuffled(order)
    order.sort(key=lambda index: -radius_deg[index])
    floor_gap = math.radians(radius_range[0]) * 0.5
    guard = 0
    for index in order:
        radius_i = math.radians(max(radius_deg[index], 0.5))
        while True:
            guard += 1
            if guard > plate_count * 600:
                floor_gap *= 0.7
                guard = plate_count * 200
                if floor_gap < 1e-3:
                    raise RuntimeError("не удалось разложить зёрна плит на сфере")
            lat = math.degrees(math.asin(rng.uniform_range(-1.0, 1.0)))
            lon = rng.uniform_range(-180.0, 180.0)
            candidate = _unit_of((lon + 180.0) % 360.0, (90.0 - lat) * height / 180.0,
                                 width, height)
            ok = True
            for other, spot in enumerate(units):
                if spot is None:
                    continue
                need = max(floor_gap, 0.55 * (radius_i + math.radians(radius_deg[other])))
                if _angle(candidate, spot) < need:
                    ok = False
                    break
            if ok:
                units[index] = candidate
                break
    seeds_units = [spot if spot else (0.0, 0.0, 1.0) for spot in units]

    # --- веса: шапкам столько, чтобы они дотянулись до своего радиуса ---------
    weights = [0.0] * plate_count
    for index in range(len(cap_signs), plate_count):
        weights[index] = radius_weight * 0.5 * math.radians(radius_deg[index]) ** 2
    for index, sign in enumerate(cap_signs):
        pole = (0.0, 0.0, 1.0 if sign > 0 else -1.0)
        reach = math.radians(cap_radius_deg)
        need = 0.0
        for other in range(plate_count):
            if other == index:
                continue
            theta = _angle(pole, seeds_units[other])
            if theta <= reach:
                continue
            need = max(need, weights[other] + math.cos(theta - reach) - math.cos(reach))
        weights[index] = max(0.0, need)

    # --- векторное покрытие (по умолчанию) или legacy-растр ---------------------
    if vector_coverage:
        # Векторный путь: ячейки, площади и контуры из planar vector_voronoi.
        # Никакого _label_grid / _areas / _rescue_small_plates / _cells_from_labels.
        from .vector_voronoi import vector_voronoi, build_vector_coverage, coverage_cell_areas

        sites_ll = []
        for su in seeds_units:
            x, y, z = su
            lon = math.degrees(math.atan2(y, x))
            lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
            sites_ll.append((lon, lat))

        cells_vv, _edges_vv = vector_voronoi(sites_ll)
        areas_frac = coverage_cell_areas(cells_vv)
        areas = [areas_frac.get(i, 0.0) * width * height for i in range(plate_count)]
        total_area = sum(areas) or 1.0

        cells = []
        for i in range(plate_count):
            poly = cells_vv.get(i, [])
            if not poly:
                cells.append([])
                continue
            ring = list(poly)
            if ring and ring[0] != ring[-1]:
                ring.append(ring[0])
            map_poly = [(lon + 180.0, 90.0 - lat) for lon, lat in ring]
            cells.append([map_poly] if len(map_poly) >= 3 else [])

        outlines = build_vector_coverage(seeds_units, weights, width=width, height=height,
                                        plate_count=plate_count)
    else:
        # Legacy-растр (только --no-vector-coverage).
        cols, rows = grid
        labels = _label_grid(seeds_units, weights, cols, rows, radius_deg)
        areas = _areas(labels, plate_count, width, height)
        for _ in range(8):
            empty = [index for index in range(plate_count) if areas[index] <= 0.0]
            if not empty:
                break
            for index in empty:
                weights[index] = weights[index] * 0.5 - 0.05 * math.radians(radius_deg[index]) ** 2
            labels = _label_grid(seeds_units, weights, cols, rows, radius_deg)
            areas = _areas(labels, plate_count, width, height)
        areas = _rescue_small_plates(labels, seeds_units, radius_deg, areas,
                                      plate_count, width, height)
        total_area = sum(areas) or 1.0

        cells = _cells_from_labels(labels, plate_count, width, height)
        outlines = trace_outlines(labels, plate_count, width, height,
                                  points_range[0], points_range[1])

    # --- кора: шапки по заказу, остальные по площади ---------------------------
    # «land»/«water» — это выбор владельца, а не имя типа коры: переводим в
    # `continental`/`oceanic`, иначе шапка не получает свою высоту.
    def _crust_of(choice: str) -> str:
        return "oceanic" if str(choice).lower() in ("water", "ocean", "oceanic") else "continental"

    cap_crust_values = []
    for position, _sign in enumerate(cap_signs):
        cap_crust_values.append(_crust_of(cap_crust[0] if position == 0 else cap_crust[1]))
    free_index = [index for index in range(plate_count) if index not in cap_index]
    free_areas = [areas[index] / total_area for index in free_index]
    free_crusts = _assign_crust_by_area(rng, free_areas, land_fraction, crust_bonus)
    crusts = ["oceanic"] * plate_count
    for position, index in enumerate(free_index):
        crusts[index] = free_crusts[position]
    for position, index in enumerate(range(len(cap_signs))):
        crusts[index] = cap_crust_values[position]

    # --- база высот и псевдовозраст --------------------------------------------
    mean_heights = [0.0] * plate_count
    ages = [0.0] * plate_count
    for index in range(plate_count):
        if crusts[index] == "continental":
            mean_heights[index] = rng.uniform_range(*land_elevation)
        else:
            mean_heights[index] = -rng.uniform_range(*ocean_depth)
        ages[index] = rng.uniform()

    # --- полюса Эйлера и скорости ---------------------------------------------
    if omega_explicit:
        magnitudes = [abs(value) for value in omega_explicit]
        if len(magnitudes) < plate_count:
            magnitudes += [magnitudes[-1] if magnitudes else 0.1] * (
                plate_count - len(magnitudes)
            )
    else:
        magnitudes = [rng.uniform_range(*omega_range) for _ in range(plate_count)]
    poles = [
        (
            rng.uniform_range(-80.0, 80.0),
            rng.uniform_range(-180.0, 180.0),
            magnitudes[index] * (1 if rng.randint(0, 1) else -1),
        )
        for index in range(plate_count)
    ]

    points = [rng.randint(points_range[0], points_range[1]) for _ in range(plate_count)]

    return [
        Plate(
            plate_id=index + 1,
            seed_point=_map_of(seeds_units[index], width, height),
            crust=crusts[index],
            pole_lat=poles[index][0],
            pole_lon=poles[index][1],
            omega_deg_my=poles[index][2],
            cells=[list(piece) for piece in cells[index]],
            outline=[list(piece) for piece in outlines[index]],
            weight=weights[index],
            target_points=points[index],
            radius_deg=radius_deg[index],
            area_value=areas[index],
            mean_height_m=mean_heights[index],
            age=ages[index],
        )
        for index in range(plate_count)
    ]


def _label_grid(seeds, weights, cols: int, rows: int, radius_deg=None):
    """Кому принадлежит каждая клетка: ближайшая плита на сфере.

    Сравнение идёт по `dot + w`: чем ближе зерно и чем больше вес, тем меньше
    величина `1 − dot − w`. Широта — по центру строки, долгота — по центру
    столбца, поэтому полюсные строки сжаты по площади так же, как карта.

    Перебор всех плит в каждой клетке — это 720×360×114 ≈ 30 млн операций на
    проход, а проходов несколько. Поэтому сначала строится карта бакетов:
    для каждой плиты помечаются бакеты в пределах её радиуса, и клетка
    проверяет только плиты своего бакета.
    """
    if radius_deg is None:
        radius_deg = [12.0] * len(seeds)

    bucket_cols = max(8, cols // 20)
    bucket_rows = max(4, rows // 20)
    bucket_size = 180.0 / bucket_rows
    candidates: list[list[int] | None] = [None] * (bucket_cols * bucket_rows)
    for bj in range(bucket_rows):
        for bi in range(bucket_cols):
            centre = _unit_of((bi + 0.5) * 360.0 / bucket_cols,
                              (bj + 0.5) * 180.0 / bucket_rows, 360.0, 180.0)
            near = []
            for index, seed in enumerate(seeds):
                reach = math.radians(max(radius_deg[index], bucket_size) * 1.6)
                if _angle(centre, seed) <= reach:
                    near.append(index)
            candidates[bj * bucket_cols + bi] = near or None

    labels = [[0] * cols for _ in range(rows)]
    for j in range(rows):
        lat = math.radians(90.0 - 180.0 * (j + 0.5) / rows)
        cos_lat = math.cos(lat)
        sin_lat = math.sin(lat)
        bj = min(bucket_rows - 1, int((j + 0.5) * bucket_rows / rows))
        row = labels[j]
        for i in range(cols):
            lon = math.radians(360.0 * (i + 0.5) / cols - 180.0)
            px = cos_lat * math.cos(lon)
            py = cos_lat * math.sin(lon)
            bi = min(bucket_cols - 1, int((i + 0.5) * bucket_cols / cols))
            near = candidates[bj * bucket_cols + bi]
            if near is None:
                near = range(len(seeds))
            best, best_value = 0, 1e9
            for index in near:
                sx, sy, sz = seeds[index]
                value = 1.0 - (px * sx + py * sy + sin_lat * sz) - weights[index]
                if value < best_value:
                    best, best_value = index, value
            row[i] = best
    return labels


def _rescue_small_plates(labels, seeds, radius_deg, areas, plate_count: int,
                         width: float, height: float):
    """Даёт задавленной плите минимальную территорию внутри её собственного диска.

    Клетки перебираются от зерна наружу: сначала самое близкое к центру плиты.
    Отбираются только у соседей, у которых площадь больше двух «своих» дисков,
    поэтому крупные плиты не разваливаются.
    """
    rows = len(labels)
    cols = len(labels[0])
    cell = (width / cols) * (height / rows) * AREA_NORMALISATION
    row_weights = [cell * math.cos(math.radians(90.0 - 180.0 * (j + 0.5) / rows))
                   for j in range(rows)]
    expected = [math.pi * radius_deg[i] ** 2 / AREA_NORMALISATION / 2.0
                for i in range(plate_count)]
    counts = [0] * plate_count
    for j, row in enumerate(labels):
        for label in row:
            counts[label] += 1

    for index in range(plate_count):
        want = max(3.0 * cell, 0.25 * expected[index])
        if areas[index] >= want:
            continue
        reach = math.radians(max(radius_deg[index], 1.0))
        seed = seeds[index]
        seed_lat = math.degrees(math.asin(max(-1.0, min(1.0, seed[2]))))
        seed_lon = math.degrees(math.atan2(seed[1], seed[0]))
        # Перебор только внутри широтного и долготного окна диска: иначе
        # каждая задавленная плита просматривала бы всю карту.
        row_from = max(0, int((90.0 - seed_lat - math.degrees(reach)) / 180.0 * rows))
        row_to = min(rows, int((90.0 - seed_lat + math.degrees(reach)) / 180.0 * rows) + 1)
        cos_lat_seed = math.cos(math.radians(seed_lat))
        span_lon = min(180.0, math.degrees(reach) / max(cos_lat_seed, 0.05) + 1.0)
        candidates = []
        for j in range(row_from, row_to):
            lat = math.radians(90.0 - 180.0 * (j + 0.5) / rows)
            cos_lat = math.cos(lat)
            sin_lat = math.sin(lat)
            for i in range(cols):
                owner = labels[j][i]
                if owner == index:
                    continue
                if counts[owner] < 2.0 * expected[owner] / (cell * 2.0):
                    continue
                lon = math.radians(360.0 * (i + 0.5) / cols - 180.0)
                lon_deg = math.degrees(lon)
                delta = abs(((lon_deg - seed_lon + 180.0) % 360.0) - 180.0)
                if delta > span_lon:
                    continue
                point = (cos_lat * math.cos(lon), cos_lat * math.sin(lon), sin_lat)
                angle = _angle(point, seed)
                if angle > reach:
                    continue
                candidates.append((angle, j, i, owner))
        candidates.sort()
        for angle, j, i, owner in candidates:
            if areas[index] >= want:
                break
            labels[j][i] = index
            counts[owner] -= 1
            counts[index] += 1
            areas[owner] -= row_weights[j]
            areas[index] += row_weights[j]
    return areas


def _areas(labels, plate_count: int, width: float, height: float) -> list[float]:
    """Площади с весом `cos(lat)`, нормированные так, что сумма равна карте."""
    rows = len(labels)
    cols = len(labels[0])
    cell = (width / cols) * (height / rows) * AREA_NORMALISATION
    areas = [0.0] * plate_count
    for j, row in enumerate(labels):
        weight = cell * math.cos(math.radians(90.0 - 180.0 * (j + 0.5) / rows))
        for label in row:
            areas[label] += weight
    return areas


def _cells_from_labels(labels, plate_count: int, width: float, height: float):
    """Ячейки плит как прямоугольники сетки меток: точное замощение сферы.

    Вертикальные подряд идущие клетки одной плиты сливаются в один
    прямоугольник, поэтому кусков немного. Это геометрия для проверки
    покрытия и площадей; для рисования служит `outline`.
    """
    rows = len(labels)
    cols = len(labels[0])
    step_x = width / cols
    step_y = height / rows
    cells: list[list[list[tuple[float, float]]]] = [
        [] for _ in range(plate_count)
    ]
    for i in range(cols):
        j = 0
        while j < rows:
            label = labels[j][i]
            end = j + 1
            while end < rows and labels[end][i] == label:
                end += 1
            cells[label].append([
                (i * step_x, j * step_y),
                ((i + 1) * step_x, j * step_y),
                ((i + 1) * step_x, end * step_y),
                (i * step_x, end * step_y),
            ])
            j = end
    return cells


def trace_outlines(labels, plate_count: int, width: float, height: float,
                   points_min: int, points_max: int,
                   start_tolerance: float = 0.05, simplify: bool = True):
    """Контуры плит по карте меток: маршевые квадраты, сглаживание, упрощение.

    Для каждой клетки сетки с разными метками по углам находится отрезок
    границы. Отрезки собираются по плитам и сшиваются в замкнутые цепочки —
    тот же приём, что и у береговой линии. `points_min/max` задают целевое
    число точек: под него подбирается допуск упрощения Дугласа—Пекера.
    """
    from . import vector

    rows = len(labels)
    cols = len(labels[0])
    segments = [[] for _ in range(plate_count)]
    for j in range(rows):
        for i in range(cols):
            a = labels[j][i]
            b = labels[j][(i + 1) % cols]
            c = labels[(j + 1) % rows][(i + 1) % cols]
            d = labels[(j + 1) % rows][i]
            if a == b == c == d:
                continue
            mids = ((i + 0.5, j), (i + 1.0, j + 0.5), (i + 0.5, j + 1.0), (i, j + 0.5))
            edges = ((a, b), (b, c), (d, c), (a, d))
            active = [k for k, (p, q) in enumerate(edges) if p != q]
            if len(active) == 2:
                k1, k2 = active
                pair = (mids[k1], mids[k2])
                for label in set(edges[k1]) | set(edges[k2]):
                    if 0 <= label < plate_count:
                        segments[label].append(pair)
            elif active:
                centre = (i + 0.5, j + 0.5)
                for k in active:
                    for label in set(edges[k]):
                        if 0 <= label < plate_count:
                            segments[label].append((mids[k], centre))

    step_x = width / cols
    step_y = height / rows
    outlines = []
    for plate_segments in segments:
        chains = vector.chain(plate_segments) if plate_segments else []
        pieces = []
        for points in chains:
            if len(points) < 3:
                continue
            coords = [(x * step_x, y * step_y) for x, y in points]
            if coords[0] != coords[-1]:
                coords.append(coords[0])
            if simplify:
                coords = _smooth(coords, 2)
                coords = _fit_points(coords, points_min, points_max, start_tolerance)
            pieces.append(coords)
        outlines.append(pieces)
    return outlines


def _smooth(points, passes: int = 2):
    """Сглаживает цепочку: каждая точка тянется к середине соседей."""
    for _ in range(max(0, passes)):
        if len(points) < 3:
            return points
        smoothed = [points[0]]
        for index in range(1, len(points) - 1):
            ax, ay = points[index - 1]
            bx, by = points[index]
            cx, cy = points[index + 1]
            smoothed.append(((ax + 2.0 * bx + cx) / 4.0, (ay + 2.0 * by + cy) / 4.0))
        smoothed.append(points[-1])
        points = smoothed
    return points


def _fit_points(points, points_min: int, points_max: int,
                start_tolerance: float = 0.05):
    """Подбирает допуск упрощения под целевое число точек."""
    from . import vector

    tolerance = max(start_tolerance, 1e-4)
    simplified = vector.simplify(points, tolerance)
    for _ in range(10):
        if len(simplified) > points_max:
            tolerance *= 1.7
        elif len(simplified) < points_min:
            tolerance /= 1.7
        else:
            break
        simplified = vector.simplify(points, tolerance)
    return simplified


def _assign_crust_by_area(rng, shares: list[float], land_fraction: float,
                          bonus: float = 0.03) -> list[str]:
    """Континентальная кора набирается по площади до заданной доли.

    Жадный набор перебирает плиты по убыванию площади и останавливается, когда
    набрана нужная доля; затем одиночные свопы доводят сумму ближе к цели.
    Без свопов плита-перебор даёт ошибку до 8 % площади, потому что плита —
    крупная единица.

    Цель берётся с небольшим запасом `bonus`: часть континентальной коры уходит
    под воду (шельфы, впадины), и без запаса суши всегда получается меньше
    заказанного.
    """
    count = len(shares)
    if count == 0:
        return []
    if count == 1:
        return ["mixed"]

    desired = min(0.95, max(0.02, land_fraction + bonus))
    order = rng.shuffled(range(count))
    ordered = sorted(order, key=lambda index: shares[index], reverse=True)

    result = ["oceanic"] * count
    accumulated = 0.0
    for index in ordered:
        if accumulated >= desired:
            break
        result[index] = "continental"
        accumulated += shares[index]

    for _ in range(count * 2):
        current = sum(shares[i] for i in range(count) if result[i] == "continental")
        best_gain, best_index, best_add = abs(current - desired), None, False
        for index in range(count):
            if result[index] == "oceanic":
                gain = abs(current + shares[index] - desired)
                if gain < best_gain - 1e-9:
                    best_gain, best_index, best_add = gain, index, True
            elif sum(1 for i in range(count) if result[i] == "continental") > 1:
                gain = abs(current - shares[index] - desired)
                if gain < best_gain - 1e-9:
                    best_gain, best_index, best_add = gain, index, False
        if best_index is None:
            break
        result[best_index] = "continental" if best_add else "oceanic"

    if "continental" not in result:
        result[ordered[0]] = "continental"
    if "oceanic" not in result:
        result[ordered[-1]] = "oceanic"
    return result
