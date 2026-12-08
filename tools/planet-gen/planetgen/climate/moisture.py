"""Стадия MOISTURE (Спека Г §7.6): влага и осадки.

Состояние — осаждаемая вода W (мм, эквивалент кг/м²; на Земле 10…50).
Бюджет §7.6:

```text
∂W/∂t + ∇·(W·V) = E − P ,   P = P_ls + P_conv + P_oro
один шаг: W(n+1) = A(W(n)) + dt·(E − P_ls − P_conv − P_oro)
```

Девять шагов спеки:

```text
1. Адвекция A — полулагранжева: обратная траектория по ветру, билинейная
   выборка с заворотом; обязательны clamp(0, W_max) и глобальная
   нормировка массы после шага.
2. Насыщение — Магнус (Alduchov & Eskridge 1996, ошибка < 0,4 % при
   −40…+50 °C):
   e_s   = 611,2·exp(17,625·T/(243,04+T))   Па
   q_s   = 0,622·e_s/(p − 0,378·e_s)        кг/кг
   W_sat = 0,35·0,622·e_s/g                 мм (при 20 °C ≈ 52 мм)
3. P_ls = max(0, W − W_sat)/τ_c ,  τ_c = 6·10³ с   — «лишнее» выпадает
4. P_conv = max(0, W − W_crit)/τ_conv + k_w·max(0, −∇·(W·V)),
   W_crit = 0,8·W_sat ,  τ_conv = 6 ч
5. P_oro = (ρ_a·q_s/γ)·max(0, V·∇h) ,  γ ≈ 100 м⁻¹  — up-slope схема
6. Дождевая тень по пути: над сушей dW/ds = −W/L_d (L_d = 300 км),
   над океаном dW/ds = +(W_sat − W)/L_e (L_e = 1500 км)
7. Испарение над водой: E = k_E·max(0, W_sat − W) ,  k_E = 1/(12 ч)
8. RH = min(1, W/W_sat) ;  c = clamp((RH − 0,4)/0,5 ; 0 ; 1)
9. Нормировка баланса: E масштабируется так, чтобы ΣP·a = ΣE·a (§7.6.9)
```

Все функции чистые (§8): полулагранжева адвекция разрешена явно (§8.5),
число шагов фиксировано (`pipeline.steps.moisture`, 400 по §4), никаких
итераций до сходимости, случайных чисел и времени процесса.

## Зафиксированные решения [Г] (двусмысленности спеки)

1. **Шаг времени dt = 6 ч** (21600 с) — проектная точка §7.6.1 («при
   Δt = 6 ч, |V| = 20 м/с снос ≈ 430 км»); число шагов —
   `pipeline.steps.moisture` (400 по §4), итоговое время прогона
   100 суток. Следствие: dt/τ_c = 3,6 > 1 — крупномасштабная
   конденсация за шаг выбрасывает излишек с перекрытием (схема не
   монотонна); выброс гасится clamp(0, W_max), а на баланс ΣP = ΣE это
   не влияет, потому что баланс восстанавливается нормировкой E
   (§7.6.9). Перекрытие даёт ограниченный clamp'ом цикл (период-2,
   ΔP до 3,2 % на шаге). Сдвиг стационара при dt = 1 ч / 2400 шагов
   замерен: до ~11 % в наветренных тени, ≤1 % зональные.
   Меньший dt ≤ τ_c = 100 мин отклонён: противоречит
   проектной точке спеки.
2. **W_max = 300 мм.** Спека границу не задаёт. W_sat растёт
   экспоненциально: при +50 °C W_sat ≈ 274 мм, поэтому 300 мм покрывают
   земноподобный диапазон с запасом (§7.6.2: «на Земле 10…50»);
   для горячих атмосфер — параметр `w_max_mm`. Магнус при e_s >
   p/0,378 (≈ 128 °C при 1 атм) даёт отрицательный знаменатель q_s —
   такой вход отвергается с ошибкой, а не зажимается молча.
3. **k_w = 0,1** — вес сходимости влаги, спекой не задан. Замер:
   вклад члена сходимости при k_w = 1 достигает ~10⁴ мм/год в зонах
   градиента W — сопоставим с сигналом тени. Консервативно выбран 0,1;
   чувствительность к k_w проверяется k_w-sweep в тесте тени
   (k_w ∈ {0; 0,1; 1}).
4. **Затухание тени (§7.6.6) — по маске ячейки прибытия** на длине пути
   s = |V|·dt: над сушей W → W·exp(−s/L_d), над океаном
   W → W_sat + (W − W_sat)·exp(−s/L_e), где W_sat — значение ячейки
   прибытия. Спека выписывает ODE вдоль пути без дискретизации;
   полулагранжев шаг и есть отрезок пути, маска прибытия — минимальная
   детерминированная аппроксимация (частица проводит шаг в этой
   ячейке).
5. **Начальное условие W₀ = 0,5·W_sat(T_sfc, p).** Спека начальное
   условие не задаёт; равномерные «земные» 30 мм дают фиктивный
   переходный выброс P_ls над холодными районами (W_sat ≈ 3 мм при
   −20 °C), который попадает в годовую сумму осадков; полунасыщенный
   старт его устраняет. Стационар от W₀ не зависит: рельаксация
   испарением (12 ч) и конвекцией (6 ч) сходится за несколько шагов.
6. **Нормировка §7.6.9 применяется к накопленной за все шаги E:**
   f = Σ(P·a)/Σ(E·a), выход — годовые суммы E·f. Единицы выхода —
   мм/год: X_год = X_накопл · (365,25 сут)/(steps·dt). Если
   Σ(E·a) = 0 (W ≥ W_sat над всей водой), f = 1 — нечего нормировать.
   Площадь a = cos φ (шаги сетки сокращаются во всех отношениях).
7. **Чувствительность осадков (§10 п.12).** Формулы §7.6 линейны по
   W_sat: стационар над водой W = c·W_sat с коэффициентом c, не
   зависящим от T, поэтому P = E ∝ W_sat ∝ e_s и глобальная
   чувствительность равна производной Магнуса
   d ln e_s/dT = 17,625·243,04/(243,04+T)² ≈ 5,7…7,3 %/К при 0…30 °C,
   а не 2…3 %/К (число Held & Soden 2006 — следствие ослабления
   циркуляции в полноценных GCM; в схеме «влага-бюджет» такого
   механизма нет). Тест измеряет фактическую чувствительность через
   полную цепочку стадий и проверяет знак и модельный диапазон;
   расхождение с буквой п.12 вынесено владельцу как открытый вопрос.
8. **ρ_a = 1,2 кг/м³** — как в стадии OCEAN (§7.7.1). γ ≈ 100 м⁻¹ —
   эффективная толщина вовлекаемого орографией столба 1/γ = 1 см;
   размерная цепочка: ρ_a [кг/м³]·q_s [кг/кг]·(1/γ) [м]·(V·∇h) [м/с]
   = кг/(м²·с) — массовый поток воды на единицу площади.
   Члены бюджета (E, P_ls, P_conv, P_oro) оцениваются на W(n) — явная
   схема по формуле спеки; финальный W зажимается в [0, W_max]:
   отрицательные выбросы явной схемы — артефакт дискретизации, а §10
   п.8 требует W ≥ 0 на выходе.
"""

