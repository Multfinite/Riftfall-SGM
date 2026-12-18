---
id: reviews.v-lf6-landforms-w6
title: "V-LF6 review - W-LF6 landforms wave 6 (ridge/canyon P2)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf6 (HYAI/Reviewer/Executor)"
model: "opencode-go/iceman-contributor-free"
task: "task_mxtg17ho_0038_okcnkr (V-LF6)"
source: "working tree (W-LF6, uncommitted): tools/planet-gen/planetgen/landforms/forms/{ridge,canyon,base}.py, landforms/registry.py, landforms/forms/__init__.py, tools/planet-gen/tests/test_landforms_forms.py"
---

# V-LF6 - ревью W-LF6 (landforms, wave 6: ridge/canyon P2)

## Вердикт

**`принято`** - блокеров нет; замечания минорные (пробелы теста/контракта и геометрическая деградация на полюсе).

## Проверено (факт / доказательство)

| Область | Что проверено | Доказательство |
|---|---|---|
| `tools/planet-gen/planetgen/landforms/forms/ridge.py:1-98` | Геометрическая форма P2 (watershed/ridge-line), только height; детерминированный RNG (`random.Random(5107)`), без `random` global | Код: `_candidates` по `min/max_height_m`, Gaussian-поперечник + гармоники неровности, `local_amp*envelope*g` только `+=`; `rng` локальный seed. |
| `tools/planet-gen/planetgen/landforms/forms/canyon.py:1-132` | Геометрический canyon proxy (эрозионный), без гидросимуляции/тектоники; локальное направление по градиенту высоты | Код: `_local_downhill_dir` читает только соседние высоты (`cell_value`); разрез только `-=` (`0.55*g + 0.45*core`); нет flow accumulation/drainage basin sim/тектоники. Grep по запрещённым токенам (тест) = пусто. |
| Без гидрологии/тектоники (контракт задачи) | В `ridge.py`/`canyon.py` нет тектоники/гидросимуляции | `python -c` grep токенов `plate_velocity,subduction,spreading_rate,lithosphere,tecton,subduct,spread,seism,hydrology,watershed_sim,river_sim,flow_accum,drainage_basin_sim` по обоим файлам => `[]`. Docstring canyon: "Geometric height modifier only (no hydrological simulation, no tectonics)". |
| `tools/planet-gen/planetgen/landforms/forms/base.py:39-63` | Общие утилиты + pole invariant | `collapse_poles(ctx, reference_offsets=(2,3,4))` выставляет pole rows (0, ny) в константу = mean опорных строк (2,3,4 от полюса), fallback на саму строку; вызывается в конце `apply()` и на early-return в обоих формах (`ridge.py:61-62,97`, `canyon.py:79-80,131`). |
| Pole invariant (факт) | Pole row константна после apply | Py-проверка: `ridge.apply` на наклонном поле 19x37 => `row0 constant True`, `rowN constant True`. (Значение полюса может сместиться к mean опорных строк - это совпадает с паттерном `field._flatten_poles`, `tools/planet-gen/planetgen/field.py:718-755`, а не дефект W-LF6.) |
| `tools/planet-gen/planetgen/landforms/registry.py:19-45,109-132` | Регистрация + порядок + provenance | `BUILTIN` содержит `canyon` и `ridge` (и сортировка `sorted(BUILTIN)`); `load_landforms` возвращает оба; `apply_landforms` пишет provenance (`applied`/`skipped`/`error`). |
| `tools/planet-gen/planetgen/landforms/forms/__init__.py:3-35` | Экспорт форм | `ridge`, `canyon` импортированы и в `__all__`. |
| `tools/planet-gen/planetgen/landforms/schema.py` / classifier | Классы присутствуют | `LandformClass.RIDGE=5`, `CANYON=6`, имена/маски/`IS_MASKS` есть (классификатор - отдельный writer, read-only для форм). |
| Тесты T-LF-07 | Сценарии ridge/canyon есть | `tools/planet-gen/tests/test_landforms_forms.py:186-288`: регистрация/id/reads/writes, ridge поднимает и не выкапывает, canyon опускает и не поднимает выше max, no-NaN, детерминизм, no tectonic/hydro-sim tokens, использует `base` utils + `collapse_poles`, provenance applied, activate=false (ocean / below min_height). |
| Регрессии | Целевые тесты зелёные | `python tools/planet-gen/tests/test_landforms.py` => `Все тесты пройдены`; `python tools/planet-gen/tests/test_landforms_forms.py` => `W-LF5 result: ALL OK`, 0 FAIL (включая T-LF-07); `python tools/planet-gen/tests/test_landforms_classifier.py` => `ALL OK`; `python tools/planet-gen/tests/test_plugins.py` => `Все тесты пройдены`. |

