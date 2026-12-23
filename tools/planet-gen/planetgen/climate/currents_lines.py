"""Векторная карта океанских течений: линии токов (streamlines) T13.

Источник — годовые поля конвейера: `ocean.u`, `ocean.v` (м/с) и
`ocean.current_kind` (uint8, стадия OCEAN §7.7.7). Поля — регулярные срезы
`(ny, nx)` центров ячеек: строка 0 — север (`lat = 90° − (j+0.5)·180°/ny`),
столбец 0 — запад (`lon = −180° + (i+0.5)·360°/nx`), долгота замкнута.
В polygon-режиме срезы приходят из `report_view (legacy name, retired)`
(nearest-center на сетке источника), в grid — нативные поля конвейера.

Алгоритм (чистая детерминированная функция, без времени процесса и RNG):

1. Затравки — фиксированная прямоугольная решётка в океане
   (`seed_lon_step × seed_lat_step`, нечётные ряды сдвинуты на полшага);
   отбрасываются затравки с `kind == 0` или `|V| < 0.02 м/с`.
2. Интегрирование линии — RK4 по нормированному направлению потока с учётом
   `cos(lat)` (шаг `step_deg` в градусах дуги): `dlon/ds = u/(|V|·cos lat)`,
   `dlat/ds = v/|V|`. Билинейная выборка `u/v` (тор по долготе, зажим по
   широте), `kind` — ближайшая ячейка. Интегрирование вперёд и назад от
   затравки (замкнутая петля не дублируется: если одно направление замкнулось,
   второе не строится).
3. Остановка: суша/`kind == 0`, слабый поток `|V| < 0.02 м/с`, полюс
   `|lat| > lat_limit_deg` (85°), петля (повтор ячейки 1° через ≥ 8 шагов),
   лимит длины `max_steps_per_dir` шагов на направление.
4. Шов ±180°: линия, пересекающая шов, режется на куски; границы кусков
   доводятся до `lon = ±180°` интерполяцией по широте — скачка долготы > 180°
   между соседними вершинами нет, все координаты в `[−180, 180] × [−90, 90]`.
5. Классификация цвета куска: доминирующий ненулевой `kind` вдоль линии,
   взвешенно по approximate-длине сегментов (`hypot(lat₂−lat₁,
   (lon₂−lon₁)·cos(φmid))`); ничья — меньший код. 1 `warm` → `#d62728`,
   2 `cold` → `#1f4fd8`, 3 `neutral` (смешанное/нейтральное) → `#111111`.
   Сегменты с `kind == 0` в веса не входят; линия без ненулевых сегментов
   отбрасывается. Названий конкретных течений нет — планета произвольная.

Артефакт — `maps/currents-lines.geojson` (`FeatureCollection` из
`LineString`) и запись слоя `currents.lines` в `maps/overlays.json`; отчёт —
блок `report.currentsLines`.
"""

from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np

from ..overlays import SCHEMA as OVERLAYS_SCHEMA
from ..overlays import _sha256_file, validate_manifest

CURRENTS_FILE = "currents-lines.geojson"
CURRENTS_LAYER_ID = "currents.lines"
CURRENTS_STAGE = "OCEAN"
CURRENTS_ORDER = 380

KIND_NONE = 0
KIND_WARM = 1
KIND_COLD = 2
KIND_NEUTRAL = 3

KIND_NAME = {KIND_WARM: "warm", KIND_COLD: "cold", KIND_NEUTRAL: "neutral"}
KIND_COLOR = {KIND_WARM: "#d62728", KIND_COLD: "#1f4fd8",
              KIND_NEUTRAL: "#111111"}
KIND_LABEL = {KIND_WARM: "Тёплое течение",
              KIND_COLD: "Холодное течение",
              KIND_NEUTRAL: "Нейтральное/смешанное течение"}

