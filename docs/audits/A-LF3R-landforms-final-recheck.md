---
id: audits.a-lf3r-landforms-final-recheck
title: "A-LF3R — узкая повторная проверка АВУ после LF-FINAL (B1 opt-in гейтинг, M1/M2)"
type: audit
status: final
verdict: accepted
authority: audit
visibility: internal
version: "1.0.0"
updated: "2026-12-19"
auditor: "auditor-lf3 (HYAI/Auditor/General)"
model: "commandcode/crux-alpha:free (тот же АВУ, что A-LF3; fixer-final LF-FINAL — commandcode/beam-contributor:free, независимо от crux)"
task: "task_mxti814y_003k_vwucth (A-LF3R); исходный аудит task_mxtgtdmy_003f_s8ve5b (A-LF3, rejected)"
sources:
  - "docs/audits/A-LF3-landforms-implementation-audit.md (B1, B2, M1, M2)"
  - "docs/reviews/LF-FINAL-fixes.md (fixer-final, beam-contributor)"
  - "planetgen/landforms/registry.py, forms/*.py; planetgen/field.py; planetgen/params.py; planetgen/plugins.py; tests/test_landforms_forms.py"
  - "независимый зонд АВУ: Q:/Temp/Multfinite/opencode/lf3r_gating_probe.py"
  - "прогоны 9 тестовых наборов; git log/show/status"
---

# A-LF3R — повторная проверка после LF-FINAL

## Вердикт: **ACCEPTED**

Блокер **B1** из A-LF3 закрыт и независимо перепроверен: реализован opt-in
гейтинг 12 экспериментальных форм (по умолчанию выключены), legacy
`plateau`/`volcano` остаются включёнными, добавлен общий выключатель
`landforms_enabled`, override `plugin.<name>.enabled=true` реально включает форму
сквозь строковый CLI-путь. `test_fullsphere.py` зелёный на неизменённом эталоне
(`coast_max=89.8853 > 85`), формы не удалены. Миноры M1/M2 закрыты. Регрессий нет:
9 наборов RC=0, тектоника отсутствует, default-on только legacy. Основной VCS
пробел B2 закрыт коммитом `ce64d54`; остаточный хвост LF-FINAL — закоммитить после
приёмки (release-note, не блокер).

Независимость: фикс LF-FINAL выполнил `fixer-final` (`commandcode/beam-contributor:free`),
независимый от crux; АВУ (crux-alpha) перепроверяет закрытие собственных замечаний
свежими первичными доказательствами (собственный зонд и прогоны), а не по отчёту
фиксера. Самоотзыв по зоне LF-F2 (W-LF2) остаётся помеченным в A-LF3; LF-FINAL
гейтинг/флаги/парсер не являются работой crux и перепроверены независимо.

---

## B1 — закрыт: opt-in гейтинг и дефолтный baseline

### Решение КВУ (исполнено LF-FINAL)
12 новых форм (`hills`, `mountain_range`, `depression_basin`, `abyssal_hills`,
`mid_ocean_ridge`, `trench`, `rift`, `shelf`, `ridge`, `canyon`, `impact_crater`,
`dune_field`) — opt-in: `enabled=False` по умолчанию; `plateau`/`volcano` —
`enabled=True`. Общий выключатель `landforms_enabled`; включение конкретной формы —
override `plugin.<name>.enabled=true`. Выключенные формы не применяются и не считаются
ошибкой.

### Реализация (прочитана в дереве)
- Флаги форм: у каждой из 14 форм `ENABLED` + `PARAMETERS["enabled"]`; эксперимент
  `False` (напр. `forms/hills.py:10,12`), legacy `True` (`forms/plateau.py:12,14`,
  `forms/volcano.py:12,14`).
- Гейтинг применения: `registry.py:124-128` — перед `activate` проверяется
  `landform.parameters.get("enabled", getattr(landform, "enabled", True))`; при
  ложном значении provenance `status="skipped", detail="disabled"`, `continue`.
  Фолбэк `getattr(..., True)` сохраняет включёнными внешние legacy-плагины без
  флага (пользователь явно добавил каталог).
- Мастер-выключатель: `field.py:1070-1071` в `_run_plugins` —
  `if not bool(getattr(params, "landforms_enabled", True)): return []` (до загрузки
  и применения; выключает в т.ч. legacy). `params.py`: `landforms_enabled: bool = True`
  + поле в `to_dict`.
- Строковый override: `plugins.py:189-213` `parse_overrides` парсит
  `plugin.<имя>.<ключ>=значение` → `{имя: {ключ: значение}}`; новая булева
  коэрция (`true/yes/on/да` → `True`, `false/no/off/нет` → `False`), числа —
  int/float, иначе строка. `registry._wrap_builtin` накладывает overrides на
  `PARAMETERS`, поэтому `enabled=True` доходит до гейтинга.
