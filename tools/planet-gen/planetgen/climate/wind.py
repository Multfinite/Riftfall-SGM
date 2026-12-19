"""Стадия WIND (Спека Г §7.5): ветер из термического контраста.

Шесть шагов спеки:

```text
1. T* = T_sfc − T̄(φ)                        T̄ — зональное среднее
2. Z = c_Z·T*,   c_Z = R_d·ln2/g ≈ 20,3 м/К  гипсометрия слоя 1000…500 гПа
3. f = 2Ω·sin φ (Ω = 2π/periodSeconds), |f| ≥ 2Ω·sin 15°
   ug = −(g/f)·∂Z/∂y ;  vg = (g/f)·∂Z/∂x
   вес w = min(1, |sin φ|/sin 15°)
   поворот к низкому давлению β = 15° океан / 25° суша
   масштаб k = 0,7 океан / 0,6 суша ;  предел |V| ≤ 25 м/с
4. ζ = ∂v/∂x − ∂u/∂y ;  ∇²ψ = ζ через FFT на торе
   u = −∂ψ/∂y + ū(φ) ;  v = ∂ψ/∂x            (без дивергенции)
5. ū(φ) = −U0·sin(6·|φ|),  U0 = 6 м/с        пассаты/западный/полярные
   (чётный профиль, решение 5 [Г] — см. ниже)
6. windKind: 1 пассат, 2 западный перенос, 3 полярный восточный,
   4 муссон (по месячным срезам, вне стадии), 5 местный
```

Все функции чистые (§8): FFT детерминирован (P-0017), никаких итераций
до сходимости, случайных чисел и времени процесса.

## Зафиксированные решения [Г] (двусмысленности спеки)

1. **Метрика и согласованный оператор Пуассона.** Шаги производных:
   `dx = 2πa/nx` по долготе, `dy = πa/ny` по меридиану (географический;
   калибровка ebalance под P₂ к ветру отношения не имеет). Завихрённость
   ζ считается центральными разностями, поэтому оператор `∇²ψ` в решении
   — их точная композиция (широкий шаблон 2dx), с собственными числами
   `λ = sin²(2πm/ny)/dy² + sin²(2πn/nx)/dx²`. При таком согласовании
   решение воспроизводит дискретную завихрённость точно, а
   `u = −∂ψ/∂y`, `v = ∂ψ/∂x` дают **нулевую** дивергенцию по построению:
   центральные разности коммутируют, `∂x(∂yψ) − ∂y(∂xψ) = 0` битово.
2. **Нуль-моды оператора.** На модах `m ∈ {0, ny/2}`, `n ∈ {0, nx/2}`
   λ численно ≈ 10⁻⁴² (шум `sin π`), а ζ там тождественно 0 (оператор ζ
   их убивает: `ddx` гасит нулевую и найквист-моду оси x, `ddy` — оси y).
   Деление шума ζ̂ ≈ 10⁻¹⁸ на λ ≈ 10⁻⁴² дало бы ψ̂ ≈ 10²⁴ и разрушило поле,
   поэтому ψ̂ = 0 на всех модах с `λ < 10⁻¹⁵·max λ` — выбор калибровки
   функции тока, значения поля не меняющий.
3. **FLAT-режим (§7.5: «шаги 3 и 5 отключаются»).** Без шага 3 у шага 4
   нет входа: поле отсутствует, а проекция чистого градиента T* даёт
   тождественный нуль (градиентные поля безвихревые). Зафиксировано:
   шаг 3 заменяется геострофической формой с **постоянным** масштабом
   `f_ref = 2Ω·sin(45°)` — середина широтной шкалы, без зависимости от φ
   («без шкалы Кориолиса»); это поток вокруг аномалий толщины,
   `ψ := (g/f_ref)·Z`, поле бездивергентно и не вырождается (~2–4 м/с на
   эталонном входе). Вес w, поворот β (Экман) и масштаб k (приземное
   трение шага 3) не применяются; шаг 5 (ū) не применяется, поэтому
   windKind = 5 (местный) всюду. Предел |V| сохранён.
4. **Порядок шага 3:** геострофический ветер с зажатым f → вес w →
   поворот на β к низкому давлению (против часовой стрелки в северном
   полушарии: у геострофического ветра низкое давление слева) → масштаб
   k → предел |V| ≤ 25. Предел применяется ещё раз после шагов 4–5:
   спектральная проекция перераспределяет амплитуды, а §10 п.8 требует
   ограничения у **финального** поля.
5. **Профиль ū чётен по широте: ū(φ) = −U0·sin(6·|φ|).** Спека выписывает
   формулу −U0·sin(6φ) и три опорные точки при положительных широтах
   (15° → пассат, 45° → западный, 75° → полярный восточный); буквальная
   формула нечётна и даёт в южном полушарии западный перенос в тропиках
   (ū(−15°) = +U0) — пассаты существуют в обоих полушариях, поэтому
   зафиксирован чётный профиль sin(6·|φ|): все опорные точки спеки
   выполняются, пояса держатся при ±15°/±45°/±75° (§10 п.6).
6. **Классификация windKind** (шаг 6, «по знаку ū и поясу»): пояс
   |φ| < 30° → ожидается ū < 0 → 1 (пассат); 30° ≤ |φ| < 60° → ū > 0 →
   2 (западный перенос); |φ| ≥ 60° → ū < 0 → 3 (полярный восточный);
   несовпадение знака с каноном пояса или ū = 0 → 5 (местный). Муссон (4)
   определяется по сезонному развороту знака в месячных срезах — для него
   нужны месячные поля ветра, это задача интеграции (CLIMATE-06).
"""

from __future__ import annotations

from .common import hemisphere_sign

import math
from typing import Any

import numpy as np

from .surface import EARTH_RADIUS_M

R_DRY = 287.05               # Дж/(кг·К), газовая постоянная сухого воздуха
GRAVITY_DEFAULT = 9.81       # м/с², manifest gravity по умолчанию (§4)
U0_DEFAULT = 6.0             # м/с, амплитуда зонального профиля (§7.5)
SPEED_LIMIT_MS = 25.0        # м/с, предел скорости ветра (§7.5)
CORIOLIS_FLOOR_DEG = 15.0    # зажим |f| ≥ 2Ω·sin 15° (§7.5)
EKMAN_OCEAN_DEG = 15.0       # поворот к низкому давлению над океаном
EKMAN_LAND_DEG = 25.0        # поворот к низкому давлению над сушей
SCALE_OCEAN = 0.7            # масштаб над океаном
SCALE_LAND = 0.6             # масштаб над сушей
FLAT_REFERENCE_DEG = 45.0    # постоянный масштаб FLAT-режима (решение 3)
MODE_SPHERICAL_PROXY = "SPHERICAL_PROXY"   # manifest pipeline.geometry
MODE_FLAT = "FLAT"
WIND_KIND_PASSAT = 1
WIND_KIND_WESTERLY = 2
WIND_KIND_POLAR_EASTERLY = 3
WIND_KIND_MONSOON = 4        # месячные срезы — вне одиночной стадии
WIND_KIND_LOCAL = 5
_NULL_RELATIVE = 1.0e-15     # порог нуль-мод оператора (решение 2 [Г])


