"""Орбитальная конфигурация и математика орбиты (дизайн orbit-seasons-sea-ice §5.1).

`OrbitConfig` — производный валидированный срез `PlanetParams` (не второй
источник истины): эксцентриситет `e`, обликвити `ε`, долгота перигелия `ϖ`,
период `P` и солнечная постоянная `S0`. Все числа приходят из параметров;
физической константой в модуле остаётся только `SOLAR_CONSTANT_WM2` (поток на
1 а.е.).

Математика (тот же раздел дизайна):

```text
M   = 2π·t/P                       средняя аномалия (равномерна по времени)
M   = E − e·sin E                   уравнение Кеплера (Ньютон)
ν   = 2·atan2(√(1+e)·sin(E/2), √(1−e)·cos(E/2))
λs  = ν + ϖ                        солнечная долгота от равноденствия
r/a = (1 − e²) / (1 + e·cos ν)      S(t) = S0 / (r/a)²
δ   = asin(sin ε · sin λs)
H0  = acos(clamp(−tan φ · tan δ, −1, 1))
S̄   = (S/π)·(H0·sin φ·sin δ + cos φ·cos δ·sin H0)
```

Месяц `m` — равный временной интервал `[m·P/12, (m+1)·P/12]`; месячное
среднее — квадратура по `samples_per_month` серединам внутри интервала. При
`e=0`, `ε=0` суточное среднее зонально равно `S0·cos φ/π`, а среднее по планете
— `S0/4`; годовое среднее по планете при `e>0` равно `S0/(4·√(1−e²))`
(среднее по времени `(1−e·cos E)⁻¹ = 1/√(1−e²)`).
"""

from __future__ import annotations

import math
from dataclasses import dataclass

import numpy as np

MONTH_COUNT = 12  # канон дизайна: 12 месяцев
SOLAR_CONSTANT_WM2 = 1361.0  # Вт/м² на 1 а.е., физическая константа [А]
KEPLER_TOL = 1e-12  # невязка уравнения Кеплера, радианы
KEPLER_MAX_ITER = 60  # лимит итераций Ньютона


