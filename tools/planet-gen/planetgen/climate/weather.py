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
                 chain_lookback: int = CHAIN_LOOKBACK_DAYS):
        self.lat_deg = np.asarray(lat_deg, dtype=float)
        self.ny, self.nx = t_month.shape[1], t_month.shape[2]
        self.t_month = np.asarray(t_month, dtype=float)
        self.p_month = np.asarray(p_month, dtype=float)      # мм/мес
        self.u_month = np.asarray(u_month, dtype=float)
        self.v_month = np.asarray(v_month, dtype=float)
        self.is_water = np.asarray(is_water, dtype=bool)
        self.water_f = self.is_water.astype(float)
        self.f_c = np.clip(np.asarray(f_c, dtype=float), 0.0, 1.0)
        self.cloudiness = np.clip(np.asarray(cloudiness, dtype=float), 0.0, 1.0)
        self.w_mm = np.asarray(w_mm, dtype=float)
        self.seed = int(seed) & MASK64
        self.period_seconds = float(period_seconds)
        self.year_seconds = float(year_seconds)
        self.pressure_pa = float(pressure_pa)
        self.radius = float(radius)
        self.lookback = int(chain_lookback)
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
            fy = y0 / self.height_m * self.ny - 0.5
            fx = x0 / self.width_m * self.nx - 0.5
            uu = _bilinear(u_ann, fy, fx)
            vv = _bilinear(v_ann, fy, fx)
            sp = math.hypot(uu, vv)
            if sp < CENTER_DIR_MIN_MS:
                ux, vx = 1.0, 0.0          # восток [Г]
            else:
                ux, vx = uu / sp, vv / sp
            w_at = _bilinear(self.w_mm, fy, fx)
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
        hour = (t_loc % t_day) / t_day * 24.0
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
        grad_t = _bilinear(g_field, fy, fx)
        front = (min(max(grad_t / GRAD_T_REF_KM, 0.0), 1.0)
                 * min(max(-dpdt / DPDT_REF_PA_S, 0.0), 1.0))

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


__all__ = ["WeatherModel", "build_weather_model", "classify_monsoon",
           "YEAR_S", "WIND_LIMIT_MS"]