def hypsometric_coefficient(gravity: float = GRAVITY_DEFAULT) -> float:
    """Гипсометрический коэффициент c_Z = R_d·ln2/g, м/К (§7.5, шаг 2)."""
    if gravity <= 0.0:
        raise ValueError(f"gravity {gravity} <= 0")
    return R_DRY * math.log(2.0) / gravity


def zonal_u_profile(lat_deg: np.ndarray,
                    u0: float = U0_DEFAULT) -> np.ndarray:
    """Зональный профиль ū(φ) = −U0·sin(6·|φ|), м/с (§7.5, шаг 5).

    15° → −U0 (пассат), 45° → +U0 (западный перенос), 75° → −U0
    (полярный восточный) — опорные точки спеки; профиль чётен по широте
    (решение 5 [Г]: пассаты есть в обоих полушариях). Положительный u —
    на восток.
    """
    if u0 <= 0.0:
        raise ValueError(f"u0 {u0} <= 0")
    return -u0 * np.sin(6.0 * np.radians(np.abs(np.asarray(lat_deg,
                                                            dtype=float))))


def derivatives(field: np.ndarray, dx_m: float,
                dy_m: float) -> tuple[np.ndarray, np.ndarray]:
    """Центральные разности на торе: (∂f/∂x, ∂f/∂y), y — на север.

    Строки сетки идут с севера на юг (lat убывает с индексом), поэтому
    производная на север — минус производная по индексу строки. Заворот
    по обеим осям — через np.roll (тор P-0016).
    """
    f = np.asarray(field, dtype=float)
    if dx_m <= 0.0 or dy_m <= 0.0:
        raise ValueError("шаги сетки должны быть положительными")
    df_dx = (np.roll(f, -1, axis=1) - np.roll(f, 1, axis=1)) / (2.0 * dx_m)
    df_dy = -((np.roll(f, -1, axis=0) - np.roll(f, 1, axis=0)) / (2.0 * dy_m))
    return df_dx, df_dy


def relative_vorticity(u: np.ndarray, v: np.ndarray, dx_m: float,
                       dy_m: float) -> np.ndarray:
    """Завихрённость ζ = ∂v/∂x − ∂u/∂y (§7.5, шаг 4)."""
    dv_dx, _ = derivatives(v, dx_m, dy_m)
    _, du_dy = derivatives(u, dx_m, dy_m)
    return dv_dx - du_dy


def divergence(u: np.ndarray, v: np.ndarray, dx_m: float,
               dy_m: float) -> np.ndarray:
    """Дивергенция ∇·V = ∂u/∂x + ∂v/∂y (санити бездивергентности)."""
    du_dx, _ = derivatives(u, dx_m, dy_m)
    _, dv_dy = derivatives(v, dx_m, dy_m)
    return du_dx + dv_dy