from __future__ import annotations

import math
import os

import numpy as np

from .surface import EARTH_RADIUS_M
from .wind import GRAVITY_DEFAULT, derivatives, divergence

MOISTURE_BACKEND = os.getenv("PLANETGEN_MOISTURE_BACKEND", os.getenv("PLANETGEN_COMPUTE_BACKEND", "auto"))

MAGNUS_A_PA = 611.2            # a, Па (Alduchov & Eskridge 1996) [В]
MAGNUS_B = 17.625              # b, безразмерный [В]
MAGNUS_C_DEG = 243.04          # c, °C [В]
EPS_RATIO = 0.622              # ε = M_воды/M_сухого воздуха (§7.6.2)
COLUMN_FRACTION = 0.35         # средняя относительная влажность столба [Г]
RHO_AIR = 1.2                  # кг/м³, плотность воздуха (§7.7.1)
TAU_CLOUD_S = 6.0e3            # τ_c, время жизни облака, с (§7.6.3)
TAU_CONV_S = 6.0 * 3600.0      # τ_conv, с (§7.6.4)
W_CRIT_FRACTION = 0.8          # W_crit = 0,8·W_sat (§7.6.4)
EVAP_TIMESCALE_S = 12.0 * 3600.0   # 1/k_E, с (§7.6.7)
ORO_COLUMN_M = 1.0 / 100.0     # 1/γ, м; γ ≈ 100 м⁻¹ (§7.6.5)
SHADOW_LAND_M = 300.0e3        # L_d, м (§7.6.6)
SHADOW_OCEAN_M = 1500.0e3      # L_e, м (§7.6.6)
CONVERGENCE_K = 0.1            # k_w (решение 3 [Г])
DT_DEFAULT_S = 6.0 * 3600.0    # Δt = 6 ч (решение 1 [Г])
STEPS_DEFAULT = 400            # pipeline.steps.moisture (§4)
W_MAX_MM = 300.0               # верхняя граница W (решение 2 [Г])
PRESSURE_DEFAULT = 101325.0    # Па, atmosphere.pressurePa по умолчанию (§4)
YEAR_S = 365.25 * 86400.0      # длина года, с (юлианский год)
_W_SAT_SCALE = COLUMN_FRACTION * EPS_RATIO
_W_SAT_TINY = 1.0e-9           # страж деления на W_sat
_MASS_TINY = 1.0e-12           # страж нормировки массы (решение 6)


