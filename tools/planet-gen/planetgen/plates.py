"""Сборка карты тектоники: плиты на сфере, их свойства и контуры.

Плита задаётся зерном (единичным вектором на сфере), радиусом, типом коры и
эйлеровым полюсом. Ячейки и контуры строятся векторно: степенная диаграмма Вороного в lon/lat-чарте
(веса площадок W = 2w·(180/π)², локально эквивалентные сферической метрике
`dot(seed, r) + w`), а площади измеряются на сфере точным ECEF-интегралом
телесного угла (`vector_voronoi.spherical_ring_area_fraction`). Растровой карты
меток больше нет.

Сферическая сборка покрытия (`weighted_spherical_cells`) реализована как
экспериментальное ядро, но в живой путь не включена: точный сферический паритет
остаётся открытым риском.
"""

from __future__ import annotations

import hashlib
import math
import random
from dataclasses import dataclass, field

from .params import POLAR_PLATE_MODES
from .rng import DEFAULT_ALGORITHM, create

CRUST_TYPES = ("continental", "oceanic", "mixed")

# Авторежим числа плит (plates_min/max не заданы): случайное число по сиду
# без верхнего предела — геометрический хвост от экспоненциального
# распределения с этим масштабом (медиана ≈ 233, среднее ≈ 338; для
# эталонного сида 120 плит).
AUTO_PLATES_SCALE = 336.0
# Шаг дискретизации общих рёбер плит при деформации, градусы. 0.2° даёт
# ~10× больше точек на полигон, чем прежние 2°, и сглаживает изломы.
WARP_RING_SEGMENT_DEG = 0.2
EDGE_ROUND_DIGITS = 7


def _auto_plate_count(rng) -> int:
    """Случайное число плит по сиду без жёсткого потолка."""
    u = rng.uniform()
    u = min(max(u, 1e-12), 1.0 - 1e-12)
    count = int(round(-math.log(1.0 - u) * AUTO_PLATES_SCALE)) + 2
    return max(2, count)


def _edge_key(point) -> tuple[float, float]:
    return (round(float(point[0]), EDGE_ROUND_DIGITS),
            round(float(point[1]), EDGE_ROUND_DIGITS))


def _smooth01(a: float, b: float, x: float) -> float:
    """Гладкий порог: 0 при x≤a, 1 при x≥b, smoothstep между."""
    if b <= a:
        return 1.0 if x >= b else 0.0
    t = max(0.0, min(1.0, (x - a) / (b - a)))
    return t * t * (3.0 - 2.0 * t)


