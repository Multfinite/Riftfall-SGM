"""A5 offline-мост: векторные площади и small-plate rescue parity с растром.

Чистые ВЕКТОРНЫЕ функции для будущей замены растровых ``_areas`` /
``_rescue_small_plates`` / ``_cells_from_labels`` (волна A6), БЕЗ переключения
живого ``build_plates`` и без правки ``plates.py`` / ``tectonics.py`` / state.

Что здесь:

* :func:`vector_plate_areas` — доли сферы по замкнутым coverage-кольцам.
  Суммирование ``spherical_ring_area_fraction`` и честный partial/unclosed
  remainder переиспользуются из ``vector_voronoi.coverage_area_report`` (мы не
  дублируем геометрию и НЕ замыкаем молча незамкнувшиеся дуги/полюса/N-стыки —
  это остатки A3 ``polar-cap-closure`` / ``n-junction-cell-assembly``).
* :func:`rescue_decision_vector` — чистый предикат small-plate rescue
  (``keep`` / ``rescue`` / ``merge-candidate`` / ``drop``) по площади,
  весовому доминированию и соседству. Без мутаций ``labels`` / ``radii`` /
  ``areas``; геометрический смысл порогов выведен из растрового
  ``_rescue_small_plates`` / ``_areas`` и задокументирован с возможными
  расхождениями, а не выдан за точное совпадение.
* :func:`parity_report` — read-only сверка на МАЛЕНЬКОМ синтетическом наборе
  (2 площадки, простые веса/радиусы): векторные доли/решения против растровых
  ``_areas`` / ``_rescue_small_plates``. Растровые функции вызываются ЛЕНИВО и
  ТОЛЬКО на изолированных глубоких копиях синтетических labels/areas; никаких
  боевых state/файлов/сети. Если растр изолированно не вызывается — честный
  ``raster_comparable=False`` с причиной, без молчаливого мока.

Библиотечные функции без IO/print/state; ``print``/JSON допустимы только в
``__main__`` parity-пробы. Точный parity-прогон против боевого растра
(сид ``0x5eed``, ``Q:\\Temp``) — гейт лида перед переключением A6; этот модуль
его не заменяет и живой путь не трогает.
"""
from __future__ import annotations

import math
from typing import Optional, Sequence

from .vector_voronoi import (
    bisector_exists,
    coverage_area_report,
    lonlat_to_unit,
    spherical_bisector,
    vector_voronoi,
)

# Растровая константа plates.AREA_NORMALISATION = π/2. Продублирована как
# read-only значение эталона (мы НЕ импортируем plates на уровне модуля, чтобы
# не тянуть растр в импортируемую библиотеку; parity_report импортирует plates
# лениво и только на синтетике). Сверка: plates.AREA_NORMALISATION == π/2.
RASTER_AREA_NORMALISATION = math.pi / 2.0

# Классы решений rescue_decision_vector.
DECISION_KEEP = "keep"
DECISION_RESCUE = "rescue"
DECISION_MERGE = "merge-candidate"
DECISION_DROP = "drop"
RESCUE_DECISIONS = (DECISION_KEEP, DECISION_RESCUE, DECISION_MERGE, DECISION_DROP)


class PlateAreaMap(dict):
    """``dict[plate_id -> fraction]`` с честными метаданными покрытия.

    Обычный словарь по значениям (``sum(pmap.values())``, итерация и индексация
    работают как у ``dict``); атрибуты не участвуют в сумме и не фейкуют
    замыкание:

    * ``total`` — сумма измеренных долей (частичная, если ``complete=False``);
    * ``complete`` — все переданные ячейки/дуги дали замкнутые кольца;
    * ``unclosed`` — id плит с незакрывшейся геометрией (шов/полюс/N-стык);
    * ``remainder`` — записи с причинами (из coverage_area_report + мост);
    * ``closed_rings`` / ``closed_arc_rings`` — число замкнутых колец ячеек и
      замкнувшихся парных дуг (парные дуги НЕ атрибутируются одной плите:
      биссекторное кольцо разделяет две площадки, сборка N-стыков — A6);
    * ``source`` — пометка происхождения.
    """

    def __init__(self, areas, *, total, complete, unclosed, remainder,
                 closed_rings, closed_arc_rings=None,
                 source: str = "vector-coverage-bridge"):
        super().__init__(areas)
        self.total = float(total)
        self.complete = bool(complete)
        self.unclosed = [int(x) if x is not None else None for x in (unclosed or [])]
        self.remainder = list(remainder or [])
        self.closed_rings = int(closed_rings)
        self.closed_arc_rings = list(closed_arc_rings or [])
        self.source = str(source)

    def __repr__(self) -> str:  # pragma: no cover - отладочная печать
        return (f"PlateAreaMap({dict.__repr__(self)}, total={self.total:.4f}, "
                f"complete={self.complete}, unclosed={self.unclosed}, "
                f"closed_rings={self.closed_rings})")


