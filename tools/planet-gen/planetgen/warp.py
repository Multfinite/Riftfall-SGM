"""Гладкий диффеоморфизм сферы: невыпуклые формы плит и общая геометрия поля.

Базовая степенная диаграмма Вороного даёт выпуклые ячейки. Чтобы плиты имели
произвольные (невыпуклые) очертания, к ней применяется общий гладкий
диффеоморфизм ``F: S² → S²`` — тот же, которым поле высот смещает точки
выборки. Геометрия плиты — прообраз ``F⁻¹(ячейка)``; топология и покрытие
сохраняются, а общие рёбра соседей деформируются одинаково (кэш рёбер).

Деформация — сумма крупного доменного искажения (`warp_cells`,
`warp_amplitude_deg`) и извилистости границ (`wiggle_cells`,
`boundary_wiggle_deg`) на сфере (3D fBm). Смещение гаснет у полюсов
(`polar_taper_deg`) и у шва долготы (`warp_seam_deg`), а его градиент
масштабируется так, чтобы норма матрицы Якоби не превышала
`warp_gradient_limit` (< 1) — гарантия взаимной однозначности отображения.

Прямое отображение ``F`` используется в горячем пути поля (билинейная выборка
сетки смещений), обратное ``F⁻¹`` (Ньютон по конечным разностям) — только для
границ плит.
"""
from __future__ import annotations

import math

import numpy as np

from .rng import DEFAULT_ALGORITHM, create
from .field import _cross, _normalize, _smoothstep, _unit, make_sphere_fbm
from .noise_plugins import make_edge_noise_stack

_WRAP = lambda value: (value + 180.0) % 360.0 - 180.0  # noqa: E731


