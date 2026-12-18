---
id: reviews.v-lf7-landforms-w7
title: "V-LF7 review - W-LF7 landforms wave 7 (impact_crater/dune_field P3)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf7 (HYAI/Reviewer/Executor)"
model: "opencode-go/subq-savant-1.4-free"
task: "task_mxtgg0m6_003d_8bxptr (V-LF7); объект ревью - W-LF7 task_mxt5kvqz_0028_ntnap5"
source: "working tree (W-LF7, uncommitted): tools/planet-gen/planetgen/landforms/forms/{impact_crater,dune_field,base}.py, landforms/forms/__init__.py, landforms/registry.py, tools/planet-gen/tests/{test_landforms_forms,test_landforms}.py, docs/plans/landforms-journal.md"
---

# V-LF7 - ревью W-LF7 (landforms, wave 7: impact_crater/dune_field, P3)

## Вердикт

**`принято`** - блокеров нет. Обе формы реализованы как геометрические height-proxy
(без тектоники, без симуляции удара и ветра), детерминированы, используют общие
base-утилиты, зарегистрированы, T-LF-09 и регрессии зелёные. Замечания минорные:
тестовое покрытие (pole invariant, структура дюн), полюсные кандидаты, побитый журнал,
недостижимость кодов class 9/10 и edge-case `collapse_poles` на малых сетках.

## Проверено (факт / доказательство)

| Область | Что проверено | Доказательство |
|---|---|---|
| `tools/planet-gen/planetgen/landforms/forms/impact_crater.py:1-98` | Геометрический кратер: радиальный профиль bowl+rim, irregularity-гармоники, только `+=`; локальный `random.Random(9011)`, без глобального RNG; `irregularity` зажат 0..0.9 | Код: `bowl=-(1-t*t)**2` при `t<1`, `rim=sin(pi*x)**2` при `0.7<=t<=1.5`, `ctx.field[jj][ii] += local_depth*bowl + local_rim*rim`. На плоском поле 200 (count=1, radius=8, irregularity=0): min=-776.45, max=+391.54, изменено 42 ячейки - чаша понижает, rim поднимает. Никакой физики удара/тектоники. |
| `tools/planet-gen/planetgen/landforms/forms/dune_field.py:1-93` | Эоловый proxy: периодическая волна поперёк направления дюн + модуляция вдоль, envelope `(1-t*t)**2`, только `+=`; локальный `random.Random(10037)` | Код: `wave=sin(2*pi*across/spacing+phase)+0.35*irregularity*sin(...)`, `mod=1+0.25*irregularity*sin(...)`, `+= local_amp*envelope*wave*mod` внутри радиуса. Ветровой/атмосферной симуляции нет. |
| Без тектоники / impact-sim / wind-sim | Запрещённые токены отсутствуют | T-LF-09 token scan (`test_landforms_forms.py:318-331`) зелёный для обеих форм; ручное чтение кода - нет плит, субдукции, спрединга, ejecta/bolide/wind/fluid sim. |
| Детерминизм и изоляция RNG | Повторный прогон идентичен; глобальный `random` не сдвигается | T-LF-09 `deterministic` зелёный; ручная проверка: `random.getstate()` до/после `apply` для обеих форм не изменился. |
| Pole invariant | После `apply` полюсные строки константны и равны среднему опорных строк | На 19x37: `row0`/`rowN` constant True; для ny=18 top == mean(rows 2,3,4), bottom == mean(rows 16,15,14) для обеих форм. Early-return (нет кандидатов, поле 9000): `activate=False`, полюсные строки константны. На малых сетках ny<5 - см. MIN-05. |
| `tools/planet-gen/planetgen/landforms/registry.py:19-52` | Регистрация и порядок | `BUILTIN` содержит `dune_field` и `impact_crater`; `load_landforms(None)` возвращает 14 builtins, отсортированных по имени; provenance через `apply_landforms` - `applied`. |
| `tools/planet-gen/planetgen/landforms/forms/__init__.py:3-18` | Экспорт форм | `dune_field`, `impact_crater` импортированы и в `__all__`. |
| `tools/planet-gen/planetgen/landforms/schema.py:30-61,108-113,158-159` | Enum и маски | `IMPACT_CRATER=9`, `DUNE_FIELD=10`, имена, `is_impact_crater`, `is_dune_field`, `IS_MASKS` - есть. Классификатор эти коды не выдаёт (MIN-06). |
| Тесты T-LF-09 | Сценарии W-LF7 есть | `tools/planet-gen/tests/test_landforms_forms.py:272-348`: регистрация/id/reads/writes/apply/activate, мутация поля, depression+rim (impact_crater), ridges+troughs+среднее около базы (dune_field), детерминизм, token scan, использование base utils, provenance applied, activate=false при count=0. |
| `expected_builtin` в `test_landforms.py` | Обновлён в обоих наборах | `test_landforms.py:42-46` и `:124-128` содержат `dune_field` и `impact_crater`; прогон теста - все проверки зелёные. |
| Регрессии | Целевые тесты зелёные | `tests/test_landforms_forms.py`, `test_landforms.py`, `test_landforms_classifier.py`, `test_plugins.py`, `test_terrain_wind.py`, `test_relief.py`, `test_mesh_landforms.py`, `test_terrain_wind_registry.py`, `test_poles.py`, `test_pole_relief.py`, `test_pole_coast.py`, `test_climate_wind.py`, `test_climate_wind_mesh.py` - exit 0, без FAIL. |
| `tests/test_fullsphere.py` | 1 FAIL - не из-за W-LF7 | Проверка «берег доходит за ±85°»: `coast_max=83.1536`. С удалением только `dune_field`+`impact_crater` из BUILTIN - те же 83.1536; с удалением всех builtins - 89.8853. Причина - формы предыдущих волн, не W-LF7. |