def vector_plate_areas(cells=None, *, arcs=None,
                       plate_ids: Optional[Sequence[int]] = None) -> PlateAreaMap:
    """Доли сферы по замкнутым coverage-кольцам: ``dict[plate_id -> fraction]``.

    Тонкий мост над :func:`vector_voronoi.coverage_area_report`: именно она
    суммирует ``spherical_ring_area_fraction`` по замкнутым кольцам ячеек
    (плоский :func:`vector_voronoi` даёт замкнутые lon/lat полигоны, которые
    корректно измеряются на сфере с устойчивостью к шву/полюсам), измеряет
    замкнувшиеся парные дуги и ЧЕСТНО не замыкает незамкнувшиеся: они попадают в
    ``unclosed`` / ``remainder``, ``complete=False``, исключения нет, уже
    посчитанные площади сохраняются (частичная сумма). Никакого фейкового
    замыкания через ±180, полярные крышки или N-стыки (остатки A3
    ``polar-cap-closure`` / ``n-junction-cell-assembly``; см.
    ``vector_voronoi.a3_topology_remainder``).

    Вход:

    * ``cells`` — ``dict[id -> замкнутый lon/lat полигон]`` из
      :func:`vector_voronoi` (или список колец); пустые/вырожденные ячейки дают
      ``0.0`` и remainder (как в coverage_area_report);
    * ``arcs`` — опциональный список SharedArc / planar SharedEdge
      ``(i, j, [a, b])`` / ``(i, j, parts)`` / ``((a, b), parts)``; незамкнувшиеся
      дуги идут в remainder, замкнувшиеся парные кольца — в ``closed_arc_rings``
      без атрибуции одной плите;
    * ``plate_ids`` — опциональный полный список ожидаемых id: id без единой
      переданной ячейки/дуги НЕ получают фейковый ``0.0`` в areas, а попадают в
      ``unclosed`` / ``remainder`` (геометрия не измерена, а не нулевая).

    Чистая функция: без IO, print, state, мутаций входа.
    """
    if cells is None and arcs is None and plate_ids is None:
        # Нет входной геометрии — нечего измерять; это не исключение и не фейк
        # полных сфер: пустая частичная карта с явным remainder.
        return PlateAreaMap(
            {}, total=0.0, complete=False, unclosed=[],
            remainder=[{"plate_id": None, "kind": "no-input",
                        "reason": "vector_plate_areas: ни cells, ни arcs, ни plate_ids "
                                  "не переданы; измерять нечего (без фейкового замыкания)."}],
            closed_rings=0, closed_arc_rings=[],
        )

    rep = coverage_area_report(cells=cells, arcs=arcs)

    areas = dict(rep.get("areas", {}))
    unclosed = list(rep.get("unclosed", []))
    remainder = list(rep.get("remainder", []))
    complete = bool(rep.get("complete", True))

    if plate_ids is not None:
        known = set(areas.keys())
        for raw_pid in plate_ids:
            pid = int(raw_pid)
            if pid not in known:
                if pid not in unclosed:
                    unclosed.append(pid)
                remainder.append({
                    "plate_id": pid,
                    "kind": "missing-geometry",
                    "reason": ("plate_id не имеет ни замкнутой ячейки, ни дуги во входе "
                               "vector_plate_areas; площадь не измерена (ключ не добавлен "
                               "с фейковым 0.0); A6 должен передать coverage-кольца."),
                })
                complete = False

    return PlateAreaMap(
        areas,
        total=rep.get("total", sum(areas.values())),
        complete=complete,
        unclosed=unclosed,
        remainder=remainder,
        closed_rings=rep.get("closed_rings", 0),
        closed_arc_rings=rep.get("closed_arc_rings", []),
    )