class WarpGrid:
    """Сетка смещений ``F`` на сфере и её численная инверсия."""

    def __init__(self, east, north, samples_x: int, samples_y: int,
                 scale: float = 1.0, raw_gradient: float = 0.0,
                 seed: int | None = None, algorithm: str = "",
                 edge_meander_deg: float = 0.0,
                 edge_wavelength_deg: float = 8.0,
                 edge_border_taper_deg: float = 6.0,
                 edge_noise=None):
        self.east = east
        self.north = north
        self.samples_x = int(samples_x)
        self.samples_y = int(samples_y)
        self.scale = float(scale)
        self.raw_gradient = float(raw_gradient)
        # Параметры изгиба рёбер контуров плит (см. plates._deform_cell_rings):
        # хранятся на деформации, чтобы кэш общих рёбер и шум были
        # согласованы для всех ячеек одного прогона. edge_noise — тот же
        # многослойный fBm (make_sphere_fbm), что и у полей/деформации.
        self.seed = None if seed is None else int(seed)
        self.algorithm = str(algorithm)
        self.edge_meander_deg = float(edge_meander_deg)
        self.edge_wavelength_deg = float(edge_wavelength_deg)
        self.edge_border_taper_deg = float(edge_border_taper_deg)
        self.edge_noise = edge_noise

    def is_identity(self) -> bool:
        if self.scale <= 0.0:
            return True
        return not any(
            abs(value) > 0.0
            for row in self.east
            for value in row
        ) and not any(
            abs(value) > 0.0
            for row in self.north
            for value in row
        )

    def _sample_nodes(self, grid, u: float, v: float) -> float:
        """Билинейная выборка узловой сетки (nx+1)×(ny+1) с заворотом по lon."""
        nx, ny = self.samples_x, self.samples_y
        fx = u * nx
        fy = v * ny
        i0 = int(math.floor(fx))
        j0 = int(math.floor(fy))
        tx = fx - i0
        ty = fy - j0
        i0 %= nx
        i1 = (i0 + 1) % nx
        j0 = max(0, min(ny, j0))
        j1 = max(0, min(ny, j0 + 1))
        top = grid[j0][i0] * (1.0 - tx) + grid[j0][i1] * tx
        bottom = grid[j1][i0] * (1.0 - tx) + grid[j1][i1] * tx
        return top * (1.0 - ty) + bottom * ty

    def offset_at(self, u: float, v: float) -> tuple[float, float]:
        return (self._sample_nodes(self.east, u, v),
                self._sample_nodes(self.north, u, v))

    def displace(self, px: float, py: float, pz: float,
                 u: float, v: float) -> tuple[float, float, float]:
        """Точка сферы, сдвинутая смещением из сетки (как field._displaced)."""
        step_e, step_n = self.offset_at(u, v)
        if step_e == 0.0 and step_n == 0.0:
            return (px, py, pz)
        base = (px, py, pz)
        tangent_e = _normalize(_cross((0.0, 0.0, 1.0), base))
        tangent_n = _cross(base, tangent_e)
        return _normalize((
            base[0] + tangent_e[0] * step_e + tangent_n[0] * step_n,
            base[1] + tangent_e[1] * step_e + tangent_n[1] * step_n,
            base[2] + tangent_e[2] * step_e + tangent_n[2] * step_n,
        ))

    def forward(self, lon_deg: float, lat_deg: float) -> tuple[float, float]:
        lat_deg = max(-90.0, min(90.0, float(lat_deg)))
        lon_deg = float(lon_deg)
        r = _unit(lat_deg, lon_deg)
        u = (lon_deg + 180.0) / 360.0
        v = (90.0 - lat_deg) / 180.0
        px, py, pz = self.displace(r[0], r[1], r[2], u, v)
        return (math.degrees(math.atan2(py, px)),
                math.degrees(math.asin(max(-1.0, min(1.0, pz)))))

    def _inverse_from(self, lon: float, lat: float, lon_t: float, lat_t: float,
                      tolerance: float, max_iter: int) -> tuple[float, float, float]:
        """Ньютон из одной стартовой точки → (lon, lat, невязка)."""
        h = 0.05
        for _ in range(max_iter):
            f_lon, f_lat = self.forward(lon, lat)
            el = _WRAP(f_lon - lon_t)
            ea = f_lat - lat_t
            err = math.hypot(el, ea)
            if err < tolerance:
                return lon, lat, err
            lat_h = max(-89.999, min(89.999, lat + h))
            fl_lon, fl_lat = self.forward(lon + h, lat)
            fa_lon, fa_lat = self.forward(lon, lat_h)
            j11 = _WRAP(fl_lon - f_lon) / h
            j21 = (fl_lat - f_lat) / h
            j12 = _WRAP(fa_lon - f_lon) / h
            j22 = (fa_lat - f_lat) / h
            det = j11 * j22 - j12 * j21
            if abs(det) < 1e-14:
                break
            dl = (-el * j22 + ea * j12) / det
            da = (-j11 * ea + j21 * el) / det
            step = math.hypot(dl, da)
            if step > 15.0:
                dl *= 15.0 / step
                da *= 15.0 / step
            lon = _WRAP(lon + dl)
            lat = max(-89.999, min(89.999, lat + da))
        f_lon, f_lat = self.forward(lon, lat)
        return lon, lat, math.hypot(_WRAP(f_lon - lon_t), f_lat - lat_t)

    def inverse(self, lon_deg: float, lat_deg: float, *,
                tolerance: float = 1e-7, max_iter: int = 24,
                guess: tuple[float, float] | None = None) -> tuple[float, float]:
        """Прообраз точки под ``F`` (Ньютон, конечные разности; h = 0.05°).

        ``guess`` — начальное приближение (например, решение для соседней
        точки того же ребра); ускоряет сгущённое сэмплирование в разы.
        Если из ``guess`` Ньютон не сошёлся (например, вблизи полюса, где
        долгота вырождена), выполняется повторный запуск из самой цели —
        иначе приближение возвращалось бы как ложное решение.
        """
        lon_t = float(lon_deg)
        lat_t = max(-90.0, min(90.0, float(lat_deg)))
        if self.is_identity():
            return lon_t, lat_t
        starts: list[tuple[float, float]] = []
        if guess is not None:
            starts.append((_WRAP(float(guess[0])),
                           max(-89.999, min(89.999, float(guess[1])))))
        starts.append((_WRAP(lon_t), max(-89.999, min(89.999, lat_t))))
        best = (lon_t, lat_t)
        best_err = float("inf")
        for start_lon, start_lat in starts:
            f_lon, f_lat = self.forward(start_lon, start_lat)
            quick = math.hypot(_WRAP(f_lon - lon_t), f_lat - lat_t)
            if quick < 1e-10:
                return start_lon, start_lat
            solved_lon, solved_lat, err = self._inverse_from(
                start_lon, start_lat, lon_t, lat_t, tolerance, max_iter)
            if err < best_err:
                best_err = err
                best = (solved_lon, solved_lat)
            if err <= tolerance * 2.0:
                return solved_lon, solved_lat
        return best

    def inverse_map_point(self, lon_deg: float, lat_deg: float) -> tuple[float, float]:
        """Прообраз в координатах карты (lon/lat → lon/lat)."""
        return self.inverse(lon_deg, lat_deg)


_WARP_CACHE: dict[tuple, WarpGrid] = {}