## Замечания

| ID | Severity | Место | Дефект | Основание | Как исправить | Кому |
|---|---|---|---|---|---|---|
| V-LF7-MIN-01 | MINOR | `tools/planet-gen/tests/test_landforms_forms.py:272-350` | T-LF-09 не проверяет pole invariant поведенчески - только текстовое наличие `collapse_poles` в исходнике; заголовок файла (`:1`, «W-LF5») и финальный print (`:350`) устарели | Задача требует проверку pole invariant; это же замечание было V-LF6-MIN-01 и осталось открытым | Добавить assert: после `apply` `len(set(field[0]))==1` и `len(set(field[ny]))==1` для обеих форм (и при early-return без кандидатов); обновить docstring/финальный print на W-LF5..W-LF7 / T-LF-06/07/09 | exec-lf7 / fixer |
| V-LF7-MIN-02 | MINOR | `tools/planet-gen/tests/test_landforms_forms.py:298-309` | Тест dune_field на сетке 36x18 (шаг 10°) при radius 5° покрывает ~2 ячейки на патч: `changed=82`, из них 74 - полюсные строки, всего 8 не-полюсных ячеек; периодическая структура дюн (spacing, чередование гребней/впадин) не проверяется, `changed > 20` выполняется за счёт полюсов | 4 патча x ~2 ячейки; волна `sin(2*pi*across/spacing)` не может быть проверена по 2 точкам на патч | Взять более мелкую сетку (например 72x36/144x72) или radius >> spacing; считать `changed` вне полюсных строк; проверить чередование знака вдоль направления дюн | exec-lf7 |
| V-LF7-MIN-03 | MINOR | `impact_crater.py:31-36`, `dune_field.py:31-36,71-79` | Кандидаты включают полюсные строки (`j==0`, `j==ny`): при `lat0=±90` `cos(lat0)=0` обнуляет lon-масштаб и форма вырождается в широтную полосу | Тот же системный паттерн, что V-LF6-MIN-02; `collapse_poles` затем сохраняет константность полюса, но геометрия формы вырождена | Исключить полюсные строки из `_candidates` (`range(1, rows-1)`), либо явно ограничить `abs(lat0) < 89`, либо зафиксировать решение документально | exec-lf7 / planner-department |
| V-LF7-MIN-04 | MINOR | `docs/plans/landforms-journal.md:17-38` | Запись W-LF7 побита: литеральные TAB вместо `\t`-последовательностей - `\task`→TAB+`ask`, `\tools`→TAB+`ools`, `\tests`→TAB+`ests`, `\expected`→TAB+`xpected`; пути нечитаемы. Также приоритет указан `medium`, а на доске `high`, и нет результата полного прогона тестов | Прямое чтение файла: строки 19, 20, 22-26, 28, 37, 38 содержат TAB | Переписать запись с экранированными backslash или forward-slash путями; выровнять приоритет с доской; добавить результат полного прогона (и известный FAIL test_fullsphere как pre-existing) | exec-lf7 / fixer |
| V-LF7-MIN-05 | MINOR | `tools/planet-gen/planetgen/landforms/forms/base.py:32-56` | `collapse_poles(reference_offsets=(2,3,4))` не защищён от малых сеток: при ny<5 опорные строки включают противоположный полюс | Проверено: ny=3,4 - top pole mean считается с участием bottom pole row (и наоборот); ny=2 оба полюса становятся средним по всей сетке. `field._flatten_poles` имеет ту же схему, но падает по индексу на малых ny | Ограничить опорные строки интервалом `1..ny-1`, пропускать `pole_row` и противоположный полюс; fallback - ближайшая внутренняя строка | fixer / exec-lf7 |
| V-LF7-MIN-06 | MINOR (интеграция, вне зоны W-LF7) | `schema.py:42-43,108-113`; `climate/terrain_flow.py:29-30,42-44`; `landforms/classifier.py` | Коды 9/10 и маски `is_impact_crater`/`is_dune_field` недостижимы: classifier - единственный writer `landform_class`, но ни одно правило не выдаёт IMPACT_CRATER/DUNE_FIELD; gating в terrain_flow для этих классов инертен | `grep IMPACT_CRATER/DUNE_FIELD` в classifier.py - пусто; коды есть только в schema и terrain_flow | Отдельная follow-up задача: эвристики classifier (кольцо высокого slope вокруг депрессии для кратера; периодическая roughness для дюн) или явно задокументировать коды 9/10 как reserved до реализации | planner-department / exec-follow-up |

