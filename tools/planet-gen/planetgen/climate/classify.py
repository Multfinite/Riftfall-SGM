"""Стадия CLASSIFY (спека Г §7.8): Кёппен, биомы, сухость.

Формулы §7.8:

```text
1. Из 12 месячных срезов: T_max, T_min, P_год, доли осадков лета
   и зимы (полушарие - по знаку lat относительно термического
   экватора).
2. Порог сухости (Peel, Finlayson & McMahon 2007):
   P_th = 2·MAT                если >= 2/3 осадков зимой;
   P_th = 2·MAT + 28           если >= 2/3 осадков летом;
   P_th = 2·MAT + 14           иначе.
3. Порядок правил: B (P < P_th) -> A (MAT >= 18) -> C (-3 < T_min < 18)
   -> D (T_min <= -3 и T_max > 10) -> E (T_max < 10). Подтипы -
   по сезонности осадков (s/w/f) и летней температуре (a/b/c/d).
   Код: u8 = (группа << 5) | подгруппа.
4. Биом - ближайшая точка в (T_год, P_год) среди biomes[].points;
   при равенстве расстояний побеждает меньший biomeId.
5. climate.aridity = clamp(100·P / PET, 0, 255), PET по Харгривсу:
   PET = 0,0023·Ra·(T + 17,8)·sqrt(dT), Ra - внеатмосферная
   радиация из стадии INSOLATION.
```

Рваные границы (§7.8): классификация идёт по сглаженным
климатологиям (скользящее среднее 3x3 на торе, `albedo.smooth3x3`).

Решения [Г] (сверх спеки, нужны для полноты Кёппена):

1. В правилах C/D спека пишет «MAT», но §7.8.1 берёт T_max/T_min -
   это T_min (минимум месяца), иначе класс D не выделяется
   (стандарт Кёппена: C: -3 < T_min; D: T_min <= -3).
2. Дырка на T_max == 10 (правила D «> 10» и E «< 10» не покрывают
   равенство): D при T_max >= 10.
3. Подтипы: s: P_dry_лето < P_wet_зима/3; w: P_dry_зима < P_wet_лето/10;
   f: иначе (Peel 2007). Третьи буквы: a: T_max >= 22; b: T_max < 22
   и >= 4 месяцев > 10; c: 0..3 месяца > 10 и T_min > -38; d: T_min <= -38.
4. W/S внутри B: W (desert) при P_ann < 0,5·P_th, иначе S.
5. Am (муссонный A): P_dry >= 100 - P_ann/25 (Peel 2007).
6. Упаковка 5 бит подгруппы не вмещает две буквы (Cfb), поэтому
   комбинации s/w/f x a/b/c/d и W/S x h/k - цельные индексы
   (см. KOPPEN_SUBGROUP_LETTERS); строка восстанавливается
   `koppen_str`.
7. Термический экватор - широта максимума зонально среднего
   годового T; при плоском профиле - 0°.
8. Летние месяцы: cos(2π(m - m0)/12) > 0 (5 месяцев у m0 из
   `surface.MONTH0_NORTH/SOUTH`), зима - остальные 7.
9. Таблица биомов `tables.biomes` задаётся манифестом; встроенный
   дефолт - опорные точки диаграммы Уиттекера (Whittaker 1975).
10. Месячные осадки: если срезы не заданы, годовая сумма
    распределяется по весам e_s(T_month) (Клаузиус-Клапейрон:
    тёплые месяцы влажнее).
11. dT для Харгривса (внутримесячная амплитуда недоступна):
    dT = clamp((T_max - T_min)/3, 2, 20) K - прокси
    континентальности.
12. Дырка T_max=0 (ET/EF): T_max=0 разрешается в EF
    недокументированно; конвенция: ET при t_max>0, EF иначе.
13. Метрика ближайшей точки биома - евклидова по нормированным осям
    T/BIOME_T_SCALE_K и P/BIOME_P_SCALE_MM (решение владельца,
    07.12.2026): сырые К и мм несоизмеримы, без нормировки P доминирует.

Стадия - чистая функция от входов (§8.1).

## Ячеечный режим на полигональной сетке (T05)

Для полигонального меша (`Mesh`) стадия CLASSIFY работает по полям ячеек
`(N,)` (индекс = `cell_id`):

- `monthly_precip_climatology_cells(precip_mm_year, t_month)` — месячные
  осадки `(12, N)` по весам `e_s(T_month)`, аналог растрового варианта;
- `thermal_equator_lat_cells(t_month, lat_deg, areas=None, belts=36)` —
  широта максимума зонального (по широтным поясам `ebalance.belt_index`)
  среднего T; плоский профиль/один пояс → `0°`;
- `classify_cells(t_month, precip_mm_year, lat_deg, sbar_month,
  precip_month=None, biomes=None, *, neighbors=None, areas=None)` —
  правила §7.8 (B → A → C → D → E, подтипы s/w/f и a/b/c/d, W/S по
  0,5·P_th, Am, биомы Уиттекера, аридитет Харгривса) на массивах
  `t_month (12, N)`, `precip_mm_year (N,)`, `lat_deg (N,)`,
  `sbar_month (12, N)`, опционально `precip_month (12, N)`. Сглаживание
  «рваных границ» — по замкнутой окрестности графа `albedo.smooth_cells`,
  если передан `neighbors` (последовательность длины `N`); без `neighbors`
  поля не сглаживаются. `areas (N,)` — веса площадей для термического
  экватора (по умолчанию равные). Выход — тот же словарь, что у растрового
  `classify`: `koppen`, `biome_id`, `aridity` (`uint8`), `t_max`, `t_min`,
  `mat`, `p_ann`, `p_th`, `thermal_equator_lat`; коды/легенды совместимы
  (`koppen_str`, `koppen_legend`, `biome_name`, `biome_legend`);
- `classify_mesh(mesh, t_month, precip_mm_year, sbar_month,
  precip_month=None, biomes=None, *, smooth=True)` — явный mesh-режим:
  широты центров — `sampling.mesh_center_latlon`, соседи — `Cell.neighbors`
  (сглаживание по графу при `smooth=True`), площади — `Cell.area_m2`.
  Геометрия меша и входные поля не изменяются, результат детерминирован.

Растровый `classify` и его сглаживание 3x3 на торе не изменены.
"""