def saturation_vapor_pressure(t_c: float | np.ndarray) -> float | np.ndarray:
    """Шаг 2 §7.6: e_s = 611,2·exp(17,625·T/(243,04+T)), Па.

    Коэффициенты Alduchov & Eskridge 1996 над водой; ошибка < 0,4 % при
    −40…+50 °C. Чистая функция от T, °C.
    """
    t = np.asarray(t_c, dtype=float)
    if not np.all(np.isfinite(t)):
        raise ValueError("t_c: содержит NaN/inf")
    return MAGNUS_A_PA * np.exp(MAGNUS_B * t / (MAGNUS_C_DEG + t))


def saturation_mixing_ratio(e_s_pa: float | np.ndarray,
                            pressure_pa: float) -> float | np.ndarray:
    """Шаг 2 §7.6: q_s = 0,622·e_s/(p − 0,378·e_s), кг/кг.

    Знаменатель обязан быть положительным: при e_s > p/0,378
    (перегретый относительно кипения воздух) формула теряет физический
    смысл — вход отвергается (решение 2 [Г]).
    """
    if pressure_pa <= 0.0:
        raise ValueError(f"pressure_pa {pressure_pa} <= 0")
    e_s = np.asarray(e_s_pa, dtype=float)
    denom = pressure_pa - 0.378 * e_s
    if float(np.min(denom)) <= 0.0:
        raise ValueError("e_s ≥ p/0,378: воздух перегрет относительно "
                         "точки кипения при данном давлении")
    return EPS_RATIO * e_s / denom


def saturation_water_mm(t_c: float | np.ndarray,
                        pressure_pa: float = PRESSURE_DEFAULT,
                        gravity: float = GRAVITY_DEFAULT
                        ) -> float | np.ndarray:
    """Шаг 2 §7.6: W_sat = 0,35·0,622·e_s/g, мм осаждаемой воды.

    При 20 °C и 1 атм даёт ≈ 52 мм — калибровка спеки §7.6.2.
    """
    if gravity <= 0.0:
        raise ValueError(f"gravity {gravity} <= 0")
    e_s = saturation_vapor_pressure(t_c)
    return _W_SAT_SCALE * np.asarray(e_s, dtype=float) / gravity


