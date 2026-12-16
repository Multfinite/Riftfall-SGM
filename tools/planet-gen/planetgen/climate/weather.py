"""Стадия WEATHER (спека Г §7.9): не растр, а функция.

```text
sample(lat, lon, t) -> {temperatureC, precipitationMmPerHour,
                        windU, windV, cloudPercent, pressureHpa}
```

§7.9:

1. База - билинейная выборка климатических полей (годовых и
   месячных по фазе года).
2. Суточный ход: dT = A_diurnal·cos(2π(t_local - 15:00)/T_day),
   A_diurnal - от континентальности (10..18 K суша, 0,5..2 K
   океан) и облачности.
3. Синоптические центры: p(x,y,t) = Sum A_i·exp(-r_i²/2R_i²),
   R_i = 500..1500 км, скорость 10..20 м/с вдоль климатического
   ветра, A_i ~ (W(x_i) - W̄). На торе - тороидальная метрика
   (эквивалент копий за кромкой).
4. Ветер/фронт: V_syn = R(-(90° - beta))·(-grad p/(rho·f)); beta
   15° океан / 25° суша (§7.5); фронт - при max |grad T| и
   dp/dt < 0; осадки - при сходимости div V < 0 и на фронте.
5. События осадков: цепь Маркова 1-го порядка (p01, p11 из
   местной климатологии), суточная сумма - гамма-распределение.
6. Детерминизм: чистая функция (seed, lat, lon, t); позиции
   центров - аналитические функции t; «случайные» эффекты -
   хэши (seed, ячейка, день) через ГСЧ репо (`rng.splitmix64`,
   `rng.stream_seed` - производное зерно, своя реализация ГСЧ
   не заводится).
7. Шаг времени: линейная интерполяция месячных срезов по фазе
   года.

Решения [Г]:

1. Марковская цепь - явная рекурсия на окне K=64 суток назад от
   дня выборки (хвост (1-p01-p11)^K пренебрежим), старт - сухой
   день; p01 = rho·p10/(1-rho) (стационарность rho = p01/(p01+p10)),
   p10 = clip(0,45 - 0,3·(rho - 0,5), 0,15, 0,7) - персистентность
   растёт во влажном климате; rho = доля влажных дней месяца =
   P_month/(S·дни), S = 12 мм - средняя сумма влажного дня.
   Клипы rho <= 0,95 и p01 <= 0,8 ломают точную стационарность
   в сверхвлажных ячейках (доля влажных дней занижена против
   климатологии при rho -> 0,95); зафиксировано [Г].
2. Суточная сумма - гамма-квантиль формы k=1,2 от хэша
   (seed, ячейка, день) через Уилсона-Хилферти + обратная нормаль
   (Аклам); индикатор влажности и сумма билинейно интерполируются
   по сетке - непрерывность в пространстве.
3. Шов суток сглаживается окном tau = 1/48 суток (smoothstep).
4. A_diurnal: суша lerp(10, 18, f_c), океан lerp(2, 0,5, cloudiness),
   демпфирование (1 - 0,4·cloudiness).
5. Муссон (§7.5.6, открытый вопрос CLIMATE-03): windKind 4 - по
   развороту знака зонального ветра между летними и зимними
   месячными срезами (месячные поля u из thermal_wind на месячных
   T); порог 1 м/с; иначе fallback `wind.classify_wind_kind`.
6. Число центров 32; амплитуда A_i = -A0·clip((W-W̄)/std(W), 0, 2,5),
   A0 = 1500 Па (циклоны рождаются там, где влажно); параметры
   центров - через `rng.create(seed, "weather.centers")`.
7. Ссылочные масштабы: фронт |grad T| >= 5e-6 K/м и dp/dt <= -3e-3
   Па/с; сходимость div V <= -1e-5 1/с; часовой вес события -
   конвективный пик 15:00 с амплитудой 0,4·(1 - cloudiness).
8. Предел |V| <= 100 м/с (§10 п.8); часовые осадки <= 200 мм/ч.
"""

from __future__ import annotations

from .common import hemisphere_sign

import math

import numpy as np

from planetgen.climate import classify as _classify
from planetgen.climate import solver as _solver
from planetgen.climate import surface as _surface
from planetgen.climate import wind as _wind
from planetgen.rng import MASK64, TWO32, create, splitmix64, stream_seed

YEAR_S = 365.25 * 86400.0      # год, с [Г] (как в moisture)
EARTH_RADIUS_M = 6.371e6
RHO_AIR = 1.2                  # кг/м^3
PERIOD_DEFAULT_S = 86400.0
PRESSURE_DEFAULT_PA = 101325.0

DIURNAL_LAND_MIN_K = 10.0      # §7.9.2
DIURNAL_LAND_MAX_K = 18.0
DIURNAL_OCEAN_MIN_K = 0.5
DIURNAL_OCEAN_MAX_K = 2.0
DIURNAL_CLOUD_DAMP = 0.4       # демпфирование облачностью [Г]

WET_DAY_MEAN_MM = 12.0         # S - средняя сумма влажного дня [Г]
GAMMA_SHAPE = 1.2              # k формы гаммы [Г]
P10_REF = 0.45                 # базовая p10 цепи [Г]
CHAIN_LOOKBACK_DAYS = 64       # окно рекурсии цепи [Г]
DAY_BLEND_FRACTION = 1.0 / 48.0  # окно сглаживания шва суток [Г]

CENTER_COUNT = 32              # число синоптических центров [Г]
CENTER_RADIUS_MIN_M = 500.0e3  # §7.9.3
CENTER_RADIUS_MAX_M = 1500.0e3
CENTER_SPEED_MIN_MS = 10.0     # §7.9.3
CENTER_SPEED_MAX_MS = 20.0
CENTER_AMPLITUDE_PA = 1500.0   # A0 [Г]
CENTER_AMP_CLIP = 2.5          # |A_i| <= A0·2,5 [Г]
CENTER_DIR_MIN_MS = 0.5        # ниже - ветер не задаёт направление [Г]

WIND_LIMIT_MS = 100.0          # §10 п.8
WIND_FLOOR_DEG = 15.0          # |f| >= 2Ω·sin 15° (§7.5)
EKMAN_OCEAN_DEG = 15.0         # beta океан (§7.5)
EKMAN_LAND_DEG = 25.0          # beta суша (§7.5)
PRECIP_HOURLY_MAX = 200.0      # предел часовых осадков [Г]
DRIZZLE_FRACTION = 0.05        # морось в сухой день [Г]
FRONT_WEIGHT = 2.0             # вес фронтального усиления [Г]
CONV_WEIGHT = 1.5              # вес сходимости [Г]
GRAD_T_REF_KM = 5.0e-6         # K/м - эталон фронта [Г]
DPDT_REF_PA_S = 3.0e-3         # Па/с - эталон циклогенеза [Г]
DIV_REF_INV_S = 1.0e-5         # 1/с - эталон сходимости [Г]
CONV_HOUR_AMPLITUDE = 0.4      # конвективный пик 15:00 [Г]
CLOUD_PRESSURE_K = 0.03        # облачность от аномалии p, 1/гПа [Г]
CLOUD_WET_K = 0.15             # облачность во влажный день [Г]

WIND_KIND_MONSOON = _wind.WIND_KIND_MONSOON  # 4
MONSOON_MIN_SPEED_MS = 1.0     # порог смысла разворота [Г]

# Полигональная сетка Mesh (T09): месячные срезы по ячейкам (12, N).
MESH_MONTHS = 12
# Кэш превью (1°, как pipeline.CACHE_GRID) и канон artifacts (72×37, 5°).
CACHE_GRID_DEFAULT = (360, 180)   # (cnx, cny), совпадает с pipeline.CACHE_GRID
MESH_CACHE_PROJECTION = "nearest-center"


def _hash_uniform(base: int, *parts: int) -> float:
    """Равномерный [0,1) из хэша (seed, ячейка, день) - ГСЧ репо."""
    h = base & MASK64
    for part in parts:
        h = splitmix64(h ^ (int(part) & MASK64))
    return (splitmix64(h) >> 32) / TWO32


def _norm_ppf(u: float) -> float:
    """Обратная функция нормального распределения (Acklam)."""
    a = (-3.969683028665376e+01, 2.209460984245205e+02,
         -2.759285104469687e+02, 1.383577518672690e+02,
         -3.066479806614716e+01, 2.506628277459239e+00)
    b = (-5.447609898823091e+01, 1.615858368580409e+02,
         -1.556989798598866e+02, 6.680131188771972e+01,
         -1.328068155288572e+01)
    c = (-7.784894002430293e-03, -3.223964580411365e-01,
         -2.400758277161838e+00, -2.549732539343734e+00,
         4.374664141464968e+00, 2.938163982698783e+00)
    d = (7.784695709041462e-03, 3.224671290700398e-01,
         2.445134137142996e+00, 3.754408661907416e+00)
    p_low, p_high = 0.02425, 1.0 - 0.02425
    if u < p_low:
        q = math.sqrt(-2.0 * math.log(u))
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q
                + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0)
    if u <= p_high:
        q = u - 0.5
        r = q * q
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r
                + a[5]) * q / (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r
                                + b[4]) * r + 1.0)
    q = math.sqrt(-2.0 * math.log(1.0 - u))
    return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q
             + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0)