from __future__ import annotations

import math

import numpy as np

from planetgen.climate import albedo, ebalance, moisture, surface

MONTH_COUNT = 12

GROUP_A = 1
GROUP_B = 2
GROUP_C = 3
GROUP_D = 4
GROUP_E = 5

KOPPEN_GROUPS = {"A": GROUP_A, "B": GROUP_B, "C": GROUP_C,
                 "D": GROUP_D, "E": GROUP_E}
GROUP_LETTERS = {v: k for k, v in KOPPEN_GROUPS.items()}

# 5 бит подгруппы: цельные комбинации букв (см. решение [Г] 6).
KOPPEN_SUBGROUP_LETTERS = {
    1: "f", 2: "m", 3: "w",
    4: "Wh", 5: "Wk", 6: "Sh", 7: "Sk",
    8: "fa", 9: "fb", 10: "fc", 11: "fd",
    12: "sa", 13: "sb", 14: "sc", 15: "sd",
    16: "wa", 17: "wb", 18: "wc", 19: "wd",
    20: "T", 21: "F",
}
SUB_F, SUB_M, SUB_W = 1, 2, 3
SUB_WH, SUB_WK, SUB_SH, SUB_SK = 4, 5, 6, 7
SUB_FA, SUB_FB, SUB_FC, SUB_FD = 8, 9, 10, 11
SUB_SA, SUB_SB, SUB_SC, SUB_SD = 12, 13, 14, 15
SUB_WA, SUB_WB, SUB_WC, SUB_WD = 16, 17, 18, 19
SUB_T, SUB_EF = 20, 21

WINTER_SHARE = 2.0 / 3.0     # >= 2/3 осадков зимой/летом (§7.8.2)
DRY_SUMMER_RATIO = 1.0 / 3.0   # s: P_dry_лето < P_wet_зима/3 [Г]
DRY_WINTER_RATIO = 1.0 / 10.0  # w: P_dry_зима < P_wet_лето/10 [Г]
DESERT_SHARE = 0.5             # W при P < 0,5·P_th [Г]
HOT_MONTH_C = 22.0             # a: T_max >= 22 [Г]
WARM_THRESHOLD_C = 10.0        # месяцы > 10 C [Г]
COLD_LIMIT_C = -38.0           # d: T_min <= -38 [Г]
AF_DRIEST_MM = 60.0            # Af: сухой месяц >= 60 мм [Г]
AM_BASE_MM = 100.0             # Am: P_dry >= 100 - P_ann/25 [Г]

HARGREAVES_C = 0.0023          # Харгривс (§7.8.5)
HARGREAVES_OFFSET_C = 17.8
DT_DIVISOR = 3.0               # dT = (T_max - T_min)/3 [Г]
DT_MIN_K, DT_MAX_K = 2.0, 20.0
SOLAR_W_TO_MJ = 86400.0e-6     # Вт/м^2 -> МДж/(м^2·сут)
YEAR_DAYS = 365.25             # [Г], как в moisture.YEAR_S
DAYS_PER_MONTH = YEAR_DAYS / MONTH_COUNT