def poisson_eigenvalues(ny: int, nx: int, dx_m: float,
                        dy_m: float) -> np.ndarray:
    """Величины собственных чисел оператора ∇² (решение 1 [Г]).

    Оператор — композиция центральных разностей, которыми считается
    завихрённость (широкий шаблон 2dx): собственное число моды (m, n)
    равно `sin²(2πm/ny)/dy² + sin²(2πn/nx)/dx² ≥ 0`. Форма (ny, nx//2+1) —
    разметка rfft2. Моды, где обе оси дают нуль, — нулевые (решение 2).
    """
    if ny < 2 or nx < 2:
        raise ValueError(f"сетка слишком мала: ({ny}, {nx})")
    m = np.arange(ny)
    n = np.arange(nx // 2 + 1)
    ky2 = np.sin(2.0 * np.pi * m / ny) ** 2 / dy_m ** 2
    kx2 = np.sin(2.0 * np.pi * n / nx) ** 2 / dx_m ** 2
    return ky2[:, None] + kx2[None, :]


def _poisson_solve(zeta: np.ndarray, dx_m: float,
                   dy_m: float) -> np.ndarray:
    """Решение ∇²ψ = ζ через FFT на торе (§7.5, шаг 4).

    ψ̂ = −ζ̂/λ на ненулевых модах; ψ̂ = 0 на нуль-модах (решение 2 [Г]):
    ζ тождественно 0 на них (центральные разности гасят нулевую и
    найквист-моду каждой оси), поэтому выбор калибровки ψ = 0 точен и
    отсекает усиление шума округления ζ̂/λ ≈ 10²⁴.
    """
    ny, nx = zeta.shape
    lam = poisson_eigenvalues(ny, nx, dx_m, dy_m)
    null = lam < _NULL_RELATIVE * float(lam.max())
    lam_safe = np.where(null, 1.0, lam)
    psi_hat = -np.fft.rfft2(zeta) / lam_safe
    psi_hat[null] = 0.0
    return np.fft.irfft2(psi_hat, s=(ny, nx))


def nondivergent_projection(u: np.ndarray, v: np.ndarray, dx_m: float,
                            dy_m: float) -> tuple[np.ndarray, np.ndarray]:
    """Шаг 4 §7.5: замена поля на бездивергентное по функции тока.

    ζ = ∂v/∂x − ∂u/∂y → ∇²ψ = ζ (FFT, решение 1–2 [Г]) →
    u = −∂ψ/∂y, v = ∂ψ/∂x. Дивергенция нового поля нулевая точно:
    центральные разности коммутируют (проверяется тестом).
    """
    psi = _poisson_solve(relative_vorticity(u, v, dx_m, dy_m), dx_m, dy_m)
    _, dpsi_dy = derivatives(psi, dx_m, dy_m)
    dpsi_dx, _ = derivatives(psi, dx_m, dy_m)
    return -dpsi_dy, dpsi_dx


def classify_wind_kind(lat_deg: np.ndarray,
                       u_zonal: np.ndarray) -> np.ndarray:
    """Шаг 6 §7.5: windKind по знаку ū и поясу, форма (ny,), uint8.

    |φ| < 30° → ожидается ū < 0 → 1; 30° ≤ |φ| < 60° → ū > 0 → 2;
    |φ| ≥ 60° → ū < 0 → 3; несовпадение знака или ū = 0 → 5
    (решение 5 [Г]).
    """
    lat = np.abs(np.asarray(lat_deg, dtype=float))
    u = np.asarray(u_zonal, dtype=float)
    if lat.shape != u.shape:
        raise ValueError(f"lat_deg/u_zonal: формы {lat.shape} и {u.shape} "
                         f"должны совпадать")
    belt = np.where(lat < 30.0, 1, np.where(lat < 60.0, 2, 3))
    expected_sign = np.where(lat < 30.0, -1.0,
                             np.where(lat < 60.0, 1.0, -1.0))
    match = np.sign(u) * expected_sign > 0.0
    kind = np.where(match, belt, WIND_KIND_LOCAL).astype(np.uint8)
    return kind


def _geostrophic_step(Z: np.ndarray, is_water: np.ndarray, lat_deg: np.ndarray,
                      omega: float, gravity: float, mode: str,
                      dx_m: float, dy_m: float
                      ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Шаг 3 §7.5: геострофический ветер с приземным трением.

    Возвращает (u, v, clipped_cells). В FLAT-режиме — постоянный масштаб
    f_ref без β-поворота, весов и масштаба k (решение 3 [Г]).
    """
    sin_phi = np.sin(np.radians(lat_deg))
    dx_f = 2.0 * omega * math.sin(math.radians(CORIOLIS_FLOOR_DEG))
    dZ_dx, dZ_dy = derivatives(Z, dx_m, dy_m)  # производные на метр
    if mode == MODE_FLAT:
        f_ref = 2.0 * omega * math.sin(math.radians(FLAT_REFERENCE_DEG))
        # ug/vg с постоянным масштабом: эквивалент ψ := (g/f_ref)·Z.
        ug = -(gravity / f_ref) * dZ_dy
        vg = (gravity / f_ref) * dZ_dx
        u, v = ug, vg
    else:
        # Зажим |f| ≥ 2Ω·sin 15° (§7.5): у экватора баланс не работает.
        f = 2.0 * omega * sin_phi
        # D0-3: единая конвенция полушарий (lat==0 -> +1). На экваторе w=0,
        # поэтому физический эффект только на границе lat==0.
        f = hemisphere_sign(lat_deg) * np.maximum(np.abs(f), dx_f)
        w = np.minimum(1.0, np.abs(sin_phi) / math.sin(math.radians(
            CORIOLIS_FLOOR_DEG)))
        ug = -(gravity / f[:, None]) * dZ_dy * w[:, None]
        vg = (gravity / f[:, None]) * dZ_dx * w[:, None]
        # Поворот к низкому давлению на β (Экман): в северном полушарии
        # низкое давление слева от геострофического ветра → поворот против
        # часовой стрелки на +β; в южном — по часовой на −β.
        beta = np.radians(np.where(is_water, EKMAN_OCEAN_DEG, EKMAN_LAND_DEG))
        s = hemisphere_sign(lat_deg)[:, None]
        u = ug * np.cos(beta) - vg * s * np.sin(beta)
        v = ug * s * np.sin(beta) + vg * np.cos(beta)
        k_scale = np.where(is_water, SCALE_OCEAN, SCALE_LAND)
        u = u * k_scale
        v = v * k_scale
    speed = np.hypot(u, v)
    limit = np.minimum(1.0, SPEED_LIMIT_MS / np.maximum(speed, 1.0e-12))
    clipped = int(np.count_nonzero(speed > SPEED_LIMIT_MS))
    return u * limit, v * limit, clipped


def apply_terrain_flow(u: np.ndarray, v: np.ndarray, height_m: np.ndarray | float | None,
                       lat_deg: np.ndarray, radius: float = EARTH_RADIUS_M,
                       *, drag_coeff: float = 0.35, slope_coeff: float = 0.15,
                       block_height_m: float = 3000.0, channel_coeff: float = 0.10,
                       gwd_coeff: float = 0.015, blocking_coeff: float = 0.8,
                       stability_n: float = 0.012,
                       max_drag_fraction: float = 0.6,
                       landform_class: Any | None = None,
                       terrain_config: Any | None = None,
                       registry: Any | None = None
                       ) -> tuple[np.ndarray, np.ndarray, dict]:
    """Terrain influence on near-surface flow via pluggable terrain entities.

    Terrain entities (mountains/highlands, hills/slopes, basins/depressions)
    and subgrid parameterizations (low-level blocking, orographic GWD) are
    represented as plugins in `terrain_flow.py`.

    `terrain_config` (TerrainFlowConfig, dict или объект с полями) заменяет
    отдельные коэффициенты; без него конфиг собирается из kwargs с прежними
    дефолтами. `landform_class` (W-LF3) опционален: None сохраняет прежнее
    поведение, иначе эффекты плагинов привязываются к классам форм.
    `registry` позволяет подменить набор terrain-flow плагинов.

    `max_drag_fraction` (V-LF3-MIN-02) доступен и в legacy-kwargs пути
    (дефолт 0.6 = прежний), и через terrain_config / terrain_params
    (`terrain_gwd_max_drag_fraction`); до фикса legacy-сигнатура не содержала
    этого параметра, хотя config-путь его поддерживал, — асимметрия убрана.
    """
    if height_m is None:
        return np.asarray(u, dtype=float), np.asarray(v, dtype=float), {"applied": False}
    from .terrain_flow import (
        TerrainFlowConfig, apply_terrain_flow_plugins, default_registry,
    )

    if terrain_config is None:
        config = TerrainFlowConfig(
            block_height_m=block_height_m, drag_coeff=drag_coeff,
            slope_coeff=slope_coeff, channel_coeff=channel_coeff,
            stability_n=stability_n, gwd_coeff=gwd_coeff,
            blocking_coeff=blocking_coeff,
            max_drag_fraction=max_drag_fraction)
    elif isinstance(terrain_config, dict):
        config = TerrainFlowConfig.from_params(terrain_config)
    else:
        config = terrain_config
    reg = default_registry() if registry is None else registry
    plugins = reg.build(config)
    return apply_terrain_flow_plugins(
        u, v, height_m=np.asarray(height_m, dtype=float),
        lat_deg=np.asarray(lat_deg, dtype=float), radius=radius,
        plugins=plugins, landform_class=landform_class,
        class_binding=config.class_binding)


def thermal_wind(t_sfc: np.ndarray,
                 is_water: np.ndarray,
                 lat_deg: np.ndarray,
                 radius: float = EARTH_RADIUS_M,
                 period_seconds: float = 86400.0,
                 gravity: float = GRAVITY_DEFAULT,
                 mode: str = MODE_SPHERICAL_PROXY,
                 u0: float = U0_DEFAULT,
                 speed_limit: float = SPEED_LIMIT_MS,
                 height_m: np.ndarray | float | None = None,
                 terrain_influence: bool = True,
                 landform_class: Any | None = None,
                 terrain_params: Any | None = None) -> dict:
    """Стадия WIND (§7.5): зональный и меридиональный ветер на 10 м.

    Входы:
    - `t_sfc` — температура поверхности стадии SURFACE_CORRECTIONS, °C,
      (ny, nx);
    - `is_water` — маска воды, bool, (ny, nx);
    - `lat_deg` — широты центров строк, (ny,);
    - `radius` — радиус планеты, м; `period_seconds` — период вращения, с
      (Ω = 2π/T); `gravity` — м/с²; `mode` — `SPHERICAL_PROXY` или `FLAT`
      (manifest pipeline.geometry); `u0` — амплитуда ū; `speed_limit` —
      предел |V|, м/с.
    - `height_m`, `terrain_influence` — рельефный проход (grid); при
      `terrain_influence=True` и заданном `height_m` применяются
      terrain-flow плагины. `landform_class` (W-LF3) — опциональное
      категориальное поле кодов форм (None = прежнее поведение);
      `terrain_params` — PlanetParams/маппинг/объект с полями `terrain_*`
      для конфигурации terrain-flow (None = штатные коэффициенты).

    Выход — словарь:
    - `u`, `v` — компоненты ветра, м/с, (ny, nx);
    - `psi` — функция тока шага 4, м²/с;
    - `t_anomaly` — аномалия T* = T_sfc − T̄(φ), K;
    - `geopotential_m` — прокси Z = c_Z·T*, м;
    - `u_zonal` — профиль ū(φ), м/с, (ny,) (в FLAT — нули: шаг 5 отключён);
    - `wind_kind` — классификация шага 6, uint8, (ny, nx);
    - `clipped_cells` — число ячеек, где предел |V| сработал.
    """
    t = np.asarray(t_sfc, dtype=float)
    if t.ndim != 2 or t.shape[0] < 2 or t.shape[1] < 2:
        raise ValueError(f"t_sfc: ожидается поле (ny, nx), получено {t.shape}")
    ny, nx = t.shape
    if not np.all(np.isfinite(t)):
        raise ValueError("t_sfc: содержит NaN/inf")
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
    if radius <= 0.0 or period_seconds <= 0.0 or gravity <= 0.0:
        raise ValueError("radius, period_seconds и gravity должны быть > 0")
    if speed_limit <= 0.0:
        raise ValueError(f"speed_limit {speed_limit} <= 0")
    if mode not in (MODE_SPHERICAL_PROXY, MODE_FLAT):
        raise ValueError(f"mode {mode!r}: ожидается "
                         f"{MODE_SPHERICAL_PROXY!r} или {MODE_FLAT!r}")

    dx_m = 2.0 * math.pi * radius / nx
    dy_m = math.pi * radius / ny
    omega = 2.0 * math.pi / period_seconds

    # Шаг 1: аномалия температуры относительно зонального среднего.
    t_anomaly = t - t.mean(axis=1)[:, None]
    # Шаг 2: геопотенциальный прокси из гипсометрии.
    geopotential = hypsometric_coefficient(gravity) * t_anomaly
    # Шаг 3: геострофический ветер с трением (+ предел |V|).
    u3, v3, clipped = _geostrophic_step(geopotential, water, lat, omega,
                                        gravity, mode, dx_m, dy_m)
    # Шаг 4: бездивергентная проекция через функцию тока (FFT на торе).
    psi = _poisson_solve(relative_vorticity(u3, v3, dx_m, dy_m),
                         dx_m, dy_m)
    _, dpsi_dy = derivatives(psi, dx_m, dy_m)
    dpsi_dx, _ = derivatives(psi, dx_m, dy_m)
    u = -dpsi_dy
    v = dpsi_dx
    # Шаг 5: зональный профиль (отключён в FLAT, решение 3 [Г]).
    if mode == MODE_SPHERICAL_PROXY:
        u_zonal = zonal_u_profile(lat, u0)
        u = u + u_zonal[:, None]
    else:
        u_zonal = np.zeros(ny)
    # Финальный предел |V| ≤ speed_limit (§10 п.8; решение 4 [Г]).
    speed = np.hypot(u, v)
    limit = np.minimum(1.0, speed_limit / np.maximum(speed, 1.0e-12))
    clipped += int(np.count_nonzero(speed > speed_limit))
    u = u * limit
    v = v * limit

    terrain_diag = {"applied": False}
    if terrain_influence and height_m is not None:
        terrain_config = None
        if terrain_params is not None:
            from .terrain_flow import TerrainFlowConfig
            terrain_config = TerrainFlowConfig.from_params(terrain_params)
        u, v, terrain_diag = apply_terrain_flow(
            u, v, height_m, lat, radius=radius,
            landform_class=landform_class, terrain_config=terrain_config)
        # Terrain drag/deflection breaks divergence-free field slightly; keep as near-surface proxy.
        speed = np.hypot(u, v)
        limit = np.minimum(1.0, speed_limit / np.maximum(speed, 1.0e-12))
        clipped += int(np.count_nonzero(speed > speed_limit))
        u = u * limit
        v = v * limit

    # Шаг 6: классификация по знаку ū и поясу.
    if mode == MODE_SPHERICAL_PROXY:
        kind_row = classify_wind_kind(lat, u_zonal)
        wind_kind = np.repeat(kind_row[:, None], nx, axis=1)
    else:
        wind_kind = np.full((ny, nx), WIND_KIND_LOCAL, dtype=np.uint8)
    if not (np.all(np.isfinite(u)) and np.all(np.isfinite(v))
            and np.all(np.isfinite(psi))):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return {"u": u, "v": v, "psi": psi, "t_anomaly": t_anomaly,
            "geopotential_m": geopotential, "u_zonal": u_zonal,
            "wind_kind": wind_kind, "clipped_cells": clipped,
            "terrainInfluence": terrain_diag}


# ═══════════════════════════════════════════════════════════════════════════
# Полигональная сетка Mesh (T07): ветер по ячейкам (N,) и рёбрам (E,)
# ═══════════════════════════════════════════════════════════════════════════
#
# Решение Q-T06-01: Mesh не хранит треугольники, поэтому вместо функции тока
# шаг 4 использует бездивергентную проекцию Гельмгольца из `solver.py`
# (`project_velocity` / `project_flux`): потенциал `phi` (ячейки) + поток
# `flux` (рёбра) бездивергентны с точностью PCG, а скорость на центрах
# восстанавливается методом наименьших квадратов (`flux_to_velocity`).
#
# Отличия от растровой версии, зафиксированные для меша:
# 1. Зональное среднее `T̄(φ)` — взвешенное по площадям среднее в широтных
#    поясах `zonal_bins` (по умолчанию 36 полос по 5°, центры совпадают с
#    рядами растра 36×72) с линейной интерполяцией по широте центра ячейки
#    (пустые пояса на грубой сетке просто пропускаются интерполяцией).
# 2. Градиент `∇Z` на ячейках — касательный 3D-вектор из потоков градиента
#    `solver.gradient` и восстановления `solver.flux_to_velocity`.
# 3. Зональный профиль `ū(φ)·e_λ` добавляется к геострофическому полю до
#    проекции: на дискретном меше зональный профиль не бездивергентен
#    тождественно, и совместная проекция даёт бездивергентный суммарный
#    поток (нужно MOISTURE/OCEAN). На растре ū добавляется после проекции,
#    потому что там аналитически ∂ū/∂x = 0.
# 4. Террейновые плагины (`terrain_flow`) перенесены на меш в W-LF4:
#    `apply_terrain_flow_mesh` считает slope/градиент по графу ячеек и
#    переиспользует те же плагины/коэффициенты, что растровый путь
#    (`apply_terrain_flow`); без `height_m` mesh wind прежний.

ZONAL_BINS = 36                 # число широтных поясов зонального среднего
MESH_MONTHS = 12                # месячных срезов в месячном режиме


def zonal_mean_cells(lat_deg: np.ndarray, area_m2: np.ndarray,
                     field: np.ndarray, *,
                     bins: int = ZONAL_BINS) -> np.ndarray:
    """Зональное среднее поля `(N,)` по широтным поясам, `(N,)`.

    Вес внутри пояса — площадь ячейки `area_m2`; пояс `k` — равные полосы
    по широте `[90° − (k+1)·180°/bins, 90° − k·180°/bins]`. Значения
    поясов относятся к их центрам и линейно интерполируются по широте
    центров ячеек (`np.interp`, за краями — ближайшее значение). Пустые
    пояса отбрасываются. При `bins = 36` центры поясов совпадают с рядами
    растровой сетки 36×72 (5°).
    """
    lat = np.asarray(lat_deg, dtype=float)
    area = np.asarray(area_m2, dtype=float)
    values = np.asarray(field, dtype=float)
    if lat.ndim != 1 or lat.size == 0:
        raise ValueError(f"lat_deg: ожидается поле (N,), получено {lat.shape}")
    n = int(lat.size)
    if area.shape != (n,):
        raise ValueError(f"area_m2: форма {area.shape} не совпадает с ({n},)")
    if values.shape != (n,):
        raise ValueError(f"field: форма {values.shape} не совпадает с ({n},)")
    if not (np.all(np.isfinite(lat)) and np.all(np.isfinite(area))
            and np.all(np.isfinite(values))):
        raise ValueError("lat_deg/area_m2/field: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(
            f"lat_deg: широты вне [-90, 90]: "
            f"[{float(lat.min())}, {float(lat.max())}]")
    if np.any(area <= 0.0):
        raise ValueError("area_m2: площади должны быть > 0")
    if int(bins) != bins or int(bins) < 1:
        raise ValueError(f"bins должен быть целым >= 1: {bins}")
    bins = int(bins)
    if bins == 1:
        return np.full(n, float(np.sum(area * values) / np.sum(area)))
    idx = np.floor((90.0 - lat) * (bins / 180.0)).astype(np.int64)
    idx = np.clip(idx, 0, bins - 1)
    num = np.bincount(idx, weights=area * values, minlength=bins)
    den = np.bincount(idx, weights=area, minlength=bins)
    centers = 90.0 - (np.arange(bins, dtype=float) + 0.5) * (180.0 / bins)
    present = den > 0.0
    if not present.any():  # pragma: no cover - недостижимо при area > 0
        raise ValueError("zonal_mean_cells: нет непустых широтных поясов")
    xp = centers[present]
    fp = num[present] / den[present]
    order = np.argsort(xp)
    xp = xp[order]
    fp = fp[order]
    if xp.size == 1:
        return np.full(n, float(fp[0]))
    return np.interp(lat, xp, fp)


def _tangent_basis(lon_deg: np.ndarray, lat_deg: np.ndarray
                   ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Локальный базис сферы: `(x, east, north)` — единичные 3D-векторы."""
    lon = np.radians(np.asarray(lon_deg, dtype=float))
    lat = np.radians(np.asarray(lat_deg, dtype=float))
    cl = np.cos(lat)
    sl = np.sin(lat)
    co = np.cos(lon)
    so = np.sin(lon)
    zeros = np.zeros_like(cl)
    x = np.stack([cl * co, cl * so, sl], axis=-1)
    east = np.stack([-so, co, zeros], axis=-1)
    north = np.stack([-sl * co, -sl * so, cl], axis=-1)
    return x, east, north


def cells_velocity(lon_deg: np.ndarray, lat_deg: np.ndarray,
                   u: np.ndarray, v: np.ndarray) -> np.ndarray:
    """Касательные 3D-векторы скорости `(..., 3)` из компонент `u` (восток),
    `v` (север). Входные массивы транслируются по общей форме."""
    lon, lat, uu, vv = np.broadcast_arrays(
        np.asarray(lon_deg, dtype=float), np.asarray(lat_deg, dtype=float),
        np.asarray(u, dtype=float), np.asarray(v, dtype=float))
    shape = lon.shape
    _, east, north = _tangent_basis(lon.ravel(), lat.ravel())
    vel = (uu.ravel()[:, None] * east + vv.ravel()[:, None] * north)
    return vel.reshape(shape + (3,))


def _mesh_surface_gradient(mesh, height_m: np.ndarray,
                           lat: np.ndarray, lon: np.ndarray
                           ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Градиент высоты на ячейках меша: `(dh/dx, dh/dy, slope)`.

    Поток градиента `solver.gradient` + LS-восстановление скорости
    `solver.flux_to_velocity` дают касательный 3D-вектор `∇h` в центрах
    ячеек (та же схема, что для геопотенциала в `_mesh_wind_core`); его
    компоненты вдоль `east`/`north` и модуль уходят в terrain-flow плагины.
    `slope` безразмерен (м/м), `lat`/`lon` — центры ячеек `(N,)`.
    """
    from . import solver

    grad_flux = solver.gradient(mesh, height_m)
    grad3 = solver.flux_to_velocity(mesh, grad_flux)
    _x, east, north = _tangent_basis(lon, lat)
    dh_dx = np.sum(grad3 * east, axis=1)
    dh_dy = np.sum(grad3 * north, axis=1)
    return dh_dx, dh_dy, np.hypot(dh_dx, dh_dy)


def apply_terrain_flow_mesh(mesh, u: np.ndarray, v: np.ndarray,
                            height_m: np.ndarray, *,
                            lat_deg: np.ndarray | None = None,
                            lon_deg: np.ndarray | None = None,
                            plugins: list[Any] | None = None,
                            landform_class: Any | None = None,
                            terrain_config: Any | None = None,
                            registry: Any | None = None,
                            speed_limit: float = SPEED_LIMIT_MS
                            ) -> tuple[np.ndarray, np.ndarray, dict[str, Any]]:
    """Terrain influence для mesh wind (W-LF4): drag/blocking/GWD на `(N,)`.

    Повторяет растровый `apply_terrain_flow` по смыслу, но геометрия берётся
    с `Mesh` контракта `planet.climate-mesh/1`: `slope` и `dh_dx/dh_dy` —
    из градиента высоты на графе ячеек (`_mesh_surface_gradient`), а не из
    конечных разностей регулярной сетки. Сами эффекты (5 плагинов, общие
    коэффициенты `TerrainFlowConfig`) не дублируются: они применяются
    `terrain_flow.apply_terrain_flow_cells`.

    `landform_class` (коды `(N,)`, W-LF2) опционален: `None`/class_binding
    False сохраняет привязку только по height/slope. После эффектов
    применяется предел `|V| ≤ speed_limit` (как в растровом `thermal_wind`);
    возвращается диагностика с агрегатами `dragMean`/`blockedFraction`/
    `maxDragFraction`, числом клипнутых ячеек и уклоном.
    """
    n, lat, lon, _areas = _mesh_cell_geometry(
        mesh, lat_deg=lat_deg, lon_deg=lon_deg)
    uu = np.asarray(u, dtype=float)
    vv = np.asarray(v, dtype=float)
    if uu.shape != (n,) or vv.shape != (n,):
        raise ValueError(
            f"u/v: ожидается форма ({n},), получено {uu.shape}/{vv.shape}")
    if not (np.all(np.isfinite(uu)) and np.all(np.isfinite(vv))):
        raise ValueError("u/v: содержит NaN/inf")
    if speed_limit <= 0.0:
        raise ValueError(f"speed_limit {speed_limit} <= 0")
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full(n, float(h))
    if h.shape != (n,):
        raise ValueError(
            f"height_m: ожидается форма ({n},), получено {h.shape}")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")
    from .terrain_flow import (
        TerrainFlowConfig, apply_terrain_flow_cells, default_registry,
    )

    if terrain_config is None:
        config = TerrainFlowConfig()
    elif isinstance(terrain_config, dict):
        config = TerrainFlowConfig.from_params(terrain_config)
    else:
        config = terrain_config
    reg = default_registry() if registry is None else registry
    if plugins is None:
        plugins = reg.build(config)
    else:
        plugins = list(plugins)
    dh_dx, dh_dy, slope = _mesh_surface_gradient(mesh, h, lat, lon)
    u_t, v_t, summary = apply_terrain_flow_cells(
        uu, vv, height_m=h, slope=slope, dh_dx=dh_dx, dh_dy=dh_dy,
        lat_deg=lat, plugins=plugins, landform_class=landform_class,
        class_binding=bool(config.class_binding))
    speed_before = np.hypot(uu, vv)
    speed = np.hypot(u_t, v_t)
    limit = np.minimum(1.0, speed_limit / np.maximum(speed, 1.0e-12))
    clipped = int(np.count_nonzero(speed > speed_limit))
    u_t = u_t * limit
    v_t = v_t * limit
    speed_after = np.hypot(u_t, v_t)
    drag = np.where(speed_before > 1.0e-12,
                    speed_after / np.maximum(speed_before, 1.0e-12), 1.0)
    summary.update({
        "speedLimitMs": float(speed_limit),
        "clippedCells": clipped,
        "maxSpeedBeforeMS": float(np.max(speed_before)),
        "maxSpeedAfterMS": float(np.max(speed_after)),
        "dragMean": float(np.mean(drag)),
        "blockedFraction": float(max(
            (float(d.get("blockedFraction", 0.0))
             for d in summary["plugins"]), default=0.0)),
        "maxDragFraction": float(max(
            (float(d.get("maxDragFraction", 0.0))
             for d in summary["plugins"]), default=0.0)),
        "slopeMax": float(np.max(slope)),
        "slopeMean": float(np.mean(slope)),
    })
    return u_t, v_t, summary


def _mesh_cell_geometry(mesh, *, lat_deg=None, lon_deg=None):
    """Ячейки меша: `(N, lat_deg, lon_deg, areas)` с валидацией."""
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    if lat_deg is None or lon_deg is None:
        from .sampling import mesh_center_latlon
        lat0, lon0 = mesh_center_latlon(mesh)
        lat = lat0 if lat_deg is None else np.asarray(lat_deg, dtype=float)
        lon = lon0 if lon_deg is None else np.asarray(lon_deg, dtype=float)
    else:
        lat = np.asarray(lat_deg, dtype=float)
        lon = np.asarray(lon_deg, dtype=float)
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


def _validate_mesh_wind_params(period_seconds: float, gravity: float,
                               u0: float, speed_limit: float,
                               mode: str, zonal_bins: int) -> None:
    if period_seconds <= 0.0:
        raise ValueError(
            f"period_seconds {period_seconds} <= 0")
    if gravity <= 0.0:
        raise ValueError(f"gravity {gravity} <= 0")
    if u0 <= 0.0:
        raise ValueError(f"u0 {u0} <= 0")
    if speed_limit <= 0.0:
        raise ValueError(f"speed_limit {speed_limit} <= 0")
    if mode not in (MODE_SPHERICAL_PROXY, MODE_FLAT):
        raise ValueError(f"mode {mode!r}: ожидается "
                         f"{MODE_SPHERICAL_PROXY!r} или {MODE_FLAT!r}")
    if int(zonal_bins) != zonal_bins or int(zonal_bins) < 1:
        raise ValueError(f"zonal_bins должен быть целым >= 1: {zonal_bins}")


def _mesh_wind_core(mesh, t_sfc: np.ndarray, is_water: np.ndarray,
                    lat: np.ndarray, lon: np.ndarray, areas: np.ndarray, *,
                    period_seconds: float, gravity: float, mode: str,
                    u0: float, speed_limit: float,
                    zonal_bins: int, solver_tol: float,
                    solver_max_iter: int,
                    solver_preconditioner: str,
                    height_m: Any | None = None,
                    terrain_influence: bool = True,
                    landform_class: Any | None = None,
                    terrain_params: Any | None = None,
                    terrain_registry: Any | None = None) -> dict:
    """Один срез ветра на ячейках меша (годовой или месяц)."""
    from . import solver

    t = np.asarray(t_sfc, dtype=float)
    n = lat.size
    if t.shape != (n,):
        raise ValueError(
            f"t_sfc: форма {t.shape}, ожидается ({n},)")
    if not np.all(np.isfinite(t)):
        raise ValueError("t_sfc: содержит NaN/inf")
    water = np.asarray(is_water, dtype=bool)
    if water.ndim == 0:
        water = np.full(n, bool(water), dtype=bool)
    if water.shape != (n,):
        raise ValueError(
            f"is_water: форма {water.shape}, ожидается ({n},)")

    # Шаг 1: аномалия относительно зонального среднего по широтным поясам.
    t_anomaly = t - zonal_mean_cells(lat, areas, t, bins=zonal_bins)
    # Шаг 2: геопотенциальный прокси (гипсометрия).
    geopotential = hypsometric_coefficient(gravity) * t_anomaly
    # Шаг 3: касательный градиент Z по ячейкам (поток градиента T06 +
    # LS-восстановление скорости) и геострофический ветер с Экманом.
    grad_flux = solver.gradient(mesh, geopotential)
    grad3 = solver.flux_to_velocity(mesh, grad_flux)
    _x, east, north = _tangent_basis(lon, lat)
    dZ_dx = np.sum(grad3 * east, axis=1)
    dZ_dy = np.sum(grad3 * north, axis=1)
    omega = 2.0 * math.pi / float(period_seconds)
    sin_phi = np.sin(np.radians(lat))
    if mode == MODE_FLAT:
        f_ref = 2.0 * omega * math.sin(math.radians(FLAT_REFERENCE_DEG))
        u = -(gravity / f_ref) * dZ_dy
        v = (gravity / f_ref) * dZ_dx
    else:
        dx_f = 2.0 * omega * math.sin(math.radians(CORIOLIS_FLOOR_DEG))
        f = hemisphere_sign(lat) * np.maximum(
            np.abs(2.0 * omega * sin_phi), dx_f)
        w = np.minimum(
            1.0, np.abs(sin_phi)
            / math.sin(math.radians(CORIOLIS_FLOOR_DEG)))
        ug = -(gravity / f) * dZ_dy * w
        vg = (gravity / f) * dZ_dx * w
        beta = np.radians(np.where(water, EKMAN_OCEAN_DEG, EKMAN_LAND_DEG))
        s = hemisphere_sign(lat)
        u = ug * np.cos(beta) - vg * s * np.sin(beta)
        v = ug * s * np.sin(beta) + vg * np.cos(beta)
        k_scale = np.where(water, SCALE_OCEAN, SCALE_LAND)
        u = u * k_scale
        v = v * k_scale
    speed = np.hypot(u, v)
    limit = np.minimum(1.0, speed_limit / np.maximum(speed, 1.0e-12))
    clipped = int(np.count_nonzero(speed > speed_limit))
    u = u * limit
    v = v * limit

    # Шаг 5: зональный профиль ū(φ)·e_λ (в FLAT отключён).
    if mode == MODE_SPHERICAL_PROXY:
        u_zonal = zonal_u_profile(lat, u0)
    else:
        u_zonal = np.zeros(n, dtype=float)

    # Шаг 4: бездивергентная проекция Гельмгольца (T06) суммарного поля
    # (термический ветер + ū): на дискретном меше зональный профиль не
    # бездивергентен тождественно, поэтому проецируется вместе с ветром.
    vel_pre = cells_velocity(lon, lat, u + u_zonal, v)
    flux_pre = solver.velocity_to_flux(mesh, vel_pre)
    proj = solver.project_flux(
        mesh, flux_pre, tol=solver_tol, max_iter=int(solver_max_iter),
        preconditioner=solver_preconditioner)
    flux = proj["flux"]
    phi = proj["phi"]
    vel = solver.flux_to_velocity(mesh, flux)
    u_out = np.sum(vel * east, axis=1)
    v_out = np.sum(vel * north, axis=1)
    div_before_max = float(np.max(np.abs(
        solver.divergence(mesh, flux_pre))))
    div_after_max = float(np.max(np.abs(
        solver.divergence(mesh, flux))))
    div_ratio = (div_after_max / div_before_max
                 if div_before_max > 0.0 else 0.0)

    # Финальный предел |V| ≤ speed_limit (§10 п.8, решение 4 [Г]).
    speed = np.hypot(u_out, v_out)
    limit = np.minimum(1.0, speed_limit / np.maximum(speed, 1.0e-12))
    clipped += int(np.count_nonzero(speed > speed_limit))
    u_out = u_out * limit
    v_out = v_out * limit
    vel_out = vel * limit[:, None]

    # Terrain influence (W-LF4): те же drag/blocking/GWD плагины, что на
    # растре, по cell height/slope/landform_class; после эффектов —
    # повторный предел |V| и согласование flux с модифицированным полем.
    # phi остаётся pre-terrain потенциалом Гельмгольца: terrain-проход меняет
    # u/v/flux, но не пересчитывает phi (LF-TD/E, provenance phiStage).
    terrain_diag: dict[str, Any] = {"applied": False,
                                    "phiStage": "pre-terrain-helmholtz"}
    if terrain_influence and height_m is not None:
        from .terrain_flow import TerrainFlowConfig

        terrain_config = (TerrainFlowConfig.from_params(terrain_params)
                          if terrain_params is not None else None)
        u_out, v_out, terrain_diag = apply_terrain_flow_mesh(
            mesh, u_out, v_out, height_m, lat_deg=lat, lon_deg=lon,
            landform_class=landform_class, terrain_config=terrain_config,
            registry=terrain_registry, speed_limit=speed_limit)
        clipped += int(terrain_diag.get("clippedCells", 0))
        vel_out = cells_velocity(lon, lat, u_out, v_out)
        flux_terrain = solver.velocity_to_flux(mesh, vel_out)
        div_projected = float(np.max(np.abs(
            solver.divergence(mesh, flux))))
        div_after = float(np.max(np.abs(
            solver.divergence(mesh, flux_terrain))))
        div_scale = float(div_before_max)
        terrain_diag.update({
            "divergencePreProjectionMax": div_scale,
            "divergenceProjectedMax": div_projected,
            "divergenceAfterTerrainMax": div_after,
            "divergenceRatio": (float(div_after / div_scale)
                                if div_scale > 0.0 else 0.0),
            "phiStage": "pre-terrain-helmholtz",
        })
        flux = flux_terrain

    # Шаг 6: классификация по знаку ū и поясу.
    if mode == MODE_SPHERICAL_PROXY:
        wind_kind = classify_wind_kind(lat, u_zonal)
    else:
        wind_kind = np.full(n, WIND_KIND_LOCAL, dtype=np.uint8)

    if not (np.all(np.isfinite(u_out)) and np.all(np.isfinite(v_out))
            and np.all(np.isfinite(flux)) and np.all(np.isfinite(phi))
            and np.all(np.isfinite(vel_out))):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return {
        "u": u_out,
        "v": v_out,
        "velocity": vel_out,
        "flux": flux,
        "phi": phi,
        "t_anomaly": t_anomaly,
        "geopotential_m": geopotential,
        "u_zonal": u_zonal,
        "wind_kind": wind_kind,
        "clipped_cells": clipped,
        "terrainInfluence": terrain_diag,
        "solver": {
            "iterations": int(proj["iterations"]),
            "rel_residual": float(proj["rel_residual"]),
            "converged": bool(proj["converged"]),
            "rhs_mean": float(proj["rhs_mean"]),
            "method": proj["method"],
            "tol": float(proj["tol"]),
            "max_iter": int(proj["max_iter"]),
            "div_before_max": div_before_max,
            "div_after_max": div_after_max,
            "div_ratio": div_ratio,
        },
        # R-1/F01: на меше функция тока psi не вычисляется и не подменяется
        # потенциалом Гельмгольца. Нативное поле — `phi` (потенциал
        # Гельмгольца, solver=helmholtz-phi, provenance в diagnostics.compat).
        # `psi_annual` в field/1 для mesh-источника отсутствует (null+provenance
        # по решению КВУ d) — см. field_export.unavailable_fields.
    }


def thermal_wind_cells(mesh, t_sfc: np.ndarray, is_water: np.ndarray,
                       lat_deg: np.ndarray, lon_deg: np.ndarray, *,
                       period_seconds: float = 86400.0,
                       gravity: float = GRAVITY_DEFAULT,
                       mode: str = MODE_SPHERICAL_PROXY,
                       u0: float = U0_DEFAULT,
                       speed_limit: float = SPEED_LIMIT_MS,
                       zonal_bins: int = ZONAL_BINS,
                       solver_tol: float = 1e-10,
                       solver_max_iter: int = 2000,
                       solver_preconditioner: str = "jacobi",
                       height_m: Any | None = None,
                       terrain_influence: bool = True,
                       landform_class: Any | None = None,
                       terrain_params: Any | None = None,
                       terrain_registry: Any | None = None) -> dict:
    """Стадия WIND на ячейках `Mesh` (T07): поле `(N,)` → поля `(N,)`.

    Входы:
    - `mesh` — `Mesh` контракта `planet.climate-mesh/1` (граф рёбер/площади);
    - `t_sfc` — температура поверхности, °C, `(N,)`;
    - `is_water` — маска воды, bool, скаляр или `(N,)`;
    - `lat_deg`, `lon_deg` — широта/долгота центров ячеек, градусы `(N,)`;
    - `period_seconds`, `gravity`, `mode`, `u0`, `speed_limit` — как у
      растровой `thermal_wind`;
    - `zonal_bins` — число широтных поясов зонального среднего;
    - `solver_tol`, `solver_max_iter`, `solver_preconditioner` — параметры
      PCG `solver.project_velocity`;
    - `height_m`, `terrain_influence`, `landform_class`, `terrain_params`,
      `terrain_registry` (W-LF4) — рельефный проход на ячейках: при
      `terrain_influence=True` и заданном `height_m` применяется
      `apply_terrain_flow_mesh` (те же drag/blocking/GWD коэффициенты, что
      на растре); `landform_class` `(N,)` опционален, `terrain_params` —
      PlanetParams/маппинг с полями `terrain_*`.

    Выход (словарь полей):
    - `u`, `v` — компоненты ветра (восток/север), м/с, `(N,)`;
    - `velocity` — касательные 3D-векторы скорости, `(N, 3)`;
    - `flux` — поток на рёбрах `Mesh.edges`, `(E,)`; без terrain-влияния
      `solver.divergence(mesh, flux) ≈ 0`, с влиянием поток согласован с
      итоговым полем и его дивергенция зафиксирована в `terrainInfluence`;
    - `phi` — потенциал Гельмгольца, `(N,)` (решение Q-T06-01: вместо
      функции тока; `flux = F_pre − gradient(phi)`);
    - `t_anomaly` — T* = T − T̄(φ), K, `(N,)`;
    - `geopotential_m` — Z = c_Z·T*, м, `(N,)`;
    - `u_zonal` — профиль ū(φ) в центрах ячеек, м/с, `(N,)` (в FLAT нули);
    - `wind_kind` — классификация шага 6, uint8, `(N,)`;
    - `clipped_cells` — число ячеек, где сработал предел |V|;
    - `terrainInfluence` — диагностика рельефного прохода (`applied`,
      `dragMean`, `blockedFraction`, `maxDragFraction`, дивергенция до/после)
      или `{"applied": False}` без него;
    - `solver` — диагностика PCG (`iterations`, `rel_residual`, `converged`,
      `rhs_mean`, `method`, `tol`, `max_iter`) и дивергенции до/после
      проекции (`div_before_max`, `div_after_max`, `div_ratio`).
    """
    _validate_mesh_wind_params(period_seconds, gravity, u0, speed_limit,
                               mode, zonal_bins)
    n, lat, lon, areas = _mesh_cell_geometry(
        mesh, lat_deg=lat_deg, lon_deg=lon_deg)
    return _mesh_wind_core(
        mesh, t_sfc, is_water, lat, lon, areas,
        period_seconds=period_seconds, gravity=gravity, mode=mode, u0=u0,
        speed_limit=speed_limit, zonal_bins=int(zonal_bins),
        solver_tol=float(solver_tol), solver_max_iter=int(solver_max_iter),
        solver_preconditioner=str(solver_preconditioner),
        height_m=height_m, terrain_influence=bool(terrain_influence),
        landform_class=landform_class, terrain_params=terrain_params,
        terrain_registry=terrain_registry)


def thermal_wind_mesh(mesh, t_sfc: np.ndarray, is_water: np.ndarray, *,
                      t_month: np.ndarray | None = None,
                      period_seconds: float = 86400.0,
                      gravity: float = GRAVITY_DEFAULT,
                      mode: str = MODE_SPHERICAL_PROXY,
                      u0: float = U0_DEFAULT,
                      speed_limit: float = SPEED_LIMIT_MS,
                      zonal_bins: int = ZONAL_BINS,
                      solver_tol: float = 1e-10,
                      solver_max_iter: int = 2000,
                      solver_preconditioner: str = "jacobi",
                      height_m: Any | None = None,
                      terrain_influence: bool = True,
                      landform_class: Any | None = None,
                      terrain_params: Any | None = None,
                      terrain_registry: Any | None = None) -> dict:
    """Явный mesh-режим WIND: годовой срез и (опционально) 12 месяцев.

    Широты/долготы центров читаются `sampling.mesh_center_latlon`, площади —
    `Cell.area_m2`, поток и проекция — `solver.project_velocity` (T06).
    Геометрия меша и входные поля не изменяются.

    - `t_sfc` — годовая температура поверхности, °C, `(N,)`;
    - `t_month` — необязательные месячные срезы, °C, `(12, N)`;
    - `height_m`, `terrain_influence`, `landform_class`, `terrain_params`,
      `terrain_registry` (W-LF4) — рельефный проход на ячейках (см.
      `thermal_wind_cells`): при `height_m=None` mesh wind не меняется
      (регрессия прежнего поведения).

    Результат — словарь `thermal_wind_cells` для годового среза; если задан
    `t_month`, добавляются месячные поля формы `(12, N)`: `u_month`,
    `v_month`, `phi_month`, `wind_kind_month` (uint8), `t_anomaly_month`,
    `clipped_cells_month` `(12,)`, `flux_month` `(12, E)` и диагностика
    решателя по месяцам `solver_iterations_month`,
    `solver_converged_month`, `solver_rel_residual_month`. При включённом
    terrain influence добавляются месячные агрегаты рельефного прохода:
    `terrainDragMean_month`, `terrainBlockedFraction_month`,
    `terrainMaxDragFraction_month` `(12,)`.
    """
    _validate_mesh_wind_params(period_seconds, gravity, u0, speed_limit,
                               mode, zonal_bins)
    n, lat, lon, areas = _mesh_cell_geometry(mesh)
    kw = dict(
        period_seconds=float(period_seconds), gravity=float(gravity),
        mode=mode, u0=float(u0), speed_limit=float(speed_limit),
        zonal_bins=int(zonal_bins), solver_tol=float(solver_tol),
        solver_max_iter=int(solver_max_iter),
        solver_preconditioner=str(solver_preconditioner),
        height_m=height_m, terrain_influence=bool(terrain_influence),
        landform_class=landform_class, terrain_params=terrain_params,
        terrain_registry=terrain_registry)
    out = _mesh_wind_core(mesh, t_sfc, is_water, lat, lon, areas, **kw)
    if t_month is None:
        return out

    months = np.asarray(t_month, dtype=float)
    if months.ndim != 2 or months.shape != (MESH_MONTHS, n):
        raise ValueError(
            f"t_month: ожидается форма ({MESH_MONTHS}, {n}), "
            f"получено {months.shape}")
    if not np.all(np.isfinite(months)):
        raise ValueError("t_month: содержит NaN/inf")
    u_m = np.empty((MESH_MONTHS, n), dtype=float)
    v_m = np.empty((MESH_MONTHS, n), dtype=float)
    phi_m = np.empty((MESH_MONTHS, n), dtype=float)
    tanom_m = np.empty((MESH_MONTHS, n), dtype=float)
    kind_m = np.empty((MESH_MONTHS, n), dtype=np.uint8)
    clipped_m = np.empty(MESH_MONTHS, dtype=np.int64)
    iters_m = np.empty(MESH_MONTHS, dtype=np.int64)
    conv_m = np.empty(MESH_MONTHS, dtype=bool)
    rel_m = np.empty(MESH_MONTHS, dtype=float)
    flux_m = np.empty((MESH_MONTHS, mesh.n_edges), dtype=float)
    terrain_months = (bool(terrain_influence) and height_m is not None)
    drag_m = np.empty(MESH_MONTHS, dtype=float) if terrain_months else None
    blocked_m = np.empty(MESH_MONTHS, dtype=float) if terrain_months else None
    maxdrag_m = np.empty(MESH_MONTHS, dtype=float) if terrain_months else None
    for m in range(MESH_MONTHS):
        r = _mesh_wind_core(mesh, months[m], is_water, lat, lon, areas, **kw)
        u_m[m] = r["u"]
        v_m[m] = r["v"]
        phi_m[m] = r["phi"]
        tanom_m[m] = r["t_anomaly"]
        kind_m[m] = r["wind_kind"]
        clipped_m[m] = r["clipped_cells"]
        iters_m[m] = r["solver"]["iterations"]
        conv_m[m] = r["solver"]["converged"]
        rel_m[m] = r["solver"]["rel_residual"]
        flux_m[m] = r["flux"]
        if drag_m is not None:
            diag = r.get("terrainInfluence") or {}
            drag_m[m] = float(diag.get("dragMean", 1.0))
            blocked_m[m] = float(diag.get("blockedFraction", 0.0))
            maxdrag_m[m] = float(diag.get("maxDragFraction", 0.0))
    out.update({
        "u_month": u_m,
        "v_month": v_m,
        "phi_month": phi_m,
        "t_anomaly_month": tanom_m,
        "wind_kind_month": kind_m,
        "clipped_cells_month": clipped_m,
        "solver_iterations_month": iters_m,
        "solver_converged_month": conv_m,
        "solver_rel_residual_month": rel_m,
        "flux_month": flux_m,
    })
    if drag_m is not None:
        out.update({
            "terrainDragMean_month": drag_m,
            "terrainBlockedFraction_month": blocked_m,
            "terrainMaxDragFraction_month": maxdrag_m,
        })
    return out