def _gamma_ppf(u: float, shape: float, scale: float) -> float:
    """Гамма-квантиль [Г]: Уилсон-Хилферти от обратной нормали."""
    u = min(max(u, 1.0e-9), 1.0 - 1.0e-9)
    z = _norm_ppf(u)
    x = (1.0 - 1.0 / (9.0 * shape) + z / (3.0 * math.sqrt(shape))) ** 3
    return max(x, 0.0) * shape * scale


def _bilinear(field: np.ndarray, fy: float, fx: float) -> float:
    """Билинейная выборка на торе (замыкание по обоим направлениям)."""
    ny, nx = field.shape
    fy = fy % ny
    fx = fx % nx
    j0 = int(math.floor(fy)) % ny
    i0 = int(math.floor(fx)) % nx
    aj = fy - math.floor(fy)
    ai = fx - math.floor(fx)
    j1 = (j0 + 1) % ny
    i1 = (i0 + 1) % nx
    return float((1.0 - aj) * (1.0 - ai) * field[j0, i0]
                 + aj * (1.0 - ai) * field[j1, i0]
                 + (1.0 - aj) * ai * field[j0, i1]
                 + aj * ai * field[j1, i1])


def classify_monsoon(u_month: np.ndarray,
                     lat_deg: np.ndarray,
                     min_speed_ms: float = MONSOON_MIN_SPEED_MS) -> np.ndarray:
    """windKind по §7.5.6 [Г]: муссон - разворот месячных ветров.

    u_month (12, ny, nx) - месячные поля u (thermal_wind на месячных
    T). Строка - муссон (4), если зональные средние лета и зимы
    противоположных знаков и оба > min_speed; иначе fallback
    `wind.classify_wind_kind` по годовому среднему.

    Конвенции полушария различаются между стадиями (терм. экватор /
    lat>=0 / lat>0) - зафиксировано [Г]; унификация - решение
    владельца при интеграции CLIMATE-07.
    """
    u = np.asarray(u_month, dtype=float)
    lat = np.asarray(lat_deg, dtype=float)
    u_zonal = u.mean(axis=2)                      # (12, ny)
    # D0-3: единая конвенция полушарий; lat==0 -> север (+1).
    m0 = np.where(hemisphere_sign(lat) >= 0.0, _surface.MONTH0_NORTH, _surface.MONTH0_SOUTH)
    months = np.arange(12, dtype=float)[:, None]
    summer = np.abs((months - m0[None, :] + 6.0) % 12.0 - 6.0) < 3.0
    winter = ~summer
    u_summer = np.where(summer, u_zonal, 0.0).sum(axis=0) / summer.sum(axis=0)
    u_winter = np.where(winter, u_zonal, 0.0).sum(axis=0) / winter.sum(axis=0)
    flip = ((np.sign(u_summer) * np.sign(u_winter) < 0.0)
            & (np.minimum(np.abs(u_summer), np.abs(u_winter)) > min_speed_ms))
    annual = u_zonal.mean(axis=0)
    base = _wind.classify_wind_kind(lat, annual)
    return np.where(flip, WIND_KIND_MONSOON, base).astype(np.uint8)


def classify_monsoon_cells(u_month: np.ndarray,
                           lat_deg: np.ndarray,
                           min_speed_ms: float = MONSOON_MIN_SPEED_MS
                           ) -> np.ndarray:
    """Меш-аналог `classify_monsoon`: windKind по ячейкам `Mesh`, `(N,)`.

    `u_month` — месячные поля `u` по ячейкам `(12, N)`, м/с; `lat_deg` —
    широты центров ячеек `(N,)`. Логика та же, что в растровом
    `classify_monsoon`, но без усреднения по долготе: лето/зима и разворот
    знака считаются для каждой ячейки, fallback — `wind.classify_wind_kind`
    по годовому среднему `u` ячейки. Возврат — `uint8 (N,)`.
    """
    u = np.asarray(u_month, dtype=float)
    lat = np.asarray(lat_deg, dtype=float)
    if u.ndim != 2 or u.shape[0] != MESH_MONTHS or u.shape[1] == 0:
        raise ValueError(
            f"u_month: ожидается форма ({MESH_MONTHS}, N), получено {u.shape}")
    n = u.shape[1]
    if lat.shape != (n,):
        raise ValueError(
            f"lat_deg: ожидается форма ({n},), получено {lat.shape}")
    if not (np.all(np.isfinite(u)) and np.all(np.isfinite(lat))):
        raise ValueError("u_month/lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(
            f"lat_deg: широты вне [-90, 90]: "
            f"[{float(lat.min())}, {float(lat.max())}]")
    # D0-3: единая конвенция полушарий; lat==0 -> север (+1).
    m0 = np.where(hemisphere_sign(lat) >= 0.0,
                  _surface.MONTH0_NORTH, _surface.MONTH0_SOUTH)
    months = np.arange(MESH_MONTHS, dtype=float)[:, None]
    summer = np.abs((months - m0[None, :] + 6.0) % 12.0 - 6.0) < 3.0
    winter = ~summer
    u_summer = np.where(summer, u, 0.0).sum(axis=0) / summer.sum(axis=0)
    u_winter = np.where(winter, u, 0.0).sum(axis=0) / winter.sum(axis=0)
    flip = ((np.sign(u_summer) * np.sign(u_winter) < 0.0)
            & (np.minimum(np.abs(u_summer), np.abs(u_winter)) > min_speed_ms))
    annual = u.mean(axis=0)
    base = _wind.classify_wind_kind(lat, annual)
    return np.where(flip, WIND_KIND_MONSOON, base).astype(np.uint8)


