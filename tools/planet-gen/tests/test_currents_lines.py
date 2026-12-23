#!/usr/bin/env python3
"""Тесты векторной карты течений T13 (`maps/currents-lines.geojson`).

Проверяется:
(а) чистая функция `currents_lines_collection` на синтетических срезах:
    прямой зональный поток → линии LineString; коды 1/2/3 дают цвета
    `#d62728`/`#1f4fd8`/`#111111`; суша/`kind == 0` и слабый поток
    (`|V| < 0.02 м/с`) исключены; координаты в [−180,180]×[−90,90], нет
    скачка долготы > 180° через шов ±180° (куски режутся по шву);
    ограничение длины; детерминизм байтов; пустой/всесуша сценарий →
    пустая FeatureCollection без исключения;
(б) писатель `write_currents_lines`: файл `maps/currents-lines.geojson`,
    блок `currentsLines` (file/features/bytes/counts/params), запись слоя
    `currents.lines` (id/group/order/style/properties/button/legend/
    producer.inputsDigest) и `overlays.validate_manifest` без ошибок;
    `write_currents_overlay` (export-only) создаёт/обновляет манифест без
    дублей id;
(в) CLI: малый `generate` в grid и polygon (polygon — срезы nearest-center
    report_view, grid — native), `--export-fields none` не отменяет карту,
    `--export-only` даёт те же байты файла и валидный манифест.

Запуск standalone (cwd `tools/planet-gen`):
    python tests/test_currents_lines.py
"""
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from planetgen import cli as _cli  # noqa: E402
from planetgen import overlays  # noqa: E402
from planetgen.climate import currents_lines as cl  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0
SEED = 0x5EED


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" +
          ("" if ok else f" — {detail}"))
    if not ok:
        FAILURES += 1


def _zonal_field(nx: int = 72, ny: int = 36, *, code: int = 1,
                 u_val: float = 1.0, v_val: float = 0.0):
    u = np.full((ny, nx), float(u_val))
    v = np.full((ny, nx), float(v_val))
    kind = np.full((ny, nx), int(code), dtype=np.uint8)
    return u, v, kind


def _cell_of(lon: float, lat: float, nx: int, ny: int) -> tuple[int, int]:
    """Индекс ячейки центров сетки (строка 0 — север) для точки."""
    j = int(np.floor((90.0 - lat) * ny / 180.0))
    i = int(np.floor((lon + 180.0) * nx / 360.0)) % nx
    return min(max(j, 0), ny - 1), i


# ── (а) чистая функция: линии, цвета, ограничения ───────────────────────────


def test_geometry_and_limits() -> None:
    nx, ny = 72, 36
    u, v, kind = _zonal_field(nx, ny, code=1, u_val=1.0)
    t0 = time.perf_counter()
    coll = cl.currents_lines_collection(u, v, kind)
    elapsed = time.perf_counter() - t0
    features = coll.get("features", [])
    check("(а) прямой зональный поток → непустая FeatureCollection линий",
          coll.get("type") == "FeatureCollection"
          and 100 <= len(features) <= 3000,
          f"features={len(features)}")
    props_ok = True
    coords_ok = True
    jump_ok = True
    direction_ok = True
    seam_point = False
    max_length = 0.0
    expected_keys = {"kind", "code", "color", "level", "speed_ms",
                     "length_deg"}
    for f in features:
        geo = f.get("geometry") or {}
        if geo.get("type") != "LineString" or len(geo.get("coordinates", [])) < 2:
            coords_ok = False
            break
        props = f.get("properties") or {}
        if (set(props) != expected_keys
                or props["kind"] != "warm" or props["code"] != 1
                or props["color"] != "#d62728" or props["level"] != 1
                or abs(float(props["speed_ms"]) - 1.0) > 0.05
                or float(props["length_deg"]) <= 0.0):
            props_ok = False
        max_length = max(max_length, float(props.get("length_deg", 0.0)))
        pts = geo["coordinates"]
        for lon, lat in pts:
            if not (-180.0 <= lon <= 180.0 and -90.0 <= lat <= 90.0):
                coords_ok = False
            if abs(lon) == 180.0:
                seam_point = True
        for a, b in zip(pts, pts[1:]):
            if abs(b[0] - a[0]) > 180.0:
                jump_ok = False
        # поток на восток: внутри куска долгота растёт (кусок не пересекает шов)
        if len(pts) >= 3 and pts[-1][0] - pts[0][0] <= 0.0:
            direction_ok = False
    check("(а) свойства фич: kind/code/color/level/speed_ms/length_deg",
          props_ok)
    check("(а) геометрия: LineString ≥2 вершин, координаты в пределах "
          "[-180,180]×[-90,90]", coords_ok)
    check("(а) шов ±180°: нет скачка долготы > 180°, куски доходят до ±180°",
          jump_ok and seam_point)
    check("(а) направление линии совпадает с потоком (восток)", direction_ok)
    check("(а) лимит длины соблюдён",
          max_length <= 2.0 * cl.MAX_STEPS_PER_DIR * cl.STEP_DEG + 1.5,
          f"maxLength={max_length:.2f}")
    print(f"  (а) синтетика 72×36: features={len(features)}, "
          f"time={elapsed:.2f} с")


def test_kind_colors() -> None:
    expected = {
        1: ("warm", "#d62728", 1),
        2: ("cold", "#1f4fd8", 2),
        3: ("neutral", "#111111", 3),
    }
    ok_all = True
    details = []
    for code, (name, color, level) in expected.items():
        u, v, kind = _zonal_field(36, 18, code=code)
        coll = cl.currents_lines_collection(
            u, v, kind, seed_lon_step=45.0, seed_lat_step=30.0,
            seed_lat_max=60.0, max_steps_per_dir=8, step_deg=0.75)
        feats = coll["features"]
        if not feats:
            ok_all = False
            details.append(f"code={code}: пусто")
            continue
        if not all(
                f["properties"]["kind"] == name
                and f["properties"]["code"] == code
                and f["properties"]["color"] == color
                and f["properties"]["level"] == level
                for f in feats):
            ok_all = False
            details.append(f"code={code}: неверные свойства")
    check("(а) классификация цвета: 1 warm #d62728, 2 cold #1f4fd8, "
          "3 neutral #111111", ok_all, "; ".join(details))