# Порог слабого потока §7.7.7 (совпадает с ocean.SPEED_NONE_MS).
SPEED_NONE_MS = 0.02

# Зафиксированные параметры построения (см. контракт
# docs/contracts/climate-map-format.md §10): подобраны на синтетике 1440×720 —
# сотни–тысячи линий, файл порядка сотен КБ, время единицы секунд.
STEP_DEG = 0.75                   # шаг интегрирования, градусы дуги
MAX_STEPS_PER_DIR = 60            # максимум шагов на направление (45°)
# T14: дефолт шага сетки затравок (широта и долгота) — 25°. Прежний дефолт
# 7.5° давал слишком густую паутину (796 линий на 1440×720, polygon freq=64);
# 25° — более чистый рисунок «как на картинках» (77 линий), при этом линии
# по-прежнему покрывают планету. Опция CLI: --currents-seed-step DEG (float > 0).
SEED_STEP_DEG = 25.0
SEED_LON_STEP = SEED_STEP_DEG     # шаг затравок по долготе, градусы
SEED_LAT_STEP = SEED_STEP_DEG     # шаг затравок по широте, градусы
SEED_LAT_MAX = 75.0               # широтный предел решётки затравок
LAT_LIMIT_DEG = 85.0              # остановка у полюсов
MIN_LINE_LENGTH_DEG = 0.75        # минимальная длина куска (≈1 шаг)
LOOP_CELL_DEG = 1.0               # ячейка детектора петель
LOOP_MIN_STEPS = 8                # не считать петлёй возврат раньше 8 шагов
LOOP_TOL_DEG = 1.5                # допуск близости при обнаружении петли

_COORD_DIGITS = 3


def validate_seed_step_deg(value) -> float:
    """Проверяет шаг сетки затравок: конечное число > 0 (градусы).

    NaN/inf, ноль, отрицательные и нечисловые значения отклоняются с
    понятной `ValueError` (используется CLI и writer-ом).
    """
    try:
        step = float(value)
    except (TypeError, ValueError) as err:
        raise ValueError(
            "currents_seed_step: ожидается число (градусы), "
            f"получено {value!r}") from err
    if not math.isfinite(step) or step <= 0.0:
        raise ValueError(
            "currents_seed_step: шаг сетки затравок должен быть конечным "
            f"числом > 0, получено {value!r}")
    return step


def _round_coord(value: float) -> float:
    """Округление координаты до 3 знаков; −0.0 нормализуется в 0.0."""
    return round(float(value), _COORD_DIGITS) + 0.0


def _wrap_lon(lon: float) -> float:
    """Долгота в [−180, 180)."""
    wrapped = (float(lon) + 180.0) % 360.0 - 180.0
    if wrapped >= 180.0:
        wrapped -= 360.0
    return wrapped


def _approx_dist_deg(lon1: float, lat1: float, lon2: float, lat2: float) -> float:
    """Приближённое расстояние на сфере в градусах дуги (равнопромежуточная)."""
    dlat = lat2 - lat1
    dlon = _wrap_lon(lon2 - lon1)
    coslat = math.cos(math.radians(0.5 * (lat1 + lat2)))
    return math.hypot(dlat, dlon * coslat)


def _segment_length_deg(lon1: float, lat1: float,
                        lon2: float, lat2: float) -> float:
    """Длина сегмента в градусах дуги с учётом cos(широты середины)."""
    dlat = lat2 - lat1
    dlon = lon2 - lon1
    if dlon > 180.0:
        dlon -= 360.0
    elif dlon < -180.0:
        dlon += 360.0
    coslat = math.cos(math.radians(0.5 * (lat1 + lat2)))
    return math.hypot(dlat, dlon * coslat)