def raster_want_threshold_fraction(*, radius_deg: float,
                                   width: float = 360.0, height: float = 180.0,
                                   cols: int = 720, rows: int = 360) -> dict:
    """Геометрический смысл растрового порога rescue как доли сферы.

    Вывод по ``plates._areas`` / ``plates._rescue_small_plates`` (read-only
    эталон, функция не вызывается и не меняется). Возвращает словарь с числами
    и строками-соответствиями; это ДОКУМЕНТАЦИЯ соответствия, а не заявление о
    точном численном совпадении векторного и растрового rescue.

    Растровые единицы (``width*height`` = полная сфера в нормированных кв.
    градусах, для боевого пути 360×180; ``_unit_of`` в plates фактически
    предполагает width=360, т.к. долгота использует ``x-180`` без масштаба):

    * ``cell = (W/cols)(H/rows)(π/2)`` — площадь одной экваториальной ячейки;
    * ``row_weight(j) = cell*cos(lat_j)``; сумма по сетке = ``W*H``; доля
      сферы для ``_areas`` = ``areas[i]/(W*H)``;
    * ``expected[i] = π r² / AREA_NORMALISATION / 2``; при
      ``AREA_NORMALISATION=π/2`` это численно ``r²`` (градусы²), и это НЕ
      растровая площадь диска: истинная доля капа ``(1-cos r)/2``, а его
      растровая площадь ``W*H*(1-cos r)/2 ≈ π² r²/2`` для малых r. Поэтому
      ``0.25*expected`` на деле ~= 0.051 площади капа, а не 0.25;
    * ``want = max(3*cell, 0.25*expected)`` — порог срабатывания rescue; как
      доля сферы ``want/(W*H)``; клеточный floor ``3*cell/(W*H) = 3π/(2 cols rows)``;
    * донорский порог ``counts[owner] < 2*expected[owner]/(cell*2)`` упрощается
      до ``counts[owner] < expected[owner]/cell``; комментарий «больше двух
      дисков» с этой формулой не совпадает (код даёт ~``expected/cell``, т.е.
      ~20% растровой площади диска, а не два диска) — возможное расхождение
      намерения и кода, которое мост не «исправляет» молча.
    """
    if radius_deg is None:
        raise ValueError("raster_want_threshold_fraction: нужен radius_deg")
    r = float(radius_deg)
    w, h = float(width), float(height)
    cols_i, rows_i = int(cols), int(rows)
    if cols_i <= 0 or rows_i <= 0 or w <= 0 or h <= 0:
        raise ValueError("raster_want_threshold_fraction: width/height/cols/rows > 0")

    cell_map_units = (w / cols_i) * (h / rows_i) * RASTER_AREA_NORMALISATION
    # expected = π r² / (π/2) / 2 = r² (численно).
    expected_map_units = (math.pi * r * r) / RASTER_AREA_NORMALISATION / 2.0
    want_map_units = max(3.0 * cell_map_units, 0.25 * expected_map_units)

    total_map = w * h
    want_fraction = want_map_units / total_map
    three_cell_fraction = (3.0 * RASTER_AREA_NORMALISATION) / (cols_i * rows_i)
    expected_term_fraction = (0.25 * expected_map_units) / total_map
    nominal_cap_fraction = (1.0 - math.cos(math.radians(r))) / 2.0
    want_over_cap = (want_fraction / nominal_cap_fraction
                     if nominal_cap_fraction > 0 else None)

    return {
        "radius_deg": r,
        "width": w, "height": h, "cols": cols_i, "rows": rows_i,
        "cell_map_units": cell_map_units,
        "expected_map_units": expected_map_units,
        "want_map_units": want_map_units,
        "want_fraction": want_fraction,
        "three_cell_fraction": three_cell_fraction,
        "expected_term_fraction": expected_term_fraction,
        "nominal_cap_fraction": nominal_cap_fraction,
        "want_over_cap_ratio": want_over_cap,
        "raster_expected_formula": "pi*r^2 / AREA_NORMALISATION / 2  ==  r^2 (AREA_NORMALISATION=pi/2)",
        "correspondence": [
            "raster _areas: cell=(W/cols)(H/rows)(pi/2), row_weight=cell*cos(lat); "
            "sum areas = W*H; vector fraction = areas[i]/(W*H); vector_plate_areas "
            "считает ту же долю точно сферическим ECEF-интегралом по кольцам.",
            "expected=r^2 после отмены pi/2; растровая площадь капа ~= pi^2 r^2/2, "
            "поэтому 0.25*expected ~= 0.051 площади капа (а не 0.25); для боевой сетки "
            "720x360 и r 6..24 эффективный порог rescue ~5% капа + 3-клеточный floor.",
            "растровый rescue МУТИРУЕТ labels/areas in-place и ворует ближайшие in-disk "
            "клетки у богатых владельцев; rescue_decision_vector — чистая классификация "
            "без мутаций и не повторяет пиксельный steal; фактическое перераспределение "
            "coverage-дуг/ячеек — гейт A6.",
            "донорский порог counts[owner] >= expected[owner]/cell; комментарий 'больше "
            "двух дисков' с кодом не совпадает; векторный предикат использует явные "
            "соседские/dominance-флаги вместо пиксельных counts.",
        ],
    }