class WeatherModel:
    """Климатология планеты + синоптика; `sample` - чистая функция."""

    def __init__(self, lat_deg: np.ndarray,
                 is_water: np.ndarray,
                 t_month: np.ndarray,
                 p_month: np.ndarray,
                 u_month: np.ndarray,
                 v_month: np.ndarray,
                 f_c: np.ndarray,
                 cloudiness: np.ndarray,
                 w_mm: np.ndarray,
                 seed: int,
                 period_seconds: float = PERIOD_DEFAULT_S,
                 year_seconds: float = YEAR_S,
                 pressure_pa: float = PRESSURE_DEFAULT_PA,
                 radius: float = EARTH_RADIUS_M,
                 rng_algorithm: str = "pcg32",
                 n_centers: int = CENTER_COUNT,
                 chain_lookback: int = CHAIN_LOOKBACK_DAYS,
                 mesh=None):
        self.mesh = mesh
        self.is_mesh = mesh is not None
        self.lat_deg = np.asarray(lat_deg, dtype=float)
        if self.is_mesh:
            n = _mesh_weather_cell_count(mesh)
            self.n_cells = n
            self.ny = None
            self.nx = None
            if self.lat_deg.shape != (n,):
                raise ValueError(
                    f"lat_deg: ожидается форма ({n},), получено "
                    f"{self.lat_deg.shape}")
            if not np.all(np.isfinite(self.lat_deg)):
                raise ValueError("lat_deg: содержит NaN/inf")
            if (float(self.lat_deg.min()) < -90.0
                    or float(self.lat_deg.max()) > 90.0):
                raise ValueError(
                    f"lat_deg: широты вне [-90, 90]: "
                    f"[{float(self.lat_deg.min())}, "
                    f"{float(self.lat_deg.max())}]")
            self.t_month = _mesh_month_field(t_month, n, "t_month")
            self.p_month = _mesh_month_field(p_month, n, "p_month")
            self.u_month = _mesh_month_field(u_month, n, "u_month")
            self.v_month = _mesh_month_field(v_month, n, "v_month")
            self.is_water = _mesh_water_field(is_water, n, "is_water")
            self.water_f = self.is_water.astype(float)
            self.f_c = np.clip(_mesh_cell_field(f_c, n, "f_c"), 0.0, 1.0)
            self.cloudiness = np.clip(
                _mesh_cell_field(cloudiness, n, "cloudiness"), 0.0, 1.0)
            self.w_mm = _mesh_cell_field(w_mm, n, "w_mm")
        else:
            self.ny, self.nx = t_month.shape[1], t_month.shape[2]
            self.t_month = np.asarray(t_month, dtype=float)
            self.p_month = np.asarray(p_month, dtype=float)      # мм/мес
            self.u_month = np.asarray(u_month, dtype=float)
            self.v_month = np.asarray(v_month, dtype=float)
            self.is_water = np.asarray(is_water, dtype=bool)
            self.water_f = self.is_water.astype(float)
            self.f_c = np.clip(np.asarray(f_c, dtype=float), 0.0, 1.0)
            self.cloudiness = np.clip(np.asarray(cloudiness, dtype=float),
                                      0.0, 1.0)
            self.w_mm = np.asarray(w_mm, dtype=float)
        self.seed = int(seed) & MASK64
        self.period_seconds = float(period_seconds)
        self.year_seconds = float(year_seconds)
        self.pressure_pa = float(pressure_pa)
        self.radius = float(radius)
        self.lookback = int(chain_lookback)
        if self.is_mesh:
            cell_size_m = math.sqrt(
                4.0 * math.pi * self.radius * self.radius / self.n_cells)
            self.dx_m = cell_size_m
            self.dy_m = cell_size_m
        else:
            self.dx_m = 2.0 * math.pi * self.radius / self.nx
            self.dy_m = math.pi * self.radius / self.ny
        self.width_m = 2.0 * math.pi * self.radius
        self.height_m = math.pi * self.radius
        self.month_hours = self.year_seconds / 12.0 / 3600.0
        self.day_blend = DAY_BLEND_FRACTION
        self._hash_base = stream_seed(self.seed, "weather.fields")
        self._build_chain_params()
        self._build_grad_t()
        self._build_centers(rng_algorithm, n_centers)

    # ----- построение (один раз, детерминировано) -----

    def _build_chain_params(self) -> None:
        days_month = self.year_seconds / self.period_seconds / 12.0
        p_m = self.p_month
        rho = np.clip(p_m / (WET_DAY_MEAN_MM * days_month), 0.02, 0.95)
        p10 = np.clip(P10_REF - 0.3 * (rho - 0.5), 0.15, 0.7)
        p01 = np.clip(rho * p10 / np.maximum(1.0 - rho, 1.0e-6), 0.01, 0.8)
        p11 = 1.0 - p10
        mu_wet = p_m / np.maximum(rho * days_month, 1.0e-6)
        theta = mu_wet / GAMMA_SHAPE
        self.rho_m = rho
        self.p01_m = p01
        self.p11_m = p11
        self.theta_m = theta

    def _build_grad_t(self) -> None:
        grad = np.empty_like(self.t_month)
        if self.is_mesh:
            for m in range(12):
                g3 = _solver.flux_to_velocity(
                    self.mesh, _solver.gradient(self.mesh, self.t_month[m]))
                grad[m] = np.sqrt(np.sum(g3 * g3, axis=1))
            self.grad_t = grad
            return
        for m in range(12):
            gx, gy = _wind.derivatives(self.t_month[m], self.dx_m, self.dy_m)
            grad[m] = np.hypot(gx, gy)
        self.grad_t = grad

    def _build_centers(self, rng_algorithm: str, n_centers: int) -> None:
        stream = create(self.seed, "weather.centers", rng_algorithm)
        w_mean = float(self.w_mm.mean())
        w_std = float(self.w_mm.std())
        w_scale = w_std if w_std > 1.0e-9 else 1.0
        u_ann = self.u_month.mean(axis=0)
        v_ann = self.v_month.mean(axis=0)
        self.centers = []
        for _ in range(int(n_centers)):
            x0 = stream.uniform_range(0.0, self.width_m)
            y0 = stream.uniform_range(0.0, self.height_m)
            r_m = stream.uniform_range(CENTER_RADIUS_MIN_M,
                                       CENTER_RADIUS_MAX_M)
            speed = stream.uniform_range(CENTER_SPEED_MIN_MS,
                                         CENTER_SPEED_MAX_MS)
            if self.is_mesh:
                lat_q = 90.0 - (y0 / self.height_m) * 180.0
                lon_q = (x0 / self.width_m) * 360.0 - 180.0
                cell = self.mesh.nearest_center_index(lat_q, lon_q)
                uu = float(u_ann[cell])
                vv = float(v_ann[cell])
                w_at = float(self.w_mm[cell])
            else:
                fy = y0 / self.height_m * self.ny - 0.5
                fx = x0 / self.width_m * self.nx - 0.5
                uu = _bilinear(u_ann, fy, fx)
                vv = _bilinear(v_ann, fy, fx)
                w_at = _bilinear(self.w_mm, fy, fx)
            sp = math.hypot(uu, vv)
            if sp < CENTER_DIR_MIN_MS:
                ux, vx = 1.0, 0.0          # восток [Г]
            else:
                ux, vx = uu / sp, vv / sp
            amp = -CENTER_AMPLITUDE_PA * min(
                max((w_at - w_mean) / w_scale, 0.0), CENTER_AMP_CLIP)
            self.centers.append((x0, y0, ux * speed, vx * speed, r_m, amp))

    # ----- цепь Маркова (детерминированная) -----

    def _month_of_day(self, day: int) -> int:
        x = ((day + 0.5) * self.period_seconds) % self.year_seconds
        return int(x / self.year_seconds * 12.0) % 12

    def _chain_cell(self, day: int, j: int, i: int) -> tuple[int, float]:
        """Состояние цепи и гамма-сумма влажного дня [Г]."""
        state = 0
        for k in range(day - self.lookback, day + 1):
            m = self._month_of_day(k)
            u = _hash_uniform(self._hash_base, j, i, k)
            thr = self.p11_m[m, j, i] if state else self.p01_m[m, j, i]
            state = 1 if u < thr else 0
        m = self._month_of_day(day)
        u2 = _hash_uniform(self._hash_base, j, i, day, 0x5DEECE66D)
        amount = _gamma_ppf(u2, GAMMA_SHAPE, self.theta_m[m, j, i])
        return state, amount

    def _day_state(self, day: int, fy: float, fx: float) -> tuple[float, float]:
        """Цепь по 4 ячейкам вокруг точки + билинейная интерполяция."""
        j0 = int(math.floor(fy))
        i0 = int(math.floor(fx))
        aj = fy - math.floor(fy)
        ai = fx - math.floor(fx)
        wet = 0.0
        amount = 0.0
        for j, i, wgt in ((j0, i0, (1.0 - aj) * (1.0 - ai)),
                          (j0 + 1, i0, aj * (1.0 - ai)),
                          (j0, i0 + 1, (1.0 - aj) * ai),
                          (j0 + 1, i0 + 1, aj * ai)):
            s, a = self._chain_cell(day, j % self.ny, i % self.nx)
            wet += wgt * s
            amount += wgt * a
        return wet, amount

    def _chain_cell_mesh(self, day: int, cell: int) -> tuple[int, float]:
        """Меш-аналог `_chain_cell`: цепь по одной ячейке `Mesh`."""
        state = 0
        for k in range(day - self.lookback, day + 1):
            m = self._month_of_day(k)
            u = _hash_uniform(self._hash_base, cell, k)
            thr = self.p11_m[m, cell] if state else self.p01_m[m, cell]
            state = 1 if u < thr else 0
        m = self._month_of_day(day)
        u2 = _hash_uniform(self._hash_base, cell, day, 0x5DEECE66D)
        amount = _gamma_ppf(u2, GAMMA_SHAPE, self.theta_m[m, cell])
        return state, amount

    # ----- синоптика (аналитические центры, §7.9.3-4) -----

    def _centers_grad(self, px: float, py: float, t: float
                      ) -> tuple[float, float]:
        gx = 0.0
        gy = 0.0
        for x0, y0, vx, vy, r_m, amp in self.centers:
            cx = (x0 + vx * t) % self.width_m
            cy = (y0 + vy * t) % self.height_m
            dx = px - cx
            dx -= self.width_m * round(dx / self.width_m)
            dy = py - cy
            dy -= self.height_m * round(dy / self.height_m)
            e = math.exp(-(dx * dx + dy * dy) / (2.0 * r_m * r_m))
            gx -= amp * e * dx / (r_m * r_m)
            gy -= amp * e * dy / (r_m * r_m)
        return gx, gy

    def _centers_pressure(self, px: float, py: float, t: float
                          ) -> tuple[float, float]:
        """(аномалия давления Па, dp/dt Па/с) - аналитически по t."""
        p = 0.0
        dpdt = 0.0
        for x0, y0, vx, vy, r_m, amp in self.centers:
            cx = (x0 + vx * t) % self.width_m
            cy = (y0 + vy * t) % self.height_m
            dx = px - cx
            dx -= self.width_m * round(dx / self.width_m)
            dy = py - cy
            dy -= self.height_m * round(dy / self.height_m)
            e = math.exp(-(dx * dx + dy * dy) / (2.0 * r_m * r_m))
            p += amp * e
            dpdt += amp * e * (dx * vx + dy * vy) / (r_m * r_m)
        return p, dpdt

    def _synoptic_wind(self, px: float, py: float, lat_deg: float,
                       beta_deg: float, t: float) -> tuple[float, float]:
        """V_syn = R(beta - 90°)·(-grad p/(rho·f)) [§7.9.4, §7.5]."""
        gx, gy = self._centers_grad(px, py, t)
        f_cor = _coriolis(lat_deg, self.period_seconds)
        v0x = -gx / (RHO_AIR * f_cor)
        v0y = -gy / (RHO_AIR * f_cor)
        ang = math.radians(beta_deg - 90.0)
        ca = math.cos(ang)
        sa = math.sin(ang)
        return v0x * ca - v0y * sa, v0x * sa + v0y * ca

    # ----- выборка (§7.9.1) -----

    def sample(self, lat: float, lon: float, t: float) -> dict:
        """Погода в точке (lat °, lon °, t с) - чистая функция."""
        if self.is_mesh:
            return self._sample_mesh(lat, lon, t)
        lat = min(max(float(lat), -90.0), 90.0)
        lon = (float(lon) + 180.0) % 360.0 - 180.0
        t = float(t)
        t_day = self.period_seconds

        # фаза года и месячная интерполяция (§7.9.7)
        phase = (t % self.year_seconds) / self.year_seconds
        mf = phase * 12.0
        m0 = int(mf) % 12
        fm = mf - math.floor(mf)
        m1 = (m0 + 1) % 12

        # местное время и локальный день
        t_loc = t + (lon / 360.0) * t_day
        day_float = t_loc / t_day
        day = math.floor(day_float)
        f_day = day_float - day

        # билинейные индексы на торе
        fy = ((90.0 - lat) / 180.0) * self.ny - 0.5
        fx = ((lon + 180.0) / 360.0) * self.nx - 0.5

        t_field = self.t_month[m0] + (self.t_month[m1]
                                      - self.t_month[m0]) * fm
        p_field = self.p_month[m0] + (self.p_month[m1]
                                      - self.p_month[m0]) * fm
        u_field = self.u_month[m0] + (self.u_month[m1]
                                      - self.u_month[m0]) * fm
        v_field = self.v_month[m0] + (self.v_month[m1]
                                      - self.v_month[m0]) * fm
        g_field = self.grad_t[m0] + (self.grad_t[m1]
                                     - self.grad_t[m0]) * fm

        t_clim = _bilinear(t_field, fy, fx)
        rate_clim = _bilinear(p_field, fy, fx) / max(self.month_hours, 1.0e-9)
        u_clim = _bilinear(u_field, fy, fx)
        v_clim = _bilinear(v_field, fy, fx)
        cloud = _bilinear(self.cloudiness, fy, fx)
        water_frac = _bilinear(self.water_f, fy, fx)
        f_c = _bilinear(self.f_c, fy, fx)
        grad_t = _bilinear(g_field, fy, fx)

        # события осадков: цепь Маркова + гамма-сумма (§7.9.5)
        tau = self.day_blend
        if f_day < tau:
            wgt = _smoothstep(f_day / tau)
            wet_prev, amt_prev = self._day_state(day - 1, fy, fx)
            wet_cur, amt_cur = self._day_state(day, fy, fx)
            wet = wet_prev + (wet_cur - wet_prev) * wgt
            amount = amt_prev + (amt_cur - amt_prev) * wgt
        else:
            wet, amount = self._day_state(day, fy, fx)
        return self._assemble_weather(
            t, lat, lon, t_clim, rate_clim, u_clim, v_clim, cloud,
            water_frac, f_c, grad_t, wet, amount)

    def _sample_mesh(self, lat: float, lon: float, t: float) -> dict:
        """Выборка по ячейкам `Mesh` (T09): ячейка = `mesh.cell_index`."""
        lat = min(max(float(lat), -90.0), 90.0)
        lon = (float(lon) + 180.0) % 360.0 - 180.0
        t = float(t)
        t_day = self.period_seconds
        cell = int(self.mesh.cell_index(lat, lon))

        # фаза года и месячная интерполяция (§7.9.7) по ячейке
        phase = (t % self.year_seconds) / self.year_seconds
        mf = phase * 12.0
        m0 = int(mf) % 12
        fm = mf - math.floor(mf)
        m1 = (m0 + 1) % 12

        # местное время и локальный день
        t_loc = t + (lon / 360.0) * t_day
        day_float = t_loc / t_day
        day = math.floor(day_float)
        f_day = day_float - day

        t_clim = float(self.t_month[m0, cell] + (
            self.t_month[m1, cell] - self.t_month[m0, cell]) * fm)
        p_m = float(self.p_month[m0, cell] + (
            self.p_month[m1, cell] - self.p_month[m0, cell]) * fm)
        rate_clim = p_m / max(self.month_hours, 1.0e-9)
        u_clim = float(self.u_month[m0, cell] + (
            self.u_month[m1, cell] - self.u_month[m0, cell]) * fm)
        v_clim = float(self.v_month[m0, cell] + (
            self.v_month[m1, cell] - self.v_month[m0, cell]) * fm)
        grad_t = float(self.grad_t[m0, cell] + (
            self.grad_t[m1, cell] - self.grad_t[m0, cell]) * fm)
        cloud = float(self.cloudiness[cell])
        water_frac = float(self.water_f[cell])
        f_c = float(self.f_c[cell])

        # события осадков: цепь Маркова по ячейке (§7.9.5)
        tau = self.day_blend
        if f_day < tau:
            wgt = _smoothstep(f_day / tau)
            wet_prev, amt_prev = self._chain_cell_mesh(day - 1, cell)
            wet_cur, amt_cur = self._chain_cell_mesh(day, cell)
            wet = wet_prev + (wet_cur - wet_prev) * wgt
            amount = amt_prev + (amt_cur - amt_prev) * wgt
        else:
            wet, amount = self._chain_cell_mesh(day, cell)
        return self._assemble_weather(
            t, lat, lon, t_clim, rate_clim, u_clim, v_clim, cloud,
            water_frac, f_c, grad_t, wet, amount)

    def _assemble_weather(self, t: float, lat: float, lon: float,
                          t_clim: float, rate_clim: float, u_clim: float,
                          v_clim: float, cloud: float, water_frac: float,
                          f_c: float, grad_t: float, wet: float,
                          amount: float) -> dict:
        """Общая физика §7.9 после выборки климатологии и цепи осадков."""
        t_day = self.period_seconds
        t_loc = t + (lon / 360.0) * t_day
        hour = (t_loc % t_day) / t_day * 24.0

        # суточный ход (§7.9.2)
        a_ocean = DIURNAL_OCEAN_MAX_K + (DIURNAL_OCEAN_MIN_K
                                         - DIURNAL_OCEAN_MAX_K) * cloud
        a_land = DIURNAL_LAND_MIN_K + (DIURNAL_LAND_MAX_K
                                       - DIURNAL_LAND_MIN_K) * f_c
        a_base = a_ocean * water_frac + a_land * (1.0 - water_frac)
        a_diurnal = a_base * (1.0 - DIURNAL_CLOUD_DAMP * cloud)
        temp = t_clim + a_diurnal * math.cos(2.0 * math.pi
                                             * (hour - 15.0) / 24.0)

        # синоптика: давление, градиент, dp/dt (§7.9.3-4)
        px = (lon + 180.0) / 360.0 * self.width_m
        py = (90.0 - lat) / 180.0 * self.height_m
        p_anom, dpdt = self._centers_pressure(px, py, t)
        beta_deg = EKMAN_LAND_DEG - (EKMAN_LAND_DEG
                                     - EKMAN_OCEAN_DEG) * water_frac
        vsx, vsy = self._synoptic_wind(px, py, lat, beta_deg, t)

        # сходимость div V_syn (климатический ветер бездивергентен §7.5.4)
        div = ((self._synoptic_wind(px + self.dx_m, py, lat, beta_deg, t)[0]
                - self._synoptic_wind(px - self.dx_m, py, lat, beta_deg,
                                      t)[0]) / (2.0 * self.dx_m)
               + (self._synoptic_wind(px, py + self.dy_m, lat, beta_deg, t)[1]
                  - self._synoptic_wind(px, py - self.dy_m, lat, beta_deg,
                                        t)[1]) / (2.0 * self.dy_m))
        conv = min(max(-div / DIV_REF_INV_S, 0.0), 1.0)

        # фронт: max |grad T| и dp/dt < 0 (§7.9.4)
        front = (min(max(grad_t / GRAD_T_REF_KM, 0.0), 1.0)
                 * min(max(-dpdt / DPDT_REF_PA_S, 0.0), 1.0))

        # события осадков: часовой вес и вклад (§7.9.5)
        a_conv = CONV_HOUR_AMPLITUDE * (1.0 - cloud)
        w_hour = 1.0 + a_conv * math.cos(2.0 * math.pi * (hour - 15.0) / 24.0)
        drizzle = DRIZZLE_FRACTION * rate_clim
        precip = ((1.0 - wet) * drizzle
                  + wet * max(amount, 0.0) * w_hour / 24.0
                  + rate_clim * (FRONT_WEIGHT * front + CONV_WEIGHT * conv))
        precip = min(max(precip, 0.0), PRECIP_HOURLY_MAX)

        # ветер: климат + синоптика, предел §10 п.8
        wx = u_clim + vsx
        wy = v_clim + vsy
        speed = math.hypot(wx, wy)
        if speed > WIND_LIMIT_MS:
            wx *= WIND_LIMIT_MS / speed
            wy *= WIND_LIMIT_MS / speed

        # давление и облачность
        p_hpa = (self.pressure_pa + p_anom) / 100.0
        cloud_pct = min(max(100.0 * (cloud + CLOUD_PRESSURE_K * (-p_anom / 100.0)
                                     + CLOUD_WET_K * wet), 0.0), 100.0)

        return {"temperatureC": temp,
                "precipitationMmPerHour": precip,
                "windU": wx,
                "windV": wy,
                "cloudPercent": cloud_pct,
                "pressureHpa": p_hpa}

    @classmethod
    def from_stages(cls, lat_deg: np.ndarray,
                    is_water: np.ndarray,
                    surface_out: dict,
                    moisture_out: dict,
                    seed: int,
                    **kwargs) -> "WeatherModel":
        """Сборка из выходов стадий SURFACE/MOISTURE (см. build_weather_model)."""
        return build_weather_model(lat_deg, is_water, surface_out,
                                   moisture_out, seed, **kwargs)

    def wind_kind(self) -> np.ndarray:
        """atmos.windKind (ny,) - муссон по развороту месячных ветров [Г]."""
        if self.is_mesh:
            return classify_monsoon_cells(self.u_month, self.lat_deg)
        return classify_monsoon(self.u_month, self.lat_deg)


