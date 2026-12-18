---
id: reviews.lf-f5-fixes
title: "LF-F5 fixes (V-LF5 BLOCKER+MIN-01..07 по W-LF5) — pole-row инвариант, гейтинг, дедуп, тесты"
type: review
status: final
authority: fix-report
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
executor: "fixer-lf5 (HYAI/Fixer/Executor)"
model: "opencode-go/iceman-contributor-free (модель отлична от exec-lf5 glyph-cluster и reviewer-lf5 flint)"
source: "docs/reviews/V-LF5-landforms-w5-review.md (V-LF5-BLOCK-01, V-LF5-MIN-01..07); задача task_mxtf97gy_0033_amzuhy (LF-F5)"
---

# LF-F5 fixes — замечания V-LF5 (W-LF5, 8 новых landforms)

## Объём и зона

Исправлены все замечания V-LF5: BLOCKER V-LF5-BLOCK-01 + MIN-01..07.

Файлы, изменённые этим прогоном (точечные правки, только `landforms/forms/` + тест + отчёт):

- `tools/planet-gen/planetgen/landforms/forms/base.py` — добавлены утилиты `cell_value`, `lat_lon`, `wrap_dlon`, `collapse_poles` (общее восстановление pole-row).
- `tools/planet-gen/planetgen/landforms/forms/hills.py` — pole-row, defaults activate/apply, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/mountain_range.py` — pole-row, land+lat-band gating без fallback на ocean/любые клетки, defaults, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/depression_basin.py` — pole-row, defaults, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/abyssal_hills.py` — pole-row, defaults, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/mid_ocean_ridge.py` — pole-row, ocean-only gating (activate требует ocean-кандидатов, без fallback на все клетки), defaults, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/trench.py` — pole-row, ocean-only gating (без fallback), defaults, early-return, dedup.
- `tools/planet-gen/planetgen/landforms/forms/rift.py` — pole-row, defaults, early-return без fallback на все клетки, dedup.
- `tools/planet-gen/planetgen/landforms/forms/shelf.py` — pole-row, удалён dead code `_is_near_land`, defaults activate/apply, dedup.
- `tools/planet-gen/tests/test_landforms_forms.py` — MIN-01 (реальная проверка shelf changed), MIN-07 (расширенная anti-tectonics проверка).
- `docs/reviews/LF-F5-fixes.md` — этот отчёт.

Не трогались (вне зоны / не требовалось): `plateau.py`, `volcano.py`, `registry.py`, `schema.py`, классификатор, pipeline, прочие тесты.

---

## V-LF5-BLOCK-01 — pole-row перезаписывался средним изменённой строки

### Проблема

`_collapse_poles` в 8 формах вычислял среднее по самой строке полюса **после** модификации и записывал его обратно. Строка оставалась константной, но её значение «уплывало» (пример из ревью: hills row0 500.0→990.33, depression_basin rowN 440.0→−1257.29, mid_ocean_ridge row0 500.0→1479.19, trench rowN 440.0→−1511.67, rift rowN 440.0→−89.24).

### Первопричина

Источник среднего — сама pole-row (`sum(row)/len(row)` по изменённой строке), а не опорные (support) строки.

### Правка

В `forms/base.py` добавлена общая функция `collapse_poles(ctx, reference_offsets=(2,3,4))`:

- берёт среднее по опорным строкам на смещениях 2,3,4 от полюса (как в `field._flatten_poles`), а не по изменённой pole-row;
- записывает это среднее константой в строку полюса;
- имеет fallback на саму строку только если опорных строк нет (малый grid).

Во всех 8 формах локальный `_collapse_poles` удалён, используется `collapse_poles` из `base.py`.

### Проверка (воспроизведение сценария ревью, после фикса)

Скриптовая проверка (synthetic field, те же параметры, что в формах; pole-row сравнивается со средним опорных строк после apply):

- `hills`: row0 const=True val=509.3538295875136 == support0 (match=True); rowN const=True val=509.59398004366284 == supportN (match=True)
- `depression_basin`: row0 433.27224803905125 == support0; rowN 432.9407029601853 == supportN
- `mid_ocean_ridge`: row0 -3915.9500188909224 == support0; rowN -4000.0 == supportN
- `trench`: row0 -4041.1955560974475 == support0; rowN -4000.0 == supportN
- `rift`: row0 100.0 == support0; rowN 94.97636038029091 == supportN
- `mountain_range`: row0 503.7863081921643 == support0; rowN 561.5538167366929 == supportN
- `abyssal_hills`: row0 -3999.073061465516 == support0; rowN -4000.7812217597348 == supportN
- `shelf`: row0 -800.0 == support0; rowN -800.0 == supportN

Инвариант: pole-row константна и равна среднему опорных строк (не средней изменённой pole-row). Значения отличаются от «исходной константы» там, где форма реально изменила опорные строки — это соответствует выбранному в задаче методу (reference rows, как в `field._flatten_poles`), а не «среднему изменённой pole-row».

---

## MIN-01 — no-op check в тесте shelf

**Было:** в цикле подсчёта `changed` стояла голая строка `check` (no-op), а проверка была только `out != coast`.

**Правка:** удалён no-op; проверка заменена на `check(f"W-LF5 shelf modifies near-coast ocean (changed={changed})", changed > 0, f"changed={changed}")` (считаются именно ocean-клетки, которые изменились).

---

## MIN-02 — неоднородный гейтинг ocean/land

**Проблема:** `mid_ocean_ridge` и `trench` при отсутствии ocean-кандидатов падали в fallback на все клетки (могли менять сушу); `mid_ocean_ridge.activate` не требовал ocean-кандидатов. `mountain_range.activate` не требовал land-кандидатов в широтной полосе и `apply` имел fallback на любые клетки в полосе (мог создавать хребет на океане).

**Правка:**

- `mid_ocean_ridge`: `activate` требует `count/height_m` (defaults как в apply) **и** наличие ocean-кандидатов (`_ocean_candidates`). `apply`: при отсутствии кандидатов — `collapse_poles(ctx); return` (без fallback на все клетки).
- `trench`: `activate` требует `count/depth_m` (defaults как в apply) **и** наличие ocean-кандидатов. `apply`: без fallback на все клетки.
- `mountain_range`: `activate` требует `count/height_m` (defaults) **и** наличие land-кандидатов в lat-band (`_land_candidates`, только `value > 0.0` и lat в диапазоне). `apply`: использует только land-кандидаты в полосе; fallback на «любые клетки в полосе» удалён; при пустых кандидатах — `collapse_poles(ctx); return`.

`hills`/`depression_basin`/`abyssal_hills` уже требовали matching candidates — сохранено.

---

## MIN-03 — дублирование `_collapse_poles` / геометрии

**Правка:** общий `collapse_poles` вынесен в `forms/base.py`. Там же добавлены малые общие хелперы, используемые формами: `cell_value(ctx, j, i)`, `lat_lon(ctx, j, i)`, `wrap_dlon(dlon)`. Во всех 8 формах удалены локальные `_collapse_poles` и локальный `cell_value` (где был); используется импорт из `.base`. 

Геометрия ridge/trench/rift остаётся в формах (разные профили/параметры), но общие утилиты (координаты, wrap, cell access, pole invariant) централизованы; дублирование pole-collapse устранено полностью.

---

## MIN-04 — dead code `_is_near_land` в shelf

Удалён неиспользуемый `_is_near_land`; inline-проверка near-land в `apply` оставлена (она работает по `original` snapshot).

---

## MIN-05 — defaults activate/apply

Приведены к одному набору (defaults из PARAMETERS / фактического apply):

- `hills`: activate count=18, height_m=260.0 (было 0/0).
- `mountain_range`: activate count=3, height_m=1800.0.
- `depression_basin`: activate count=3, depth_m=900.0.
- `abyssal_hills`: activate count=40, amplitude_m=180.0.
- `mid_ocean_ridge`: activate count=2, height_m=1200.0.
- `trench`: activate count=2, depth_m=2500.0.
- `rift`: activate count=2, depth_m=700.0.
- `shelf`: activate strength=0.35.

---

## MIN-06 — early-return не восстанавливал pole-row

Во всех формах с ранним `return` при пустых candidates (`hills`, `mountain_range`, `depression_basin`, `abyssal_hills`, `mid_ocean_ridge`, `trench`, `rift`) перед `return` вызывается `collapse_poles(ctx)`, чтобы pole-row инвариант соблюдался даже для входа с неконстантными полюсными строками.

---

## MIN-07 — слабая anti-tectonics проверка

Список запрещённых токенов расширен: `plate_velocity`, `subduction`, `spreading_rate`, `lithosphere`, `plate`, `tecton`, `subduct`, `spread`, `seism` (покрывает `plate/tectonic/spreading/subduction/seismic` по подстроке).

Чтобы не ловить ложные срабатывания на дисклеймерах вида «no tectonic engine» в module-docstring, тест перед проверкой отрезает ведущий module docstring (`"""..."""`). Проверяется фактический код форм.

---

## Проверки

| Проверка | Команда | Результат |
|---|---|---|
| T-LF5 (цель фикса) | `python tools/planet-gen/tests/test_landforms_forms.py` | rc=0, `W-LF5 result: ALL OK` |
| Landforms W-LF1 (+LF-F1W1) | `python tools/planet-gen/tests/test_landforms.py` | rc=0, «всё хорошо» |
| Classifier (W-LF2) | `python tools/planet-gen/tests/test_landforms_classifier.py` | rc=0, `ALL OK` |
| Legacy plugin loader | `python tools/planet-gen/tests/test_plugins.py` | rc=0, «всё прошло» |
| Terrain wind (W-LF3) | `python tools/planet-gen/tests/test_terrain_wind.py` | rc=0, «Итог: всё прошло» |
| Relief | `python tools/planet-gen/tests/test_relief.py` | rc=0, «итого: всё прошло» |
| Compile | `python -m py_compile tools/planet-gen/planetgen/climate/mesh_pipeline.py` | OK (`COMPILE_OK`) |

## Ограничения / остаточный риск

- Полный набор `tools/planet-gen/tests/` не запускался (только целевые регрессии, как в V-LF5).
- end-to-end генерация планеты не выполнялась.
- Значение pole-row теперь = среднее опорных строк (reference rows) после apply, а не исходное значение до apply. Это соответствует формулировке задачи/методу `field._flatten_poles`; тест W-LF5 на точное значение полюса не добавлял (минимальная правка), но ручная проверка подтверждает константность и источник.
- Плато/volcano (более ранние формы) не унифицировались под `collapse_poles` — вне scope V-LF5 (в ревью фигурируют 8 файлов W-LF5).