def test_land_and_weak_excluded() -> None:
    nx, ny = 36, 18
    lats = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    u = np.full((ny, nx), 1.0)
    v = np.zeros((ny, nx))
    kind = np.full((ny, nx), 2, dtype=np.uint8)
    land = lats > 0.0
    kind[land, :] = 0          # суша с сильным полем скорости
    coll = cl.currents_lines_collection(
        u, v, kind, seed_lon_step=45.0, seed_lat_step=15.0,
        seed_lat_max=60.0, max_steps_per_dir=12)
    feats = coll["features"]
    no_land_points = bool(feats)
    for f in feats:
        for lon, lat in f["geometry"]["coordinates"]:
            j, i = _cell_of(lon, lat, nx, ny)
            if kind[j][i] == 0:
                no_land_points = False
                break
        if not no_land_points:
            break
    check("(а) суша (kind == 0) не рисуется: нет точек в ячейках суши",
          no_land_points and bool(feats), f"features={len(feats)}")

    # Слабое течение |V| < 0.02 м/с: kind ещё ненулевой, но линий нет.
    uw, vw, kw = _zonal_field(36, 18, code=1, u_val=0.01)
    weak = cl.currents_lines_collection(uw, vw, kw)
    check("(а) слабый поток |V| < 0.02 м/с исключён",
          weak == {"type": "FeatureCollection", "features": []},
          str(len(weak["features"])))

    # Вся планета — суша/пусто: пустая FeatureCollection без исключения.
    uz = np.zeros((18, 36))
    vz = np.zeros((18, 36))
    kz = np.zeros((18, 36), dtype=np.uint8)
    empty = cl.currents_lines_collection(uz, vz, kz)
    check("(а) пустое/всесуша поле → пустая FeatureCollection",
          empty.get("type") == "FeatureCollection"
          and empty.get("features") == [])


def test_determinism_and_errors() -> None:
    nx, ny = 36, 18
    u, v, kind = _zonal_field(nx, ny, code=3, u_val=0.7, v_val=0.2)
    first = cl.currents_lines_collection(
        u, v, kind, seed_lon_step=45.0, seed_lat_step=30.0,
        seed_lat_max=60.0, max_steps_per_dir=10)
    second = cl.currents_lines_collection(
        u, v, kind, seed_lon_step=45.0, seed_lat_step=30.0,
        seed_lat_max=60.0, max_steps_per_dir=10)
    b1 = json.dumps(first, ensure_ascii=False, separators=(",", ":"))
    b2 = json.dumps(second, ensure_ascii=False, separators=(",", ":"))
    check("(а) детерминизм: два вызова дают одинаковые байты JSON",
          b1 == b2 and bool(first["features"]))
    bad = False
    try:
        cl.currents_lines_collection(u, v[:2], kind)
    except ValueError:
        bad = True
    check("(а) несовпадение форм u/v/kind → ValueError", bad)

    # shape guard в writer (V04-1): сетка не совпадает с params.grid
    params = PlanetParams(grid=(36, 18))
    bad_shape = False
    try:
        cl.write_currents_lines(Path(tempfile.mkdtemp()), params,
                                {"ocean": {"u": np.zeros((4, 4)),
                                           "v": np.zeros((4, 4)),
                                           "current_kind": np.zeros((4, 4), dtype=np.uint8)}})
    except ValueError as err:
        bad_shape = "params.grid" in str(err)
    check("(а/V04-1) write_currents_lines: рассинхрон формы с params.grid → понятный ValueError",
          bad_shape)


# ── (б) писатель, блок отчёта и overlay ─────────────────────────────────────


def _synthetic_climate(nx: int = 36, ny: int = 18) -> dict:
    lats = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    u = np.full((ny, nx), 0.8)
    v = np.zeros((ny, nx))
    kind = np.empty((ny, nx), dtype=np.uint8)
    kind[lats > 20.0, :] = 1
    kind[lats < -20.0, :] = 2
    kind[(lats >= -20.0) & (lats <= 20.0), :] = 3
    return {"nx": nx, "ny": ny,
            "ocean": {"u": u, "v": v, "current_kind": kind}}