def currents_lines_collection(
    u: np.ndarray,
    v: np.ndarray,
    kind: np.ndarray,
    *,
    step_deg: float = STEP_DEG,
    max_steps_per_dir: int = MAX_STEPS_PER_DIR,
    seed_lon_step: float = SEED_LON_STEP,
    seed_lat_step: float = SEED_LAT_STEP,
    seed_lat_max: float = SEED_LAT_MAX,
    lat_limit_deg: float = LAT_LIMIT_DEG,
    min_length_deg: float = MIN_LINE_LENGTH_DEG,
    min_speed_ms: float = SPEED_NONE_MS,
    loop_cell_deg: float = LOOP_CELL_DEG,
    loop_min_steps: int = LOOP_MIN_STEPS,
    loop_tol_deg: float = LOOP_TOL_DEG,
) -> dict:
    """Строит GeoJSON FeatureCollection линий тока из срезов `u`, `v`, `kind`.

    `u`, `v` — скорость течения, м/с, `(ny, nx)`; `kind` — классификация
    `current_kind` (0 нет/суша/слабое, 1 тёплое, 2 холодное, 3 смешанное),
    `(ny, nx)`. Строка 0 — север, центры ячеек, долгота −180…+180 (тор).
    Возвращает `FeatureCollection` из `LineString`; при отсутствии
    подходящих затравок/линий — пустой `features` (без исключения).
    """
    u_arr = np.asarray(u, dtype=float)
    v_arr = np.asarray(v, dtype=float)
    k_arr = np.asarray(kind)
    if u_arr.ndim != 2:
        raise ValueError(
            f"currents_lines: u ожидается (ny, nx), получено {u_arr.shape}")
    if v_arr.shape != u_arr.shape:
        raise ValueError(
            f"currents_lines: v форма {v_arr.shape} != u {u_arr.shape}")
    if k_arr.shape != u_arr.shape:
        raise ValueError(
            f"currents_lines: kind форма {k_arr.shape} != u {u_arr.shape}")
    ny, nx = u_arr.shape
    if ny < 2 or nx < 2:
        raise ValueError(
            f"currents_lines: сетка должна быть >= 2×2, получено {ny}×{nx}")
    if (not (math.isfinite(step_deg) and math.isfinite(seed_lon_step)
             and math.isfinite(seed_lat_step))
            or step_deg <= 0.0 or seed_lon_step <= 0.0 or seed_lat_step <= 0.0):
        raise ValueError(
            "currents_lines: шаги должны быть конечными числами > 0")
    if max_steps_per_dir < 1:
        raise ValueError("currents_lines: max_steps_per_dir должен быть >= 1")
    if min_speed_ms < 0.0:
        raise ValueError("currents_lines: min_speed_ms должен быть >= 0")
    if not (np.all(np.isfinite(u_arr)) and np.all(np.isfinite(v_arr))):
        raise ValueError("currents_lines: u/v содержат NaN/inf")

    # Быстрый скалярный доступ: списки Python быстрее скаляров numpy.
    u_rows = u_arr.tolist()
    v_rows = v_arr.tolist()
    k_rows = k_arr.astype(np.int64).tolist()

    scale_y = ny / 180.0
    scale_x = nx / 360.0
    cos_limit = 1.0e-6
    loop_cell = float(loop_cell_deg)

    def sample_uv(lon: float, lat: float) -> tuple[float, float]:
        fy = (90.0 - lat) * scale_y - 0.5
        if fy <= 0.0:
            j0 = 0
            j1 = 0
            aj = 0.0
        elif fy >= ny - 1:
            j0 = ny - 1
            j1 = j0
            aj = 0.0
        else:
            j0 = int(fy)
            aj = fy - j0
            j1 = j0 + 1
        fx = ((lon + 180.0) * scale_x - 0.5) % nx
        i0 = int(fx)
        ai = fx - i0
        i1 = i0 + 1
        if i1 >= nx:
            i1 = 0
        w00 = (1.0 - aj) * (1.0 - ai)
        w10 = aj * (1.0 - ai)
        w01 = (1.0 - aj) * ai
        w11 = aj * ai
        u0, u1 = u_rows[j0], u_rows[j1]
        v0, v1 = v_rows[j0], v_rows[j1]
        uu = w00 * u0[i0] + w10 * u1[i0] + w01 * u0[i1] + w11 * u1[i1]
        vv = w00 * v0[i0] + w10 * v1[i0] + w01 * v0[i1] + w11 * v1[i1]
        return uu, vv

    def kind_at(lon: float, lat: float) -> int:
        fy = (90.0 - lat) * scale_y - 0.5
        j = int(math.floor(fy + 0.5))
        if j < 0:
            j = 0
        elif j >= ny:
            j = ny - 1
        fx = ((lon + 180.0) * scale_x - 0.5) % nx
        i = int(math.floor(fx + 0.5)) % nx
        return k_rows[j][i]

    def deriv(lon: float, lat: float, sign: float):
        uu, vv = sample_uv(lon, lat)
        speed = math.hypot(uu, vv)
        if speed < min_speed_ms:
            return None
        if kind_at(lon, lat) not in KIND_NAME:
            # 0 (суша/слабое) и любые неизвестные коды не трассируем.
            return None
        coslat = math.cos(math.radians(lat))
        if coslat < cos_limit:
            return None
        return (sign * uu / (speed * coslat), sign * vv / speed)

    def trace(lon0: float, lat0: float, sign: float):
        """Интегрирует линию от затравки в направлении sign.

        Возвращает `(points, closed_loop)`: точки `(lon, lat)` в обёрнутой
        долготе [−180, 180), первая — затравка; `closed_loop` — остановка по
        обнаруженной петле (повтор близкой точки).
        """
        points = [(lon0, lat0)]
        visited: dict[tuple[int, int], tuple[int, float, float]] = {}
        ky0 = int(math.floor((lat0 + 90.0) / loop_cell))
        kx0 = int(math.floor(((lon0 + 180.0) % 360.0) / loop_cell))
        visited[(ky0, kx0)] = (0, lat0, lon0)
        lon = lon0
        lat = lat0
        closed = False
        half = 0.5 * step_deg
        for step_i in range(1, max_steps_per_dir + 1):
            k1 = deriv(lon, lat, sign)
            if k1 is None:
                break
            k2 = deriv(_wrap_lon(lon + half * k1[0]), lat + half * k1[1], sign)
            if k2 is None:
                break
            k3 = deriv(_wrap_lon(lon + half * k2[0]), lat + half * k2[1], sign)
            if k3 is None:
                break
            k4 = deriv(_wrap_lon(lon + step_deg * k3[0]),
                       lat + step_deg * k3[1], sign)
            if k4 is None:
                break
            nlon = _wrap_lon(lon + step_deg / 6.0
                             * (k1[0] + 2.0 * k2[0] + 2.0 * k3[0] + k4[0]))
            nlat = lat + step_deg / 6.0 * (
                k1[1] + 2.0 * k2[1] + 2.0 * k3[1] + k4[1])
            if abs(nlat) > lat_limit_deg:
                break
            if kind_at(nlon, nlat) not in KIND_NAME:
                break
            ky = int(math.floor((nlat + 90.0) / loop_cell))
            kx = int(math.floor(((nlon + 180.0) % 360.0) / loop_cell))
            key = (ky, kx)
            previous = visited.get(key)
            if previous is not None:
                prev_i, prev_lat, prev_lon = previous
                if (step_i - prev_i >= loop_min_steps
                        and _approx_dist_deg(nlon, nlat, prev_lon, prev_lat)
                        <= loop_tol_deg):
                    closed = True
                    break
            visited[key] = (step_i, nlat, nlon)
            points.append((nlon, nlat))
            lon = nlon
            lat = nlat
        return points, closed

    def split_seam(points: list[tuple[float, float]]) -> list[list[tuple[float, float]]]:
        """Режет ломаную по шву ±180° с интерполяцией точки пересечения."""
        if len(points) < 2:
            return []
        pieces: list[list[tuple[float, float]]] = []
        current = [points[0]]
        for prev, cur in zip(points, points[1:]):
            lon_prev, lat_prev = prev
            lon_cur, lat_cur = cur
            dlon = lon_cur - lon_prev
            if abs(dlon) <= 180.0:
                current.append(cur)
                continue
            if dlon < -180.0:
                # Выход на восток через +180°: lon_cur = −179.x, разворот +360.
                unwrapped_cur = lon_cur + 360.0
                span = unwrapped_cur - lon_prev
                t = ((180.0 - lon_prev) / span) if span else 0.0
                lat_cross = lat_prev + t * (lat_cur - lat_prev)
                current.append((180.0, lat_cross))
                if len(current) >= 2:
                    pieces.append(current)
                current = [(-180.0, lat_cross), cur]
            else:
                # Выход на запад через −180°: lon_cur = +179.x, разворот −360.
                unwrapped_cur = lon_cur - 360.0
                span = unwrapped_cur - lon_prev
                t = ((-180.0 - lon_prev) / span) if span else 0.0
                lat_cross = lat_prev + t * (lat_cur - lat_prev)
                current.append((-180.0, lat_cross))
                if len(current) >= 2:
                    pieces.append(current)
                current = [(180.0, lat_cross), cur]
        if len(current) >= 2:
            pieces.append(current)
        return pieces

    def classify_piece(piece: list[tuple[float, float]]):
        """Доминирующий kind (взвешенно по длине), средняя скорость, длина.

        В длину/веса входят только ненулевые сегменты (`kind in {1,2,3}`):
        суша/`kind == 0` не влияет на выбор цвета и не засчитывается в порог
        `minLengthDeg` (см. контракт §10.2 п.5).
        """
        weights = {KIND_WARM: 0.0, KIND_COLD: 0.0, KIND_NEUTRAL: 0.0}
        speed_sum = 0.0
        total_len = 0.0
        for (lon1, lat1), (lon2, lat2) in zip(piece, piece[1:]):
            seg = _segment_length_deg(lon1, lat1, lon2, lat2)
            if seg <= 0.0:
                continue
            mid_lon = _wrap_lon(0.5 * (lon1 + lon2))
            mid_lat = 0.5 * (lat1 + lat2)
            code = kind_at(mid_lon, mid_lat)
            if code not in weights:
                continue
            total_len += seg
            weights[code] += seg
            uu, vv = sample_uv(mid_lon, mid_lat)
            speed_sum += math.hypot(uu, vv) * seg
        if total_len < min_length_deg or total_len <= 0.0:
            return None
        best_code = max((KIND_WARM, KIND_COLD, KIND_NEUTRAL),
                        key=lambda c: (weights[c], -c))
        if weights[best_code] <= 0.0:
            return None
        mean_speed = speed_sum / total_len
        return best_code, mean_speed, total_len

    features: list[dict] = []
    n_rows = int(round(2.0 * seed_lat_max / seed_lat_step))
    n_cols = max(1, int(round(360.0 / seed_lon_step)))
    for row in range(n_rows + 1):
        seed_lat = -seed_lat_max + row * seed_lat_step
        if abs(seed_lat) > lat_limit_deg:
            continue
        offset = 0.5 * seed_lon_step if (row % 2) else 0.0
        for col in range(n_cols):
            seed_lon = -180.0 + offset + col * seed_lon_step
            if seed_lon >= 180.0:
                continue
            seed_lon = _wrap_lon(seed_lon)
            code0 = kind_at(seed_lon, seed_lat)
            if code0 not in KIND_NAME:
                continue
            uu0, vv0 = sample_uv(seed_lon, seed_lat)
            if math.hypot(uu0, vv0) < min_speed_ms:
                continue
            forward, fwd_closed = trace(seed_lon, seed_lat, 1.0)
            if fwd_closed:
                full = forward
            else:
                backward, bwd_closed = trace(seed_lon, seed_lat, -1.0)
                if bwd_closed:
                    full = list(reversed(backward))
                else:
                    full = list(reversed(backward)) + forward[1:]
            if len(full) < 2:
                continue
            for piece in split_seam(full):
                if len(piece) < 2:
                    continue
                result = classify_piece(piece)
                if result is None:
                    continue
                best_code, mean_speed, total_len = result
                name = KIND_NAME[best_code]
                coords = [[_round_coord(lon), _round_coord(lat)]
                          for lon, lat in piece]
                # После округления возможны совпавшие соседние вершины —
                # удаляем их, чтобы не плодить вырожденные сегменты.
                cleaned = [coords[0]]
                for point in coords[1:]:
                    if point != cleaned[-1]:
                        cleaned.append(point)
                if len(cleaned) < 2:
                    continue
                features.append({
                    "type": "Feature",
                    "geometry": {"type": "LineString", "coordinates": cleaned},
                    "properties": {
                        "kind": name,
                        "code": int(best_code),
                        "color": KIND_COLOR[best_code],
                        "level": int(best_code),
                        "speed_ms": round(float(mean_speed), 3),
                        "length_deg": round(float(total_len), 3),
                    },
                })
    return {"type": "FeatureCollection", "features": features}