def _meander_edge(base, p0, p1, length: float, warp):
    """Поперечный изгиб общего ребра плиты (один и тот же для соседей).

    Глобальный диффеоморфизм ``F⁻¹`` с пределом градиента < 1 на малых
    плитах почти аффинен и сохраняет выпуклость ячейки. Поэтому каждое
    каноническое ребро после деформации дополнительно изгибается по нормали
    детерминированной суммой синусоид, зависящей от ключа ребра и сида:
    концы закреплены, на границе карты (шов/полюса) изгиб гаснет. Кривая
    хранится в кэше общего ребра, так что две соседние ячейки используют
    одну и ту же ломаную — щелей и наложений не возникает.
    """
    if not base or len(base) < 5:
        return base
    amp_deg = float(getattr(warp, "edge_meander_deg", 0.0) or 0.0)
    seed = getattr(warp, "seed", None)
    if amp_deg <= 0.0 or seed is None:
        return base
    wavelength = max(1e-3, float(getattr(warp, "edge_wavelength_deg", 8.0) or 8.0))
    border_taper = max(1e-3, float(getattr(warp, "edge_border_taper_deg", 6.0) or 6.0))
    # На коротких рёбрах амплитуда ограничена долей длины, чтобы соседние
    # рёбра крошечных плит не пересекались.
    amp = min(amp_deg, 0.20 * length)
    if amp <= 1e-9:
        return base
    algorithm = str(getattr(warp, "algorithm", "") or "")
    raw_key = (f"{int(seed)}:{algorithm}:"
               f"{p0[0]:.7f}:{p0[1]:.7f}:{p1[0]:.7f}:{p1[1]:.7f}")
    digest = hashlib.blake2b(raw_key.encode("ascii"), digest_size=16).digest()
    rng = random.Random(int.from_bytes(digest, "big"))
    waves = max(1.0, length / wavelength)
    ph1 = rng.uniform(0.0, 2.0 * math.pi)
    ph2 = rng.uniform(0.0, 2.0 * math.pi)
    ph3 = rng.uniform(0.0, 2.0 * math.pi)
    gain = 0.55 + 0.45 * rng.random()
    steps = len(base) - 1
    offsets = []
    for k in range(1, steps):
        t = k / steps
        env = math.sin(math.pi * t)
        sig = (0.62 * math.sin(2.0 * math.pi * waves * t + ph1)
               + 0.25 * math.sin(2.0 * math.pi * (2.05 * waves + 0.31) * t + ph2)
               + 0.13 * math.sin(2.0 * math.pi * (3.7 * waves + 0.73) * t + ph3))
        offsets.append(env * sig)
    max_abs = max((abs(v) for v in offsets), default=0.0)
    if max_abs <= 1e-12:
        return base
    scale = amp * gain / max_abs
    from .vector_voronoi import wrap_dlon
    result = list(base)
    for k in range(1, steps):
        lon0, lat0 = base[k - 1]
        lon1, lat1 = base[k + 1]
        tx = wrap_dlon(lon1 - lon0)
        ty = lat1 - lat0
        tangent = math.hypot(tx, ty)
        if tangent <= 1e-12:
            continue
        lon, lat = base[k]
        if abs(lon) >= 180.0 - 1e-12 or abs(lat) >= 90.0 - 1e-12:
            continue
        taper = (_smooth01(0.0, border_taper, 90.0 - abs(lat))
                 * _smooth01(0.0, border_taper, 180.0 - abs(lon)))
        if taper <= 0.0:
            continue
        off = offsets[k - 1] * scale * taper
        nx, ny = -ty / tangent, tx / tangent
        nlon = lon + nx * off
        nlat = max(-90.0, min(90.0, lat + ny * off))
        # Не даём изгибу пересечь шов/полюс: там taper уже ноль, но
        # страхуемся от выхода за диапазон lon/lat.
        nlon = max(-180.0, min(180.0, nlon))
        result[k] = (nlon, nlat)
    return result


def _deform_cell_rings(cells_vv, warp, *, segment_deg: float = WARP_RING_SEGMENT_DEG):
    """Деформировать ячейки Вороного общим диффеоморфизмом `warp`.

    Возвращает ``(map_cells, lonlat_rings)``: ``map_cells[i]`` — список
    колец в map-координатах (как ``Plate.cells``), ``lonlat_rings[i]`` —
    замкнутое lon/lat-кольцо для сферической площади. Общие рёбра соседних
    ячеек канонизируются (округление вершин) и деформируются один раз в
    кэше, поэтому границы совпадают точно; при ``warp is None`` или
    тождественном отображении возвращается прежняя выпуклая ячейка.
    """
    from .vector_voronoi import wrap_dlon

    identity = warp is None or warp.is_identity()
    meander = (warp is not None
               and float(getattr(warp, "edge_meander_deg", 0.0) or 0.0) > 0.0
               and getattr(warp, "seed", None) is not None)
    edge_cache: dict[tuple, list[tuple[float, float]]] = {}
    map_cells: dict[int, list] = {}
    lonlat_rings: dict[int, list] = {}
    for index, poly in cells_vv.items():
        if not poly or len(poly) < 3:
            map_cells[index] = []
            lonlat_rings[index] = []
            continue
        if identity and not meander:
            map_cells[index] = [_map_cell_ring(poly)]
            lonlat_rings[index] = [(float(lo), float(la)) for lo, la in poly]
            continue
        keys = [_edge_key(pt) for pt in poly]
        out: list[tuple[float, float]] = []
        count = len(keys)
        for k in range(count):
            a_key, b_key = keys[k], keys[(k + 1) % count]
            if a_key == b_key:
                continue
            if a_key <= b_key:
                p0, p1 = a_key, b_key
                cache_key, forward = (a_key, b_key), True
            else:
                p0, p1 = b_key, a_key
                cache_key, forward = (b_key, a_key), False
            full = edge_cache.get(cache_key)
            if full is None:
                dx = wrap_dlon(p1[0] - p0[0])
                dy = p1[1] - p0[1]
                length = math.hypot(dx, dy)
                steps = max(1, int(math.ceil(length / max(segment_deg, 1e-6))))
                full = []
                guess = None
                for step in range(steps + 1):
                    if step == 0:
                        lon, lat = p0
                    elif step == steps:
                        lon, lat = p1
                    else:
                        t = step / steps
                        # Промежуточные точки: непрерывно от p0 по короткой дуге;
                        # крайние точки — точные ключи вершин. Нормируем только
                        # выход за ±180: шовная кромка +180 остаётся +180
                        # (x=360), иначе она схлопывается к x=0 и кольцо рвётся.
                        lon = p0[0] + dx * t
                        if lon > 180.0:
                            lon -= 360.0
                        elif lon < -180.0:
                            lon += 360.0
                        lat = p0[1] + dy * t
                    # Шов ±180° и сами полюса деформация не сдвигает
                    # (затухание taper = 0): там прообраз равен точке.
                    if abs(lon) >= 180.0 - 1e-12 or abs(lat) >= 90.0 - 1e-12:
                        solved = (lon, lat)
                    else:
                        solved = warp.inverse(lon, lat, guess=guess)
                        # Держим долготу на стороне цели (шов +180 не должен
                        # перескочить в -180 и порвать кольцо).
                        slon, slat = solved
                        slon += 360.0 * round((lon - slon) / 360.0)
                        solved = (slon, slat)
                    full.append(solved)
                    guess = solved
                if meander:
                    full = _meander_edge(full, p0, p1, length, warp)
                edge_cache[cache_key] = full
            points = full[:-1] if forward else list(reversed(full))[:-1]
            out.extend(points)
        if not out:
            map_cells[index] = []
            lonlat_rings[index] = []
            continue
        out.append(out[0])
        lonlat_rings[index] = out
        map_ring = _map_cell_ring(out[:-1])
        map_cells[index] = [map_ring] if len(map_ring) >= 3 else []
    return map_cells, lonlat_rings