# Опорные точки диаграммы Уиттекера [Г] (T °C, P мм/год).
# Спека: «ближайшая точка в (T_год, P_год)»; точки выбраны так,
# чтобы сырая евклидова метрика осмысленно разбивала пояс P.
WHITTAKER_BIOMES = [
    {"id": 1, "name": "TropicalRainForest", "points": [(26.0, 2600.0)]},
    {"id": 2, "name": "TropicalSeasonalForest",
     "points": [(24.0, 1600.0), (21.0, 1300.0)]},
    {"id": 3, "name": "Savanna", "points": [(23.0, 700.0), (23.0, 1000.0)]},
    {"id": 4, "name": "SubtropicalDesert", "points": [(29.0, 80.0)]},
    {"id": 5, "name": "WoodlandShrubland",
     "points": [(17.0, 450.0), (17.0, 650.0)]},
    {"id": 6, "name": "TemperateRainForest",
     "points": [(10.0, 2400.0), (16.0, 2000.0)]},
    {"id": 7, "name": "TemperateDeciduousForest",
     "points": [(10.0, 900.0), (10.0, 1300.0)]},
    {"id": 8, "name": "TemperateGrassland",
     "points": [(7.0, 400.0), (7.0, 600.0)]},
    {"id": 9, "name": "BorealForest", "points": [(-2.0, 450.0), (-2.0, 700.0)]},
    {"id": 10, "name": "DesertScrub", "points": [(14.0, 150.0), (8.0, 100.0)]},
    {"id": 11, "name": "Tundra", "points": [(-4.0, 150.0), (-1.0, 250.0)]},
    {"id": 12, "name": "PolarIce", "points": [(-16.0, 100.0)]},
]

_TINY = 1.0e-9
BIOME_T_SCALE_K = 50.0     # нормировка оси T метрики биомов [А владельца]
BIOME_P_SCALE_MM = 3000.0  # нормировка оси P метрики биомов [А владельца]


def koppen_str(code: int) -> str:
    """Код u8 -> строка Кёппена («Cfb», «BWh», «ET»...)."""
    code = int(code) & 0xFF
    group = code >> 5
    sub = code & 0x1F
    if group not in GROUP_LETTERS or sub not in KOPPEN_SUBGROUP_LETTERS:
        return "?"
    letters = KOPPEN_SUBGROUP_LETTERS[sub]
    if len(letters) == 2 and letters[0] in ("W", "S"):
        # B: одна составная подгруппа (Wh/Wk/Sh/Sk)
        return GROUP_LETTERS[group] + letters[0] + letters[1]
    return GROUP_LETTERS[group] + letters


def biome_name(biome_id: int) -> str:
    """Имя биома из встроенной таблицы Уиттекера."""
    for biome in WHITTAKER_BIOMES:
        if biome["id"] == int(biome_id):
            return biome["name"]
    return "?"


def monthly_precip_climatology(precip_mm_year: np.ndarray,
                               t_month: np.ndarray) -> np.ndarray:
    """Месячные осадки [Г]: годовая сумма по весам e_s(T_month)."""
    p = np.asarray(precip_mm_year, dtype=float)
    e_s = np.asarray(moisture.saturation_vapor_pressure(t_month), dtype=float)
    total = e_s.sum(axis=0)
    safe = np.maximum(total, _TINY)
    w = e_s / safe
    w = np.maximum(w, 1.0e-6)
    return w / w.sum(axis=0, keepdims=True) * p[None, :, :]


def thermal_equator_lat(zonal_t: np.ndarray, lat_deg: np.ndarray) -> float:
    """Широта термического экватора [Г]: максимум зонального T.

    Конвенции полушария различаются между стадиями (терм. экватор /
    lat>=0 / lat>0) - зафиксировано [Г]; унификация - решение
    владельца при интеграции CLIMATE-07.
    """
    z = np.asarray(zonal_t, dtype=float)
    lat = np.asarray(lat_deg, dtype=float)
    if z.size == 0:
        return 0.0
    if float(z.max() - z.min()) < 1.0e-9:
        return 0.0
    return float(lat[int(np.argmax(z))])


def _smooth_stack(field: np.ndarray) -> np.ndarray:
    """Сглаживание 3x3 на торе для каждого месяца (§7.8)."""
    f = np.asarray(field, dtype=float)
    return np.stack([albedo.smooth3x3(f[m]) for m in range(f.shape[0])])


def _nearest_biome(t_year: np.ndarray, p_year: np.ndarray,
                   biomes: list[dict]) -> np.ndarray:
    """Ближайшая точка (T, P) [§7.8.4]; ties -> меньший id.

    Оси нормированы (решение 13 [Г]): T/BIOME_T_SCALE_K, P/BIOME_P_SCALE_MM.
    """
    best = np.zeros(np.broadcast(t_year, p_year).shape, dtype=np.uint8)
    best_d = np.full(best.shape, np.inf)
    for biome in sorted(biomes, key=lambda b: int(b["id"])):
        bid = int(biome["id"])
        for t_ref, p_ref in biome["points"]:
            dt = (t_year - float(t_ref)) / BIOME_T_SCALE_K
            dp = (p_year - float(p_ref)) / BIOME_P_SCALE_MM
            d = dt * dt + dp * dp
            closer = d < best_d - _TINY
            best = np.where(closer, bid, best)
            best_d = np.where(closer, d, best_d)
    return best