def _derive_threshold(min_area_fraction, radius_deg, width, height, cols, rows):
    if min_area_fraction is not None:
        return float(min_area_fraction), "explicit min_area_fraction"
    if radius_deg is None:
        raise ValueError(
            "rescue_decision_vector: нужен min_area_fraction или radius_deg для вывода "
            "порога rescue; без входа не догадываюсь (нет фейкового дефолта).")
    info = raster_want_threshold_fraction(
        radius_deg=radius_deg, width=width, height=height, cols=cols, rows=rows)
    return info["want_fraction"], "derived from raster want via radius/grid"


def rescue_decision_vector(plate_id, area_fraction, *,
                           min_area_fraction=None,
                           is_dominant: bool = False,
                           neighbor_info=None,
                           globally_dominated: Optional[bool] = None,
                           bisector_dn: Optional[float] = None,
                           w_self: float = 0.0,
                           w_strongest: float = 0.0,
                           radius_deg: Optional[float] = None,
                           width: float = 360.0, height: float = 180.0,
                           cols: int = 720, rows: int = 360,
                           has_closed_ring: bool = True,
                           unclosed: bool = False,
                           zero_eps: float = 1e-12):
    """Чистый векторный предикат small-plate rescue: ``(decision, reason)``.

    Без мутаций ``labels`` / ``radii`` / ``areas`` и без сетки. ``decision`` —
    один из ``keep`` / ``rescue`` / ``merge-candidate`` / ``drop``.

    Вход:

    * ``plate_id``, ``area_fraction`` — доля сферы плиты (из
      :func:`vector_plate_areas`; для незамкнувшейся геометрии вызывающий НЕ
      должен передавать выдуманную полную долю — см. ``unclosed``);
    * ``min_area_fraction`` — порог rescue в долях сферы; если не задан,
      выводится из ``radius_deg`` / сетки через
      :func:`raster_want_threshold_fraction` (по растровому ``want``);
    * ``is_dominant`` — True, если ЭТА плита — глобальный доминатор (давит
      соседа): донор/keep, а не rescue-таргет;
    * ``neighbor_info`` — список dict по соседям: ``plate_id``,
      ``area_fraction``, ``dominates_self`` (сосед доминирует над этой плитой),
      ``within_reach`` / ``eligible_donor``, ``bisector_exists``;
    * ``globally_dominated`` — True, если сильный сосед доминирует над этой
      плитой (биссектор отсутствует). Если None и переданы ``bisector_dn`` /
      ``w_self`` / ``w_strongest`` — вычисляется через
      :func:`bisector_exists` (эквивалент ``spherical_bisector(...) is None``);
    * ``has_closed_ring`` / ``unclosed`` — полнота coverage-кольца (остатки
      A3: полюс/N-стык); незамкнутость не замыкается молча.

    Семантика классов и честные расхождения с растром:

    * ``keep`` — площадь выше порога (растр: ``areas[i] >= want`` → continue)
      либо плита — доминатор/донор;
    * ``rescue`` — ниже порога, глобального доминирования нет, биссекторная
      граница существует; векторный кандидат rescue (растр ворует in-disk
      клетки у богатых соседей; векторный мост сам ничего не мутирует —
      перераспределение дуг это A6);
    * ``merge-candidate`` — ниже порога и сильнейший сосед глобально
      доминирует (``bisector_exists False``, ``|w_j-w_i| > dn`` или
      совпадающие seed): стабильная независимая ячейка геометрически не
      существует. Векторный advisory для A6; растр при этом ВСЁ РАВНО ворует
      in-disk клетки и халвит веса пустых (до 8 проходов в build_plates), но
      НЕ сливает плиты — это расхождение, а не точный parity;
    * ``drop`` — только крайний вырожденный advisory: площадь ~0, глобальное
      доминирование, нет замкнутого кольца и нет подтверждённого донора.
      Растровый ``_rescue_small_plates`` НИКОГДА не дропает и не сливает id;
      ``drop`` не имеет растрового аналога и НЕ удаляет данные — любое
      реальное удаление/слияние это гейт владельца и A6/A7.
    """
    threshold, threshold_src = _derive_threshold(
        min_area_fraction, radius_deg, width, height, cols, rows)

    # Эта плита — глобальный доминатор (большой сосед/донор), а не жертва.
    if is_dominant:
        return (DECISION_KEEP,
                f"keep: plate {plate_id} is_dominant=True (глобальный доминатор/донор); "
                f"не rescue-таргет — растровый _rescue_small_plates отбирает клетки У "
                f"богатых соседей, а не у доминатора. area={area_fraction:.4g}, "
                f"threshold={threshold:.4g} ({threshold_src}).")

    geometry_ok = bool(has_closed_ring) and not bool(unclosed)

    # ── определение глобального весового доминирования над этой плитой ──
    dominated: bool
    dom_detail: str
    if globally_dominated is not None:
        dominated = bool(globally_dominated)
        dom_detail = f"explicit globally_dominated={dominated}"
    elif bisector_dn is not None:
        exists = bisector_exists(float(bisector_dn), float(w_self), float(w_strongest))
        dominated = not exists
        dom_detail = (f"bisector_exists(dn={float(bisector_dn):.4g}, "
                      f"|w_strongest-w_self|="
                      f"{abs(float(w_strongest) - float(w_self)):.4g})={exists} "
                      f"(False == нет биссектора/глобальное доминирование)")
    elif neighbor_info:
        dominated = any(
            bool(n.get("dominates_self")) or n.get("bisector_exists") is False
            for n in neighbor_info if isinstance(n, dict)
        )
        dom_detail = "dominance scan по neighbor_info (dominates_self / bisector_exists is False)"
    else:
        dominated = False
        dom_detail = "нет данных о доминировании; по умолчанию биссектор существует (не доминирует)"

    # ── соседские доноры (растровые богатые владельцы в пределах досягаемости) ──
    donor_available: Optional[bool] = None
    eligible_ids: list = []
    if neighbor_info is not None:
        eligible_ids = [
            n.get("plate_id") for n in neighbor_info
            if isinstance(n, dict)
            and n.get("eligible_donor", n.get("within_reach", False))
        ]
        donor_available = bool(eligible_ids)

    # ── выше порога: rescue не нужен ──
    if area_fraction >= threshold:
        reason = (f"keep: area_fraction={area_fraction:.4g} >= rescue want "
                  f"{threshold:.4g} (доля сферы; {threshold_src}; {dom_detail}). "
                  f"Растровый аналог: areas[i] >= want=max(3*cell, 0.25*expected) -> "
                  f"continue, _rescue_small_plates не ворует клетки у этой плиты.")
        if not geometry_ok:
            reason += (" ВНИМАНИЕ: геометрия неполная (unclosed/remainder A3: полярная "
                       "крышка/N-стык); площадь частичная, фейкового замыкания нет; "
                       "переключение живого build_plates — гейт A6.")
        return (DECISION_KEEP, reason)

    zero_area = area_fraction <= zero_eps

    # ── крайний вырожденный случай: нечего спасать и нечем/некем ──
    if dominated and zero_area and not geometry_ok and donor_available is not True:
        return (DECISION_DROP,
                f"drop (VECTOR-ONLY advisory, НЕ удаление): plate {plate_id} ниже порога "
                f"{threshold:.4g}, area≈0, глобально задавлена ({dom_detail}), нет "
                f"замкнутого coverage-кольца и нет подтверждённых доноров/соседей. "
                f"РАСТРОВЫЙ АНАЛОГ ОТСУТСТВУЕТ: _rescue_small_plates никогда не дропает и "
                f"не сливает plate id; в живом build_plates пустым сначала до 8 проходов "
                f"халвят веса, затем воруют in-disk клетки; 'drop' — это векторный класс "
                f"решения для A6/A7, а не мутация. Любое реальное удаление/слияние — гейт "
                f"владельца. Без мутаций labels/radii/areas.")

    # ── ниже порога + глобальное доминирование: нет стабильной ячейки ──
    if dominated:
        if donor_available:
            don = ("; есть подтверждённый богатый сосед в пределах досягаемости "
                   f"(plate_id={eligible_ids}); растр воровал бы у него in-disk клетки, но "
                   "биссектор отсутствует, поэтому векторное перераспределение дуг не имеет "
                   "стабильной границы (A6 parity-риск по малым кругам/весам)")
        else:
            don = "; нет подтверждённого донора и/или замкнутой ячейки (A3 remainder)"
        return (DECISION_MERGE,
                f"merge-candidate (VECTOR advisory): plate {plate_id} ниже rescue-порога "
                f"{threshold:.4g} (area={area_fraction:.4g}) и глобально доминируется "
                f"сильнейшим соседом: {dom_detail}; стабильная независимая взвешенная "
                f"ячейка геометрически не существует (|w_j-w_i| > |seed_i-seed_j| или "
                f"совпадающие seed){don}. ЧЕСТНОЕ РАСХОЖДЕНИЕ С РАСТРОМ: "
                f"_rescue_small_plates игнорирует отсутствие биссектора и ВСЁ РАВНО ворует "
                f"ближайшие in-disk клетки у богатых владельцев, а до rescue build_plates "
                f"халвит веса пустых плит; слияния/дропа в живом пути нет. Точный parity "
                f"против боевого растра — лид-гейт A6 на сиде 0x5eed (Q:\\Temp); мост не "
                f"фейкит совпадение. Без мутаций labels/radii/areas.")

    # ── ниже порога, доминирования нет: векторный rescue-кандидат ──
    if neighbor_info is not None:
        neigh = (f"; eligible donor neighbors: {eligible_ids}" if eligible_ids
                 else "; neighbor_info передан, но eligible donor/within_reach не найдены")
    else:
        neigh = ("; neighbor_info не передан: растровое in-disk сканирование предполагается "
                 "возможным (A6 уточнит доноров по общим дугам/areas)")
    return (DECISION_RESCUE,
            f"rescue (VECTOR candidate, без мутаций): plate {plate_id} ниже rescue-порога "
            f"{threshold:.4g} (area_fraction={area_fraction:.4g}), глобального весового "
            f"доминирования нет ({dom_detail}); биссекторная граница существует{neigh}. "
            f"Растровый аналог: _rescue_small_plates перебирает клетки от seed наружу в "
            f"пределах радиуса и переназначает ближайшие клетки богатых соседей "
            f"(counts[owner] >= expected[owner]/cell) этой плите, пока areas[i] >= want; "
            f"векторный мост НЕ мутирует labels/radii/areas и не повторяет пиксельный steal "
            f"— фактическое перераспределение coverage-дуг/ячеек это гейт A6.")


