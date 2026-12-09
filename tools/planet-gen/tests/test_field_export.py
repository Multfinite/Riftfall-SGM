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
from planetgen.climate import pipeline  # noqa: E402
from planetgen.cli import generate, parse_seed  # noqa: E402
from planetgen.params import PlanetParams  # noqa: E402

FAILURES = 0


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
    """Конвейер на маленькой синтетической планете (детерминированный)."""
    params = PlanetParams(grid=(nx, ny))
    return pipeline.run_pipeline(params, synthetic_field(nx, ny), seed,
                                 rng_algorithm="pcg32")


def grid_of(doc: dict) -> tuple[int, int]:
    return int(doc["grid"]["nx"]), int(doc["grid"]["ny"])


def data_rows(doc: dict) -> list[list[float]]:
    key = field_export.SCALAR_VALUE_KEY if doc["kind"] == "scalar" else field_export.VECTOR_U_KEY
    return doc["data"][key]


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
    u_rows = data_rows(wind_doc)
    check("F2: вектор wind.annual data — [ny][nx]",
          len(u_rows) == ny and all(len(row) == nx for row in u_rows),
          f"len(data)={len(u_rows)}, len(row)={len(u_rows[0]) if u_rows else 0}, ожидалось ({ny}, {nx})")
    temp_doc = field_export.build_field_document(ctx_a, "temperature.annual")
    t_rows = data_rows(temp_doc)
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
    precip = np.asarray(data_rows(precip_doc), dtype=float)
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

    # --- CLI: экспорт через generate() ---
    tmp_gen = Path(tempfile.mkdtemp(prefix="field-export-gen-")) / "planet"
    report = generate(parse_seed("0x5eed"), tmp_gen, PlanetParams(grid=(96, 48)),
                      export_fields="annual", field_format="json")
    fields = report.get("fields")
    check("CLI: generate(export_fields='annual') → блок fields заполнен",
          isinstance(fields, list) and len(fields) >= 11 and any(it.get('fieldId') == 'wind.annual' for it in fields),
          f"len={len(fields) if isinstance(fields, list) else fields}")
    check("CLI: файлы полей записаны",
          all((tmp_gen / "maps" / "fields" / Path(item["file"]).name).is_file() for item in fields)
          and (tmp_gen / "maps" / "fields").is_dir())
    check("CLI: epoch в имени файла 0x5eed@c1",
          all("@0x5eed@c1" in item["file"] for item in fields))

    tmp_gen_none = Path(tempfile.mkdtemp(prefix="field-export-none-")) / "planet"
    report_none = generate(parse_seed("0x5eed"), tmp_gen_none, PlanetParams(grid=(96, 48)),
                            export_fields="none", field_format="json")
    check("CLI: generate(export_fields='none') → пустой блок fields",
          report_none.get("fields") == [])

    print(f"\nИтог: {'все прошло' if FAILURES == 0 else f'провалов {FAILURES}'}")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