def build_warp(seed: int, algorithm: str = DEFAULT_ALGORITHM, params=None, *,
               samples_x: int | None = None,
               samples_y: int | None = None) -> WarpGrid:
    """Построить деформацию ``F`` по сиду и параметрам `PlanetParams`.

    Результат кэшируется по ключу (сид, алгоритм, параметры деформации):
    один и тот же ``WarpGrid`` переиспользуется между `build_plates`,
    `build_field` и тестами без повторного расчёта шума.
    """
    if params is None:
        from .params import PlanetParams
        params = PlanetParams()
    if samples_x is None or samples_y is None:
        samples_x, samples_y = params.fine_grid
    sx = max(8, int(samples_x))
    sy = max(8, int(samples_y))
    cache_key = (
        int(seed), str(algorithm), sx, sy,
        params.warp_cells, params.warp_amplitude_deg,
        params.boundary_wiggle_deg, params.wiggle_cells,
        params.polar_taper_deg, params.warp_seam_deg,
        params.warp_gradient_limit, params.noise_octaves,
        params.noise_gain, params.max_noise_cells,
        params.plate_edge_meander_deg,
        params.plate_edge_meander_wavelength_deg,
        params.plate_edge_border_taper_deg,
    )
    cached = _WARP_CACHE.get(cache_key)
    if cached is not None:
        return cached

    rng = create(seed, "warp", algorithm)
    octaves = params.noise_octaves
    gain = params.noise_gain
    max_cells = params.max_noise_cells

    def fbm(cells: int):
        return make_sphere_fbm(rng, cells, octaves=octaves, gain=gain,
                               max_cells=max_cells)

    warp_east = fbm(params.warp_cells)
    warp_north = fbm(params.warp_cells)
    wiggle_east = fbm(params.wiggle_cells) if params.boundary_wiggle_deg > 0 else None
    wiggle_north = fbm(params.wiggle_cells) if params.boundary_wiggle_deg > 0 else None
    warp_rad = math.radians(max(0.0, params.warp_amplitude_deg))
    wiggle_rad = math.radians(max(0.0, params.boundary_wiggle_deg))
    polar_deg = params.polar_taper_deg
    seam_deg = params.warp_seam_deg
    gradient_limit = params.warp_gradient_limit

    east = [[0.0] * (sx + 1) for _ in range(sy + 1)]
    north = [[0.0] * (sx + 1) for _ in range(sy + 1)]
    for j in range(sy + 1):
        lat = 90.0 - 180.0 * j / sy
        taper_p = _smoothstep(0.0, polar_deg, 90.0 - abs(lat))
        for i in range(sx + 1):
            lon = 360.0 * i / sx - 180.0
            taper_s = _smoothstep(0.0, seam_deg, 180.0 - abs(lon))
            taper = taper_p * taper_s
            x, y, z = _unit(lat, lon)
            value_e = warp_east(x, y, z) * warp_rad
            value_n = warp_north(x, y, z) * warp_rad
            if wiggle_east is not None:
                value_e += wiggle_east(x, y, z) * wiggle_rad
                value_n += wiggle_north(x, y, z) * wiggle_rad
            east[j][i] = taper * value_e
            north[j][i] = taper * value_n

    arr_e = np.asarray(east, dtype=float)
    arr_n = np.asarray(north, dtype=float)
    dx = math.radians(360.0 / sx)
    dy = math.radians(180.0 / sy)
    lats = np.radians(90.0 - 180.0 * np.arange(sy + 1) / sy)[:, None]
    cos_lat = np.maximum(np.cos(lats), 1e-3)

    e0 = arr_e[:, :sx]
    n0 = arr_n[:, :sx]
    de_dx = (np.roll(e0, -1, axis=1) - np.roll(e0, 1, axis=1)) / (2.0 * dx * cos_lat)
    dn_dx = (np.roll(n0, -1, axis=1) - np.roll(n0, 1, axis=1)) / (2.0 * dx * cos_lat)
    de_dy = np.zeros_like(e0)
    dn_dy = np.zeros_like(n0)
    if sy >= 2:
        de_dy[1:-1] = (arr_e[2:, :sx] - arr_e[:-2, :sx]) / (2.0 * dy)
        dn_dy[1:-1] = (arr_n[2:, :sx] - arr_n[:-2, :sx]) / (2.0 * dy)
    grad = np.sqrt(de_dx * de_dx + dn_dx * dn_dx + de_dy * de_dy + dn_dy * dn_dy)
    raw_gradient = float(grad.max()) if grad.size else 0.0
    scale = 1.0
    if raw_gradient > 1e-12 and gradient_limit > 0.0:
        scale = min(1.0, float(gradient_limit) / raw_gradient)
    if scale != 1.0:
        arr_e = arr_e * scale
        arr_n = arr_n * scale
    edge_noise = None
    if params.plate_edge_meander_deg > 0.0:
        # Многоалгоритмический стек шума для изгиба рёбер: fBm + все
        # доступные алгоритмы (value, perlin, simplex, ridged_simplex,
        # curl-потенциал) + два Gabor (sparse-convolution).
        edge_noise = make_edge_noise_stack(seed, algorithm, params)
    grid = WarpGrid(arr_e.tolist(), arr_n.tolist(), sx, sy,
                    scale=scale, raw_gradient=raw_gradient,
                    seed=int(seed), algorithm=str(algorithm),
                    edge_meander_deg=params.plate_edge_meander_deg,
                    edge_wavelength_deg=params.plate_edge_meander_wavelength_deg,
                    edge_border_taper_deg=params.plate_edge_border_taper_deg,
                    edge_noise=edge_noise)
    if len(_WARP_CACHE) > 32:
        _WARP_CACHE.clear()
    _WARP_CACHE[cache_key] = grid
    return grid