def classify(t_month: np.ndarray,
             precip_mm_year: np.ndarray,
             lat_deg: np.ndarray,
             sbar_month: np.ndarray,
             precip_month: np.ndarray | None = None,
             biomes: list[dict] | None = None) -> dict:
    """Стадия CLASSIFY (§7.8): коды Кёппен, биомы, сухость.

    Вход: t_month (12,ny,nx) °C; precip_mm_year (ny,nx) мм/год;
    lat_deg (ny,); sbar_month (12,ny,nx) Вт/м^2 (INSOLATION, Ra для
    Харгривса); precip_month (12,ny,nx) мм/мес (иначе [Г]-вывод);
    biomes - таблица `tables.biomes` (иначе встроенный Уиттекер).
    Выход: koppen/biome_id/aridity (u8, ny,nx) + диагностика.
    """
    t_m = np.asarray(t_month, dtype=float)
    p_ann = albedo.smooth3x3(np.asarray(precip_mm_year, dtype=float))
    lat = np.asarray(lat_deg, dtype=float)
    if precip_month is not None:
        p_m = np.asarray(precip_month, dtype=float)
    else:
        p_m = monthly_precip_climatology(np.asarray(precip_mm_year, dtype=float),
                                         t_m)
    t_s = _smooth_stack(t_m)
    p_s = _smooth_stack(p_m)

    mat = t_s.mean(axis=0)
    t_max = t_s.max(axis=0)
    t_min = t_s.min(axis=0)

    # Полушарие относительно термического экватора (§7.8.1)
    zonal = t_s.mean(axis=(0, 2))
    lat_te = thermal_equator_lat(zonal, lat)
    m0 = np.where(lat > lat_te, surface.MONTH0_NORTH, surface.MONTH0_SOUTH)
    months = np.arange(MONTH_COUNT, dtype=float)[:, None, None]
    phase = np.cos(2.0 * math.pi
                   * (months - m0[None, :, None]) / MONTH_COUNT)
    summer_mask = np.broadcast_to(phase > 0.0, t_s.shape)
    winter_mask = ~summer_mask

    # Доли осадков и порог сухости (§7.8.2)
    p_winter = (p_s * winter_mask).sum(axis=0)
    p_summer = (p_s * summer_mask).sum(axis=0)
    safe_p = np.maximum(p_ann, _TINY)
    frac_w = np.where(p_ann > _TINY, p_winter / safe_p, 0.0)
    frac_s = np.where(p_ann > _TINY, p_summer / safe_p, 0.0)
    p_th = np.where(frac_w >= WINTER_SHARE, 2.0 * mat,
                    np.where(frac_s >= WINTER_SHARE, 2.0 * mat + 28.0,
                             2.0 * mat + 14.0))

    # Порядок правил §7.8.3: B -> A -> C -> D -> E
    is_b = p_ann < p_th
    group = np.where(is_b, GROUP_B,
                     np.where(mat >= 18.0, GROUP_A,
                              np.where(t_min > -3.0, GROUP_C,
                                       np.where(t_max >= 10.0, GROUP_D,
                                                GROUP_E)))).astype(np.uint8)
    is_a = group == GROUP_A
    is_c = group == GROUP_C
    is_d = group == GROUP_D
    is_e = group == GROUP_E

    # Сезонность осадков (подтипы, [Г] 3)
    big = 1.0e30
    p_dry = p_s.min(axis=0)
    p_dry_summer = np.where(summer_mask, p_s, big).min(axis=0)
    p_wet_winter = np.where(winter_mask, p_s, -big).max(axis=0)
    p_dry_winter = np.where(winter_mask, p_s, big).min(axis=0)
    p_wet_summer = np.where(summer_mask, p_s, -big).max(axis=0)
    s_cond = p_dry_summer < DRY_SUMMER_RATIO * p_wet_winter
    w_cond = p_dry_winter < DRY_WINTER_RATIO * p_wet_summer
    n_hot = (t_s > WARM_THRESHOLD_C).sum(axis=0)

    third = np.where(t_max >= HOT_MONTH_C, 0,
                     np.where(n_hot >= 4, 1,
                              np.where(t_min > COLD_LIMIT_C, 2, 3)))
    cd_base = np.where(s_cond, SUB_SA, np.where(w_cond, SUB_WA, SUB_FA))
    sub_cd = cd_base + third

    sub = np.select(
        [
            is_a & (p_dry >= AF_DRIEST_MM),
            is_a & (p_dry >= AM_BASE_MM - p_ann / 25.0),
            is_a,
            is_b & (p_ann < DESERT_SHARE * p_th) & (mat >= 18.0),
            is_b & (p_ann < DESERT_SHARE * p_th),
            is_b & (mat >= 18.0),
            is_b,
            is_e & (t_max > 0.0),
            is_e,
        ],
        [SUB_F, SUB_M, SUB_W, SUB_WH, SUB_WK, SUB_SH, SUB_SK, SUB_T, SUB_EF],
        default=sub_cd,
    ).astype(np.int32)
    koppen = (group.astype(np.int32) << 5 | sub).astype(np.uint8)

    # Биом (§7.8.4)
    table = biomes if biomes is not None else WHITTAKER_BIOMES
    biome_id = _nearest_biome(mat, p_ann, table)

    # Сухость по Харгривсу (§7.8.5)
    ra = np.asarray(sbar_month, dtype=float) * SOLAR_W_TO_MJ  # МДж/(м^2·сут)
    dt_h = np.clip((t_max - t_min) / DT_DIVISOR, DT_MIN_K, DT_MAX_K)
    pet_day = (HARGREAVES_C * ra
               * np.clip(t_s + HARGREAVES_OFFSET_C, 0.0, None)
               * np.sqrt(dt_h))
    pet_year = pet_day.sum(axis=0) * DAYS_PER_MONTH
    safe_pet = np.maximum(pet_year, _TINY)
    aridity = np.clip(100.0 * p_ann / safe_pet, 0.0, 255.0).astype(np.uint8)
    aridity = np.where(pet_year <= _TINY, 255, aridity).astype(np.uint8)

    return {"koppen": koppen, "biome_id": biome_id, "aridity": aridity,
            "t_max": t_max, "t_min": t_min, "mat": mat, "p_ann": p_ann,
            "p_th": p_th, "thermal_equator_lat": lat_te}