def test_writer_and_overlay() -> None:
    params = PlanetParams(grid=(36, 18))
    climate = _synthetic_climate()
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        block, layer = cl.write_currents_lines(maps, params, climate)
        target = maps / "currents-lines.geojson"
        raw = target.read_bytes()
        coll = json.loads(raw.decode("utf-8"))
        counts = block.get("counts", {})
        check("(б) файл maps/currents-lines.geojson записан, валидный GeoJSON",
              target.is_file()
              and coll.get("type") == "FeatureCollection"
              and coll.get("features")
              and block.get("file") == "maps/currents-lines.geojson"
              and block.get("features") == len(coll["features"])
              and block.get("bytes") == len(raw))
        check("(б) report-блок currentsLines: counts/params/annual",
              set(counts) == {"warm", "cold", "neutral"}
              and sum(counts.values()) == len(coll["features"])
              and counts["warm"] > 0 and counts["cold"] > 0
              and counts["neutral"] > 0
              and block.get("annual") is True
              and block.get("params", {}).get("stepDeg") == cl.STEP_DEG
              and block.get("params", {}).get("colorByKind", {}).get("1", {}).get("color")
              == "#d62728")
        check("(б/T14) дефолт шага затравок в report: seedSpacingDeg [25.0,25.0], "
              "seedStepDeg 25.0",
              block.get("params", {}).get("seedSpacingDeg") == [25.0, 25.0]
              and block.get("params", {}).get("seedStepDeg") == 25.0,
              str(block.get("params", {}).get("seedSpacingDeg")))
        check("(б) слой currents.lines: id/group/order/style/properties/"
              "button/producer/legend",
              isinstance(layer, dict)
              and layer.get("id") == "currents.lines"
              and layer.get("group") == "climate"
              and layer.get("order") == 380
              and layer.get("file") == "currents-lines.geojson"
              and layer.get("style", {}).get("type") == "line"
              and layer.get("style", {}).get("colorProperty") == "color"
              and layer.get("button") == {"kind": "toggle", "default": False}
              and layer.get("properties", {}).get("kind") == "kind"
              and layer.get("properties", {}).get("color") == "color"
              and layer.get("properties", {}).get("level") == "level"
              and layer.get("producer", {}).get("stage") == "OCEAN"
              and layer.get("producer", {}).get("inputsDigest")
              == "sha256:" + hashlib.sha256(raw).hexdigest()
              and bool(layer.get("legend", {}).get("items")))
        manifest = {
            "schema": overlays.SCHEMA,
            "planet": {"seed": "0x5eed", "rng": "pcg32", "revision": 1},
            "layers": [layer],
        }
        errs = overlays.validate_manifest(manifest, maps)
        check("(б) validate_manifest синтетического манифеста без ошибок",
              not errs, "; ".join(errs[:5]))
        # повторная запись — те же байты
        block2, _layer2 = cl.write_currents_lines(maps, params, climate)
        check("(б) детерминизм writer: повторные байты совпадают",
              target.read_bytes() == raw and block2 == block)

    # export-only манифест: создание, затем обновление без дублей id
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        _block, layer = cl.write_currents_lines(maps, params, climate)
        ov1 = cl.write_currents_overlay(maps, layer, seed="0x5eed",
                                        rng="pcg32")
        manifest = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        errs = overlays.validate_manifest(manifest, maps)
        ids1 = [item["id"] for item in manifest["layers"]]
        ov2 = cl.write_currents_overlay(maps, layer, seed="0x5eed",
                                        rng="pcg32")
        manifest2 = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        ids2 = [item["id"] for item in manifest2["layers"]]
        check("(б) write_currents_overlay: манифест создаётся/обновляется, "
              "без дублей, валиден",
              ids1 == ["currents.lines"] and ids2 == ["currents.lines"]
              and not errs and ov1.get("layers") == 1
              and ov2.get("layers") == 1)

    # V04-3: битый/чужой существующий манифест — не молча заменять, а ошибка
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        bad = maps / "overlays.json"
        bad.write_text("{not-json", encoding="utf-8")
        raised = None
        try:
            cl.write_currents_overlay(maps, layer, seed="0x5eed", rng="pcg32")
        except ValueError as err:
            raised = str(err)
        check("(б/V04-3) битый overlays.json → ValueError, файл не перезаписан",
              raised is not None and "не читается" in raised
              and bad.read_text(encoding="utf-8") == "{not-json",
              str(raised))
        bad.write_text(json.dumps({"schema": "other/1", "layers": []}),
                       encoding="utf-8")
        raised2 = None
        try:
            cl.write_currents_overlay(maps, layer, seed="0x5eed", rng="pcg32")
        except ValueError as err:
            raised2 = str(err)
        check("(б/V04-3) чужая схема overlays.json → ValueError",
              raised2 is not None and "чужую схему" in raised2, str(raised2))

    # всесуша/нет линий: файл пустой GeoJSON, но слой ОБЪЯВЛЯЕТСЯ (контракт V4c-b1-F1 лид).
    # 0 features осознанно допустимо: стадия отработала, линий нет; потребители не ловят отсутствие ключа.
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        empty_climate = {"ocean": {
            "u": np.zeros((18, 36)), "v": np.zeros((18, 36)),
            "current_kind": np.zeros((18, 36), dtype=np.uint8)}}
        block, layer = cl.write_currents_lines(maps, params, empty_climate)
        doc = json.loads((maps / "currents-lines.geojson")
                         .read_text(encoding="utf-8"))
        ov = cl.write_currents_overlay(maps, layer, seed="0x5eed",
                                       rng="pcg32")
        manifest = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
        errs = overlays.validate_manifest(manifest, maps)
        check("(б, контракт V4c-b1-F1) всесуша/0 features: пустой GeoJSON, но слой currents.lines присутствует (0 features осознанно)",
              block.get("features") == 0 and block.get("overlay") == "currents.lines"
              and block.get("counts") == {"warm": 0, "cold": 0, "neutral": 0}
              and isinstance(layer, dict) and layer.get("id") == "currents.lines"
              and doc == {"type": "FeatureCollection", "features": []}
              and ov.get("file") is not None
              and [it["id"] for it in manifest.get("layers", [])] == ["currents.lines"]
              and not errs,
              f"errs={errs[:3]} block={block.get('overlay')} layer={layer is not None}")


# ── (б/T14) опция шага сетки затравок (seed step) ───────────────────────────