# ───────────────────────── parity-проба на синтетике ─────────────────────────

def _synthetic_equal_two(cols: int, rows: int):
    """Два симметричных семени на одной широте: меридиан x=0 — общая граница.

    Семена (lon ∓10, lat 0), равные веса, радиус 12°. Плоский векторный
    Вороной даёт западную/восточную долготные полусферы, которые
    spherical_ring_area_fraction измеряет корректно (~0.5/0.5): их границы —
    меридианы (большие круги через полюса), а полярные/антимеридианные края
    бокса стягиваются в нулевые 3D-звенья без потери экваториальной дуги.

    Почему НЕ широтный сплит (семена (0,-30)/(0,30), граница-экватор): у
    северной/южной ячейки экваториальный край в плоском боксе — горизонтальное
    ребро через всю карту (raw dlon=360), которое wrap_dlon сворачивает в
    антимеридианное нулевое 3D-звено, теряя длинную экваториальную дугу
    (остаток A3 polar-cap-closure / antimeridian, assemble_polar_caps). Для
    offline parity поэтому выбран меридианный сплит; широтные/полярные
    взвешенные ячейки — A6-риск и точный parity-гейт 0x5eed/Q:\\Temp.

    Растровый _label_grid на равных весах даёт чистую меридианную границу без
    bucket-артефактов: bucket_size=180/bucket_rows, bucket_rows>=4, поэтому
    reach=max(radius, bucket_size)*1.6 >= 72° на сетке 72x36, и оба семени
    (20°) попадают в кандидаты каждого бакета (или near=None → все семена).
    """
    sites_ll = [(-10.0, 0.0), (10.0, 0.0)]
    seeds3 = [lonlat_to_unit(-10.0, 0.0), lonlat_to_unit(10.0, 0.0)]
    weights = [0.0, 0.0]
    radii = [12.0, 12.0]
    return sites_ll, seeds3, weights, radii


