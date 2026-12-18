# Журнал: landforms

## 2026-12-18 — LF-0 (ПУО, дизайн/план)

- Задача: `task_mxsycjfn_001j_inbjgt` (LF-0, Planner/Department).
- Вход изучен: `docs/contracts/phenomenon-plugin-system.md`, `tools/planet-gen/planetgen/plugins.py`, `plugins/plateau.py`, `plugins/volcano.py`, `planetgen/climate/terrain_flow.py`, `planetgen/climate/wind.py`, `planetgen/field.py`, `planetgen/params.py`, `tests/test_plugins.py`, `tests/test_terrain_wind.py`, `tests/test_relief.py`.
- Отсутствует: `docs/research/landforms-study.md` (не найдено в репозитории) — каталог форм нужно сверить после появления исследования.
- Выход: создан `docs/plans/landforms-design.md` (draft) — каталог landform-плагинов, сопоставление с plateau/volcano и terrain_flow, регистрация/маски/class grid+Mesh, параметры, ветровые эффекты, тесты, волны W-LF0..W-LF7, риски.
- Уточнение владельца учтено: нормализация в `planetgen/landforms/` + отдельная сущность на каждый вид формы (`forms/<name>.py`), legacy plateau/volcano сохраняют совместимость.
- Код не менялся, контракты не менялись, approved не ставился. Следующий шаг: W-LF1 (registry+adapter+перенос plateau/volcano) по решению КУО/КВУ.

## Correction addendum (2026-12-18, N-R3)

- Строка 7 («Отсутствует: docs/research/landforms-study.md») устарела: исследование появилось позднее (LF-F1, коммит 508264f) и теперь существует (`docs/research/landforms-study.md`, 123 строк). Каталог форм в дизайне сверен с исследованием (study §3.1).
- LF-F1 закрыл B1-B9; повторный аудит A-LF1R и финальный A-LF2 приняли дизайн (accepted, не owner-approved).
- Условия реализации W-LF1+: N-R2 (синхронизация контракта phenomenon-plugin-system.md: ReliefPluginAdapter → from_legacy_relief_plugin) выполнена 2026-12-18; Q-LF1 (коды enum) утверждены владельцем (impact_crater=9, dune_field=10, …); Q-LF5 (sphere naming) resolved: sphere=`lithosphere`, domain=`topography`, id prefix=`topography.*`.
## 2026-12-18 — W-LF7 (Executor, impact_crater + dune_field)

- Задача: task_mxt5kvqz_0028_ntnap5 (W-LF7, medium), исполнитель exec-lf7.
- Вход: дизайн docs/plans/landforms-design.md (Q-LF1 resolved: impact_crater=9, dune_field=10), контракт docs/contracts/phenomenon-plugin-system.md (naming topography.*), существующие формы/registry/schema (landforms/forms/*, landforms/registry.py, landforms/schema.py), тесты tests/test_landforms_forms.py.
- Сделано (только разрешённая зона):
  - tools/planet-gen/planetgen/landforms/forms/impact_crater.py — геометрический proxy ударного кратера: понижение чаши + приподнятый rim (радиальный профиль bowl+rim, irregularity, детерминированный RNG seed 9011). Без физики удара/тектоники.
  - tools/planet-gen/planetgen/landforms/forms/dune_field.py — эоловый proxy: периодические dune-ridges/тroughs (micro-relief) в локальном патче с envelope, spacing/irregularity, детерминированный RNG seed 10037. Без ветровой/атмосферной симуляции.
  - tools/planet-gen/planetgen/landforms/forms/__init__.py — экспорт dune_field, impact_crater.
  - tools/planet-gen/planetgen/landforms/registry.py — регистрация dune_field, impact_crater в BUILTIN.
  - tools/planet-gen/tests/test_landforms_forms.py — добавлен блок W-LF7 / T-LF-09: манифест/id/reads/writes/apply/activate, мутация поля, depression+rim (impact_crater), micro-relief ridges+troughs+среднее около базы (dune_field), детерминизм, no-tectonic/impact-sim/wind-sim token scan, использование base utils, provenance через apply_landforms, activation guards.
- Контракт/enum не менялись: коды уже в schema.py (IMPACT_CRATER=9, DUNE_FIELD=10), manifest id = lithosphere.relief.<name>, reads/writes = ("relief.height",).
- Проверено (из tools/planet-gen):
  - python tests/test_landforms_forms.py — ALL OK (включая новый T-LF-09).
  - python tests/test_landforms_classifier.py — ALL OK.
  - python tests/test_plugins.py — ALL OK.
  - python tests/test_terrain_wind.py — ALL OK.
  - python tests/test_relief.py — ALL OK.
  - python tests/test_landforms.py — 4 FAILURES, но все из-за устаревшего hardcoded ожидания набора builtins (тест не обновлялся после W-LF6/W-LF7; ожидает 12 форм, фактически 14 с dune_field+impact_crater). Не в моей зоне правок; логика/контракты форм проходят.
- Ограничения соблюдены: без тектоники/impact-sim/wind-sim, только разрешённые файлы, worktree не использовался.

- Follow-up (lead request, zone расширена): обновлён tools/planet-gen/tests/test_landforms.py — в оба expected_builtin набора добавлены dune_field и impact_crater (ridge/canyon и формы W-LF5 уже были). Поведение форм не менялось.
- Повторный прогон: test_landforms.py — ALL OK; test_landforms_forms.py — ALL OK; test_landforms_classifier.py — ALL OK; test_plugins.py — ALL OK (ранее также проходили test_terrain_wind.py, test_relief.py).