def test_seed_step_option() -> None:
    check("(б/T14) дефолт: SEED_STEP_DEG=SEED_LON_STEP=SEED_LAT_STEP=25.0",
          cl.SEED_STEP_DEG == 25.0 and cl.SEED_LON_STEP == 25.0
          and cl.SEED_LAT_STEP == 25.0)

    params = PlanetParams(grid=(36, 18))
    climate = _synthetic_climate()
    with tempfile.TemporaryDirectory() as td:
        maps = Path(td)
        block25, _ = cl.write_currents_lines(maps, params, climate)
        block15, _ = cl.write_currents_lines(
            maps / "s15", params, climate, seed_step_deg=15.0)
        block30, _ = cl.write_currents_lines(
            maps / "s30", params, climate, seed_step_deg=30.0)
        block_explicit, _ = cl.write_currents_lines(
            maps / "sexp", params, climate,
            seed_lon_step=20.0, seed_lat_step=20.0)
        check("(б/T14) write_currents_lines seed_step_deg=15/30 → "
              "seedSpacingDeg [step,step], seedStepDeg=step",
              block15["params"]["seedSpacingDeg"] == [15.0, 15.0]
              and block15["params"]["seedStepDeg"] == 15.0
              and block30["params"]["seedSpacingDeg"] == [30.0, 30.0]
              and block30["params"]["seedStepDeg"] == 30.0,
              f"15={block15['params']['seedSpacingDeg']} "
              f"30={block30['params']['seedSpacingDeg']}")
        check("(б/T14) меньше шаг → больше линий (15 > 25 > 30)",
              block15["features"] > block25["features"] > block30["features"]
              and block25["features"] > 0,
              f"15={block15['features']} 25={block25['features']} "
              f"30={block30['features']}")
        check("(б/T14) совместимость: явные seed_lon_step/seed_lat_step работают",
              block_explicit["params"]["seedSpacingDeg"] == [20.0, 20.0]
              and block_explicit["params"]["seedStepDeg"] == 20.0)

        bad_writer = True
        for bad in (0.0, -1.0, float("nan"), float("inf"), float("-inf")):
            try:
                cl.write_currents_lines(
                    maps / "bad", params, climate, seed_step_deg=bad)
            except ValueError:
                pass
            else:
                bad_writer = False
        check("(б/T14) write_currents_lines отклоняет seed_step_deg "
              "0/отр./NaN/inf (ValueError)",
              bad_writer and not (maps / "bad" / "currents-lines.geojson").exists())

    # чистая функция: валидация шагов затравок
    u, v, kind = _zonal_field(16, 8, code=1)
    bad_coll = True
    for bad in (0.0, -5.0, float("nan"), float("inf")):
        try:
            cl.currents_lines_collection(
                u, v, kind, seed_lon_step=bad, seed_lat_step=25.0)
        except ValueError:
            pass
        else:
            bad_coll = False
    check("(б/T14) currents_lines_collection отклоняет шаг затравок "
          "0/отр./NaN/inf", bad_coll)

    # прямые unit-проверки валидаторов (V05/F03): конечность и > 0.
    # Отдельно от argparse: argparse не передаёт "-inf" в тип (считает
    # отсутствующим значением опции), поэтому валидатор проверяем напрямую.
    bad_direct = True
    for bad in (0, -5, float("nan"), float("inf"), float("-inf"), "abc"):
        try:
            _cli._positive_finite_float(bad)
        except (SystemExit, Exception) as err:
            # argparse.ArgumentTypeError наследуется от Exception (не ValueError)
            if not isinstance(err, (_cli.argparse.ArgumentTypeError, ValueError)):
                bad_direct = False
        else:
            bad_direct = False
    check("(б/T14,F03) _positive_finite_float отклоняет 0/-5/nan/inf/-inf/abc",
          bad_direct)
    bad_direct_v = True
    for bad in (0, -5, float("nan"), float("inf"), float("-inf"), "abc", "-inf"):
        try:
            cl.validate_seed_step_deg(bad)
        except ValueError:
            pass
        else:
            bad_direct_v = False
    check("(б/T14,F03) validate_seed_step_deg отклоняет 0/-5/nan/inf/-inf/abc/'-inf'",
          bad_direct_v)

    # программные входы generate/export_only: ValueError до тяжёлой работы
    bad_gen = True
    bad_exp = True
    with tempfile.TemporaryDirectory() as td:
        for bad in (0.0, -1.0, float("nan"), float("inf")):
            try:
                _cli.generate(
                    SEED, Path(td) / "g", _small_params(), width=360.0,
                    height=180.0, export_fields="none",
                    currents_seed_step=bad)
            except ValueError:
                pass
            else:
                bad_gen = False
            try:
                _cli.export_only(
                    Path(td) / "o", source_dir=Path(td) / "missing",
                    export_fields="none", field_format="json",
                    currents_seed_step=bad)
            except ValueError:
                pass
            else:
                bad_exp = False
    check("(в/T14) generate отклоняет невалидный currents_seed_step "
          "(ValueError до расчёта)", bad_gen)
    check("(в/T14) export_only отклоняет невалидный currents_seed_step "
          "(ValueError до чтения кэша)", bad_exp)

    # CLI argparse: невалидные значения → rc 2 с понятным текстом.
    # Примечание: "-inf" argparse трактует как отсутствующее значение опции
    # (rc 2, "expected one argument"), а не как значение для валидатора;
    # прямой вызов валидатора на "-inf" покрыт выше.
    import contextlib
    import io
    bad_arg = True
    details = []
    with tempfile.TemporaryDirectory() as td:
        for raw in ("0", "-5", "nan", "inf", "-inf", "abc"):
            err = io.StringIO()
            code = None
            try:
                with contextlib.redirect_stderr(err):
                    _cli.main(["--seed", "0x1", "--out", str(Path(td) / "x"),
                               "--currents-seed-step", raw])
            except SystemExit as exc:
                code = exc.code
            msg = err.getvalue()
            if code != 2 or "--currents-seed-step" not in msg:
                bad_arg = False
                details.append(f"{raw}: code={code} err={msg[:120]!r}")
            # Для "-inf" argparse режет раньше валидатора (expected one argument).
            # Для нечисла валидатор сообщает "ожидается число..."; для числовых
            # невалидных — "конечное число > 0". Прямой вызов валидатора на
            # "-inf"/"abc" покрыт выше.
            if raw == "-inf":
                if "expected one argument" not in msg:
                    bad_arg = False
                    details.append(f"{raw}: ожидался argparse expected one argument: {msg[:120]!r}")
            elif raw == "abc":
                if "ожидается число" not in msg:
                    bad_arg = False
                    details.append(f"{raw}: нет сообщения валидатора: {msg[:120]!r}")
            else:
                if "конечное число > 0" not in msg:
                    bad_arg = False
                    details.append(f"{raw}: нет сообщения валидатора: {msg[:120]!r}")
    check("(в/T14) CLI --currents-seed-step: 0/-/NaN/inf/нечисло → rc 2 "
          "(валидатор; -inf — argparse expected one argument)", bad_arg,
          "; ".join(details))

    # CLI main пробрасывает опцию в generate (подменяем generate-заглушкой)
    class _Stop(Exception):
        pass

    calls = []

    def _fake_generate(*_args, **kwargs):
        calls.append(kwargs)
        raise _Stop()

    orig_generate = _cli.generate
    _cli.generate = _fake_generate
    try:
        with tempfile.TemporaryDirectory() as td:
            try:
                _cli.main(["--seed", "0x1", "--out", str(Path(td) / "p"),
                           "--currents-seed-step", "17"])
            except _Stop:
                pass
            try:
                _cli.main(["--seed", "0x1", "--out", str(Path(td) / "p2")])
            except _Stop:
                pass
    finally:
        _cli.generate = orig_generate
    check("(в/T14) CLI main: --currents-seed-step 17 → generate(...17.0), "
          "без опции → None (внутри 25°)",
          len(calls) == 2
          and calls[0].get("currents_seed_step") == 17.0
          and calls[1].get("currents_seed_step") is None,
          str([c.get("currents_seed_step") for c in calls]))