# ═══════════════════════════════════════════════════════════════════════════
# Ячеечный/mesh-режим (полигональная сетка, T05)
# ═══════════════════════════════════════════════════════════════════════════

__all__ = [
    "MONTH_COUNT", "GROUP_A", "GROUP_B", "GROUP_C", "GROUP_D", "GROUP_E",
    "KOPPEN_GROUPS", "GROUP_LETTERS", "KOPPEN_SUBGROUP_LETTERS",
    "WHITTAKER_BIOMES", "BIOME_T_SCALE_K", "BIOME_P_SCALE_MM",
    "koppen_str", "biome_name", "koppen_legend", "biome_legend",
    "monthly_precip_climatology", "thermal_equator_lat", "classify",
    "monthly_precip_climatology_cells", "thermal_equator_lat_cells",
    "classify_cells", "classify_mesh",
]


def koppen_legend(codes) -> dict:
    """Легенда Кёппена `{str(code): koppen_str(code)}` для использованных кодов.

    Совместима с легендой `planet.climate-points/1` (`polygons.py`):
    ключи — строковые целые коды u8, значения — строки Кёппена.
    """
    arr = np.asarray(codes)
    if arr.size == 0:
        return {}
    if not np.issubdtype(arr.dtype, np.integer):
        raise ValueError(f"codes: ожидаются целые коды, получено {arr.dtype}")
    uniq = sorted({int(c) for c in arr.ravel().tolist()})
    return {str(c): koppen_str(c) for c in uniq}


def biome_legend(biome_ids, biomes: list[dict] | None = None) -> dict:
    """Легенда биомов `{str(id): name}` для использованных id.

    `biomes` — таблица `tables.biomes` (иначе встроенный Уиттекер);
    неизвестный id → `"?"` (как `biome_name`).
    """
    arr = np.asarray(biome_ids)
    if arr.size == 0:
        return {}
    if not np.issubdtype(arr.dtype, np.integer):
        raise ValueError(
            f"biome_ids: ожидаются целые id, получено {arr.dtype}")
    table = biomes if biomes is not None else WHITTAKER_BIOMES
    names = {int(b["id"]): str(b.get("name", "?")) for b in table}
    uniq = sorted({int(v) for v in arr.ravel().tolist()})
    return {str(v): names.get(v, "?") for v in uniq}


def _cell_month_field(value, name: str, n_expected: int | None = None
                      ) -> np.ndarray:
    """Вход `(12, N)` → `float64 (12, N)` с проверками формы/конечности."""
    arr = np.asarray(value, dtype=float)
    if arr.ndim != 2 or arr.shape[0] != MONTH_COUNT:
        raise ValueError(
            f"{name}: ожидается форма ({MONTH_COUNT}, N), получено {arr.shape}")
    if arr.shape[1] == 0:
        raise ValueError(f"{name}: пустой массив ячеек")
    if n_expected is not None and arr.shape[1] != n_expected:
        raise ValueError(
            f"{name}: число ячеек {arr.shape[1]} != {n_expected}")
    if not np.all(np.isfinite(arr)):
        raise ValueError(f"{name}: содержит NaN/inf")
    return arr