def condensation_rates(w_mm: np.ndarray,
                       w_sat_mm: np.ndarray) -> tuple[np.ndarray,
                                                      np.ndarray]:
    """Шаги 3–4 §7.6 без члена сходимости: (P_ls, P_conv), мм/с.

    P_ls = max(0, W − W_sat)/τ_c ; P_conv = max(0, W − 0,8·W_sat)/τ_conv.
    Член k_w·max(0, −∇·(W·V)) добавляется в основном цикле — он зависит
    от ветра и метрики.
    """
    w = np.asarray(w_mm, dtype=float)
    w_sat = np.asarray(w_sat_mm, dtype=float)
    if w.shape != w_sat.shape:
        raise ValueError(f"w/w_sat: формы {w.shape} и {w_sat.shape} "
                         f"должны совпадать")
    if not (np.all(np.isfinite(w)) and np.all(np.isfinite(w_sat))):
        raise ValueError("w/w_sat: содержат NaN/inf")
    p_ls = np.maximum(0.0, w - w_sat) / TAU_CLOUD_S
    w_crit = W_CRIT_FRACTION * w_sat
    p_conv = np.maximum(0.0, w - w_crit) / TAU_CONV_S
    return p_ls, p_conv


def evaporation_rate(w_mm: np.ndarray, w_sat_mm: np.ndarray,
                     is_water: np.ndarray) -> np.ndarray:
    """Шаг 7 §7.6: E = k_E·max(0, W_sat − W) над водой, над сушей E = 0,
    мм/с (решение: «испарение над водой» — сушка источник не даёт)."""
    w = np.asarray(w_mm, dtype=float)
    w_sat = np.asarray(w_sat_mm, dtype=float)
    if w.shape != w_sat.shape:
        raise ValueError(f"w/w_sat: формы {w.shape} и {w_sat.shape} "
                         f"должны совпадать")
    water = np.asarray(is_water, dtype=bool)
    if water.shape != w.shape:
        raise ValueError(f"is_water: форма {water.shape} не совпадает "
                         f"с полем W {w.shape}")
    deficit = np.maximum(0.0, w_sat - w) / EVAP_TIMESCALE_S
    return np.where(water, deficit, 0.0)


def relative_humidity(w_mm: np.ndarray,
                      w_sat_mm: np.ndarray) -> np.ndarray:
    """Шаг 8 §7.6: RH = min(1, W/W_sat); при W_sat → 0 (очень холодный
    воздух) RH = 0 — влаги столб не держит."""
    w = np.asarray(w_mm, dtype=float)
    w_sat = np.asarray(w_sat_mm, dtype=float)
    if w.shape != w_sat.shape:
        raise ValueError(f"w/w_sat: формы {w.shape} и {w_sat.shape} "
                         f"должны совпадать")
    safe = np.maximum(w_sat, _W_SAT_TINY)
    return np.minimum(1.0, np.where(w_sat > _W_SAT_TINY, w / safe, 0.0))


def cloudiness(rh: np.ndarray) -> np.ndarray:
    """Шаг 8 §7.6: c = clamp((RH − 0,4)/0,5 ; 0 ; 1)."""
    return np.clip((np.asarray(rh, dtype=float) - 0.4) / 0.5, 0.0, 1.0)