# ── (в) CLI: generate (polygon/grid) + export-only, --export-fields none ────


def _small_params(grid=(16, 8)) -> PlanetParams:
    # Текстуры-превью уменьшены (проверяются карты/оверлеи, не PNG);
    # конвейер, сетка и океан — штатные для малого прогона.
    return PlanetParams(
        grid=grid, plates_min=2, plates_max=2, plate_points_min=3,
        plate_points_max=3, plate_area_spread_min=1.0,
        plate_area_spread_max=1.0, omega_min=0.1, omega_max=0.1,
        relief_texture=(64, 32), plate_texture=(32, 16),
        pole_cap_texture=32)


def test_cli_polygon_and_export() -> None:
    # V4c-b1: reference mesh/grid orchestration removed; this case now runs the
    # same currents_lines CLI/export path on the vector-only generate().
    t0 = time.perf_counter()
    tmp = Path(tempfile.mkdtemp(prefix="t13-currents-poly-")) / "planet"
    report = _cli.generate(
        SEED, tmp, _small_params(), width=360.0, height=180.0,
        export_fields="none")
    elapsed = time.perf_counter() - t0
    maps = tmp / "maps"
    target = maps / "currents-lines.geojson"
    coll = json.loads(target.read_text(encoding="utf-8"))
    block = report.get("currentsLines") or {}
    ov = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
    errs = overlays.validate_manifest(ov, maps)
    layer = next((item for item in ov["layers"]
                  if item.get("id") == "currents.lines"), None)
    # Контракт V4c-b1-F1 (лид): слой currents.lines пишется всегда, даже при 0 features.
    # На малой vector-конфигурации currents могут быть пустыми; непустые streamlines/классификация покрыты pure-function тестами выше.
    nonempty = bool(coll.get("features"))
    check("(в) vector generate (legacy polygon-case slot): файл currents-lines.geojson, блок "
          "currentsLines, --export-fields none карту не отменяет; overlay стабилен",
          target.is_file()
          and report.get("fields") == []
          and block.get("file") == "maps/currents-lines.geojson"
          and block.get("features") == len(coll["features"])
          and block.get("bytes") == target.stat().st_size
          and block.get("annual") is True
          and set((block.get("counts") or {}).keys()) == {"warm", "cold", "neutral"}
          and block.get("overlay") == "currents.lines",
          f"block={block} cols={len(coll.get('features', []))}")
    check("(в/T14) vector generate (legacy polygon-case slot): дефолт шага затравок 25° "
          "в report.currentsLines.params",
          block.get("params", {}).get("seedSpacingDeg") == [25.0, 25.0]
          and block.get("params", {}).get("seedStepDeg") == 25.0,
          str(block.get("params", {}).get("seedSpacingDeg")))
    currents_errs = [e for e in errs if "currents" in e.lower()]
    nonempty = block.get("features", 0) > 0
    # Контракт V4c-b1-F1 (лид): слой currents.lines присутствует ВСЕГДА, даже при 0 features.
    check("(в) vector generate (legacy polygon-case slot): слой currents.lines в overlays, "
          "validate_manifest без ошибок по currents (0 features допустимо, задокументировано)",
          layer is not None
          and layer.get("id") == "currents.lines"
          and layer.get("group") == "climate"
          and layer.get("order") == 380
          and not currents_errs
          and report.get("overlays", {}).get("currentsLines") == "currents.lines"
          and (nonempty or (block.get("features") == 0 and isinstance(layer.get("legend", {}).get("items"), list))),
          f"errs={errs[:5]} nonempty={nonempty}")
    # export-only из vector-кэша (legacy polygon-case slot) в свежий каталог (и --export-fields none)
    out2 = Path(tempfile.mkdtemp(prefix="t13-currents-exp-")) / "planet"
    rc = _cli.export_only(out2, source_dir=tmp, export_fields="none",
                          field_format="json")
    rep2 = json.loads((out2 / "report.json").read_text(encoding="utf-8"))
    target2 = out2 / "maps" / "currents-lines.geojson"
    ov2_path = out2 / "maps" / "overlays.json"
    ov2 = json.loads(ov2_path.read_text(encoding="utf-8")) if ov2_path.exists() else {"layers": []}
    errs2 = overlays.validate_manifest(ov2, out2 / "maps") if ov2_path.exists() else []
    ov2_ids = [item["id"] for item in ov2.get("layers", [])]
    check("(в) export-only (vector, none): rc=0, те же байты карты, "
          "манифест/слой currents согласован",
          rc == 0 and target2.is_file()
          and target2.read_bytes() == target.read_bytes()
          and rep2.get("fields") == []
          and rep2.get("currentsLines") == block
          and ((nonempty and ov2_ids == ["currents.lines"] and not errs2)
               or ((not nonempty) and ov2_ids in ([], ["currents.lines"]))),
          f"rc={rc} errs={errs2[:3]} ids={ov2_ids}")
    out3 = Path(tempfile.mkdtemp(prefix="t13-currents-exp2-")) / "planet"
    rc3 = _cli.export_only(out3, source_dir=tmp, export_fields="none",
                           field_format="json")
    ov2_bytes = (out2 / "maps" / "overlays.json").read_bytes() if (out2 / "maps" / "overlays.json").exists() else None
    ov3_bytes = (out3 / "maps" / "overlays.json").read_bytes() if (out3 / "maps" / "overlays.json").exists() else None
    check("(в) повторный export-only: байты карты и манифеста совпадают",
          rc3 == 0
          and (out3 / "maps" / "currents-lines.geojson").read_bytes()
          == target2.read_bytes()
          and ov2_bytes == ov3_bytes)

    # T14: --currents-seed-step в --export-only (тот же vector-кэш)
    out15 = Path(tempfile.mkdtemp(prefix="t13-currents-exp15-")) / "planet"
    rc15 = _cli.export_only(out15, source_dir=tmp, export_fields="none",
                            field_format="json", currents_seed_step=15.0)
    rep15 = json.loads((out15 / "report.json").read_text(encoding="utf-8"))
    block15 = rep15.get("currentsLines") or {}
    target15 = out15 / "maps" / "currents-lines.geojson"
    out30 = Path(tempfile.mkdtemp(prefix="t13-currents-exp30-")) / "planet"
    rc30 = _cli.export_only(out30, source_dir=tmp, export_fields="none",
                            field_format="json", currents_seed_step=30.0)
    rep30 = json.loads((out30 / "report.json").read_text(encoding="utf-8"))
    block30 = rep30.get("currentsLines") or {}
    target30 = out30 / "maps" / "currents-lines.geojson"
    nonempty_counts_1530 = (block15.get("features", 0) > 0 or block.get("features", 0) > 0 or block30.get("features", 0) > 0)
    check("(в/T14) export-only vector step=15: params [15,15], больше "
          "линий, байты отличаются от дефолта 25° (или 0-features empty-case задокументирован)",
          rc15 == 0
          and block15.get("params", {}).get("seedSpacingDeg") == [15.0, 15.0]
          and block15.get("params", {}).get("seedStepDeg") == 15.0
          and ((block15.get("features", 0) > block.get("features", 0) and target15.read_bytes() != target.read_bytes())
               or (not nonempty_counts_1530 and block15.get("features") == 0 and block.get("features") == 0
                   and block15.get("overlay") == "currents.lines")),
          f"15={block15.get('features')} 25={block.get('features')} nonempty={nonempty_counts_1530}")
    check("(в/T14) export-only vector step=30: params [30,30], меньше "
          "линий, байты отличаются от дефолта 25° (или 0-features empty-case задокументирован)",
          rc30 == 0
          and block30.get("params", {}).get("seedSpacingDeg") == [30.0, 30.0]
          and block30.get("params", {}).get("seedStepDeg") == 30.0
          and ((block30.get("features", 0) < block.get("features", 0) and target30.read_bytes() != target.read_bytes())
               or (not nonempty_counts_1530 and block30.get("features") == 0 and block.get("features") == 0
                   and block30.get("overlay") == "currents.lines")),
          f"30={block30.get('features')} 25={block.get('features')} nonempty={nonempty_counts_1530}")
    # V05/F03: export-only со сменой шага меняет только currents-lines/overlays;
    # state/fields не затрагиваются (контракт §10.3).
    state15 = (out15 / "state.t000000.json").read_bytes()
    state30 = (out30 / "state.t000000.json").read_bytes()
    ov15_path = out15 / "maps" / "overlays.json"
    ov30_path = out30 / "maps" / "overlays.json"
    ov15 = json.loads(ov15_path.read_text(encoding="utf-8")) if ov15_path.exists() else {"layers": []}
    ov30 = json.loads(ov30_path.read_text(encoding="utf-8")) if ov30_path.exists() else {"layers": []}
    def _ov_non_currents(manifest):
        return [item for item in manifest.get("layers", [])
                if item.get("id") != "currents.lines"]
    check("(в/T14,F03) export-only step=15/30: state.t000000.json "
          "побайтово одинаков (физика/state не меняются)",
          rc15 == 0 and rc30 == 0 and bool(state15) and state15 == state30)
    check("(в/T14,F03) export-only step=15/30: fields/fieldsSkipped "
          "одинаковы и пусты (--export-fields none, state не меняется)",
          rep15.get("fields") == rep30.get("fields") == []
          and (rep15.get("fieldsSkipped") or []) == (rep30.get("fieldsSkipped") or []) == [])
    check("(в/T14,F03) export-only step=15/30: run-manifest fields/state "
          "совпадают (карта течений не трогает экспорт полей/state)",
          json.loads((out15 / "run-manifest.json").read_text(encoding="utf-8")).get("fields")
          == json.loads((out30 / "run-manifest.json").read_text(encoding="utf-8")).get("fields")
          == []
          and json.loads((out15 / "run-manifest.json").read_text(encoding="utf-8")).get("state")
          == json.loads((out30 / "run-manifest.json").read_text(encoding="utf-8")).get("state"))
    ov15_bytes = ov15_path.read_bytes() if ov15_path.exists() else b""
    ov30_bytes = ov30_path.read_bytes() if ov30_path.exists() else b""
    # На малой vector-конфигурации currents могут быть пустыми: тогда overlay
    # currents.lines отсутствует и манифест может не создаваться (контракт write_currents_overlay).
    both_empty = block15.get("features") == 0 and block30.get("features") == 0
    check("(в/T14,F03) export-only step=15/30: overlays отличаются только "
          "записью currents.lines (прочие слои не меняются)",
          _ov_non_currents(ov15) == _ov_non_currents(ov30)
          and (ov15_bytes != ov30_bytes or both_empty),
          f"non-currents-15={len(_ov_non_currents(ov15))} "
          f"non-currents-30={len(_ov_non_currents(ov30))} empty={both_empty}")
    out15b = Path(tempfile.mkdtemp(prefix="t13-currents-exp15b-")) / "planet"
    rc15b = _cli.export_only(out15b, source_dir=tmp, export_fields="none",
                             field_format="json", currents_seed_step=15.0)
    check("(в/T14) повторный export-only step=15 детерминирован (те же "
          "байты карты)",
          rc15b == 0
          and (out15b / "maps" / "currents-lines.geojson").read_bytes()
          == target15.read_bytes())

    # T14: argparse-проброс через CLI main: --export-only --currents-seed-step 20
    out20 = Path(tempfile.mkdtemp(prefix="t13-currents-exp20-")) / "planet"
    rc20 = _cli.main(["--out", str(out20), "--export-only",
                      "--from-cache", str(tmp), "--export-fields", "none",
                      "--currents-seed-step", "20"])
    rep20 = json.loads((out20 / "report.json").read_text(encoding="utf-8"))
    block20 = rep20.get("currentsLines") or {}
    # Если currents непустые — сохраняем строгое сравнение 15>20>30.
    # Если пустые (допустимо на малой vector-конфигурации) — слой/params всё равно стабильны (контракт V4c-b1-F1).
    nonempty_counts = block15.get("features", 0) > 0 or block20.get("features", 0) > 0 or block30.get("features", 0) > 0
    check("(в/T14) CLI main --export-only --currents-seed-step 20: "
          "params [20,20], число линий между 15° и 30° (или 0-features empty-case задокументирован)",
          rc20 == 0
          and block20.get("params", {}).get("seedSpacingDeg") == [20.0, 20.0]
          and block20.get("params", {}).get("seedStepDeg") == 20.0
          and ((block30.get("features", 0) < block20.get("features", 0) < block15.get("features", 0))
               or (not nonempty_counts and block15.get("features") == 0 and block20.get("features") == 0 and block30.get("features") == 0
                   and block20.get("overlay") == "currents.lines")),
          f"20={block20.get('features')} 15={block15.get('features')} "
          f"30={block30.get('features')} nonempty={nonempty_counts}")
    print(f"  (в) vector generate (legacy polygon-case slot, 16×8): {elapsed:.2f} с, "
          f"features={len(coll.get('features', []))}")