# Скорости взяты из диапазона, в котором существует реальная тектоника:
# при R = 1,5 R⊕ это примерно 8…100 мм/год на «экваторе» полюса.
OMEGA_RANGE = (0.05, 0.60)

# Площадь считается в «нормированных квадратных градусах»: сумма по сетке
# взвешена `cos(lat)` и умножена на π/2, поэтому сумма площадей всех плит
# ровно равна `width × height`. Так доля суши остаётся долей карты, а не
# искажается сжатием к полюсам.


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


def _map_cell_ring(poly):
    """Кольцо ячейки в координатах карты: замкнутое, по часовой стрелке.

    Единственная нормализация для `build_plates` и `advance_plates`: без modulo
    (вершина lon=180 даёт x=360, а не 0, иначе кольцо рвётся на шве) и с
    отрицательной ориентированной площадью, чтобы заливка nonzero не зависела
    от порядка вершин клиппера.
    """
    ring = list(poly)
    if ring and ring[0] != ring[-1]:
        ring.append(ring[0])
    map_poly = [(lon + 180.0, 90.0 - lat) for lon, lat in ring]
    signed = 0.0
    for k in range(len(map_poly) - 1):
        x1, y1 = map_poly[k]
        x2, y2 = map_poly[k + 1]
        signed += x1 * y2 - x2 * y1
    if signed > 0:
        map_poly = list(reversed(map_poly))
    return map_poly