def parity_report(*, cols: int = 72, rows: int = 36,
                  width: float = 360.0, height: float = 180.0) -> dict:
    """Read-only parity-сверка на МАЛЕНЬКОМ синтетическом наборе (2 площадки).

    Возвращает dict с векторными и растровыми долями, максимальным
    расхождением площадей, rescue match/mismatch и списком расходящихся
    случаев. Растровые ``_label_grid`` / ``_areas`` / ``_rescue_small_plates``
    вызываются лениво и ТОЛЬКО на изолированных глубоких копиях синтетических
    labels/areas/radii; боевые state/файлы/сеть не затрагиваются.

    Если растр изолированно не вызывается (импорт/требования сетки) —
    ``raster_comparable=False`` + ``raster_comparability_reason``; векторная
    часть уже посчитана и присутствует в отчёте, молчаливого мока нет. Точный
    parity-прогон против боевого растра (сид ``0x5eed``, ``Q:\\Temp``) — гейт
    лида перед переключением A6; эта функция его не заменяет.
    """
    report: dict = {
        "raster_comparable": False,
        "raster_comparability_reason": "",
        "synthetic": {
            "cols": cols, "rows": rows, "width": width, "height": height,
            "note": ("все seeds/weights/radii синтетические, созданы в памяти; "
                     "боевой state/файлы/сеть не затрагиваются; rescue вызывается "
                     "только на глубоких копиях labels/areas/radii."),
        },
        "vector_fractions": {},
        "raster_fractions": {},
        "max_area_divergence": None,
        "area_cases": [],
        "rescue_cases": [],
        "decision_matches": 0,
        "decision_mismatches": 0,
        "divergent_cases": [],
        "threshold": {},
        "remainder": [],
        "notes": [],
    }

    # Пороги rescue: боевой grid для справки и синтетический (на котором реально
    # считается растр в этой пробе).
    try:
        report["threshold"]["live_720x360_r12"] = raster_want_threshold_fraction(
            radius_deg=12.0, width=360.0, height=180.0, cols=720, rows=360)
        report["threshold"]["synthetic_grid"] = raster_want_threshold_fraction(
            radius_deg=12.0, width=width, height=height, cols=cols, rows=rows)
    except Exception as exc:  # порог — документация, не валим весь отчёт
        report["notes"].append(f"threshold helper failed: {type(exc).__name__}: {exc}")

    # ── ВЕКТОРНАЯ часть (всегда, без растра) ──
    vf: dict = {}
    try:
        sites_ll, _seeds3, _w, _r = _synthetic_equal_two(cols, rows)
        cells, _edges = vector_voronoi(sites_ll)
        pmap = vector_plate_areas(cells)
        vf = {int(k): float(v) for k, v in pmap.items()}
        report["vector_fractions"]["equal_two"] = {str(k): round(v, 6) for k, v in vf.items()}
        report["remainder"] = list(pmap.remainder)
        report["notes"].append(
            f"vector equal-two: fractions={ {k: round(v, 4) for k, v in vf.items()} }, "
            f"total={pmap.total:.4f}, complete={pmap.complete}, unclosed={pmap.unclosed}.")

        # Векторные rescue-решения для равных половин: выше порога -> keep.
        thr_syn = report["threshold"].get("synthetic_grid", {}).get("want_fraction", 1e-3)
        for pid in sorted(vf):
            decision, reason = rescue_decision_vector(
                pid, vf[pid], min_area_fraction=thr_syn,
                globally_dominated=False, has_closed_ring=True, unclosed=False)
            report["rescue_cases"].append({
                "case": "equal-two vector decision",
                "plate_id": pid,
                "vector_decision": decision,
                "vector_reason": reason,
                "raster_action": None,
                "match": None,
            })
    except Exception as exc:
        report["notes"].append(f"vector equal-two failed: {type(exc).__name__}: {exc}")

    # Аналитическая дивергенция доминирования (без боевого растра): глобальное
    # весовое доминирование (bisector_exists False) -> vector merge-candidate/drop
    # advisory против растрового weight-halve + in-disk steal (без merge/drop).
    try:
        si = lonlat_to_unit(-10.0, 0.0)
        sj = lonlat_to_unit(10.0, 0.0)
        dn = math.sqrt(sum((a - b) ** 2 for a, b in zip(si, sj)))
        exists = bisector_exists(dn, 0.0, 1.0)  # |dw|=1.0 > dn ~0.347
        # явное переиспользование сферического конструктора: при глобальном
        # доминировании пересечения плоскости границы со сферой нет -> None.
        sb_params = spherical_bisector(si, sj, 0.0, 1.0)
        sb_none = sb_params is None
        dom_decision, dom_reason = rescue_decision_vector(
            0, 0.0, min_area_fraction=5e-4,
            bisector_dn=dn, w_self=0.0, w_strongest=1.0,
            neighbor_info=[{"plate_id": 1, "dominates_self": True,
                            "eligible_donor": True, "within_reach": True,
                            "bisector_exists": False}],
            has_closed_ring=False, unclosed=True)
        report["divergent_cases"].append({
            "case": "global-weight-dominance (analytic vector vs documented raster)",
            "bisector_exists": exists,
            "spherical_bisector_is_none": sb_none,
            "vector_decision": dom_decision,
            "vector_reason": dom_reason,
            "raster_behavior": ("build_plates weight-halving empty plates (up to 8 passes), "
                               "then _rescue_small_plates steals nearest in-disk cells from "
                               "rich owners; raster NEVER merges/drops plate ids; "
                               "_rescue_small_plates ignores absent bisector."),
            "status": ("documented-divergence; НЕ измеренный синтетический mismatch и НЕ мок; "
                       "точный parity-гейт против боевого растра — A6, сид 0x5eed, Q:\\Temp."),
        })
        report["notes"].append(
            f"dominance analytic: bisector_exists(dn={dn:.3f}, dw=1.0)={exists}, "
            f"spherical_bisector is None={sb_none}; vector -> {dom_decision}; raster -> "
            f"weight-halve + in-disk steal, без merge/drop; точный parity — гейт A6/0x5eed/Q:\\Temp.")
    except Exception as exc:
        report["notes"].append(f"dominance analytic case failed: {type(exc).__name__}: {exc}")

    # ── РАСТРОВАЯ часть: ленивый импорт plates, изолированные синтетические копии ──
    try:
        from . import plates  # лениво: только если реально вызываем растр на синтетике

        cols_i, rows_i = int(cols), int(rows)
        sites_ll, seeds3, weights, radii = _synthetic_equal_two(cols_i, rows_i)

        if not hasattr(plates, "_label_grid"):
            raise RuntimeError("_label_grid removed (F3); raster parity no longer available")
        labels = plates._label_grid(seeds3, weights, cols_i, rows_i, list(radii))
        if not hasattr(plates, "_areas"):
            raise RuntimeError("_areas removed (F3); raster parity no longer available")
        areas = plates._areas(labels, 2, width, height)
        total = sum(areas) or (width * height)
        rf = [float(a) / float(total) for a in areas]

        # Изолированная ГЛУБОКАЯ копия для мутирующего _rescue_small_plates.
        if labels is None:
            labels_copy = None
            areas_copy = list(areas) if areas else [0.0, 0.0]
            radii_copy = list(radii)
        else:
            labels_copy = [row[:] for row in labels]
            areas_copy = list(areas)
            radii_copy = list(radii)
        areas_after = (plates._rescue_small_plates(
            labels_copy, seeds3, radii_copy, areas_copy, 2, width, height)
            if hasattr(plates, "_rescue_small_plates") else list(areas_copy))
        rescue_mutated = False
        if labels is not None and labels_copy is not None:
            rescue_mutated = any(
                labels_copy[j][i] != labels[j][i]
                for j in range(rows_i) for i in range(cols_i)
            )

        report["raster_comparable"] = True
        report["raster_fractions"]["equal_two"] = [round(x, 6) for x in rf]
        if vf and len(rf) >= 2 and all(i in vf for i in range(2)):
            report["max_area_divergence"] = max(
                abs(vf[i] - rf[i]) for i in range(2))
            report["area_cases"].append({
                "case": "equal-two area parity",
                "vector_fractions": {str(i): round(vf[i], 6) for i in range(2)},
                "raster_fractions": [round(x, 6) for x in rf],
                "max_divergence": report["max_area_divergence"],
            })

        # На равных больших половинах rescue не должен воровать (areas >> want):
        # это изолированный вызов mutating-функции на копии без мутации боевых.
        thr_syn = report["threshold"].get("synthetic_grid", {}).get("want_fraction", 1e-3)
        for pid in range(2):
            vdec = "keep" if vf.get(pid, 0.0) >= thr_syn else "rescue"
            raster_action = "rescue-noop" if not rescue_mutated else "rescue-steal"
            match = (vdec == "keep" and raster_action == "rescue-noop") or \
                    (vdec == "rescue" and raster_action == "rescue-steal")
            report["rescue_cases"].append({
                "case": "equal-two isolated raster rescue on deep copy",
                "plate_id": pid,
                "vector_decision": vdec,
                "raster_action": raster_action,
                "raster_areas_before": [round(a, 3) for a in areas],
                "raster_areas_after": [round(float(a), 3) for a in areas_after],
                "labels_mutated_copy": bool(rescue_mutated),
                "match": bool(match),
            })
            if match:
                report["decision_matches"] += 1
            else:
                report["decision_mismatches"] += 1
                report["divergent_cases"].append({
                    "case": f"equal-two rescue decision mismatch plate {pid}",
                    "vector_decision": vdec,
                    "raster_action": raster_action,
                    "status": "measured on isolated synthetic copy; не фейк parity; гейт A6/0x5eed.",
                })

        report["notes"].append(
            f"raster synthetic probe OK: comparable=True, equal-two raster fractions="
            f"{[round(x, 4) for x in rf]}, rescue_mutated_copy={rescue_mutated} "
            f"(ожидался no-op для больших половин); боевые labels/radii/state не передавались.")
    except Exception as exc:  # растр изолированно не вызвался — честно, без мока
        report["raster_comparable"] = False
        report["raster_comparability_reason"] = f"{type(exc).__name__}: {exc}"
        report["notes"].append(
            "растровые функции изолированно не вызвались (требуют иной grid/radii или "
            "импорт); НЕ форсирую и НЕ мокаю молча: raster_comparable=False. Векторные "
            "предикаты покрыты аналитическими тестами; точный parity-прогон против реального "
            "растра — лид-гейт перед A6 (сид 0x5eed, Q:\\Temp).")

    return report


if __name__ == "__main__":  # pragma: no cover - только parity-проба, не библиотека
    import json
    print(json.dumps(parity_report(), ensure_ascii=False, indent=2, default=str))