- Тесты форм: `tests/test_landforms_forms.py` provenance/apply-прогоны явно
  включают целевые формы через `load_landforms(None, overrides={name:
  {"enabled": True}})` (`:181`, `:260`, `:340`); прямые `module.apply` тесты геометрии
  работают в обход гейтинга и не вакуумны (мутации/assert'ы сохранены).

### Независимый зонд АВУ (первичные доказательства)
`Q:/Temp/Multfinite/opencode/lf3r_gating_probe.py`, тот же seed/params, что
`test_fullsphere.py` (`0x5EED`, 12 плит, grid 120×60, land_fraction 0.32):

| Проверка | Результат зонда |
|---|---|
| Парсинг CLI-строки | `plugin.hills.enabled=true` → `{'hills':{'enabled':True}}`; `trench.enabled=false` → `False`; `plateau.count=7` → `7` (int) |
| Дефолтные флаги | все 12 эксперимент `enabled=False`; plateau/volcano `True`; загружено 14 форм |
| Интегрированный `solve_planet` default | applied **ровно** `['plateau','volcano']`; disabled **ровно** 12 эксперимент (`skipped/disabled`); other_skip `[]`, errors `[]` |
| Берег baseline | `coast_max=89.8853` (>85) — эталон `test_fullsphere.py` **не менялся**, seed/порог прежние |
| Override включает форму сквозь реальный путь | `plugin.hills.enabled=true` → hills `parameters.enabled=True`; `apply_landforms` → `('hills','applied')`, поле изменено (sumdelta +48009.77) |
| Мастер-выключатель | `landforms_enabled=False` → `pluginsApplied=[]`, `landformProvenance` отсутствует (ранний возврат `_run_plugins`) |

`PROBE A-LF3R ALL PASS`. Формы не удалены (все 14 в BUILTIN), 12 доступны opt-in.

### Регрессии (запуск АВУ, из `tools/planet-gen`, Python 3.11.9)
Все RC=0:

```
RC=0 test_fullsphere            RC=0 test_terrain_wind
RC=0 test_landforms            RC=0 test_terrain_wind_registry
RC=0 test_landforms_classifier RC=0 test_mesh_landforms
RC=0 test_landforms_forms      RC=0 test_plugins
RC=0 test_relief
```

`test_fullsphere.py`: 18 ok / 0 FAIL (`OK: полная сфера`), `coast_max=89.8853`.
Это закрывает B1 из A-LF3: красный сторож был следствием 12 default-on форм; после
opt-in гейтинга дефолтный baseline вернулся к legacy plateau/volcano (89.89),
реальный инвариант FULLSPHERE-01 (нет обрезки ±85) и эталон не тронуты.

## M1 / M2 / прочее

- **M1 закрыт.** `registry.py:136` — `print(f"плагин {landform.name} упал: {error}")`
  (валидный UTF-8, кириллица); скан `?{3,}` по `planetgen/landforms/` — 0 попаданий.
- **M2 закрыт.** `docs/plans/landforms-journal.md:19-38` — чистый UTF-8, TAB/ESC/BEL
  и съеденные первые буквы восстановлены (`task_…`, `tools/…`, `tests/…`,
  `apply_landforms`, `expected_builtin`, `exec-lf7`); смысл сохранён. Временный
  `_tmp_fix_journal.py` удалён лидом (проверено: отсутствует в корне и в tests/).
- **Тектоника.** Скан не-negation упоминаний
  `plate_velocity|subduction|spreading_rate|mantle_convection|seismic|tectonic_engine`
  в `planetgen/landforms/` — 0; формы остаются геометрическими height/mask proxy.
- **B2 (VCS provenance) — основное закрыто.** Коммит `ce64d54`
  `feat(landforms): W-LF1..W-LF7 implementation + reviews/fixes/audits` содержит
  пакет `planetgen/landforms/` (все формы, registry/adapter/classifier/schema/context),
  5 новых тестов, ревью V-LF1..V-LF7, фиксы LF-F1W1/LF-F2/LF-F5 и отчёт A-LF3
  (282 строки). Остаточный хвост: delta LF-FINAL (20 изменённых файлов: enabled-флаги
  форм, registry/field/params/plugins/test/journal) + новый `docs/reviews/LF-FINAL-fixes.md`
  + настоящий A-LF3R ещё не закоммичены (`git status`: 21 запись). Это ожидаемый
  порядок «фикс → приёмка АВУ → коммит»; **release-note (не блокер)**: закоммитить
  LF-FINAL delta и A-LF3R после accepted, чтобы запиннить финальное принятое состояние.
- **NIT (не блокер, опциональная чистка).** `docs/reviews/LF-FINAL-fixes.md:70` —
  одинокая строка `PY` (похоже на случайно записанный heredoc-терминатор); убрать
  при следующем коммите/правке отчёта. На код, тесты и вердикт не влияет.

## Основание вердикта

- A-LF3 `rejected` (B1 красный test_fullsphere + не закрытое решение об эталоне/
  гейтинге; B2 отсутствие VCS-коммита) → LF-FINAL (beam-contributor) реализовал
  opt-in гейтинг по решению КВУ, M1/M2; A-LF3R независимо перепроверил: зонд
  (дефолт provenance, CLI-override, мастер-выключатель, coast 89.89), 9 тестов
  RC=0, сканы кодировки/тектоники, git-история.
- B1 закрыт поведенчески и без изменения эталона/удаления форм; B2 основно́й закрыт
  коммитом `ce64d54`; остаток — коммит хвоста после приёмки (release-note) и NIT по
  строке `PY`.

**Итог: landforms W-LF1..W-LF7 в финальном состоянии принят (`accepted`);
блокирующих замечаний нет. Рекомендуемое действие лида — закоммитить LF-FINAL delta
и настоящий отчёт A-LF3R (снять NIT `PY`).**