def _kind_counts(features: list[dict]) -> dict:
    counts = {name: 0 for name in ("warm", "cold", "neutral")}
    for feature in features:
        name = (feature.get("properties") or {}).get("kind")
        if name in counts:
            counts[name] += 1
    return counts


def currents_layer_entry(collection: dict, *, file: str = CURRENTS_FILE,
                         digest: str | None = None) -> dict:
    """Запись слоя `currents.lines` для `maps/overlays.json`.

    Контракт стабильности (V4c-b1-F1, решение лида): слой пишется ВСЕГДА,
    когда стадия течений отработала, даже при 0 features. GeoJSON при этом
    остаётся пустой FeatureCollection; legend/properties корректны, линии не
    фабрикуются. Потребители (мод/просмотрщик) не должны ловить отсутствие ключа.
    """
    features = collection.get("features") or []
    counts = _kind_counts(features)
    present_codes = [code for code in (KIND_WARM, KIND_COLD, KIND_NEUTRAL)
                     if counts[KIND_NAME[code]] > 0]
    # Для пустого набора даём стабильную легенду всех категорий (без линий).
    legend_codes = present_codes if present_codes else [KIND_WARM, KIND_COLD, KIND_NEUTRAL]
    legend_items = [{"label": KIND_LABEL[code], "color": KIND_COLOR[code]}
                    for code in legend_codes]
    if digest is None:
        digest = "sha256:"
    return {
        "id": CURRENTS_LAYER_ID,
        "label": "Течения (тёплое/холодное/нейтральное)",
        "group": "climate",
        "order": CURRENTS_ORDER,
        "file": file,
        "style": {"type": "line", "colorProperty": "color",
                  "width": 1.6, "opacity": 0.9},
        "properties": {"color": "color", "level": "level", "kind": "kind"},
        "button": {"kind": "toggle", "default": False},
        "legend": {"kind": "categories", "items": legend_items},
        "producer": {"stage": CURRENTS_STAGE,
                     "inputsDigest": digest,
                     "epoch": 0},
    }