## Ограничения проверки

- Полный набор `tools/planet-gen/tests/` не прогонялся: выполнены целевые landforms-тесты, полюсные/ветровые регрессии и `test_fullsphere.py`; e2e-генерация планеты и mesh-pipeline не запускались.
- Диффа W-LF7 нет (working tree, формы и тесты untracked): объём восстановлен по журналу и mtime - W-LF7 касался ровно заявленных файлов (forms/{impact_crater,dune_field,__init__}.py, registry.py, test_landforms_forms.py, test_landforms.py, journal).
- `test_fullsphere.py` FAIL (1 проверка) - pre-existing, не W-LF7 (см. таблицу); это не блокер данного ревью, но должно быть учтено отделом.

## Итог

W-LF7 закрывает заявленный объём: `impact_crater` и `dune_field` - геометрические height-proxy
с детерминированным изолированным RNG, без тектоники/симуляции удара/ветра, с общими
base-утилитами, pole-row invariant на нормальных сетках, регистрацией в `BUILTIN`/`forms.__all__`,
кодами enum 9/10 и тестами T-LF-09; `expected_builtin` в `test_landforms.py` обновлён, целевые
регрессии зелёные. Рекомендуемые доработки - MINOR: покрыть pole invariant тестом, усилить
dune-тест, исключить полюсные кандидаты, переписать побитую запись журнала, защитить
`collapse_poles` на малых сетках и завести follow-up на достижимость class 9/10.
