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
                       stability_n: float = 0.012) -> tuple[np.ndarray, np.ndarray, dict]:
    """Terrain influence on near-surface flow via pluggable terrain entities.

    Terrain entities (mountains/highlands, hills/slopes, basins/depressions)
    and subgrid parameterizations (low-level blocking, orographic GWD) are
    represented as plugins in `terrain_flow.py`.
    """
    if height_m is None:
        return np.asarray(u, dtype=float), np.asarray(v, dtype=float), {"applied": False}
    from .terrain_flow import (
        MountainBarrierPlugin, HillSlopeDragPlugin, DepressionBasinChannelPlugin,
        LowLevelBlockingPlugin, OrographicGravityWaveDragPlugin, apply_terrain_flow_plugins,
    )

    plugins = [
        MountainBarrierPlugin(block_height_m=block_height_m, drag_coeff=drag_coeff),
        HillSlopeDragPlugin(slope_coeff=slope_coeff),
        DepressionBasinChannelPlugin(channel_coeff=channel_coeff),
        LowLevelBlockingPlugin(stability_n=stability_n, coeff=blocking_coeff),
        OrographicGravityWaveDragPlugin(stability_n=stability_n, coeff=gwd_coeff),
    ]
    return apply_terrain_flow_plugins(u, v, height_m=np.asarray(height_m, dtype=float), lat_deg=np.asarray(lat_deg, dtype=float), radius=radius, plugins=plugins)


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
                 terrain_influence: bool = True) -> dict:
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
        u, v, terrain_diag = apply_terrain_flow(u, v, height_m, lat, radius=radius)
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