def orographic_rate(u: np.ndarray, v: np.ndarray, height_m: np.ndarray,
                    q_sat: np.ndarray, dx_m: float,
                    dy_m: float) -> np.ndarray:
    """Шаг 5 §7.6: P_oro = (ρ_a·q_s/γ)·max(0, V·∇h), мм/с.

    V·∇h — центральные разности на торе (derivatives из wind.py);
    max(0, ·) оставляет только наветренные склоны, подъём воздуха.
    Она же создаёт дождевую тень: влага тратится на наветренном склоне.
    """
    u_a = np.asarray(u, dtype=float)
    v_a = np.asarray(v, dtype=float)
    h = np.asarray(height_m, dtype=float)
    q = np.asarray(q_sat, dtype=float)
    if not (u_a.shape == v_a.shape == h.shape == q.shape):
        raise ValueError("u/v/height_m/q_sat: формы должны совпадать")
    if dx_m <= 0.0 or dy_m <= 0.0:
        raise ValueError("шаги сетки должны быть положительными")
    dh_dx, dh_dy = derivatives(h, dx_m, dy_m)
    up_slope = np.maximum(0.0, u_a * dh_dx + v_a * dh_dy)
    return RHO_AIR * q * ORO_COLUMN_M * up_slope


def _make_bilinear_sampler(ny: int, nx: int, dj: np.ndarray,
                           di: np.ndarray):
    """Precompute bilinear indices/weights for constant (dj, di).

    D3: wind is constant across the moisture step loop, so index/weight
    computation is hoisted out of the 4800-step iteration.
    """
    rows = np.arange(ny, dtype=np.int64)[:, None]
    cols = np.arange(nx, dtype=np.int64)[None, :]
    sj = rows - np.asarray(dj, dtype=float)
    si = cols - np.asarray(di, dtype=float)
    j0 = np.floor(sj).astype(np.int64)
    i0 = np.floor(si).astype(np.int64)
    aj = sj - j0
    ai = si - i0
    j0m = j0 % ny
    j1m = (j0 + 1) % ny
    i0m = i0 % nx
    i1m = (i0 + 1) % nx
    w00 = (1.0 - aj) * (1.0 - ai)
    w10 = aj * (1.0 - ai)
    w01 = (1.0 - aj) * ai
    w11 = aj * ai
    return j0m, j1m, i0m, i1m, w00, w10, w01, w11


def _sample_bilinear_precomputed(field: np.ndarray, sampler) -> np.ndarray:
    """Sample field using precomputed bilinear indices/weights."""
    j0m, j1m, i0m, i1m, w00, w10, w01, w11 = sampler
    f00 = field[j0m, i0m]
    f10 = field[j1m, i0m]
    f01 = field[j0m, i1m]
    f11 = field[j1m, i1m]
    return w00 * f00 + w10 * f10 + w01 * f01 + w11 * f11


def _sample_bilinear(field: np.ndarray, dj: np.ndarray,
                     di: np.ndarray) -> np.ndarray:
    """Bilinear sample g(j,i)=f(j-dj,i-di) with periodic wrap (both axes).

    Kept as compatibility wrapper; hot loop uses precomputed sampler.
    """
    ny, nx = field.shape
    sampler = _make_bilinear_sampler(ny, nx, dj, di)
    return _sample_bilinear_precomputed(field, sampler)