def _coriolis(lat_deg: float, period_seconds: float) -> float:
    omega = 2.0 * math.pi / period_seconds
    f_cor = 2.0 * omega * math.sin(math.radians(lat_deg))
    floor = 2.0 * omega * math.sin(math.radians(WIND_FLOOR_DEG))
    if abs(f_cor) < floor:
        return math.copysign(floor, f_cor if f_cor != 0.0 else 1.0)
    return f_cor


def _smoothstep(x: float) -> float:
    x = min(max(x, 0.0), 1.0)
    return x * x * (3.0 - 2.0 * x)


def build_weather_model(lat_deg: np.ndarray,
                        is_water: np.ndarray,
                        surface_out: dict,
                        moisture_out: dict,
                        seed: int,
                        wind_month: tuple[np.ndarray, np.ndarray] | None = None,
                        period_seconds: float = PERIOD_DEFAULT_S,
                        year_seconds: float = YEAR_S,
                        pressure_pa: float = PRESSURE_DEFAULT_PA,
                        radius: float = EARTH_RADIUS_M,
                        gravity: float = 9.81,
                        rng_algorithm: str = "pcg32",
                        n_centers: int = CENTER_COUNT) -> WeatherModel:
    """Сборка WeatherModel из выходов стадий SURFACE/MOISTURE/WIND.

    wind_month - опциональные месячные поля (u, v) из WIND; иначе
    считаются `wind.thermal_wind` по месячным T [Г] (муссон).
    """
    t_month = surface_out["t_month"]
    if wind_month is None:
        us = []
        vs = []
        for m in range(12):
            r = _wind.thermal_wind(np.asarray(t_month[m], dtype=float),
                                   is_water, lat_deg, radius=radius,
                                   period_seconds=period_seconds,
                                   gravity=gravity)
            us.append(r["u"])
            vs.append(r["v"])
        wind_month = (np.stack(us), np.stack(vs))
    return WeatherModel(lat_deg, is_water, t_month,
                        _classify.monthly_precip_climatology(
                            moisture_out["precip_mm_year"], t_month),
                        wind_month[0], wind_month[1],
                        surface_out["f_c"], moisture_out["cloudiness"],
                        moisture_out["w"], seed,
                        period_seconds=period_seconds,
                        year_seconds=year_seconds,
                        pressure_pa=pressure_pa, radius=radius,
                        rng_algorithm=rng_algorithm, n_centers=n_centers)