def build_plates(
    seed: int, width: float, height: float,
    count: int | tuple[int, int] | None = None,
    algorithm: str = DEFAULT_ALGORITHM,
    omega_range: tuple[float, float] = OMEGA_RANGE,
    omega_explicit: list[float] | None = None,
    land_fraction: float = 0.30,
    points_range: tuple[int, int] = (24, 160),
    radius_range: tuple[float, float] = (6.0, 24.0),
    radius_weight: float = 1.0,
    grid: tuple[int, int] = (720, 360),
    polar_plates: str = "random",
    cap_min_plates: int = 2,
    crust_bonus: float = 0.03,
    cap_crust: tuple[str, str] = ("land", "land"),
    cap_radius_deg: float = 6.0,
    land_elevation: tuple[float, float] = (200.0, 900.0),
    ocean_depth: tuple[float, float] = (3800.0, 5600.0),
    warp=None,
) -> list[Plate]:
    """Раскладывает плиты по сфере и выдаёт им геометрию, кору и базовые высоты.

    `count` — точное число плит, пара границ или `None`: авторежим, число
    плит — случайная величина по сиду без верхнего предела. Форма плит —
    прообраз ячейки под общим гладким диффеоморфизмом `warp` (невыпуклые
    очертания); если `warp` не передан, он строится по сиду и умолчаниям
    `PlanetParams`.

    Размер плиты задаётся её радиусом (`radius_range`, градусы), форму даёт
    сферический Вороной: вес `w = r²/2` делает плиту с большим радиусом
    крупнее, но границы остаются произвольными, а не круговыми.
    """
    rng = create(seed, "plates", algorithm)
    if count is None:
        plate_count = _auto_plate_count(rng)
        if polar_plates == "must":
            plate_count = max(plate_count, cap_min_plates + 1)
        # В авторежиме число плит не ограничено сверху: радиусы зёрен
        # подстраиваются под средний угловой размер плиты на сфере
        # (2π(1−cos θ) = 4π/N), иначе при больших N жадная раскладка зёрен
        # не находит места.
        theta_avg = math.degrees(math.acos(
            max(-1.0, min(1.0, 1.0 - 2.0 / max(2, plate_count)))))
        scale = min(1.0, 0.75 * theta_avg / max(1e-6, 0.5 * (radius_range[0] + radius_range[1])))
        if scale < 1.0:
            radius_range = (radius_range[0] * scale, radius_range[1] * scale)
    else:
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
    # Векторный путь: ячейки, площади и контуры из planar vector_voronoi.
    from .vector_voronoi import vector_voronoi, build_vector_coverage, coverage_cell_areas

    sites_ll = []
    for su in seeds_units:
        x, y, z = su
        lon = math.degrees(math.atan2(y, x))
        lat = math.degrees(math.asin(max(-1.0, min(1.0, z))))
        sites_ll.append((lon, lat))

    # Плоская степенная диаграмма (взвешенный Вороной в lon/lat-чарте):
    # веса учитываются, топология соседства чистая. Сферическая сборка
    # (weighted_spherical_cells) реализована, но в живой путь не включена:
    # точный сферический паритет остаётся открытым риском (UML §7).
    from .vector_voronoi import power_weights_from_sphere
    cells_vv, _edges_vv = vector_voronoi(sites_ll, weights=power_weights_from_sphere(weights))
    # Векторный rescue: задавленная плита получает минимальный вес, при
    # котором её seed принадлежит ей, и растёт до четверти номинальной шапки
    # (аналог растрового halving+steal без пиксельного воровства). Вес
    # пишется в Plate.weight.
    from .vector_voronoi import spherical_ring_area_fraction
    for _ in range(8):
        empty = [i for i in range(plate_count) if not cells_vv.get(i)]
        small = []
        for i in range(plate_count):
            if i in empty:
                continue
            ring = cells_vv.get(i) or []
            frac = spherical_ring_area_fraction(ring) if ring else 0.0
            want = 0.25 * (1.0 - math.cos(math.radians(radius_deg[i]))) / 2.0
            if frac < want:
                small.append(i)
        if not empty and not small:
            break
        for i in empty:
            si = seeds_units[i]
            need = max((weights[j] - 1.0 + (si[0] * seeds_units[j][0] + si[1] * seeds_units[j][1] + si[2] * seeds_units[j][2])
                        for j in range(plate_count) if j != i), default=0.0)
            weights[i] = max(weights[i], need) + 1e-3
        for i in small:
            weights[i] = weights[i] * 1.5 + 0.01 * math.radians(radius_deg[i]) ** 2
        cells_vv, _edges_vv = vector_voronoi(
            sites_ll, weights=power_weights_from_sphere(weights))
    # Форма плит: прообраз ячейки под общим гладким диффеоморфизмом (warp).
    # Если warp не передан, строится штатная деформация по умолчанию (seed,
    # algorithm, умолчания PlanetParams) — плиты невыпуклые и в прямом вызове.
    if warp is None:
        from .warp import build_warp
        warp = build_warp(seed, algorithm)
    map_cells, deformed_rings = _deform_cell_rings(cells_vv, warp)
    areas_frac = coverage_cell_areas(deformed_rings)
    areas = [areas_frac.get(i, 0.0) * width * height for i in range(plate_count)]
    total_area = sum(areas) or 1.0

    cells = []
    for i in range(plate_count):
        cells.append(list(map_cells.get(i, [])))

    outlines = build_vector_coverage(seeds_units, weights, width=width, height=height,
                                    plate_count=plate_count, warp=warp)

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

