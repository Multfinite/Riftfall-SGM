# Журнал: landforms

## 2026-12-18 — LF-0 (ПУО, дизайн/план)

- Задача: `task_mxsycjfn_001j_inbjgt` (LF-0, Planner/Department).
- Вход изучен: `docs/contracts/phenomenon-plugin-system.md`, `tools/planet-gen/planetgen/plugins.py`, `plugins/plateau.py`, `plugins/volcano.py`, `planetgen/climate/terrain_flow.py`, `planetgen/climate/wind.py`, `planetgen/field.py`, `planetgen/params.py`, `tests/test_plugins.py`, `tests/test_terrain_wind.py`, `tests/test_relief.py`.
- Отсутствует: `docs/research/landforms-study.md` (не найдено в репозитории) — каталог форм нужно сверить после появления исследования.
- Выход: создан `docs/plans/landforms-design.md` (draft) — каталог landform-плагинов, сопоставление с plateau/volcano и terrain_flow, регистрация/маски/class grid+Mesh, параметры, ветровые эффекты, тесты, волны W-LF0..W-LF7, риски.
- Уточнение владельца учтено: нормализация в `planetgen/landforms/` + отдельная сущность на каждый вид формы (`forms/<name>.py`), legacy plateau/volcano сохраняют совместимость.
- Код не менялся, контракты не менялись, approved не ставился. Следующий шаг: W-LF1 (registry+adapter+перенос plateau/volcano) по решению КУО/КВУ.