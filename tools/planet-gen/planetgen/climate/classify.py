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
"""

from __future__ import annotations

import math

import numpy as np

from planetgen.climate import albedo, moisture, surface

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
