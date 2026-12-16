---
id: audits.a1-c1-full-run
title: "Проверка условия C1 аудита A1: полный прогон planet-gen на итоговом main"
type: report
status: final
visibility: internal
updated: "2026-12-16"
---

# A1 condition C1 — full `planet-gen` run

- **Команда:** `python tools/run_tests.py --include planet-gen`
- **Контекст:** итоговый `agent/climate-spec7-polygons` после F01/F01R/`cf0cfd1`
  и слияния отчёта A1 (`c78d345`), до старта A2.
- **Результат:** `итог: 41/41 прошли за 525.6s` (exit 0).
- **Полный лог:** `Q:\Temp\Multfinite\opencode\full_planet_gen_tests_after_A1.log`.
- **Ключевые файлы:** `test_climate_integration.py` 112.3s OK,
  `test_field_export.py` 215.2s OK, `test_climate_outputs_mesh.py` 38.6s OK,
  `test_climate_pipeline_mesh.py` 11.2s OK, `test_climate_mesh.py` 31.4s OK.
- **Исполнитель:** КВУ (проверка ворот), без правок кода.

Условие C1 аудита A1 `docs/audits/A1-department-audit.md` выполнено.