def monthly_precip_climatology_cells(precip_mm_year: np.ndarray,
                                     t_month: np.ndarray) -> np.ndarray:
    """Месячные осадки по ячейкам `(12, N)` по весам `e_s(T_month)` [Г].

    Аналог `monthly_precip_climatology` для полей ячеек: годовая сумма
    `precip_mm_year (N,)` распределяется по весам Клаузиуса–Клапейрона
    `moisture.saturation_vapor_pressure(t_month)` с полом веса `1e−6`,
    нормированным на 1 по месяцам для каждой ячейки.
    """
    t = _cell_month_field(t_month, "t_month")
    p = np.asarray(precip_mm_year, dtype=float)
    if p.ndim != 1 or p.shape[0] != t.shape[1]:
        raise ValueError(
            f"precip_mm_year: ожидается форма ({t.shape[1]},), "
            f"получено {p.shape}")
    if not np.all(np.isfinite(p)):
        raise ValueError("precip_mm_year: содержит NaN/inf")
    e_s = np.asarray(moisture.saturation_vapor_pressure(t), dtype=float)
    total = e_s.sum(axis=0)
    safe = np.maximum(total, _TINY)
    w = e_s / safe
    w = np.maximum(w, 1.0e-6)
    out = w / w.sum(axis=0, keepdims=True) * p[None, :]
    if not np.all(np.isfinite(out)):
        raise ValueError("monthly_precip_climatology_cells: результат NaN/inf")
    return out