def write_currents_lines(maps, params, climate: dict, *,
                         seed_step_deg: float | None = None,
                         **kwargs) -> tuple[dict, dict | None]:
    """Пишет `maps/currents-lines.geojson` из годовых полей `climate`.

    `climate` — выход конвейера (grid) или `report_view (legacy name, retired)`
    (polygon): используются срезы `ocean.u`, `ocean.v`, `ocean.current_kind`
    `(ny, nx)`. Возвращает `(block, layer)`: `block` — для
    `report["currentsLines"]`; `layer` — запись `currents.lines` для
    `maps/overlays.json` (или `None`, если линий нет). Файл пишется всегда
    (в пустом случае — валидный `FeatureCollection` с пустым `features`).

    `seed_step_deg` (T14) — единый шаг сетки затравок по долготе и широте
    (конечное число > 0, градусы); если не задан, используются
    `seed_lon_step`/`seed_lat_step` (по умолчанию `SEED_STEP_DEG = 25°`).
    Явные `seed_lon_step`/`seed_lat_step` в `kwargs` сохраняют приоритет
    (совместимость API).
    """
    if seed_step_deg is not None:
        seed_step = validate_seed_step_deg(seed_step_deg)
        kwargs.setdefault("seed_lon_step", seed_step)
        kwargs.setdefault("seed_lat_step", seed_step)
    effective_seed_lon = float(kwargs.get("seed_lon_step", SEED_LON_STEP))
    effective_seed_lat = float(kwargs.get("seed_lat_step", SEED_LAT_STEP))
    maps = Path(maps)
    grid = getattr(params, "grid", None)
    if grid is not None and len(grid) == 2:
        nx_expected, ny_expected = int(grid[0]), int(grid[1])
    else:
        nx_expected = ny_expected = None
    ocean = (climate or {}).get("ocean") or {}
    u = ocean.get("u")
    v = ocean.get("v")
    kind = ocean.get("current_kind")
    if u is None or v is None or kind is None:
        raise ValueError(
            "write_currents_lines: в climate.ocean нужны u, v, current_kind")
    u_arr = np.asarray(u)
    v_arr = np.asarray(v)
    k_arr = np.asarray(kind)
    if u_arr.ndim != 2:
        raise ValueError(
            "write_currents_lines: ocean.u ожидается (ny, nx), "
            f"получено {u_arr.shape}")
    if v_arr.shape != u_arr.shape or k_arr.shape != u_arr.shape:
        raise ValueError(
            "write_currents_lines: формы ocean.u/v/current_kind не совпадают: "
            f"u={u_arr.shape}, v={v_arr.shape}, current_kind={k_arr.shape}")
    if (nx_expected is not None
            and u_arr.shape != (ny_expected, nx_expected)):
        raise ValueError(
            "write_currents_lines: форма ocean.u/v/current_kind "
            f"{u_arr.shape} не совпадает с params.grid "
            f"(nx={nx_expected}, ny={ny_expected}) -> ожидалось "
            f"({ny_expected}, {nx_expected})")
    collection = currents_lines_collection(u, v, kind, **kwargs)
    features = collection["features"]
    counts = _kind_counts(features)
    target = maps / CURRENTS_FILE
    target.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(collection, ensure_ascii=False,
                      separators=(",", ":")) + "\n"
    target.write_text(text, encoding="utf-8", newline="\n")
    block = {
        "file": "maps/" + CURRENTS_FILE,
        "features": len(features),
        "bytes": len(text.encode("utf-8")),
        "counts": counts,
        "annual": True,
        # Контракт стабильности (V4c-b1-F1): слой объявляется всегда при успешной стадии.
        "overlay": CURRENTS_LAYER_ID,
        "params": {
            "stepDeg": float(kwargs.get("step_deg", STEP_DEG)),
            "maxStepsPerDirection": int(kwargs.get("max_steps_per_dir",
                                                   MAX_STEPS_PER_DIR)),
            "seedSpacingDeg": [effective_seed_lon, effective_seed_lat],
            "seedStepDeg": (effective_seed_lon
                            if effective_seed_lon == effective_seed_lat
                            else None),
            "seedLatMaxDeg": float(kwargs.get("seed_lat_max",
                                              SEED_LAT_MAX)),
            "latLimitDeg": float(kwargs.get("lat_limit_deg",
                                            LAT_LIMIT_DEG)),
            "minLengthDeg": float(kwargs.get("min_length_deg",
                                             MIN_LINE_LENGTH_DEG)),
            "minSpeedMS": float(kwargs.get("min_speed_ms", SPEED_NONE_MS)),
            "colorByKind": {
                "1": {"kind": KIND_NAME[KIND_WARM],
                      "color": KIND_COLOR[KIND_WARM]},
                "2": {"kind": KIND_NAME[KIND_COLD],
                      "color": KIND_COLOR[KIND_COLD]},
                "3": {"kind": KIND_NAME[KIND_NEUTRAL],
                      "color": KIND_COLOR[KIND_NEUTRAL]},
            },
        },
    }
    layer = currents_layer_entry(collection, file=CURRENTS_FILE,
                                 digest=_sha256_file(target))
    return block, layer


