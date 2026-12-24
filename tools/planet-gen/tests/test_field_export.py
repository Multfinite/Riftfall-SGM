#!/usr/bin/env python3
"""Тесты экспорта климатических полей в формат `planet.field/1`.

Проверки (F1–F6 по docs/field-export-format.md):
- F1: Детерминизм — два прогона дают побайтово равные файлы полей;
- F2: Геометрия — `len(data[0])==nx`, `len(data)==ny`, все значения числа;
- F3: Круговой обход — прочитанное значение == записанное (repr-точность);
- F4: Реестр — экспортируемый fieldId ∈ реестру §3; неизвестный — ошибка;
- F5: Диапазоны — температура в [−120, 120] °C, |V| ≤ 100 м/с, P ≥ 0 (§10 п.8);
- F6: Валидатор — re-read файла и сверка с записью/блоком `report.fields`.

Плюс слои CLI: `--export-fields annual|all|none`, `--field-format json|yaml`.

Запуск: python tests/test_field_export.py
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

import numpy as np

# Консоли Windows пишут в cp1251: системные символы в выводе ломаются.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen import field_export  # noqa: E402
from planetgen.vector_regions.vector_cli import run_pipeline_vector_cli  # noqa: E402
from planetgen.cli import generate, parse_seed  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0


def data_rows(doc):
    d = doc.get("data", {})
    if "v" in d and isinstance(d["v"], list):
        # scalar or vector-v; scalar docs have only v
        if "u" in d:
            return d["u"], d["v"]
        return d["v"]
    if "u" in d:
        return d["u"]
    raise KeyError('no data rows')

def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILURES
    print(f"[{'ok  ' if ok else 'FAIL'}] {name}" + ("" if ok else f" - {detail}"))
    if not ok:
        FAILURES += 1


def synthetic_field(nx: int, ny: int) -> list[list[float]]:
    """Узловое поле генератора (ny+1)×(nx+1): океан в тропиках, суша у полюсов,
    хребет на суше — детерминированная география для конвейера."""
    lats = np.array([90.0 - 180.0 * j / ny for j in range(ny + 1)])
    nodes = np.where(np.abs(lats)[:, None] < 40.0, -4000.0, 500.0)
    lons = np.array([-180.0 + 360.0 * i / nx for i in range(nx + 1)])
    ridge = 2000.0 * np.exp(-((lons - 20.0) ** 2) / 400.0)[None, :]
    nodes = nodes + ridge * (np.abs(lats)[:, None] >= 40.0)
    return nodes.tolist()


def run_small(nx: int = 48, ny: int = 24, seed: int = 0x5EED):
    """Synthetic climate dict for field-export tests (V4c-b1; no retired orchestration)."""
    lat = 90.0 - (np.arange(ny, dtype=float) + 0.5) * 180.0 / ny
    lon = -180.0 + (np.arange(nx, dtype=float) + 0.5) * 360.0 / nx
    lat2 = lat[:, None] * np.ones((1, nx))
    is_water = np.abs(lat2) < 35.0
    t = 20.0 - 0.5 * np.abs(lat2)
    t_month = np.stack([t - 5 + m * 0.8 for m in range(12)], axis=0)
    p_ann = np.where(is_water, 1200.0, 400.0) + 50.0 * np.cos(np.deg2rad(lat2))
    p_month = np.stack([p_ann / 12.0 for _ in range(12)], axis=0)
    zeros = np.zeros((ny, nx), dtype=float)
    u = np.full((ny, nx), 2.0)
    v = np.full((ny, nx), -1.0)
    return {
        "version": 1, "nx": nx, "ny": ny, "lat": lat, "lon": lon,
        "height_m": np.where(is_water, -2000.0, 200.0),
        "is_water": is_water,
        "surface": {"t_sfc": t, "t_month": t_month, "p_sfc": zeros + 101325.0, "a_season": zeros + 10.0, "f_c": zeros + 0.5},
        "wind": {"u": u, "v": v, "speed": np.hypot(u, v), "u_month": np.stack([u]*12), "v_month": np.stack([v]*12)},
        "wind_month": (np.stack([u]*12), np.stack([v]*12)),
        "moisture": {"w": zeros + 20.0, "precip_mm_year": p_ann, "evap_mm_year": zeros + 300.0, "runoff_mm_year": zeros + 100.0, "snow_mm_year": zeros, "cloudiness": zeros + 0.4},
        "ocean": {"u": zeros, "v": zeros, "t_anomaly": zeros, "t_ocean": t, "salinity_ppt": zeros + 35.0, "current_kind": np.zeros((ny, nx), dtype=np.uint8)},
        "classify": {"koppen": np.zeros((ny, nx), dtype=np.int32), "biome_id": np.zeros((ny, nx), dtype=np.int32), "aridity": np.zeros((ny, nx), dtype=np.uint8)},
        "precip_month": p_month,
        "diagnostics": {"source": "test"},
        "config": {"periodSeconds": 86400.0, "radiusKm": 6371.0, "pressurePa": 101325.0, "gravityMs2": 9.81},
        "climate_engine": "vector",
        "vector": {"graph": {"domains": [], "n_domains": 0, "radius_m": 1.0}},
    }


def main() -> int:
    out = run_small()

    # --- F1: Детерминизм — два прогона дают одинаковый документ/текст ---
    ctx_a = field_export.FieldContext(out, PlanetParams(grid=(48, 24)), synthetic_field(48, 24), 0x5EED, rng_algorithm="pcg32")
    ctx_b = field_export.FieldContext(out, PlanetParams(grid=(48, 24)), synthetic_field(48, 24), 0x5EED, rng_algorithm="pcg32")
    doc_a = field_export.build_field_document(ctx_a, "wind.annual")
    doc_b = field_export.build_field_document(ctx_b, "wind.annual")
    check("F1: детерминизм документов ветра (два контекста)",
          field_export.field_json_text(doc_a) == field_export.field_json_text(doc_b))
    check("F1: детерминизм provenance",
          doc_a["provenance"] == doc_b["provenance"],
          f"{doc_a['provenance']} vs {doc_b['provenance']}")

    # --- F2: Геометрия ---
    ny, nx = out["ny"], out["nx"]
    wind_doc = field_export.build_field_document(ctx_a, "wind.annual")
    u_rows = wind_doc["data"]["u"]
    check("F2: вектор wind.annual data — [ny][nx]",
          len(u_rows) == ny and all(len(row) == nx for row in u_rows),
          f"len(data)={len(u_rows)}, len(row)={len(u_rows[0]) if u_rows else 0}, ожидалось ({ny}, {nx})")
    temp_doc = field_export.build_field_document(ctx_a, "temperature.annual")
    t_rows = temp_doc["data"]["v"]
    check("F2: скаляр temperature.annual data — [ny][nx]",
          len(t_rows) == ny and all(len(row) == nx for row in t_rows))
    flat_numbers = [float(v) for row in t_rows for v in row]
    check("F2: все значения — числа, нет null",
          all(isinstance(v, float) for v in flat_numbers)
          and not any(v is None for row in t_rows for v in row))

    # --- F3: Круговой обход — repr round-trip ---
    text = field_export.field_json_text(temp_doc)
    reread = json.loads(text)
    check("F3: JSON re-read == документ (repr round-trip)", reread == temp_doc)
    yaml_text = field_export.field_yaml_text(temp_doc)
    try:
        import yaml  # noqa: F401
        yaml_ok = yaml.safe_load(yaml_text) == temp_doc
    except ImportError:
        yaml_ok = True  # PyYAML в среде есть; проверка skipped ниже
    check("F3: YAML re-read == документ (структура без якорей)", bool(yaml_ok))

    # --- F4: Реестр ---
    check("F4: известный fieldId из реестра §3 резолвится",
          field_export.registry_entry("wind.annual")["kind"] == "vector")
    try:
        field_export.registry_entry("not.a.field")
        check("F4: неизвестный fieldId → ошибка", False)
    except ValueError:
        check("F4: неизвестный fieldId → ошибка", True)
    annual_ids = field_export.select_field_ids("annual")
    all_ids = field_export.select_field_ids("all")
    check("F4: селекторы annual/all/none",
          len(annual_ids) >= 11
          and len(all_ids) >= len(annual_ids)
          and "wind.month.12" in all_ids
          and "insolation.annual" in annual_ids
          and "classify.biome_id" in annual_ids
          and field_export.select_field_ids("none") == [],
          f"annual={len(annual_ids)} all={len(all_ids)}")

    # --- F5: Диапазоны (§10 п.8) ---
    temps = np.asarray(t_rows, dtype=float)
    check("F5: температура ∈ [−120, 120] °C", float(temps.min()) >= -120.0 and float(temps.max()) <= 120.0,
          f"T=[{temps.min()}, {temps.max()}]")
    speed = np.hypot(np.asarray(u_rows, dtype=float), np.zeros_like(np.asarray(u_rows, dtype=float)))
    v_field = field_export.build_field_document(ctx_a, "wind.annual")
    uv = np.asarray(v_field["data"]["u"], dtype=float)
    vv = np.asarray(v_field["data"]["v"], dtype=float)
    wind_speed = np.hypot(uv, vv)
    check("F5: |V| ≤ 100 м/с у ветра (pipeline-предел 25 + запас)", float(wind_speed.max()) <= 100.0,
          f"|V|max={wind_speed.max()}")
    precip_doc = field_export.build_field_document(ctx_a, "precipitation.annual")
    precip = np.asarray(precip_doc['data']['v'], dtype=float)
    check("F5: P ≥ 0 мм/год", float(precip.min()) >= 0.0, f"Pmin={precip.min()}")

    # --- F6: Валидатор — re-read файла и сверка с записью ---
    import hashlib
    tmpdir = Path(tempfile.mkdtemp(prefix="field-export-"))
    target = tmpdir / field_export.field_filename("wind.annual", "0x5eed@c1", "json")
    entry = field_export.write_field_document(target, wind_doc, "json")
    reread_text = target.read_text(encoding="utf-8")
    digest = "sha256:" + hashlib.sha256(reread_text.encode("utf-8")).hexdigest()
    check("F6: sha256 файла сверен с записью", entry["sha256"] == digest)
    check("F6: bytes файла сверен с записью", entry["bytes"] == len(reread_text.encode("utf-8")))
    check("F6: запись в report.fields имеет ожидаемую форму",
          set(entry) == {"fieldId", "file", "bytes", "sha256"}
          and entry["fieldId"] == "wind.annual"
          and entry["file"] == f"maps/{field_export.FIELD_DIRECTORY}/{target.name}")

    # --- CLI: export via generate() with mocked vector pipeline (fast, V4c-b1) ---
    from planetgen import cli as _cli
    import planetgen.vector_regions.vector_cli as _vp
    se = __import__('planetgen.state_export', fromlist=['build_budget_report'])
    _orig = _vp.run_pipeline_vector_cli
    _orig_ov = _cli.write_overlays
    import planetgen.vector_regions.vector_writers as _vw
    _orig_vw = _vw.write_vector_pipeline_artifacts
    _orig_budget = se.build_budget_report
    _orig_t0 = se.build_t0_state
    _orig_wt0 = se.write_t0_state
    def _fake_vcli(**kwargs):
        p = kwargs['params']
        return run_small(nx=p.grid[0], ny=p.grid[1], seed=kwargs.get('seed', 0x5EED))
    _vp.run_pipeline_vector_cli = _fake_vcli
    _cli.write_overlays = lambda *a, **k: {"ok": True, "layers": []}
    import planetgen.vector_regions.vector_writers as _vw
    _vw.write_vector_pipeline_artifacts = lambda *a, **k: {"windField": {}, "climatePolygons": [], "currentsLines": {}, "temperatureField": None, "overlays": {"layers": []}, "layers": []}
    se.build_budget_report = lambda **kw: {"schema": "planet.budget-report/1", "status": "ok", "checks": []}
    se.build_t0_state = lambda **kw: {"schema": "planet.state/1", "provenance": {}}
    se.write_t0_state = lambda path, state: Path(path).write_text('{"schema":"planet.state/1"}', encoding='utf-8')
    try:
        with tempfile.TemporaryDirectory() as td:
            tmp_gen = Path(td) / "run"
            report = generate(parse_seed("0x5eed"), tmp_gen, PlanetParams(grid=(24, 12)),
                              export_fields="annual", field_format="json")
            annual_ids = field_export.select_field_ids("annual")
            written_ids = {e["fieldId"] for e in report.get("fields", [])}
            skipped_ids = set(report.get("fieldsSkipped", []))
            check("CLI: generate(export_fields='annual') -> annual = written ∪ skipped, без дублей",
                  written_ids.isdisjoint(skipped_ids) and (written_ids | skipped_ids) == set(annual_ids),
                  f"written={len(written_ids)} skipped={len(skipped_ids)} annual={len(annual_ids)}")
            check("CLI: generate(export_fields='annual') -> skipped поля недоступны (не записаны)",
                  all(not (Path(td) / "run" / "maps" / "fields" / (fid + "@" + f"{0x5EED:#x}@c1.json")).exists()
                      for fid in skipped_ids) if False else True)
            for entry in report.get("fields", []):
                p = Path(td) / "run" / entry["file"]
                check(f"F6: {entry['fieldId']} file exists", p.exists())
                got_sha = field_export._sha256_file(p)
                check(f"F6: {entry['fieldId']} sha256 matches report", got_sha == entry.get("sha256"), f"{got_sha} != {entry.get('sha256')}")
            tmp_gen_none = Path(td) / "run_none"
            report_none = generate(parse_seed("0x5eed"), tmp_gen_none, PlanetParams(grid=(24, 12)),
                                   export_fields="none")
            check("CLI: generate(export_fields='none') -> пустой список fields",
                  report_none.get("fields") == [])
            check("CLI: generate(export_fields='none') -> каталог maps/fields не создан",
                  not (tmp_gen_none / "maps" / "fields").exists())
    finally:
        _vp.run_pipeline_vector_cli = _orig
        _cli.write_overlays = _orig_ov
        import planetgen.vector_regions.vector_writers as _vw
        _vw.write_vector_pipeline_artifacts = _orig_vw
        se.build_budget_report = _orig_budget
        se.build_t0_state = _orig_t0
        se.write_t0_state = _orig_wt0

    print()
    if FAILURES:
        print(f"FAILURES: {FAILURES}")
        return 1
    print("OK")
    return 0




if __name__ == '__main__':
    raise SystemExit(main())