@dataclass
class OrbitConfig:
    """Орбита и наклон оси планеты (дизайн §4.1): валидированный срез параметров.

    Диапазоны: `0 ≤ e < 0.95`, `0 ≤ ε ≤ 90°`, `0 ≤ ϖ < 360°`, `P > 0`,
    `S0 > 0`; все значения конечны. Неверное значение → `ValueError`.
    """

    eccentricity: float
    obliquity_deg: float
    perihelion_longitude_deg: float
    period_days: float
    solar_constant_wm2: float

    def __post_init__(self) -> None:
        self.eccentricity = self._finite("eccentricity", self.eccentricity)
        self.obliquity_deg = self._finite("obliquity_deg", self.obliquity_deg)
        self.perihelion_longitude_deg = self._finite(
            "perihelion_longitude_deg", self.perihelion_longitude_deg)
        self.period_days = self._finite("period_days", self.period_days)
        self.solar_constant_wm2 = self._finite(
            "solar_constant_wm2", self.solar_constant_wm2)
        if not 0.0 <= self.eccentricity < 0.95:
            raise ValueError(
                f"OrbitConfig.eccentricity: ожидается 0 ≤ e < 0.95, "
                f"получено {self.eccentricity!r}")
        if not 0.0 <= self.obliquity_deg <= 90.0:
            raise ValueError(
                f"OrbitConfig.obliquity_deg: ожидается 0 ≤ ε ≤ 90, "
                f"получено {self.obliquity_deg!r}")
        if not 0.0 <= self.perihelion_longitude_deg < 360.0:
            raise ValueError(
                f"OrbitConfig.perihelion_longitude_deg: ожидается [0, 360), "
                f"получено {self.perihelion_longitude_deg!r}")
        if not self.period_days > 0.0:
            raise ValueError(
                f"OrbitConfig.period_days: ожидается > 0, "
                f"получено {self.period_days!r}")
        if not self.solar_constant_wm2 > 0.0:
            raise ValueError(
                f"OrbitConfig.solar_constant_wm2: ожидается > 0, "
                f"получено {self.solar_constant_wm2!r}")

    @staticmethod
    def _finite(name: str, value) -> float:
        """Привести значение к float и потребовать конечности."""
        try:
            number = float(value)
        except (TypeError, ValueError):
            raise ValueError(
                f"OrbitConfig.{name}: ожидается число, получено {value!r}") from None
        if not math.isfinite(number):
            raise ValueError(
                f"OrbitConfig.{name}: ожидается конечное число, получено {number!r}")
        return number

    @classmethod
    def from_params(cls, params) -> "OrbitConfig":
        """Построить конфигурацию из `PlanetParams` (или совместимого объекта).

        Читает `rotation_axis_tilt_deg`, `orbit_eccentricity`,
        `orbit_perihelion_longitude_deg`, `orbit_period_days` и звёздные поля
        `star_luminosity_lsun`, `star_distance_au`, `s0_scale`; скрытых
        дефолтов нет — S0 считается только из параметров:
        `S0 = 1361 · L/L☉ / (a/а.е.)² · s0_scale`.
        """
        solar_constant = (SOLAR_CONSTANT_WM2
                          * float(params.star_luminosity_lsun)
                          / float(params.star_distance_au) ** 2
                          * float(params.s0_scale))
        return cls(
            eccentricity=float(params.orbit_eccentricity),
            obliquity_deg=float(params.rotation_axis_tilt_deg),
            perihelion_longitude_deg=float(params.orbit_perihelion_longitude_deg),
            period_days=float(params.orbit_period_days),
            solar_constant_wm2=solar_constant,
        )

    # --- календарь ---------------------------------------------------------

    def month_boundaries_days(self) -> list[float]:
        """Границы 12 равных по времени месяцев: 13 значений `[0, P/12, …, P]`."""
        return [self.period_days * m / MONTH_COUNT for m in range(MONTH_COUNT + 1)]

    def month_weights(self) -> list[float]:
        """Веса месяцев: 12 значений по `1/12` (сумма 1)."""
        return [1.0 / MONTH_COUNT] * MONTH_COUNT

    def mean_anomaly_deg(self, t_days: float) -> float:
        """Средняя аномалия `M = 360°·t/P` (по модулю 360°) для времени `t`, сутки."""
        t = float(t_days)
        if not math.isfinite(t):
            raise ValueError(f"t_days: ожидается конечное число, получено {t!r}")
        return (360.0 * (t / self.period_days)) % 360.0

    # --- Кеплер и аномалии -------------------------------------------------

    @staticmethod
    def solve_eccentric_anomaly(mean_anomaly_rad: float,
                               eccentricity: float) -> float:
        """Решить уравнение Кеплера `M = E − e·sin E` методом Ньютона.

        `M` в радианах; `0 ≤ e < 1`; сходимость по невязке `KEPLER_TOL`,
        не больше `KEPLER_MAX_ITER` итераций, иначе `ValueError`.
        """
        m = float(mean_anomaly_rad)
        e = float(eccentricity)
        if not math.isfinite(m):
            raise ValueError(
                f"mean_anomaly_rad: ожидается конечное число, получено {m!r}")
        if not math.isfinite(e) or not 0.0 <= e < 1.0:
            raise ValueError(
                f"эксцентриситет уравнения Кеплера: ожидается 0 ≤ e < 1, "
                f"получено {e!r}")
        m %= 2.0 * math.pi
        ecc = math.pi if e >= 0.8 else m
        for _ in range(KEPLER_MAX_ITER):
            residual = ecc - e * math.sin(ecc) - m
            if abs(residual) <= KEPLER_TOL:
                return ecc
            ecc -= residual / (1.0 - e * math.cos(ecc))
        raise ValueError(
            f"уравнение Кеплера не сошлось за {KEPLER_MAX_ITER} итераций: "
            f"M={m!r}, e={e!r}")

    def true_anomaly_deg_from_mean(self, mean_anomaly_deg: float) -> float:
        """Истинная аномалия `ν` в `[0, 360)` из средней аномалии в градусах."""
        m = float(mean_anomaly_deg)
        if not math.isfinite(m):
            raise ValueError(
                f"mean_anomaly_deg: ожидается конечное число, получено {m!r}")
        e = self.eccentricity
        ecc = self.solve_eccentric_anomaly(math.radians(m), e)
        nu = 2.0 * math.atan2(
            math.sqrt(1.0 + e) * math.sin(ecc / 2.0),
            math.sqrt(1.0 - e) * math.cos(ecc / 2.0))
        return math.degrees(nu) % 360.0

    def solar_longitude_deg(self, mean_anomaly_deg: float) -> float:
        """Солнечная долгота от равноденствия `λs = ν + ϖ` (по модулю 360°)."""
        return (self.true_anomaly_deg_from_mean(mean_anomaly_deg)
                + self.perihelion_longitude_deg) % 360.0

    # --- расстояние, поток, склонение --------------------------------------

    def r_over_a(self, true_anomaly_rad: float) -> float:
        """Относительное расстояние `r/a = (1 − e²)/(1 + e·cos ν)`."""
        nu = float(true_anomaly_rad)
        if not math.isfinite(nu):
            raise ValueError(
                f"true_anomaly_rad: ожидается конечное число, получено {nu!r}")
        e = self.eccentricity
        return (1.0 - e * e) / (1.0 + e * math.cos(nu))

    def flux_at_solar_longitude(self, solar_longitude_deg: float) -> float:
        """Поток на верхней границе `S = S0/(r/a)²` при солнечной долготе `λs`."""
        lam = float(solar_longitude_deg)
        if not math.isfinite(lam):
            raise ValueError(
                f"solar_longitude_deg: ожидается конечное число, получено {lam!r}")
        ratio = self.r_over_a(math.radians(lam - self.perihelion_longitude_deg))
        return self.solar_constant_wm2 / (ratio * ratio)

    def declination_deg(self, solar_longitude_deg: float) -> float:
        """Склонение Солнца `δ = asin(sin ε · sin λs)`, градусы."""
        lam = float(solar_longitude_deg)
        if not math.isfinite(lam):
            raise ValueError(
                f"solar_longitude_deg: ожидается конечное число, получено {lam!r}")
        sin_delta = (math.sin(math.radians(self.obliquity_deg))
                     * math.sin(math.radians(lam)))
        return math.degrees(math.asin(max(-1.0, min(1.0, sin_delta))))

    # --- суточное и месячное среднее ---------------------------------------

    @staticmethod
    def _daily_mean(lat_rad, delta_rad, flux):
        """Суточное среднее `S̄` для широт `φ`, склонения `δ` и потока `S`.

        Работает и со скалярами, и с массивами широт (broadcast). Полюс при
        `δ = 0`: произведение `−tan φ·tan δ` даёт `inf·0 = NaN` в плавающей
        точке; NaN заменяется на 0, что даёт `H0 = π/2` — половину суток
        освещения, математически верно для `δ = 0`.
        """
        cos_h0 = -np.tan(lat_rad) * np.tan(delta_rad)
        cos_h0 = np.where(np.isnan(cos_h0), 0.0, cos_h0)
        cos_h0 = np.clip(cos_h0, -1.0, 1.0)
        h0 = np.arccos(cos_h0)
        return (flux / np.pi) * (
            h0 * np.sin(lat_rad) * np.sin(delta_rad)
            + np.cos(lat_rad) * np.cos(delta_rad) * np.sin(h0))

    def daily_mean_flux(self, lat_deg: float, solar_longitude_deg: float) -> float:
        """Суточное среднее потока на широте `φ` при солнечной долготе `λs`, Вт/м²."""
        lat_deg = float(lat_deg)
        if not math.isfinite(lat_deg) or not -90.0 <= lat_deg <= 90.0:
            raise ValueError(f"lat_deg: ожидается широта в [-90, 90], получено {lat_deg!r}")
        delta = math.radians(self.declination_deg(solar_longitude_deg))
        flux = self.flux_at_solar_longitude(solar_longitude_deg)
        return float(self._daily_mean(math.radians(lat_deg), delta, flux))

    @staticmethod
    def _samples(samples_per_month) -> int:
        """Проверить число точек квадратуры месяца: целое ≥ 1."""
        if isinstance(samples_per_month, bool):
            raise ValueError(
                f"samples_per_month: ожидается целое ≥ 1, получено {samples_per_month!r}")
        try:
            samples = int(samples_per_month)
        except (TypeError, ValueError):
            raise ValueError(
                f"samples_per_month: ожидается целое ≥ 1, "
                f"получено {samples_per_month!r}") from None
        if samples != samples_per_month or samples < 1:
            raise ValueError(
                f"samples_per_month: ожидается целое ≥ 1, "
                f"получено {samples_per_month!r}")
        return samples

    def monthly_mean_flux(self, lat_deg, samples_per_month: int = 8) -> np.ndarray:
        """Месячное среднее потока по широтам, форма `(12, len(lat))`.

        Месяц `m` — равный временной интервал `[m·P/12, (m+1)·P/12]`; в нём
        берутся `samples_per_month` равных точек времени (середины долей),
        для каждой считаются `M`, `ν`, `λs`, `S`, `δ` и суточное среднее;
        результат месяца — среднее по точкам.
        """
        lat = np.asarray(lat_deg, dtype=float)
        if lat.ndim != 1 or lat.size == 0:
            raise ValueError(
                f"lat_deg: ожидается непустой одномерный массив (N,), "
                f"получено {lat.shape}")
        if not np.all(np.isfinite(lat)):
            raise ValueError("lat_deg: содержит NaN/inf")
        if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
            raise ValueError(
                f"lat_deg: широты вне [-90, 90]: "
                f"[{float(lat.min())}, {float(lat.max())}]")
        samples = self._samples(samples_per_month)
        lat_rad = np.radians(lat)
        out = np.empty((MONTH_COUNT, lat.size), dtype=float)
        for m in range(MONTH_COUNT):
            acc = np.zeros(lat.size, dtype=float)
            for k in range(samples):
                t = (m + (k + 0.5) / samples) * self.period_days / MONTH_COUNT
                lam = self.solar_longitude_deg(self.mean_anomaly_deg(t))
                delta = math.radians(self.declination_deg(lam))
                flux = self.flux_at_solar_longitude(lam)
                acc += self._daily_mean(lat_rad, delta, flux)
            out[m] = acc / samples
        return out

    def annual_mean_flux(self, lat_deg, samples_per_month: int = 8) -> np.ndarray:
        """Годовое среднее потока по широтам, `(len(lat),)`: среднее 12 месяцев."""
        return self.monthly_mean_flux(lat_deg, samples_per_month).mean(axis=0)