def thermal_equator_lat_cells(t_month: np.ndarray, lat_deg: np.ndarray,
                              areas: np.ndarray | None = None, *,
                              belts: int = ebalance.DEFAULT_BELTS) -> float:
    """Широта термического экватора по ячейкам: максимум зонального T.

    Ячейки группируются в широтные пояса `ebalance.belt_index` (по
    умолчанию 36 поясов по 5°, центры — `ebalance.belt_centers_deg`,
    север → юг). Для пояса — среднее `T_mat = mean_m(t_month)` с весами
    `areas` (по умолчанию равные). Возвращается широта центра пояса с
    максимумом; ничья → более северный пояс (первый в порядке убывания
    широты, как `np.argmax` в `thermal_equator_lat`). Плоский профиль
    (размах < 1e−9) или менее двух занятых поясов → `0.0`.
    """
    t = _cell_month_field(t_month, "t_month")
    n = t.shape[1]
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != (n,):
        raise ValueError(
            f"lat_deg: ожидается форма ({n},), получено {lat.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    if areas is None:
        w = np.ones(n, dtype=float)
    else:
        w = np.asarray(areas, dtype=float)
        if w.shape != (n,):
            raise ValueError(
                f"areas: ожидается форма ({n},), получено {w.shape}")
        if not np.all(np.isfinite(w)):
            raise ValueError("areas: содержит NaN/inf")
        if float(w.min()) <= 0.0:
            raise ValueError("areas: площади должны быть > 0")
    mat = t.mean(axis=0)
    idx = ebalance.belt_index(lat, belts)
    centers = ebalance.belt_centers_deg(belts)
    b = int(len(centers))
    num = np.bincount(idx, weights=mat * w, minlength=b)
    den = np.bincount(idx, weights=w, minlength=b)
    active = den > 0.0
    if int(active.sum()) <= 1:
        return 0.0
    z = np.where(active, num / np.where(active, den, 1.0), -np.inf)
    vals = z[active]
    if float(vals.max() - vals.min()) < 1.0e-9:
        return 0.0
    return float(centers[int(np.argmax(z))])


def _smooth_cells_stack(field: np.ndarray,
                        neighbors: np.ndarray | list) -> np.ndarray:
    """Сглаживание `(12, N)` по графу для каждого месяца."""
    return np.stack([albedo.smooth_cells(field[m], neighbors)
                     for m in range(field.shape[0])])


def classify_cells(t_month: np.ndarray,
                   precip_mm_year: np.ndarray,
                   lat_deg: np.ndarray,
                   sbar_month: np.ndarray,
                   precip_month: np.ndarray | None = None,
                   biomes: list[dict] | None = None, *,
                   neighbors: np.ndarray | list | None = None,
                   areas: np.ndarray | None = None) -> dict:
    """Стадия CLASSIFY по ячейкам полигональной сетки (§7.8, T05).

    Вход:
    - `t_month (12, N)` — месячные температуры, °C;
    - `precip_mm_year (N,)` — годовая сумма осадков, мм/год;
    - `lat_deg (N,)` — широты центров ячеек, градусы `[−90, 90]`;
    - `sbar_month (12, N)` — внеатмосферная радиация Ra, Вт/м² (INSOLATION);
    - `precip_month (12, N)` — месячные осадки, мм/мес (иначе вывод по
      `monthly_precip_climatology_cells`);
    - `biomes` — таблица `tables.biomes` (иначе встроенный Уиттекер);
    - `neighbors` — граф соседей (последовательность длины `N`); если задан,
      T и осадки сглаживаются по замкнутой окрестности графа
      (`albedo.smooth_cells`) — аналог сглаживания 3x3 растрового пути;
    - `areas (N,)` — площади ячеек для весов термического экватора
      (по умолчанию равные).

    Выход — словарь как у растрового `classify`: `koppen`, `biome_id`,
    `aridity` (`uint8 (N,)`), `t_max`, `t_min`, `mat`, `p_ann`, `p_th`
    (`float64 (N,)`), `thermal_equator_lat` (`float`). Правила, подтипы,
    пороги и упаковка кода — те же константы, что в растровом `classify`.
    """
    raw_t = _cell_month_field(t_month, "t_month")
    n = raw_t.shape[1]
    raw_p_ann = np.asarray(precip_mm_year, dtype=float)
    if raw_p_ann.shape != (n,):
        raise ValueError(
            f"precip_mm_year: ожидается форма ({n},), получено {raw_p_ann.shape}")
    if not np.all(np.isfinite(raw_p_ann)):
        raise ValueError("precip_mm_year: содержит NaN/inf")
    lat = np.asarray(lat_deg, dtype=float)
    if lat.shape != (n,):
        raise ValueError(f"lat_deg: ожидается форма ({n},), получено {lat.shape}")
    if not np.all(np.isfinite(lat)):
        raise ValueError("lat_deg: содержит NaN/inf")
    if float(lat.min()) < -90.0 or float(lat.max()) > 90.0:
        raise ValueError(f"lat_deg: широты вне [-90, 90]: "
                         f"[{float(lat.min())}, {float(lat.max())}]")
    raw_sbar = _cell_month_field(sbar_month, "sbar_month", n_expected=n)
    if precip_month is not None:
        raw_p_m = _cell_month_field(precip_month, "precip_month",
                                    n_expected=n)
    else:
        raw_p_m = None
    if neighbors is not None:
        # ранняя проверка графа (ошибки neighbors → ValueError до расчёта)
        albedo.smooth_cells(raw_p_ann, neighbors)

    # Сглаживание по графу (аналог §7.8 «3x3 на торе»); без neighbors — нет.
    if neighbors is not None:
        p_ann = albedo.smooth_cells(raw_p_ann, neighbors)
        t_s = _smooth_cells_stack(raw_t, neighbors)
    else:
        p_ann = raw_p_ann
        t_s = raw_t
    if raw_p_m is not None:
        p_m = raw_p_m
    else:
        p_m = monthly_precip_climatology_cells(raw_p_ann, raw_t)
    p_s = (_smooth_cells_stack(p_m, neighbors)
           if neighbors is not None else p_m)

    mat = t_s.mean(axis=0)
    t_max = t_s.max(axis=0)
    t_min = t_s.min(axis=0)

    # Полушарие относительно термического экватора (§7.8.1)
    lat_te = thermal_equator_lat_cells(t_s, lat, areas)
    m0 = np.where(lat > lat_te, surface.MONTH0_NORTH, surface.MONTH0_SOUTH)
    months = np.arange(MONTH_COUNT, dtype=float)[:, None]
    phase = np.cos(2.0 * math.pi * (months - m0[None, :]) / MONTH_COUNT)
    summer_mask = phase > 0.0
    winter_mask = ~summer_mask

    # Доли осадков и порог сухости (§7.8.2)
    p_winter = (p_s * winter_mask).sum(axis=0)
    p_summer = (p_s * summer_mask).sum(axis=0)
    safe_p = np.maximum(p_ann, _TINY)
    frac_w = np.where(p_ann > _TINY, p_winter / safe_p, 0.0)
    frac_s = np.where(p_ann > _TINY, p_summer / safe_p, 0.0)
    p_th = np.where(frac_w >= WINTER_SHARE, 2.0 * mat,
                    np.where(frac_s >= WINTER_SHARE, 2.0 * mat + 28.0,
                             2.0 * mat + 14.0))

    # Порядок правил §7.8.3: B -> A -> C -> D -> E
    is_b = p_ann < p_th
    group = np.where(is_b, GROUP_B,
                     np.where(mat >= 18.0, GROUP_A,
                              np.where(t_min > -3.0, GROUP_C,
                                       np.where(t_max >= 10.0, GROUP_D,
                                                GROUP_E)))).astype(np.uint8)
    is_a = group == GROUP_A
    is_e = group == GROUP_E

    # Сезонность осадков (подтипы, [Г] 3)
    big = 1.0e30
    p_dry = p_s.min(axis=0)
    p_dry_summer = np.where(summer_mask, p_s, big).min(axis=0)
    p_wet_winter = np.where(winter_mask, p_s, -big).max(axis=0)
    p_dry_winter = np.where(winter_mask, p_s, big).min(axis=0)
    p_wet_summer = np.where(summer_mask, p_s, -big).max(axis=0)
    s_cond = p_dry_summer < DRY_SUMMER_RATIO * p_wet_winter
    w_cond = p_dry_winter < DRY_WINTER_RATIO * p_wet_summer
    n_hot = (t_s > WARM_THRESHOLD_C).sum(axis=0)

    third = np.where(t_max >= HOT_MONTH_C, 0,
                     np.where(n_hot >= 4, 1,
                              np.where(t_min > COLD_LIMIT_C, 2, 3)))
    cd_base = np.where(s_cond, SUB_SA, np.where(w_cond, SUB_WA, SUB_FA))
    sub_cd = cd_base + third

    sub = np.select(
        [
            is_a & (p_dry >= AF_DRIEST_MM),
            is_a & (p_dry >= AM_BASE_MM - p_ann / 25.0),
            is_a,
            is_b & (p_ann < DESERT_SHARE * p_th) & (mat >= 18.0),
            is_b & (p_ann < DESERT_SHARE * p_th),
            is_b & (mat >= 18.0),
            is_b,
            is_e & (t_max > 0.0),
            is_e,
        ],
        [SUB_F, SUB_M, SUB_W, SUB_WH, SUB_WK, SUB_SH, SUB_SK, SUB_T, SUB_EF],
        default=sub_cd,
    ).astype(np.int32)
    koppen = (group.astype(np.int32) << 5 | sub).astype(np.uint8)

    # Биом (§7.8.4)
    table = biomes if biomes is not None else WHITTAKER_BIOMES
    biome_id = _nearest_biome(mat, p_ann, table)

    # Сухость по Харгривсу (§7.8.5)
    ra = raw_sbar * SOLAR_W_TO_MJ  # МДж/(м^2·сут)
    dt_h = np.clip((t_max - t_min) / DT_DIVISOR, DT_MIN_K, DT_MAX_K)
    pet_day = (HARGREAVES_C * ra
               * np.clip(t_s + HARGREAVES_OFFSET_C, 0.0, None)
               * np.sqrt(dt_h))
    pet_year = pet_day.sum(axis=0) * DAYS_PER_MONTH
    safe_pet = np.maximum(pet_year, _TINY)
    aridity = np.clip(100.0 * p_ann / safe_pet, 0.0, 255.0).astype(np.uint8)
    aridity = np.where(pet_year <= _TINY, 255, aridity).astype(np.uint8)

    return {"koppen": koppen, "biome_id": biome_id, "aridity": aridity,
            "t_max": t_max, "t_min": t_min, "mat": mat, "p_ann": p_ann,
            "p_th": p_th, "thermal_equator_lat": lat_te}


def classify_mesh(mesh, t_month: np.ndarray, precip_mm_year: np.ndarray,
                  sbar_month: np.ndarray,
                  precip_month: np.ndarray | None = None,
                  biomes: list[dict] | None = None, *,
                  smooth: bool = True) -> dict:
    """Явный mesh-режим CLASSIFY: поля по ячейкам `Mesh` → коды/биомы/сухость.

    Широты центров читаются `sampling.mesh_center_latlon` (проверка
    `Cell.id == i`, диапазон широт); при `smooth=True` (по умолчанию,
    аналог сглаживания растрового конвейера) поля сглаживаются по графу
    `Cell.neighbors`; площади `Cell.area_m2` — веса термического экватора.
    Геометрия меша и входные поля не изменяются, результат детерминирован.
    """
    cells = getattr(mesh, "cells", None)
    if cells is None:
        raise ValueError("mesh: отсутствует атрибут cells")
    n = len(cells)
    if n == 0:
        raise ValueError("mesh: список ячеек пуст")
    from .sampling import mesh_center_latlon
    lat, _lon = mesh_center_latlon(mesh)
    neighbors = None
    if smooth:
        neighbors = []
        for i, cell in enumerate(cells):
            row = list(cell.neighbors)
            neighbors.append(row)
    areas = np.empty(n, dtype=float)
    for i, cell in enumerate(cells):
        try:
            a = float(cell.area_m2)
        except (TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"mesh.cells[{i}].area_m2 некорректна") from exc
        if not math.isfinite(a) or a <= 0.0:
            raise ValueError(
                f"mesh.cells[{i}].area_m2={a}: ожидается конечное > 0")
        areas[i] = a
    return classify_cells(
        t_month, precip_mm_year, lat, sbar_month,
        precip_month=precip_month, biomes=biomes,
        neighbors=neighbors, areas=areas,
    )