# ═══════════════════════════════════════════════════════════════════════════
# Полигональная сетка Mesh (T09): месячные/годовые поля погоды и кэш 1°
# ═══════════════════════════════════════════════════════════════════════════
#
# Режим Mesh: поля стадий — массивы по ячейкам `(N,)` и `(12, N)`:
# `t_month`, `p_month` (мм/мес), `u_month`, `v_month` (м/с), `f_c`,
# `cloudiness`, `w_mm`, `is_water`. `WeatherModel(mesh=...)` выбирает ячейку
# `mesh.cell_index(lat, lon)` и интерполирует месячные срезы по фазе года;
# цепь Маркова идёт по ячейке (без билинейной смеси 4 ячеек растра), градиент
# `|∇T|` — по графу меша (`solver.gradient` + `flux_to_velocity`), синоптические
# центры берут климатологию в ближайшем центре ячейки.
#
# Кэш превью: `cache_climate_fields_mesh` проецирует поля ячеек на сетку 1°
# (`CACHE_GRID_DEFAULT = (360, 180)`, как `pipeline.CACHE_GRID`) ближайшим
# центром ячейки (`nearest-center`) и возвращает словарь с теми же ключами,
# типами и семантикой, что `pipeline.cache_climate_fields` (архивное превью
# строит растровый `WeatherModel` через `weather_model_from_cache`).
# Проекция на канон artifacts (72×37, 5°) — `mesh_artifacts_grid()` +
# `project_mesh_field_to_grid()` (та же семантика ближайшего центра).


def _mesh_weather_cell_count(mesh) -> int:
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    return int(n)


def _mesh_cell_geometry_weather(mesh):
    """Ячейки меша: `(N, lat_deg, lon_deg, areas)` с валидацией."""
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    from .sampling import mesh_center_latlon
    lat, lon = mesh_center_latlon(mesh)
    lat = np.asarray(lat, dtype=float)
    lon = np.asarray(lon, dtype=float)
    if lat.shape != (n,):
        raise ValueError(f"lat_deg: форма {lat.shape}, ожидается ({n},)")
    if lon.shape != (n,):
        raise ValueError(f"lon_deg: форма {lon.shape}, ожидается ({n},)")
    if not (np.all(np.isfinite(lat)) and np.all(np.isfinite(lon))):
        raise ValueError("lat_deg/lon_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(
            f"lat_deg: широты вне [-90, 90]: "
            f"[{float(lat.min())}, {float(lat.max())}]")
    areas = np.empty(n, dtype=float)
    for i, cell in enumerate(cells):
        try:
            area = float(cell.area_m2)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"mesh.cells[{i}].area_m2 некорректна") from exc
        if not math.isfinite(area) or area <= 0.0:
            raise ValueError(
                f"mesh.cells[{i}].area_m2={area}: ожидается конечное > 0")
        areas[i] = area
    return n, lat, lon, areas