def moisture_budget(u: np.ndarray,
                    v: np.ndarray,
                    t_sfc: np.ndarray,
                    height_m: float | np.ndarray,
                    is_water: np.ndarray,
                    lat_deg: np.ndarray,
                    pressure_pa: float = PRESSURE_DEFAULT,
                    gravity: float = GRAVITY_DEFAULT,
                    radius: float = EARTH_RADIUS_M,
                    steps: int = STEPS_DEFAULT,
                    dt_seconds: float = DT_DEFAULT_S,
                    w_max_mm: float = W_MAX_MM,
                    convergence_k: float = CONVERGENCE_K,
                    checkpoint_every: int = 0,
                    step_callback=None,
                    start_step: int = 0,
                    initial_state: dict | None = None) -> dict:
    """Стадия MOISTURE (§7.6): влага, осадки и испарение.

    Входы:
    - `u`, `v` — ветер стадии WIND, м/с, (ny, nx);
    - `t_sfc` — температура поверхности стадии SURFACE_CORRECTIONS, °C,
      (ny, nx);
    - `height_m` — высота рельефа, м (§5.1), скаляр или (ny, nx);
    - `is_water` — маска воды, bool, (ny, nx) или скаляр;
    - `lat_deg` — широты центров строк, (ny,);
    - `pressure_pa` — atmosphere.pressurePa, Па (§4, скаляр);
    - `gravity` — м/с²; `radius` — радиус планеты, м;
    - `steps` — ровно число шагов (pipeline.steps.moisture, §4);
    - `dt_seconds` — шаг, с (решение 1 [Г]);
    - `w_max_mm` — верхняя граница W (решение 2 [Г]);
    - `convergence_k` — вес k_w члена сходимости (решение 3 [Г]).

    Выход — словарь:
    - `w` — осаждаемая вода в конце прогона, мм;
    - `precip_mm_year`, `evap_mm_year` — годовые суммы осадков и
      нормированного испарения (§7.6.9), мм/год;
    - `p_ls_mm_year`, `p_conv_mm_year`, `p_oro_mm_year` — компоненты P;
    - `evap_scale` — масштаб нормировки f = ΣP/ΣE (§7.6.9);
    - `balance_ratio` — |ΣP·a − ΣE·a|/(ΣE·a) после нормировки (§10 п.2);
    - `w_sat`, `q_sat`, `e_s` — насыщение по Магнусу;
    - `rh`, `cloudiness` — шаг 8 §7.6.
    """
    u_in = np.asarray(u, dtype=float)
    v_in = np.asarray(v, dtype=float)
    t_in = np.asarray(t_sfc, dtype=float)
    if u_in.shape != v_in.shape or u_in.shape != t_in.shape:
        raise ValueError(f"u/v/t_sfc: формы {u_in.shape}, {v_in.shape}, "
                         f"{t_in.shape} должны совпадать")
    if t_in.ndim != 2 or t_in.shape[0] < 2 or t_in.shape[1] < 2:
        raise ValueError(f"t_sfc: ожидается поле (ny, nx), получено "
                         f"{t_in.shape}")
    ny, nx = t_in.shape
    if not (np.all(np.isfinite(u_in)) and np.all(np.isfinite(v_in))
            and np.all(np.isfinite(t_in))):
        raise ValueError("u/v/t_sfc: содержат NaN/inf")
    h = np.asarray(height_m, dtype=float)
    if h.ndim == 0:
        h = np.full((ny, nx), float(h))
    if h.shape != (ny, nx):
        raise ValueError(f"height_m: форма {h.shape} не совпадает с сеткой "
                         f"({ny}, {nx})")
    if not np.all(np.isfinite(h)):
        raise ValueError("height_m: содержит NaN/inf")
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
    if pressure_pa <= 0.0 or gravity <= 0.0 or radius <= 0.0:
        raise ValueError("pressure_pa, gravity и radius должны быть > 0")
    if steps < 1:
        raise ValueError(f"steps {steps} < 1")
    if dt_seconds <= 0.0:
        raise ValueError(f"dt_seconds {dt_seconds} <= 0")
    if w_max_mm <= 0.0:
        raise ValueError(f"w_max_mm {w_max_mm} <= 0")
    if convergence_k < 0.0:
        raise ValueError(f"convergence_k {convergence_k} < 0")
    start_step = int(start_step)
    if start_step < 0 or start_step > steps:
        raise ValueError(f"start_step {start_step} out of range 0..{steps}")

    dx_m = 2.0 * math.pi * radius / nx
    dy_m = math.pi * radius / ny
    area = np.broadcast_to(np.cos(np.radians(lat))[:, None], (ny, nx))

    # Шаг 2: насыщение по Магнусу (не зависит от W — считается один раз).
    e_s = np.asarray(saturation_vapor_pressure(t_in), dtype=float)
    q_sat = np.asarray(saturation_mixing_ratio(e_s, pressure_pa),
                       dtype=float)
    w_sat = _W_SAT_SCALE * e_s / gravity

    # Шаг 5: орографические осадки не зависят от W — вынос из цикла.
    oro_rate = orographic_rate(u_in, v_in, h, q_sat, dx_m, dy_m)

    # Шаг 6: множители затухания тени на длине пути s = |V|·dt (решение 4).
    speed = np.hypot(u_in, v_in)
    land_f = np.exp(-speed * dt_seconds / SHADOW_LAND_M)
    ocean_f = np.exp(-speed * dt_seconds / SHADOW_OCEAN_M)

    # Начальное условие: W₀ = 0,5·W_sat (решение 5 [Г]).
    # Step-resume: восстановление из sub-checkpoint state (w + накопленные суммы).
    if initial_state is not None and start_step > 0:
        def _arr(name: str) -> np.ndarray:
            if name not in initial_state:
                raise ValueError(f"initial_state missing key {name!r}")
            arr = np.array(initial_state[name], dtype=float)
            if arr.shape != (ny, nx):
                raise ValueError(
                    f"initial_state[{name!r}]: shape {arr.shape} != grid {(ny, nx)}")
            return arr
        w = _arr("w")
        p_ls_total = _arr("p_ls_total")
        p_conv_total = _arr("p_conv_total")
        p_oro_total = _arr("p_oro_total")
        e_total = _arr("e_total")
    else:
        w = 0.5 * w_sat.copy()
        p_ls_total = np.zeros((ny, nx))
        p_conv_total = np.zeros((ny, nx))
        p_oro_total = np.zeros((ny, nx))
        e_total = np.zeros((ny, nx))

    # D4: native kernel (range-split), fallback to original python loop.
    backend = str(MOISTURE_BACKEND).lower().strip()
    aliases = {"cpu": "native", "gpu": "vulkan", "vulkan": "vulkan"}
    backend = aliases.get(backend, backend)
    if backend not in {"auto", "native", "python", "vulkan"}:
        backend = "auto"
    if backend == "vulkan":
        raise RuntimeError("moisture backend gpu/vulkan requested but Vulkan kernel is not implemented (scaffold only); use --compute cpu/auto")
    _nk = None
    try:
        from .. import native_kernels as _nk
    except Exception:
        if backend == "native":
            raise
        _nk = None

    if _nk is not None:
        # Chunk by checkpoint_every to preserve step_callback/progress.
        cb_every = checkpoint_every if (checkpoint_every > 0 and step_callback is not None) else 0
        step_from = start_step
        while step_from < steps:
            if cb_every > 0:
                next_boundary = ((step_from // cb_every) + 1) * cb_every
                step_to = min(next_boundary, steps)
            else:
                step_to = steps
            _nk.moisture_step_range(
                w, u_in, v_in, t_in, h, water, lat,
                dt_seconds=dt_seconds, pressure_pa=pressure_pa, gravity=gravity,
                radius_m=radius, w_max_mm=w_max_mm, convergence_k=convergence_k,
                step_from=step_from, step_to=step_to,
                p_ls=p_ls_total, p_conv=p_conv_total, p_oro=p_oro_total, evap=e_total,
                backend=backend,
            )
            if cb_every > 0 and (step_to % cb_every == 0 or step_to == steps):
                _state = {"w": w, "p_ls_total": p_ls_total, "p_conv_total": p_conv_total,
                          "p_oro_total": p_oro_total, "e_total": e_total}
                try:
                    step_callback(step_to, steps, _state)
                except TypeError:
                    step_callback(step_to, steps)
            step_from = step_to
    else:
        # Original python loop (fallback when native_kernels import fails).
        # D3: ���� ����ﭥ� - �।���᫨�� �������/��� bilinear ���� ࠧ.
        adv_sampler = _make_bilinear_sampler(
            ny, nx, -v_in * dt_seconds / dy_m, u_in * dt_seconds / dx_m)

        for _step in range(start_step + 1, steps + 1):                                            # ஢�� steps, ��� �室�����
            # ��� 1: ���࠭���� ������� (���⭠� �ࠥ����).
            w_dep = _sample_bilinear_precomputed(w, adv_sampler)
            # ��� 6: ����堭�� ⥭� �� ���, �� ��᪥ �祩�� �ਡ���.
            w_adv = np.where(water, w_sat + (w_dep - w_sat) * ocean_f,
                             w_dep * land_f)
            # ��� 1: clamp(0, W_max) � ������쭠� ��ନ஢�� �����.
            w_adv = np.clip(w_adv, 0.0, w_max_mm)
            mass_in = float((w * area).sum())
            mass_out = float((w_adv * area).sum())
            if mass_out > _MASS_TINY:
                w_adv = w_adv * (mass_in / mass_out)
            # ����� ��� - �� W(n), �� �奬� (��㫠 ᯥ��).
            p_ls, p_conv_th = condensation_rates(w, w_sat)
            conv = np.maximum(0.0, -divergence(w * u_in, w * v_in, dx_m, dy_m))
            p_conv = p_conv_th + convergence_k * conv
            e_rate = evaporation_rate(w, w_sat, water)
            w = w_adv + dt_seconds * (e_rate - p_ls - p_conv - oro_rate)
            # ���������� ���筨���/�⮪�� (��).
            p_ls_total += dt_seconds * p_ls
            p_conv_total += dt_seconds * p_conv
            p_oro_total += dt_seconds * oro_rate
            e_total += dt_seconds * e_rate
            if checkpoint_every > 0 and step_callback is not None and (_step % checkpoint_every == 0 or _step == steps):
                _state = {"w": w, "p_ls_total": p_ls_total, "p_conv_total": p_conv_total, "p_oro_total": p_oro_total, "e_total": e_total}
                try:
                    step_callback(_step, steps, _state)
                except TypeError:
                    step_callback(_step, steps)

    # Финальный зажим состояния (решение 8 конца [Г]: W ≥ 0 на выходе).
    w = np.clip(w, 0.0, w_max_mm)

    # Шаг 9: нормировка баланса §7.6.9 — E масштабируется до ΣP = ΣE.
    # Ветвление Σ(E·a) = 0 → f = 1, balance_ratio = 0 (решение 6 [Г]):
    # маскирует дисбаланс при ΣP > 0; достижимо только на планете без
    # испарения (лёд/сухой океан).
    sum_p = float((p_ls_total * area).sum()
                  + (p_conv_total * area).sum()
                  + (p_oro_total * area).sum())
    sum_e = float((e_total * area).sum())
    evap_scale = sum_p / sum_e if sum_e > _MASS_TINY else 1.0
    e_total = e_total * evap_scale
    sum_e_scaled = float((e_total * area).sum())
    balance_ratio = (abs(sum_p - sum_e_scaled) / sum_e_scaled
                     if sum_e_scaled > _MASS_TINY else 0.0)

    # Годовые суммы: мм за прогон → мм/год (решение 6 [Г]).
    to_year = YEAR_S / (steps * dt_seconds)
    p_ls_year = p_ls_total * to_year
    p_conv_year = p_conv_total * to_year
    p_oro_year = p_oro_total * to_year
    e_year = e_total * to_year
    precip_year = p_ls_year + p_conv_year + p_oro_year

    # Шаг 8: влажность и облачность по конечному состоянию.
    rh = relative_humidity(w, w_sat)
    clouds = cloudiness(rh)

    if not (np.all(np.isfinite(w)) and np.all(np.isfinite(precip_year))
            and np.all(np.isfinite(e_year)) and np.all(np.isfinite(w_sat))
            and np.all(np.isfinite(q_sat))):
        raise ValueError("результат содержит NaN/inf: проверьте входы")
    return {"w": w, "precip_mm_year": precip_year, "evap_mm_year": e_year,
            "p_ls_mm_year": p_ls_year, "p_conv_mm_year": p_conv_year,
            "p_oro_mm_year": p_oro_year, "evap_scale": evap_scale,
            "balance_ratio": balance_ratio, "w_sat": w_sat, "q_sat": q_sat,
            "e_s": e_s, "rh": rh, "cloudiness": clouds}