## Замечания

| ID | Severity | Место | Дефект | Основание | Как исправить | Кому |
|---|---|---|---|---|---|---|
| V-LF6-MIN-01 | MINOR | `tools/planet-gen/tests/test_landforms_forms.py:186-288,299` | T-LF-07 не проверяет pole invariant (константность строк полюсов) для ridge/canyon; заголовок/финальный print файла остались `W-LF5` | Задача требует "pole invariant ... тесты T-LF-07"; проверка полюса делалась вручную в ревью. Формат файла исторически W-LF5, но W-LF6-секция уже внутри. | Добавить в T-LF-07 assert: после `apply` `len(set(field[0]))==1` и `len(set(field[ny]))==1` для ridge и canyon (и при раннем выходе no-candidates); обновить docstring/final print на W-LF5+W-LF6/T-LF-07. | fixer-lf1w1 / exec-lf6 |
| V-LF6-MIN-02 | MINOR | `tools/planet-gen/planetgen/landforms/forms/ridge.py:50-53`, `canyon.py:66-70` | Кандидаты включают полюсные строки (`j==0`, `j==ny`); при выборе источника на полюсе `cos(lat0)≈0` обнуляет lon-масштаб (`wrap_dlon(...)*cos_lat`/`cos(lat0)`), форма деградирует в широтную полосу | Py-проверка: source j=18 lat0=-90, `cos(lat0)=6.12e-17` => dlon-компонента схлопывается. `collapse_poles` затем сохраняет константность полюса, но геометрия формы вырождается. Системный паттерн и для других форм, но проявляется и у W-LF6. | Исключить полюсные строки из кандидатов/доменов выборки (`range(1, rows-1)`) или принять min |lat0| < 89°; зафиксировать решением (поведение системное). | exec-lf6 / planner-department |
| V-LF6-MIN-03 | MINOR | `tools/planet-gen/planetgen/landforms/forms/ridge.py:44-48`, `canyon.py:60-64` | Асимметрия валидации знака: ridge активируется при `height_m != 0` (отрицательное значение инвертирует смысл в «выемку»), canyon корректно требует `depth_m > 0` | Контракт формы ridge — поднятие (docstring/тест проверяет raise+no-excavate для default). Отрицательный параметр сейчас не запрещён. | В `activate`/`apply` нормализовать: `amp = abs(float(...))` или требовать `> 0` (и зеркально для canyon оставить `>0`); покрыть тестом на отрицательный параметр. | exec-lf6 |
| V-LF6-MIN-04 | MINOR | `tools/planet-gen/planetgen/landforms/forms/canyon.py:45-47` | Направление «downhill» считается в индексном пространстве (dz/drow, dz/dcol) без метрического учёта широты для градиента | Для proxy допустимо; при высоких широтах направление чуть смещено. Функционально не ломает геометрический proxy (нет требования к физической гидроточности). | Документировать как index-space proxy или умножать dlon-компоненту на `cos(lat)` в градиенте; не блокер. | exec-lf6 (по желанию) |

## Ограничения проверки

- Полный `python3 HYAI/tools/run_checks.py` не запускался (нет в этом репо/не требовался для адресной правки landforms; прогнаны адресные тесты landforms/plugins/classifier/terrain_wind/relief).
- End-to-end генерация планеты/mesh-pipeline не запускалась.
- Шов equirectangular (дублирующая колонка nx==0) не проверялся тестом; ridge/canyon следуют существующему паттерну plateau (модификация полного node-grid).

## Итог

W-LF6 закрывает заявленный объём: ridge/canyon (P2) реализованы как геометрические height-модификаторы, без гидросимуляции/тектоники, с детерминированным RNG, pole-row invariant (константность) обеспечен через `base.collapse_poles`, регистрация и T-LF-07/регрессии зелёные. Рекомендуемые доработки — MINOR (покрыть pole invariant тестом, убрать полюсные источники, нормализовать знак ridge height).