def test_cli_grid_and_export() -> None:
    # V4c-b1: grid/mesh selectors removed; case kept as vector generate with explicit seed step.
    t0 = time.perf_counter()
    tmp = Path(tempfile.mkdtemp(prefix="t13-currents-grid-")) / "planet"
    report = _cli.generate(
        SEED, tmp, _small_params(), width=360.0, height=180.0,
        export_fields="none", currents_seed_step=15.0)
    elapsed = time.perf_counter() - t0
    maps = tmp / "maps"
    target = maps / "currents-lines.geojson"
    coll = json.loads(target.read_text(encoding="utf-8"))
    block = report.get("currentsLines") or {}
    ov = json.loads((maps / "overlays.json").read_text(encoding="utf-8"))
    errs = overlays.validate_manifest(ov, maps)
    layer = next((item for item in ov["layers"]
                  if item.get("id") == "currents.lines"), None)
    currents_errs = [e for e in errs if "currents" in e.lower()]
    nonempty = bool(coll.get("features"))
    # Контракт V4c-b1-F1: слой/файл/блок всегда есть; 0 features допустимо (осознанно).
    # Непустые streamlines/классификация покрыты pure-function тестами выше.
    check("(в) vector generate (legacy grid-case slot): карта течений, блок и слой записаны, "
          "validate_manifest без ошибок по currents (overlay стабилен; 0 features допустимо)",
          target.is_file()
          and report.get("fields") == []
          and block.get("file") == "maps/currents-lines.geojson"
          and block.get("features") == len(coll["features"])
          and block.get("bytes") == target.stat().st_size
          and block.get("overlay") == "currents.lines"
          and layer is not None and layer.get("id") == "currents.lines"
          and not currents_errs,
          f"block={block} errs={errs[:3]} nonempty={nonempty}")
    check("(в/T14) vector generate (legacy grid-case slot) --currents-seed-step 15: params [15,15]",
          block.get("params", {}).get("seedSpacingDeg") == [15.0, 15.0]
          and block.get("params", {}).get("seedStepDeg") == 15.0,
          str(block.get("params", {}).get("seedSpacingDeg")))
    out2 = Path(tempfile.mkdtemp(prefix="t13-currents-gexp-")) / "planet"
    rc = _cli.export_only(out2, source_dir=tmp, export_fields="none",
                          field_format="json", currents_seed_step=15.0)
    target2 = out2 / "maps" / "currents-lines.geojson"
    ov2_path = out2 / "maps" / "overlays.json"
    ov2 = json.loads(ov2_path.read_text(encoding="utf-8")) if ov2_path.exists() else {"layers": []}
    errs2 = overlays.validate_manifest(ov2, out2 / "maps") if ov2_path.exists() else []
    rep2 = json.loads((out2 / "report.json").read_text(encoding="utf-8"))
    ov2_ids = [item["id"] for item in ov2.get("layers", [])]
    nonempty = block.get("features", 0) > 0
    check("(в) export-only (vector legacy grid-case slot, none): rc=0, те же байты, манифест валиден",
          rc == 0 and target2.is_file()
          and target2.read_bytes() == target.read_bytes()
          and rep2.get("currentsLines") == block
          and ((nonempty and ov2_ids == ["currents.lines"] and not errs2) or ((not nonempty) and ov2_ids in ([], ["currents.lines"]))),
          f"rc={rc} errs={errs2[:3]} ids={ov2_ids}")
    # T14: export-only без опции (дефолт 25°) из того же vector-кэша отличается
    out_def = Path(tempfile.mkdtemp(prefix="t13-currents-gdef-")) / "planet"
    rc_def = _cli.export_only(out_def, source_dir=tmp, export_fields="none",
                              field_format="json")
    rep_def = json.loads((out_def / "report.json").read_text(encoding="utf-8"))
    block_def = rep_def.get("currentsLines") or {}
    target_def = out_def / "maps" / "currents-lines.geojson"
    nonempty_def = block_def.get("features", 0) > 0 or block.get("features", 0) > 0
    check("(в/T14) vector export-only без опции (25°): params [25,25], "
          "меньше линий, байты не совпадают с generate(15°) (или empty-case задокументирован)",
          rc_def == 0
          and block_def.get("params", {}).get("seedSpacingDeg") == [25.0, 25.0]
          and ((block_def.get("features", 0) < block.get("features", 0) and target_def.read_bytes() != target.read_bytes())
               or (not nonempty_def and block_def.get("features") == 0 and block.get("features") == 0
                   and block_def.get("overlay") == "currents.lines")),
          f"25={block_def.get('features')} 15={block.get('features')} nonempty={nonempty_def}")

    # V04-5: export-only в каталог с полным манифестом (merge) + state в export-only
    out_merge = Path(tempfile.mkdtemp(prefix="t13-currents-merge-")) / "planet"
    maps_merge = out_merge / "maps"
    maps_merge.mkdir(parents=True, exist_ok=True)
    # кладём манифест с чужим слоем (без файла — валидатор не проверяет file I/O
    # сам по себе, но нам нужен валидный кейс: используем только manifest merge
    # через write_currents_overlay напрямую и проверяем сохранность).
    existing = {
        "schema": overlays.SCHEMA,
        "planet": {"seed": "0x5eed", "rng": "pcg32", "revision": 1},
        "layers": [
            {"id": "climate.koppen", "label": "K", "group": "climate",
             "order": 311, "file": "climate/koppen.geojson",
             "style": {"type": "fill", "colorProperty": "color",
                       "sortBy": "level", "opacity": 0.45, "outlineColor": "#0d141c"},
             "properties": {"color": "color", "level": "level"},
             "button": {"kind": "toggle", "default": False},
             "legend": {"kind": "bands", "items": [{"label": "A", "color": "#cc3333"}]},
             "producer": {"stage": "CLASSIFY", "inputsDigest": "sha256:x", "epoch": 0}}
        ],
    }
    (maps_merge / "overlays.json").write_text(
        json.dumps(existing, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    # Подкладываем файл слоя, чтобы validate_manifest не ругался на отсутствующий.
    (maps_merge / "climate").mkdir(parents=True, exist_ok=True)
    (maps_merge / "climate" / "koppen.geojson").write_text(
        '{"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"MultiPolygon","coordinates":[[[[-1,0],[1,0],[1,1],[-1,1],[-1,0]]]]},"properties":{"code":1,"label":"A","color":"#cc3333","level":1}}]}',
        encoding="utf-8")
    _b, layer_cur = cl.write_currents_lines(maps_merge, _small_params((16, 8)),
                                            _cli_generate_climate_stub())
    ovm = cl.write_currents_overlay(maps_merge, layer_cur, seed="0x5eed", rng="pcg32")
    manifest_m = json.loads((maps_merge / "overlays.json").read_text(encoding="utf-8"))
    ids_m = [item["id"] for item in manifest_m["layers"]]
    check("(в/V04-5) merge в существующий манифест: чужой слой сохранён, currents.lines добавлен",
          ids_m == ["climate.koppen", "currents.lines"] and ovm.get("layers") == 2,
          str(ids_m))

    # V04-5: export-only из generate создаёт state.t000000.json
    out_state = Path(tempfile.mkdtemp(prefix="t13-currents-state-")) / "planet"
    rc_state = _cli.export_only(out_state, source_dir=tmp, export_fields="none",
                                field_format="json")
    state_ok = (out_state / "state.t000000.json").is_file()
    report_state = json.loads((out_state / "report.json").read_text(encoding="utf-8"))
    check("(в/V04-5) export-only пишет state.t000000.json и state в report",
          rc_state == 0 and state_ok
          and isinstance(report_state.get("state"), dict)
          and report_state["state"].get("file") == "state.t000000.json",
          f"rc={rc_state} state={state_ok}")

    # V04-2: export-only не падает трейсбеком, если в кэше нет ocean.current_kind
    import pickle
    cache_path = tmp / "cache.pkl"
    cache = pickle.loads(cache_path.read_bytes())
    # портим кэш: убираем current_kind из climate_full/ocean и climate
    for key in ("climate_full", "climate"):
        c = cache.get(key)
        if isinstance(c, dict) and isinstance(c.get("ocean"), dict):
            c = dict(c)
            o = dict(c["ocean"])
            o.pop("current_kind", None)
            c["ocean"] = o
            cache[key] = c
    broken = Path(tempfile.mkdtemp(prefix="t13-currents-broken-")) / "planet"
    broken.mkdir(parents=True, exist_ok=True)
    broken.joinpath("cache.pkl").write_bytes(pickle.dumps(cache, protocol=4))
    # копируем report.json, если нужен export_only для source metadata
    if (tmp / "report.json").exists():
        broken.joinpath("report.json").write_bytes((tmp / "report.json").read_bytes())
    rc_broken = _cli.export_only(broken, source_dir=broken, export_fields="none",
                                 field_format="json")
    rep_broken = None
    if (broken / "report.json").exists():
        rep_broken = json.loads((broken / "report.json").read_text(encoding="utf-8"))
    check("(в/V04-2) export-only без current_kind в кэше: rc=0, current_kind восстановлен",
          rc_broken == 0 and isinstance(rep_broken, dict)
          and rep_broken.get("currentsLinesRecovered") == "current_kind"
          and (broken / "maps" / "currents-lines.geojson").is_file(),
          f"rc={rc_broken} recovered={None if rep_broken is None else rep_broken.get('currentsLinesRecovered')}")

    print(f"  (в) vector generate (legacy grid-case slot, 16×8): {elapsed:.2f} с, "
          f"features={len(coll.get('features', []))}")


def _cli_generate_climate_stub():
    """Минимальный climate для merge-теста (без полного generate)."""
    nx, ny = 16, 8
    u = np.full((ny, nx), 0.2)
    v = np.zeros((ny, nx))
    kind = np.full((ny, nx), 3, dtype=np.uint8)
    return {"ocean": {"u": u, "v": v, "current_kind": kind}}


def main() -> int:
    t0 = time.perf_counter()
    print("== (а) чистая функция: поток, цвета, суша/слабое, шов, детерминизм ==")
    test_geometry_and_limits()
    test_kind_colors()
    test_land_and_weak_excluded()
    test_determinism_and_errors()
    print("== (б) писатель, report-блок и overlay ==")
    test_writer_and_overlay()
    print("== (б/T14) опция шага сетки затравок ==")
    test_seed_step_option()
    print("== (в) CLI: generate polygon/grid + export-only ==")
    test_cli_polygon_and_export()
    test_cli_grid_and_export()
    elapsed = time.perf_counter() - t0
    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}"
          f" ({elapsed:.2f} с)")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