def write_currents_overlay(maps, layer: dict | None, *, seed: str,
                           rng: str) -> dict:
    """Пишет/обновляет `maps/overlays.json` в `--export-only` (T13).

    В свежем каталоге export-only есть только карта течений, поэтому
    манифест содержит только слой `currents.lines`. Если `overlays.json`
    уже есть (например, экспорт в тот же каталог `--out`), он сохраняется:
    запись `currents.lines` заменяется/добавляется, остальные слои не
    трогаются. Манифест проверяется `validate_manifest` до записи.

    При битом/нечитаемом существующем манифесте (не JSON, чужая схема,
    `layers` не список) функция падает с понятной `ValueError` и не
    перезаписывает файл — чтобы не потерять чужие слои молча.
    """
    maps = Path(maps)
    target = maps / "overlays.json"
    manifest = None
    if target.is_file():
        raw = target.read_text(encoding="utf-8")
        try:
            loaded = json.loads(raw)
        except ValueError as err:
            raise ValueError(
                f"write_currents_overlay: существующий {target.name} не читается "
                f"как JSON: {err}") from err
        if not isinstance(loaded, dict):
            raise ValueError(
                "write_currents_overlay: существующий overlays.json должен быть "
                f"JSON-объектом, получен {type(loaded).__name__}")
        if loaded.get("schema") != OVERLAYS_SCHEMA:
            raise ValueError(
                "write_currents_overlay: существующий overlays.json имеет чужую "
                f"схему {loaded.get('schema')!r}, ожидалась {OVERLAYS_SCHEMA!r}")
        if not isinstance(loaded.get("layers"), list):
            raise ValueError(
                "write_currents_overlay: существующий overlays.json.layers должен "
                f"быть списком, получен {type(loaded.get('layers')).__name__}")
        manifest = loaded
    if manifest is None:
        manifest = {
            "schema": OVERLAYS_SCHEMA,
            "planet": {"seed": seed, "rng": rng, "revision": 1},
            "layers": [],
        }
    existing_layers = manifest.get("layers", [])
    layers = [item for item in existing_layers
              if not (isinstance(item, dict)
                      and item.get("id") == CURRENTS_LAYER_ID)]
    if layer is not None:
        layers.append(layer)
    manifest["layers"] = layers
    if layer is None and not layers:
        return {"file": None, "bytes": 0, "layers": 0}
    # Контракт V4c-b1-F1: слой currents.lines может быть пустым (0 features).
    # Это осознанно: стадия отработала, линий нет. Не валидируем как ошибку.
    errors = [e for e in validate_manifest(manifest, maps)
              if not (isinstance(e, str) and e.startswith("currents.lines: пустые features"))]
    if errors:
        raise ValueError("манифест оверлеев (export-only) невалиден: "
                         + "; ".join(errors))
    text = json.dumps(manifest, ensure_ascii=False, indent=2) + "\n"
    target.write_text(text, encoding="utf-8", newline="\n")
    return {"file": str(target), "bytes": len(text.encode("utf-8")),
            "layers": len(layers)}