def _mesh_month_field(value, n: int, name: str) -> np.ndarray:
    arr = np.asarray(value, dtype=float)
    if arr.ndim != 2 or arr.shape != (MESH_MONTHS, n):
        raise ValueError(
            f"{name}: ожидается форма ({MESH_MONTHS}, {n}), "
            f"получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _mesh_cell_field(value, n: int, name: str) -> np.ndarray:
    arr = np.asarray(value, dtype=float)
    if arr.shape != (n,):
        raise ValueError(
            f"{name}: ожидается форма ({n},), получено {arr.shape}")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def _mesh_water_field(value, n: int, name: str = "is_water") -> np.ndarray:
    arr = np.asarray(value)
    if arr.ndim == 0:
        return np.full(n, bool(arr), dtype=bool)
    if arr.shape != (n,):
        raise ValueError(
            f"{name}: ожидается скаляр или форма ({n},), получено {arr.shape}")
    if arr.dtype != bool:
        if arr.dtype.kind in "fiu" and not np.all(np.isfinite(arr)):
            raise ValueError(f"{name}: содержит NaN/inf")
    return arr.astype(bool, copy=False)


def _mesh_weather_core(mesh, is_water, surface_out: dict,
                       moisture_out: dict, seed: int,
                       wind_month: tuple[np.ndarray, np.ndarray] | None, *,
                       period_seconds: float, year_seconds: float,
                       pressure_pa: float, radius: float | None,
                       gravity: float, rng_algorithm: str, n_centers: int):
    """Общая сборка mesh-полей погоды и `WeatherModel(mesh=...)`."""
    if period_seconds <= 0.0:
        raise ValueError(f"period_seconds {period_seconds} <= 0")
    if year_seconds <= 0.0:
        raise ValueError(f"year_seconds {year_seconds} <= 0")
    if pressure_pa <= 0.0:
        raise ValueError(f"pressure_pa {pressure_pa} <= 0")
    if radius is None:
        radius = float(getattr(mesh, "radius_m", EARTH_RADIUS_M))
    if radius <= 0.0:
        raise ValueError(f"radius {radius} <= 0")
    if gravity <= 0.0:
        raise ValueError(f"gravity {gravity} <= 0")
    if int(n_centers) != n_centers or int(n_centers) < 0:
        raise ValueError(f"n_centers должен быть целым >= 0: {n_centers}")
    if not isinstance(surface_out, dict):
        raise ValueError("surface_out: ожидается словарь выходов SURFACE")
    if not isinstance(moisture_out, dict):
        raise ValueError("moisture_out: ожидается словарь выходов MOISTURE")
    for key in ("t_month", "f_c"):
        if key not in surface_out:
            raise ValueError(f"surface_out: отсутствует ключ {key!r}")
    for key in ("precip_mm_year", "cloudiness", "w"):
        if key not in moisture_out:
            raise ValueError(f"moisture_out: отсутствует ключ {key!r}")
    n, lat, lon, areas = _mesh_cell_geometry_weather(mesh)
    t_month = _mesh_month_field(surface_out["t_month"], n,
                                "surface_out['t_month']")
    f_c = _mesh_cell_field(surface_out["f_c"], n, "surface_out['f_c']")
    cloud = _mesh_cell_field(moisture_out["cloudiness"], n,
                             "moisture_out['cloudiness']")
    w_mm = _mesh_cell_field(moisture_out["w"], n, "moisture_out['w']")
    p_year = _mesh_cell_field(moisture_out["precip_mm_year"], n,
                              "moisture_out['precip_mm_year']")
    water = _mesh_water_field(is_water, n, "is_water")
    if wind_month is None:
        t_annual = t_month.mean(axis=0)
        wind_res = _wind.thermal_wind_mesh(
            mesh, t_annual, water, t_month=t_month,
            period_seconds=float(period_seconds), gravity=float(gravity))
        u_month = _mesh_month_field(wind_res["u_month"], n, "u_month")
        v_month = _mesh_month_field(wind_res["v_month"], n, "v_month")
    else:
        if not isinstance(wind_month, (tuple, list)) or len(wind_month) != 2:
            raise ValueError(
                "wind_month: ожидается пара (u_month (12,N), v_month (12,N))")
        u_month = _mesh_month_field(wind_month[0], n, "wind_month[0]")
        v_month = _mesh_month_field(wind_month[1], n, "wind_month[1]")
    p_month = np.asarray(
        _classify.monthly_precip_climatology_cells(p_year, t_month),
        dtype=float)
    model = WeatherModel(
        lat, water, t_month, p_month, u_month, v_month, f_c, cloud, w_mm,
        seed, period_seconds=float(period_seconds),
        year_seconds=float(year_seconds), pressure_pa=float(pressure_pa),
        radius=float(radius), rng_algorithm=rng_algorithm,
        n_centers=int(n_centers), mesh=mesh)
    fields = {
        "model": model,
        "t_month": t_month.copy(),
        "p_month": p_month,
        "u_month": u_month.copy(),
        "v_month": v_month.copy(),
        "t_annual": t_month.mean(axis=0),
        "p_annual": p_month.sum(axis=0),
        "u_annual": u_month.mean(axis=0),
        "v_annual": v_month.mean(axis=0),
        "precip_mm_year": p_year.copy(),
        "f_c": model.f_c.copy(),
        "cloudiness": model.cloudiness.copy(),
        "w_mm": model.w_mm.copy(),
        "is_water": water.copy(),
        "grad_t_month": model.grad_t.copy(),
        "grad_t": model.grad_t.mean(axis=0),
        "wind_kind": model.wind_kind(),
        "lat_deg": lat.copy(),
        "lon_deg": lon.copy(),
        "area_m2": areas.copy(),
    }
    return model, fields


def build_weather_model_mesh(mesh, is_water, surface_out: dict,
                             moisture_out: dict, seed: int,
                             wind_month: tuple[np.ndarray, np.ndarray]
                             | None = None, *,
                             period_seconds: float = PERIOD_DEFAULT_S,
                             year_seconds: float = YEAR_S,
                             pressure_pa: float = PRESSURE_DEFAULT_PA,
                             radius: float | None = None,
                             gravity: float = 9.81,
                             rng_algorithm: str = "pcg32",
                             n_centers: int = CENTER_COUNT) -> WeatherModel:
    """Сборка `WeatherModel` на `Mesh` из выходов SURFACE/MOISTURE/WIND (T09).

    Входы — поля по ячейкам `(N,)`/`(12, N)`: `surface_out["t_month"]`,
    `surface_out["f_c"]`, `moisture_out["precip_mm_year"|"cloudiness"|"w"]`,
    `is_water` (скаляр или `(N,)`), `wind_month=(u_month, v_month)`
    (`(12, N)`, из `wind.thermal_wind_mesh`; если `None` — считается
    `wind.thermal_wind_mesh` по `t_month`). Месячные осадки —
    `classify.monthly_precip_climatology_cells`. `radius=None` — радиус меша
    `mesh.radius_m`. Возвращает `WeatherModel` в mesh-режиме:
    `sample(lat, lon, t)` выбирает ячейку `mesh.cell_index`.
    """
    model, _fields = _mesh_weather_core(
        mesh, is_water, surface_out, moisture_out, seed, wind_month,
        period_seconds=period_seconds, year_seconds=year_seconds,
        pressure_pa=pressure_pa, radius=radius, gravity=gravity,
        rng_algorithm=rng_algorithm, n_centers=n_centers)
    return model


def weather_fields_mesh(mesh, is_water, surface_out: dict,
                        moisture_out: dict, seed: int,
                        wind_month: tuple[np.ndarray, np.ndarray]
                        | None = None, *,
                        period_seconds: float = PERIOD_DEFAULT_S,
                        year_seconds: float = YEAR_S,
                        pressure_pa: float = PRESSURE_DEFAULT_PA,
                        radius: float | None = None,
                        gravity: float = 9.81,
                        rng_algorithm: str = "pcg32",
                        n_centers: int = CENTER_COUNT) -> dict:
    """Месячные и годовые поля погоды на `Mesh` (T09).

    Возвращает словарь:
    - `model` — `WeatherModel` в mesh-режиме (то же, что
      `build_weather_model_mesh` с теми же аргументами);
    - месячные поля `(12, N)`: `t_month` (°C), `p_month` (мм/мес,
      климатология по Клаузиусу–Клапейрону), `u_month`, `v_month` (м/с),
      `grad_t_month` (K/м);
    - годовые поля `(N,)`: `t_annual`, `p_annual` (сумма месяцев, мм/год),
      `u_annual`, `v_annual`, `grad_t`, `precip_mm_year`, `f_c`,
      `cloudiness`, `w_mm`, `wind_kind` (uint8, `classify_monsoon_cells`),
      `is_water` (bool);
    - геометрия ячеек: `lat_deg`, `lon_deg`, `area_m2`.
    """
    _model, fields = _mesh_weather_core(
        mesh, is_water, surface_out, moisture_out, seed, wind_month,
        period_seconds=period_seconds, year_seconds=year_seconds,
        pressure_pa=pressure_pa, radius=radius, gravity=gravity,
        rng_algorithm=rng_algorithm, n_centers=n_centers)
    return fields


# ── кэш 1° для превью и проекция на сетки artifacts ─────────────────────────


def mesh_cache_grid(cnx: int = CACHE_GRID_DEFAULT[0],
                    cny: int = CACHE_GRID_DEFAULT[1]
                    ) -> tuple[np.ndarray, np.ndarray]:
    """Сетка кэша превью: `(lat (cny,), lon (cnx,))` по конвенции pipeline.

    Строка 0 — север: `lat[j] = 90° − (j+0.5)·180°/cny` (строго убывают);
    столбцы: `lon[i] = −180° + (i+0.5)·360°/cnx` (возрастают, < 360°).
    По умолчанию 1° (`360×180`, как `pipeline.CACHE_GRID`).
    """
    for name, val in (("cnx", cnx), ("cny", cny)):
        if int(val) != val or int(val) < 1:
            raise ValueError(f"{name}: ожидается целое >= 1, получено {val!r}")
    cnx = int(cnx)
    cny = int(cny)
    lat = 90.0 - (np.arange(cny, dtype=float) + 0.5) * (180.0 / cny)
    lon = -180.0 + (np.arange(cnx, dtype=float) + 0.5) * (360.0 / cnx)
    return lat, lon


def mesh_artifacts_grid() -> tuple[np.ndarray, np.ndarray]:
    """Каноническая сетка artifacts: `(lat (37,), lon (72,))`, шаг 5°.

    Совпадает с `artifacts._canonical_lats()/_canonical_lons()` и
    контрактом `planet.temperature/1` (`temperature.py`: `lon -180..175`,
    `lat -90..90`, строка 0 — юг, координаты с шагом 5°).
    """
    from ..temperature import (LAT_COUNT, LAT_MIN, LAT_STEP, LON_COUNT,
                               LON_MIN, LON_STEP)
    lat = LAT_MIN + np.arange(LAT_COUNT, dtype=float) * LAT_STEP
    lon = LON_MIN + np.arange(LON_COUNT, dtype=float) * LON_STEP
    return lat, lon


def _nearest_cells_grid(mesh, lat_pts: np.ndarray,
                        lon_pts: np.ndarray) -> np.ndarray:
    """Ячейки с ближайшим центром для декартова произведения (lat × lon).

    Точная семантика `Mesh.nearest_center_index`: максимум скалярного
    произведения единичных векторов центра и точки; ничья → меньший `id`.
    Ускорение: ячейки отсортированы по широте центра; сначала берётся
    кандидат из узкой широтной полосы, затем (для гарантии точности) все
    ячейки в полосе `±d_max` найденного кандидата — любая ячейка вне полосы
    имеет угловое расстояние `≥ |Δlat| > d_max`, т.е. строго меньшее
    скалярное произведение. Возврат — `int64 (len(lat), len(lon))`.
    """
    n = _mesh_weather_cell_count(mesh)
    cells = mesh.cells
    lat = np.asarray(lat_pts, dtype=float)
    lon = np.asarray(lon_pts, dtype=float)
    if lat.ndim != 1 or lon.ndim != 1:
        raise ValueError(
            f"lat_pts/lon_pts: ожидаются одномерные массивы, получено "
            f"{lat.shape}/{lon.shape}")
    if not (np.all(np.isfinite(lat)) and np.all(np.isfinite(lon))):
        raise ValueError("lat_pts/lon_pts: содержит NaN/inf")
    if lat.size and (float(lat.min()) < -90.0 or float(lat.max()) > 90.0):
        raise ValueError(
            f"lat_pts: широты вне [-90, 90]: "
            f"[{float(lat.min())}, {float(lat.max())}]")
    if lat.size == 0 or lon.size == 0:
        return np.zeros((int(lat.size), int(lon.size)), dtype=np.int64)
    ensure = getattr(mesh, "_ensure_centers_xyz", None)
    if callable(ensure):
        xyz = np.asarray(ensure(), dtype=float)
    else:  # pragma: no cover - защитный путь для нестандартного Mesh
        clat = np.array([float(c.center_lat) for c in cells], dtype=float)
        clon = np.array([float(c.center_lon) for c in cells], dtype=float)
        cl = np.cos(np.radians(clat))
        xyz = np.stack([cl * np.cos(np.radians(clon)),
                        cl * np.sin(np.radians(clon)),
                        np.sin(np.radians(clat))], axis=1)
    if xyz.shape != (n, 3):
        raise ValueError(
            f"mesh.centers_xyz: форма {xyz.shape}, ожидается ({n}, 3)")
    if not np.all(np.isfinite(xyz)):
        raise ValueError("mesh.centers_xyz: содержит NaN/inf")
    cell_lat = np.array([float(c.center_lat) for c in cells], dtype=float)
    if cell_lat.shape != (n,):
        raise ValueError("mesh.cells: некорректные center_lat")
    if not np.all(np.isfinite(cell_lat)):
        raise ValueError("mesh.cells: center_lat содержит NaN/inf")
    if float(cell_lat.min()) < -90.0 or float(cell_lat.max()) > 90.0:
        raise ValueError("mesh.cells: center_lat вне [-90, 90]")
    order = np.argsort(cell_lat, kind="stable")
    lat_sorted = cell_lat[order]
    ids = np.empty((int(lat.size), int(lon.size)), dtype=np.int64)
    lon_r = np.radians(lon)
    cos_lon = np.cos(lon_r)
    sin_lon = np.sin(lon_r)
    for j in range(int(lat.size)):
        lat_v = float(lat[j])
        lat_r = math.radians(lat_v)
        cl = math.cos(lat_r)
        sl = math.sin(lat_r)
        q = np.column_stack([cl * cos_lon, cl * sin_lon,
                             np.full(lon.size, sl, dtype=float)])
        cand = None
        for width in (2.0, 5.0, 15.0, 45.0, 180.0):
            lo = int(np.searchsorted(lat_sorted, lat_v - width,
                                     side="left"))
            hi = int(np.searchsorted(lat_sorted, lat_v + width,
                                     side="right"))
            if hi > lo:
                cand = order[lo:hi]
                break
        if cand is None:  # pragma: no cover - недостижимо при N > 0
            cand = order
        dots = q @ xyz[cand].T
        best = dots.max(axis=1)
        d_deg = np.degrees(np.arccos(np.clip(best, -1.0, 1.0)))
        half = float(d_deg.max()) + 1.0e-7
        lo2 = int(np.searchsorted(lat_sorted, lat_v - half, side="left"))
        hi2 = int(np.searchsorted(lat_sorted, lat_v + half, side="right"))
        cand2 = np.sort(order[lo2:hi2])   # по возрастанию id → ничья = min id
        dots2 = q @ xyz[cand2].T
        best_idx = np.argmax(dots2, axis=1)
        ids[j] = cand2[best_idx]
    return ids


def project_mesh_field_to_grid(mesh, values: np.ndarray,
                               lat_pts: np.ndarray,
                               lon_pts: np.ndarray) -> np.ndarray:
    """Проекция поля ячеек `(N,)` на сетку `(len(lat), len(lon))`.

    Значение в узле сетки — значение ячейки с ближайшим центром
    (`mesh.nearest_center_index`, ничья → меньший `id`). Детерминировано,
    сохраняет dtype значений (float32/uint8 — для кэша/artifacts).
    Сетка задаётся декартовым произведением `lat_pts × lon_pts`
    (широты — массив строк, долготы — столбцов).
    """
    n, _lat, _lon, _areas = _mesh_cell_geometry_weather(mesh)
    arr = np.asarray(values)
    if arr.shape != (n,):
        raise ValueError(
            f"values: ожидается форма ({n},), получено {arr.shape}")
    ids = _nearest_cells_grid(mesh, lat_pts, lon_pts)
    return arr[ids]


def _mesh_uint8_field(value, n: int, name: str) -> np.ndarray:
    arr = np.asarray(value)
    if arr.shape != (n,):
        raise ValueError(
            f"{name}: ожидается форма ({n},), получено {arr.shape}")
    if arr.dtype.kind in "iu":
        ints = arr.astype(np.int64, copy=False)
    else:
        f = np.asarray(arr, dtype=float)
        if not np.all(np.isfinite(f)):
            raise ValueError(f"{name}: содержит NaN/inf")
        if np.any(f != np.floor(f)):
            raise ValueError(f"{name}: ожидаются целые коды")
        ints = f.astype(np.int64)
    if int(ints.min()) < 0 or int(ints.max()) > 255:
        raise ValueError(
            f"{name}: коды вне [0, 255]: [{int(ints.min())}, "
            f"{int(ints.max())}]")
    return ints.astype(np.uint8)


def cache_climate_fields_mesh(mesh, out: dict, seed: int,
                              rng_algorithm: str, *,
                              cache_grid: tuple[int, int]
                              = CACHE_GRID_DEFAULT) -> dict:
    """Кэш превью 1° из mesh-полей конвейера (T09), совместимый с `cache.pkl`.

    Входы:
    - `mesh` — `Mesh` контракта `planet.climate-mesh/1`;
    - `out` — словарь результатов mesh-конвейера: `surface.t_month (12,N)`,
      `surface.f_c (N,)`, `moisture.cloudiness (N,)`, `moisture.w (N,)`,
      `wind_month=(u_month, v_month)` (`(12,N)`), `is_water (N,)`,
      `classify.koppen/biome_id/aridity` (uint8 `(N,)`), `precip_month (12,N)`
      или `moisture.precip_mm_year (N,)`; опционально `version`, `grid`,
      `config` (`periodSeconds`, `radiusKm`, `pressurePa`, `gravityMs2`);
    - `seed`, `rng_algorithm` — как в `pipeline.cache_climate_fields`;
    - `cache_grid=(cnx, cny)` — размер кэша (по умолчанию `(360, 180)` — 1°).

    Выход — словарь с ключами и типами `pipeline.cache_climate_fields`:
    `version`, `grid`, `cacheGrid`, `lat` (float32 `(cny,)`, север→юг),
    `periodSeconds`, `radiusM`, `pressurePa`, `gravityMs2`, `seed`, `rng`,
    `isWater` (bool `(cny, cnx)`), `fC`/`cloudiness`/`wMm` (float32),
    `tMonth`/`pMonthMm`/`uMonth`/`vMonth` (float32 `(12, cny, cnx)`),
    `koppen`/`biomeId`/`aridity` (uint8 `(cny, cnx)`); плюс метаданные
    `mesh` (`schema`, `nCells`, `nEdges`, `projection="nearest-center"`).
    Проекция — ближайший центр ячейки (`project_mesh_field_to_grid`).
    """
    if not isinstance(out, dict):
        raise ValueError("out: ожидается словарь результатов mesh-конвейера")
    for key in ("surface", "moisture", "wind_month", "is_water", "classify"):
        if key not in out:
            raise ValueError(f"out: отсутствует ключ {key!r}")
    if not isinstance(cache_grid, (tuple, list)) or len(cache_grid) != 2:
        raise ValueError(
            f"cache_grid: ожидается пара (cnx, cny), получено {cache_grid!r}")
    cnx, cny = cache_grid
    if (int(cnx) != cnx or int(cny) != cny
            or int(cnx) < 1 or int(cny) < 1):
        raise ValueError(
            f"cache_grid: ожидаются целые > 0, получено {cache_grid!r}")
    cnx, cny = int(cnx), int(cny)
    n, _lat, _lon, _areas = _mesh_cell_geometry_weather(mesh)
    surface_out = out["surface"]
    moisture_out = out["moisture"]
    if not isinstance(surface_out, dict):
        raise ValueError("out['surface']: ожидается словарь")
    if not isinstance(moisture_out, dict):
        raise ValueError("out['moisture']: ожидается словарь")
    for key in ("t_month", "f_c"):
        if key not in surface_out:
            raise ValueError(f"out['surface']: отсутствует ключ {key!r}")
    for key in ("cloudiness", "w"):
        if key not in moisture_out:
            raise ValueError(f"out['moisture']: отсутствует ключ {key!r}")
    t_month = _mesh_month_field(surface_out["t_month"], n,
                                "out['surface']['t_month']")
    f_c = _mesh_cell_field(surface_out["f_c"], n,
                           "out['surface']['f_c']")
    cloudiness = _mesh_cell_field(moisture_out["cloudiness"], n,
                                  "out['moisture']['cloudiness']")
    w_mm = _mesh_cell_field(moisture_out["w"], n, "out['moisture']['w']")
    wind_month = out["wind_month"]
    if not isinstance(wind_month, (tuple, list)) or len(wind_month) != 2:
        raise ValueError(
            "out['wind_month']: ожидается пара (u_month (12,N), v_month (12,N))")
    u_month = _mesh_month_field(wind_month[0], n, "out['wind_month'][0]")
    v_month = _mesh_month_field(wind_month[1], n, "out['wind_month'][1]")
    is_water = _mesh_water_field(out["is_water"], n, "out['is_water']")
    if out.get("precip_month") is not None:
        p_month = _mesh_month_field(out["precip_month"], n,
                                    "out['precip_month']")
    elif "precip_mm_year" in moisture_out:
        p_year = _mesh_cell_field(moisture_out["precip_mm_year"], n,
                                  "out['moisture']['precip_mm_year']")
        p_month = np.asarray(
            _classify.monthly_precip_climatology_cells(p_year, t_month),
            dtype=float)
    else:
        raise ValueError(
            "out: нужен precip_month или out['moisture']['precip_mm_year']")
    classify_out = out["classify"]
    if not isinstance(classify_out, dict):
        raise ValueError("out['classify']: ожидается словарь")
    for key in ("koppen", "biome_id", "aridity"):
        if key not in classify_out:
            raise ValueError(f"out['classify']: отсутствует ключ {key!r}")
    koppen = _mesh_uint8_field(classify_out["koppen"], n,
                               "out['classify']['koppen']")
    biome_id = _mesh_uint8_field(classify_out["biome_id"], n,
                                 "out['classify']['biome_id']")
    aridity = _mesh_uint8_field(classify_out["aridity"], n,
                                "out['classify']['aridity']")
    config = out.get("config") or {}
    if not isinstance(config, dict):
        raise ValueError("out['config']: ожидается словарь")
    period_seconds = float(config.get("periodSeconds", PERIOD_DEFAULT_S))
    pressure_pa = float(config.get("pressurePa", PRESSURE_DEFAULT_PA))
    gravity = float(config.get("gravityMs2", 9.81))
    if config.get("radiusKm") is not None:
        radius_m = float(config["radiusKm"]) * 1000.0
    else:
        radius_m = float(getattr(mesh, "radius_m", EARTH_RADIUS_M))
    for name, val in (("periodSeconds", period_seconds),
                      ("pressurePa", pressure_pa),
                      ("gravityMs2", gravity),
                      ("radiusM", radius_m)):
        if not math.isfinite(val) or val <= 0.0:
            raise ValueError(f"{name}: ожидается конечное > 0, получено {val}")
    lats, lons = mesh_cache_grid(cnx, cny)
    ids = _nearest_cells_grid(mesh, lats, lons)
    t_cache = np.stack([t_month[m][ids] for m in range(MESH_MONTHS)]
                       ).astype(np.float32)
    p_cache = np.stack([p_month[m][ids] for m in range(MESH_MONTHS)]
                       ).astype(np.float32)
    u_cache = np.stack([u_month[m][ids] for m in range(MESH_MONTHS)]
                       ).astype(np.float32)
    v_cache = np.stack([v_month[m][ids] for m in range(MESH_MONTHS)]
                       ).astype(np.float32)
    n_edges = getattr(mesh, "n_edges", None)
    if n_edges is None:
        n_edges = len(getattr(mesh, "edges", []))
    grid_out = out.get("grid")
    if grid_out is None:
        grid_out = [cnx, cny]
    return {
        "version": int(out.get("version", 1)),
        "grid": list(grid_out),
        "cacheGrid": [cnx, cny],
        "lat": lats.astype(np.float32),
        "periodSeconds": period_seconds,
        "radiusM": radius_m,
        "pressurePa": pressure_pa,
        "gravityMs2": gravity,
        "seed": int(seed),
        "rng": rng_algorithm,
        "isWater": is_water[ids],
        "fC": f_c[ids].astype(np.float32),
        "cloudiness": cloudiness[ids].astype(np.float32),
        "wMm": w_mm[ids].astype(np.float32),
        "tMonth": t_cache,
        "pMonthMm": p_cache,
        "uMonth": u_cache,
        "vMonth": v_cache,
        "koppen": koppen[ids],
        "biomeId": biome_id[ids],
        "aridity": aridity[ids],
        "mesh": {"schema": "planet.climate-mesh/1", "nCells": int(n),
                 "nEdges": int(n_edges),
                 "projection": MESH_CACHE_PROJECTION},
    }


def weather_model_from_cache(cache: dict) -> WeatherModel:
    """Собрать растровый `WeatherModel` из кэша 1° (как архивное превью).

    Обратная сторона `cache_climate_fields_mesh`/`cache_climate_fields`:
    читает ключи `lat`, `isWater`, `tMonth`, `pMonthMm`, `uMonth`,
    `vMonth`, `fC`, `cloudiness`, `wMm`, `seed`, `periodSeconds`,
    `pressurePa`, `radiusM`, `rng`. Возвращает модель в растровом режиме
    (`mesh=None`), `sample(lat, lon, t)` работает по билинейной сетке 1°.
    """
    if not isinstance(cache, dict):
        raise ValueError("cache: ожидается словарь кэша климата")
    for key in ("lat", "isWater", "tMonth", "pMonthMm", "uMonth", "vMonth",
                "fC", "cloudiness", "wMm", "seed"):
        if key not in cache:
            raise ValueError(f"cache: отсутствует ключ {key!r}")
    return WeatherModel(
        np.asarray(cache["lat"], dtype=float),
        np.asarray(cache["isWater"], dtype=bool),
        np.asarray(cache["tMonth"], dtype=float),
        np.asarray(cache["pMonthMm"], dtype=float),
        np.asarray(cache["uMonth"], dtype=float),
        np.asarray(cache["vMonth"], dtype=float),
        np.asarray(cache["fC"], dtype=float),
        np.asarray(cache["cloudiness"], dtype=float),
        np.asarray(cache["wMm"], dtype=float),
        int(cache["seed"]),
        period_seconds=float(cache.get("periodSeconds", PERIOD_DEFAULT_S)),
        pressure_pa=float(cache.get("pressurePa", PRESSURE_DEFAULT_PA)),
        radius=float(cache.get("radiusM", EARTH_RADIUS_M)),
        rng_algorithm=str(cache.get("rng", "pcg32")),
    )


__all__ = ["WeatherModel", "build_weather_model", "classify_monsoon",
           "build_weather_model_mesh", "weather_fields_mesh",
           "classify_monsoon_cells", "mesh_cache_grid",
           "mesh_artifacts_grid", "project_mesh_field_to_grid",
           "cache_climate_fields_mesh", "weather_model_from_cache",
           "MESH_MONTHS", "CACHE_GRID_DEFAULT", "MESH_CACHE_PROJECTION",
           "YEAR_S", "WIND_LIMIT_MS"]
