#!/usr/bin/env python3
"""Тесты стадии CLASSIFY (спека Г §7.8).

Проверки §10:
- п.6 (биомы эталона): синтетические профили -> Кёппен и биом
  (жарко-влажный -> Af; жарко-сухой -> BWh; умеренный -> Cfb;
  полярный -> ET/EF);
- п.8 (диапазоны): aridity в u8;
- упаковка кода: старшие 3 бита - группа, младшие 5 - подгруппа;
- сухость по Харгривсу (§7.8.5): PET от Ra стадии INSOLATION;
- сглаживание 3x3 против «рваных границ» (§7.8, лечение);
- детерминизм (§8.1): два прогона дают равные массивы.

Пороги сверены со спекой §7.8 (Peel, Finlayson & McMahon 2007):
P_th = 2·MAT (>= 2/3 зимой) / +28 (>= 2/3 летом) / +14 (иначе);
порядок правил B -> A -> C -> D -> E. Подтипы s/w/f и a/b/c/d,
деление W/S по 0,5·P_th и Am - стандарт Кёппена, в спеке не
детализированы [Г].

Запуск: python tests/test_climate_classify.py
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import numpy as np

# Консоли Windows пишут в cp1251: системные символы в выводе ломаются.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.climate import classify  # noqa: E402

FAILURES = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def profile(t_by_month, p_by_month, p_year, lat_deg):
    """Одноячеечная планета с заданным месячным ходом T и P."""
    t_month = np.asarray(t_by_month, dtype=float).reshape(12, 1, 1)
    p_month = np.asarray(p_by_month, dtype=float).reshape(12, 1, 1)
    sbar = np.full((12, 1, 1), 340.0)
    return classify.classify(
        t_month,
        np.array([[float(p_year)]]),
        np.array([float(lat_deg)]),
        sbar,
        precip_month=p_month,
    )


def even(month_count, total):
    """Равномерное распределение суммы по месяцам."""
    return [total / month_count] * month_count


def main() -> int:
    m = list(range(12))

    # --- 1. Жарко-влажный экватор -> Af, биом TropicalRainForest ---
    res = profile([27.0] * 12, even(12, 2500.0), 2500.0, 5.0)
    code = int(res["koppen"][0, 0])
    check("Af: жарко-влажный -> код Af", classify.koppen_str(code) == "Af",
          f"code={code} str={classify.koppen_str(code)}")
    check("Af: упаковка group<<5|sub", code == (1 << 5) | 1, f"code={code}")
    check("Af: биом TropicalRainForest (id 1)",
          int(res["biome_id"][0, 0]) == 1,
          f"biome={res['biome_id'][0, 0]}")
    arid = int(res["aridity"][0, 0])
    check("Af: сухость низкая (гумидно), aridity > 100", 100 <= arid <= 255,
          f"aridity={arid}")

    # --- 2. Жарко-сухой -> BWh, биом SubtropicalDesert ---
    res = profile([30.0] * 12, even(12, 20.0), 20.0, 20.0)
    code = int(res["koppen"][0, 0])
    check("BWh: жарко-сухой -> код BWh", classify.koppen_str(code) == "BWh",
          f"code={code} str={classify.koppen_str(code)}")
    check("BWh: упаковка", code == (2 << 5) | 4, f"code={code}")
    check("BWh: биом SubtropicalDesert (id 4)",
          int(res["biome_id"][0, 0]) == 4,
          f"biome={res['biome_id'][0, 0]}")
    arid = int(res["aridity"][0, 0])
    check("BWh: сухость экстремальная, aridity < 10", arid < 10, f"aridity={arid}")

    # --- 3. Aw: сухая зима/месяц в поясе A ---
    p_aw = [30.0] + [1470.0 / 11.0] * 11  # сухой месяц 30 мм, сумма 1500
    res = profile([27.0] * 12, p_aw, 1500.0, 5.0)
    code = int(res["koppen"][0, 0])
    check("Aw: сухой месяц < 60 мм и < 100-P/25 -> Aw",
          classify.koppen_str(code) == "Aw",
          f"code={code} str={classify.koppen_str(code)}")

    # --- 4. Умеренный -> Cfb, биом TemperateDeciduousForest ---
    t_cfb = [10.0 + 7.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m]
    res = profile(t_cfb, even(12, 900.0), 900.0, 45.0)
    code = int(res["koppen"][0, 0])
    check("Cfb: умеренный морской -> код Cfb",
          classify.koppen_str(code) == "Cfb",
          f"code={code} str={classify.koppen_str(code)}")
    check("Cfb: упаковка", code == (3 << 5) | 9, f"code={code}")
    check("Cfb: биом TemperateDeciduousForest (id 7)",
          int(res["biome_id"][0, 0]) == 7,
          f"biome={res['biome_id'][0, 0]}")

    # --- 5. Csa: осадки только зимой, сухое жаркое лето ---
    t_csa = [14.0 + 9.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m]
    p_winter = [50.0 if k in (7, 8, 9, 10, 11, 0) else 0.0 for k in m]
    res = profile(t_csa, p_winter, 300.0, 40.0)
    code = int(res["koppen"][0, 0])
    check("Csa: зимние осадки, сухое лето -> Csa",
          classify.koppen_str(code) == "Csa",
          f"code={code} str={classify.koppen_str(code)}")

    # --- 6. Полярный -> ET, биом Tundra ---
    t_et = [0.0 + 4.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m]
    res = profile(t_et, even(12, 150.0), 150.0, 80.0)
    code = int(res["koppen"][0, 0])
    check("ET: T_max in (0, 10) -> ET", classify.koppen_str(code) == "ET",
          f"code={code} str={classify.koppen_str(code)}")
    check("ET: биом Tundra (id 11)", int(res["biome_id"][0, 0]) == 11,
          f"biome={res['biome_id'][0, 0]}")
    arid = int(res["aridity"][0, 0])
    check("ET: сухость в разумном диапазоне", 0 < arid < 100, f"aridity={arid}")

    # --- 7. Полярный морозный -> EF, биом PolarIce ---
    t_ef = [-8.0 + 4.0 * math.cos(2.0 * math.pi * (k - 4) / 12.0) for k in m]
    res = profile(t_ef, even(12, 100.0), 100.0, 85.0)
    code = int(res["koppen"][0, 0])
    check("EF: T_max <= 0 -> EF", classify.koppen_str(code) == "EF",
          f"code={code} str={classify.koppen_str(code)}")
    # Нормированная метрика (T/50 K, P/3000 мм [А владельца]): -8 °C
    # ближе к опорной точке тундры (-4, 150), чем полярного льда (-16, 100).
    check("EF: биом Tundra (id 11) по нормированной метрике",
          int(res["biome_id"][0, 0]) == 11,
          f"biome={res['biome_id'][0, 0]}")

    # --- 8. Порог сухости спеки: зимне-доминантные осадки -> P_th = 2·MAT ---
    # T=10, P=300 всюду зимой (>= 2/3) -> P_th = 20 -> C (не B).
    res_wet = profile([10.0] * 12, p_winter, 300.0, 40.0)
    p_th = float(res_wet["p_th"][0, 0])
    check("Порог сухости: >= 2/3 зимой -> P_th = 2·MAT = 20",
          abs(p_th - 20.0) < 1e-9, f"p_th={p_th}")
    # Летне-доминантные -> P_th = 2·MAT + 28.
    p_summer = [50.0 if k in (2, 3, 4, 5, 6) else 0.0 for k in m]
    res_sum = profile([10.0] * 12, p_summer, 300.0, 40.0)
    p_th_s = float(res_sum["p_th"][0, 0])
    check("Порог сухости: >= 2/3 летом -> P_th = 2·MAT + 28 = 48",
          abs(p_th_s - 48.0) < 1e-9, f"p_th={p_th_s}")

    # --- 9. Биом: равенство расстояний -> меньший biomeId ---
    biomes = [
        {"id": 5, "name": "Later", "points": [(10.0, 1000.0)]},
        {"id": 2, "name": "Earlier", "points": [(10.0, 1000.0)]},
    ]
    t_month = np.full((12, 2, 2), 10.0)
    p_ann = np.full((2, 2), 1000.0)
    sbar = np.full((12, 2, 2), 340.0)
    res_tie = classify.classify(t_month, p_ann, np.array([45.0, -45.0]),
                                sbar, precip_month=np.full((12, 2, 2), 1000.0 / 12),
                                biomes=biomes)
    ids = {int(v) for v in res_tie["biome_id"].ravel()}
    check("Биом: равенство расстояний -> меньший biomeId", ids == {2},
          f"ids={sorted(ids)}")

    # --- 10. Сглаживание 3x3 против рваных границ ---
    ny, nx = 8, 8
    t_month = np.full((12, ny, nx), 27.0)
    p_ann = np.full((ny, nx), 2000.0)
    p_ann[3, 3] = 10.0  # точечный выброс «пустыни»
    p_month = np.stack([p_ann / 12.0] * 12)
    sbar = np.full((12, ny, nx), 340.0)
    res = classify.classify(t_month, p_ann, np.full(ny, 5.0), sbar,
                            precip_month=p_month)
    codes = {classify.koppen_str(int(c)) for c in res["koppen"].ravel()}
    check("Сглаживание 3x3: выброс одной ячейки не рвёт пояс (все Af)",
          codes == {"Af"}, f"codes={sorted(codes)}")

    # --- 11. Детерминизм §8.1 ---
    lat_arr = np.linspace(80.0, -80.0, 6)
    t_grid = np.broadcast_to(np.linspace(30.0, -30.0, 6).reshape(6, 1),
                             (6, 4)).copy()
    a_grid = np.where(lat_arr < 0.0, 0.25, 1.0).reshape(6, 1)
    tm = np.stack([t_grid + a_grid * math.cos(2 * math.pi * (k - 4) / 12)
                   for k in m])
    p_ann = np.broadcast_to((np.linspace(2500, 100, 6))[:, None], (6, 4)).copy()
    pm = np.stack([p_ann / 12.0] * 12)
    sbar = np.full((12, 6, 4), 340.0)
    r1 = classify.classify(tm, p_ann, lat_arr, sbar, precip_month=pm)
    r2 = classify.classify(tm, p_ann, lat_arr, sbar, precip_month=pm)
    det = all(np.array_equal(r1[k], r2[k]) for k in r1)
    check("Детерминизм: два прогона равны", det)

    # --- 12. Диапазоны u8 ---
    ok8 = (r1["koppen"].dtype == np.uint8
           and r1["biome_id"].dtype == np.uint8
           and r1["aridity"].dtype == np.uint8)
    check("Выходные массивы u8", bool(ok8))

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
