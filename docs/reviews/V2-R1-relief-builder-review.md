# Отчёт V2-R1: код-ревью relief-anchored vector domain builder (коммит 4c8cc74)

Дата: 2026-12-20
Задача: VEC-V2, коммит 4c8cc74
Роль: Reviewer | Executor
Модель: commandcode/flint-v1.1:free

## Вход

- Артефакты: `docs/plans/vector-regions-design.md` (§1 якоря приоритета, §2 инварианты, §4 reuse, §6 волны V1–V4, §9 acceptance A1/A6), `docs/reviews/V2-relief-anchored-builder.md` (отчёт исполнителя), код `tools/planet-gen/planetgen/vector_regions/relief_builder.py` (491 строк), тест `tools/planet-gen/tests/test_vector_relief_builder.py`, код-опоры `tools/planet-gen/planetgen/hydro.py` (ocean_mask ~49, priority_flood ~84, find_lakes ~117-192), `tools/planet-gen/planetgen/isobands.py` (build_bands ~26-79), `tools/planet-gen/planetgen/field.py` (build_field ~565), `tools/planet-gen/planetgen/vector.py` (level_polygons/segments_for_levels), V1b API (`vector_regions/{dissolve,coverage,policy,spherical_ops,domain_graph,mesh_adapter}.py`).
- Метод: grep/read; числа, паритет и тесты — запуск через `W:/Python/Python311/python.exe`; pip/сеть не использовались.

## Вердикт

`доработать`

## Проверка пунктов

| № | Пункт | Статус | Ключевые проверки |
|---|---|---|---|
| 1 | READ-ONLY границы | закрыты | git show --name-only 4c8cc74 — только report, `vector_regions/__init__.py`, `vector_regions/relief_builder.py`, `tests/test_vector_relief_builder.py`; production (climate/, hydro.py, isobands.py, field.py, vector.py, solver/wind/moisture/ocean/mesh_pipeline/sampling/regions) не изменены (git diff пуст); relief_builder импортирует только hydro/isobands/vector; вызывает только hydro.ocean_mask, hydro.priority_flood, hydro.find_lakes (isobands.build_bands и vector.level_polygons заявлены, но не вызываются — см. блокеры) |
| 2 | Якоря и домены | частично закрыто | ocean/shelf/lake/land/highland группы по water+ocean_mask+lake membership; kind/is_water согласованы; НО озёра создаются как отдельные домены kind="lake" (требование задачи: озёра — часть water-мask, отдельных water-доменов не требуется); НО долой не гарантирована (нижняя ячейка может попасть в верхнюю полосу — см. блокеры) |
| 3 | Геометрия/топology | частично закрыто | домены из cell-rect pieces, группируются через `spherical_ops.geography_from_pieces` (sequential union → spherely.union); create_multipolygon на touching не используется; min_area (drop, safe fallback из 528d3d1); Σarea подгоняется (test_covers_sphere: area_rel_error=0.0 ≤ 1e-9); соседства/рёбра симметричны, a<b, length>0, shared>0; число доменов/рёбер разрежено (6/12 для 288 ячеек) |
| 4 | Детерминизм, валидация, документирование ограничений | закрыто | детерминизм (to_dict равен), DomainGraph.validate ok (без NaN), centroids конечны, |xyz|=1.0; spherely limitations задокументированы в отчёте V1b/V2 |
| 5 | Тесты | частично закрыто | test_vector_relief_builder (rc=0): covers_sphere, kinds, coastline, bands, neighbors/edges, seams<50/<200, antimeridian/coverage validate, determinism, schema roundtrip, simple grid, aliases; регрессии vector_foundation/climate_mesh/relief rc=0 |

## Незакрытые замечания

### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:47-51` | `_infer_dims` ошибочно детектирует cell-grid: для (ny, nx) с rows>1, cols>1 ставит nx=cols-1, ny=rows-1 (off-by-one); корректно работает только для node-grid (ny+1, nx+1) | Сигнатура/отчёт: «Поддерживает node-grid (ny+1, nx+1) и cell-grid (ny, nx)»; тесты передают nx/ny явно, поэтому баг не ловится | В `_infer_dims` для cell-grid (rows==nx? нет: rows==ny, cols==nx) ставить nx=cols, ny=rows; диференцировать по фактической формы (rows==ny и cols==nx → cell grid) |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:239-246` | band_index «проваливает» ячейки ниже самой низкой границы в верхнюю полосу (`return len(thresholds) - 2`) | Из-за этого один домен может «перекрывать» sea_level: на field [[-50,-10,5,100]] с water_mask все False получается домен ('highland', -50, 100), что нарушает coastline/anchor invariant (A6: ни один домен не должен смыкаться через sea_level) | В `land_band_index` для h < thresholds[0] либо явно создавать отдельную полосу/домен ниже sea_level, либо (если такая ячейка не должно существовать по water-правилу) добавить enforce/проверку: после группировки проверять, что у каждого домена min/max не пересекаются sea_level; при пересечении — разделить группу |
| `docs/plans/vector-regions-design.md` §4 / `relief_builder.py:8-10,29,445-446` | isobands.build_bands и vector.level_polygons заявлены как источники (docstring, anchors) и импортируются (строка 29), но не вызываются | Дизайн §4: «Relief anchors … isobands.py:26 (build_bands), vector.py:13/69/192/268 — переиспользовать как источник»; отчёт: «высотные пояса (miquantile высот → 3 полосы)». Реализация использует квантили высот (строки 225-237) вместо build_bands | Использовать `isobands.build_bands` для порогов (или задокументировать, что квантили — намеренная замена) и убрать неиспользуемые импорты isobands/vector из relief_builder |
| Зона: озёра | Отдельные домены kind="lake" создаются (find_lakes → группы lake, строки 273-280) | Требование задачи: «озёра — water-мask часть суши (MVP), отдельные water-домены не требуются» | Решить: либо исключить создание доменов kind="lake" (объединить озёрные ячейки в water/ocean группу), либо уточнить требование |

### Неблокирующие замечания (рекомендации)

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:274` | Запутанная мёртвая ветка: `... if False else ...` | Код мёртвый, читаемость страдает | Убрать первый (бессмысленный) цикл построения lake-групп; оставить только чистый пересчёт `cells_ji = [(c[1], c[0]) for c in s]` |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:302` | Постоянная строка `pass` | Мёртвый код | Удалить |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:107-109` | Комментарий «water if at least 3 of 4 corners water», код `w >= 2` | Расхождение смысла | Синхронизировать (либо комментарий «at least 2 of 4», либо код) |
| `tools/planet-gen/planetgen/vector_regions/__init__.py:10-13` | Экспорт из relief_builder неполный: из `__all__` отсутствуют `build_relief`, `relief_build`, `build_relief_builder` | API-дифференциация | Добавить недостающие алиасы в импорт/экспорт или убрать из `__all__` строки relief_builder |

Замечания, не считающиеся дефектами (TO-BE / допуски):
- `min_area` all-below-threshold fallback (keep original pieces) — осознанное решение из 528d3d1, задокументировано; не дефект.
- Sliver-пересечения соседних доменов не считаются overlap (tol=1 m²) — задокументировано.
- `geography_to_pieces` best-effort (holes не сохраняются) — лимит V2.

## Проверенные факты

- git show --name-only 4c8cc74: только `docs/reviews/V2-relief-anchored-builder.md`, `vector_regions/__init__.py`, `vector_regions/relief_builder.py`, `tests/test_vector_relief_builder.py`; git diff по production (climate/, hydro.py, isobands.py, field.py, vector.py, solver/wind/moisture/ocean/mesh_pipeline/sampling/regions) — пусто.
- `_infer_dims`: 2x3 поле без nx/ny → nx=2, ny=1 (expected 3,2) — off-by-one воспроизведён.
- Straddle: field [[-50,-10,5,100]], water_mask все False → домен ('highland', -50, 100) нарушает sea_level=0.
- isobands/vector: 0 вызовов `isobands.*`/`vector.level_polygons` в relief_builder (только упоминания в docstring/anchors).
- Тесты: test_vector_relief_builder rc=0 ("ALL VEC-V2 TESTS OK": covers_sphere 6 domains, area_rel_error 0.0; kinds incl. lake; coastline ok на тестовой планете; bands ≥2; topology 12 edges; seams 6/12; antimeridian/coverage validate ok; determinism; schema roundtrip; simple grid; aliases). Регрессии vector_foundation/climate_mesh/relief rc=0.
- Планет (seed=1, 24x12): все домены имеют конечные centroid, |representative_xyz|=1.0; n_domains=6, n_edges=12 для 288 ячеек (проблема 12k швов/3MB решается).

## От кого адресована доработка

Блокирующие замечания — исполнителю VEC-V2 (vector_regions) и владельцу (КВУ/ПУО).

## V2-R1R — повторная проверка (коммит 4a7121e)

Дата: 2026-12-20
Проверка независимая: grep/read по реальному коду + точечные прогоны `tools/planet-gen/tests/test_vector_relief_builder.py` и `tools/planet-gen/tests/test_vector_foundation.py` через `W:/Python/Python311/python.exe`; pip/сеть/Q:\ сканы не использовались.

### Статус закрытий V2-R1

| V2-R1 пункт | Статус после 4a7121e |
|---|---|
| `_infer_dims` off-by-one (2x3 → nx=2, ny=1) | **закрыто** — `_infer_dims` теперь `nx=max(1, cols)`, `ny=max(1, rows)`; тест `test_infer_dims_cell_grid` (2x3 → (3,2)) проходит; node-grid с явными nx/ny агрегируется (`_cell_heights` для (ny+1, nx+1)) |
| долой / lower-bound clamp | **закрыто** — `land_band_index` имеет clamp `if h < thresholds[0]: return 0`; регрессия `[[-50,-10,5,100]]` (mask все False) даёт shelf (-50,-10) и land/highland (5,100), ни один домен не пересекает sea_level (тест `test_no_straddle_sea_level` проходит) |
| isobands.build_bands / vector.level_polygons без вызова | **закрыто** — импорты `isobands`/`vector` удалены (`from planetgen import hydro` только); docstring говорит, что contour-источники не используются в V2 и отложены на V3; anchors: `"contour_sources": "deferred to V3 (isobands/level_polygons)"` |
| dead `pass` ~302 | **закрыто** — удалён; оставшийся `pass` (relief_builder.py:403) — легитимный `except` для нормировки xyz |
| запутанная lake dead-ветка (~274) | **закрыто** — удалена |
| corners comment «3 of 4» | **закрыто** — комментарий синхронизирован: «at least 2 of 4 corners water», код `w >= 2` |
| отдельные Domain kind="lake" | **закрыто** — kind="lake" отсутствует в kinds (тест `test_no_lake_kind`) |

### Остающиеся замечания

#### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:258,267,280` | Озёра не присоединяются к объёмлющему land-региону | `is_water` включает `lake_member` (строка 258), но lake-ячейки исключаются из land-групп (строки 280-283: `if is_water: continue`) и попадают в water-группы (h >= sea_level → `shelf_above_cells`, строки 267); на планете (seed=1) lake-ячейки (h≈310–381 м) образуют отдельный домен kind="shelf" (id 2, hmin≈310.5, hmax≈381.4), а не присоединяются к enclosing land-домену (id 3, kind="land", h 107.5–783.0). Domain (domain_graph.py) не имеет internal-water флага. Требование V2-R1R: lake water-mask ячейки присоединяются к объёмлющему land-региону (тот же region/domain) с internal-water флагом/маски | Принадлежность lake-ячеек области enclosing land-региона: объединить lake-ячейки в cell-набор enclosing land-домена; добавить internal-water флаг (или эквивалент) в Domain/domain_graph; true lake holes — явный deferred-V3 комментарий |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:258-267` | Водные ячейки с высотой далеко выше sea_level ошибочно классируются как shelf | Спек: ocean = water_mask ИЛИ height<sea_level; shelf — «мелкий» (|h−sea_level| ≤ shelf_depth=1000). Репр: field [[5000,5000,5000]], water_mask все True, sea_level=0 → домен kind="shelf" (hmin=hmax=5000); ожидался kind="ocean" | При классификации water-ячеек: если |h−sea_level| > shelf_depth → ocean; только |h−sea_level| ≤ shelf_depth → shelf |

#### Неблокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/__init__.py:10-13` | Экспорт из relief_builder неполный: отсутствуют `build_relief`, `relief_build`, `build_relief_builder` | API-дифференциация (перенесено из V2-R1) | Добавить недостающие алиасы в импорт/`__all__` или убрать из `__all__` строки relief_builder |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:416` | Vestigial: `is_water=gd["kind"] in ("ocean", "shelf", "lake")` — "lake" не может встречаться (kind="lake" убран) | Мёртвая ссылка в кортеже | Оставить `("ocean", "shelf")` |
| Комментарий про отложенные lake holes | Не найден явного deferred-V3 комментария для holes/настоящих lake-polygon (grep: есть только для contour sources — docstring line 10, anchors `"contour_sources": "deferred to V3 (isobands/level_polygons)"` в relief_builder.py:439) | Требование V2-R1R | Добавить явный комментарий про lake holes (deferred V3) |

### Проверенные факты повторной проверки

- git show --stat HEAD (4a7121e): только `docs/reviews/V2-F1-fixes.md`, `docs/reviews/V2-R1-relief-builder-review.md`, `vector_regions/relief_builder.py`, `tests/test_vector_relief_builder.py`; production (climate/, hydro.py, isobands.py, field.py, vector.py, solver/wind/moisture/ocean/mesh_pipeline/sampling/regions) не изменены.
- Тесты: `test_vector_relief_builder.py` → "ALL VEC-V2 TESTS OK", rc=0 (включает test_infer_dims_cell_grid, test_no_straddle_sea_level, test_no_lake_kind); `test_vector_foundation.py` → "ALL VEC-V1a/V1B TESTS OK", rc=0.
- Планет (seed=1, 24x12, node-grid 13x25, nx=24, ny=12): validate ok; Σarea_rel_error=0.0 (≤ AREA_REL_TOL=1e-9); соседства симметричны; рёбра a<b, length_m>0, shared_length_m>0; centroid/xyz конечны, |xyz|=1.0; kinds {'highland','land','ocean','shelf'}; n_domains=6, n_edges=12; ни один домен не пересекает sea_level; lake_member непуст (3 ячейки find_lakes) и они не в land-домене.
- Вода mask node-grid: majority w>=2 согласован с комментарием (`_normalize_water_mask`, node-grid (ny+1, nx+1)); реп [[True,False],[True,False]] при nx=2, ny=1 даёт маску [[True,False]] (cell 0 — из 2 из 4 corners water; cell 1 — 0 из 4).

### Вердикт повторной проверки

`доработать` — закрыты 3 из 4 блокеров V2-R1 + миноры (dead pass, lake dead branch, corners comment), но lake-фolding (блокер 4) и классификация водных ячеек далеко выше sea_level (новый блокер) не реализованы; миноры __init__-экспорт и vestigial "lake" остаются.

## V2-R1R2 — повторная проверка (коммит b9697e1)

Дата: 2026-12-20
Проверка независимая: grep/read по реальному коду + точечный прогон `tools/planet-gen/tests/test_vector_relief_builder.py` через `W:/Python/Python311/python.exe` (climate_mesh/relief не перегонялись — они зелёные). pip/сеть/Q:\ сканы не использовались.

### Статус закрытий V2-R1R

| V2-R1R пункт | Статус после b9697e1 |
|---|---|
| Водная классификация (ocean/shelf только океанские воды; shelf — мелкий, глубокий → ocean; внутренняя вода не shelf/ocean) | **закрыто** — код: `oceanic = om or h<sea_level`; не-oceanic → `inland_water_cells`; oceanic: `h >= sea_level - shelf_depth` → shelf, иначе ocean. Репы: `[[-5000,-100]]` → kinds {ocean, shelf}; `[[5000,5000,5000]]` с wm=True → без domain'ов (нет shelf/ocean/lake) (тесты test_deep_shallow_classification, test_high_inland_water_not_shelf) |
| Озёра присоединяются к объёмлющему land-региону (тот же domain id), marker internal_water/water_cells | **закрыто частично** — lake ячеек (план, seed=1: [[5,6],[6,6],[6,7]], совпадают с find_lakes) присоединены к enclosing land-домену (id 2, kind=land; domain 2 polygon pieces 19 = 16 land + 3 lake); marker записан в graph.params (`internal_water_domains=[2]`, `internal_water_cells={'2': [[5,6],[6,6],[6,7]]`). Domain (domain_graph.py) не имеет полей internal_water/water_cells — см. блокер |
| vestigial 'lake' из is_water кортежа | **закрыто** — `is_water=gd["kind"] in ("ocean", "shelf")` |
| __init__.py экспорт алиасов | **закрыто** — `build_relief`, `relief_build`, `build_relief_builder` импортируются без ImportError (проверено) |

### Остающиеся замечания

#### Блокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/domain_graph.py` (Domain, ~строки 21-36) | Domain не имеет internal_water/water_cells полей; marker реализован только в graph.params (relief_builder.py:474-482) | Требование V2-R1R2: «на land-домене есть internal_water/water_cells маркер»; marker не доступен на самом Domain-объекте (to_dict/from_dict domain_graph тоже не несут его) | Добавить поля `internal_water` (bool) / `internal_water_cells` (list) в Domain (domain_graph.py), заполнить их при сборке групп с inland-water ячеек, и включить в to_dict/from_dict при необходимости |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:276-285` и `:288-297` | Дублирующийся блок построения `land_groups` (две идентичные конструкции `land_groups = {}` + цикл) | Мёртвый код, удвоение работы по всем ячейкам | Удалить первую конструкцию (строки 276-285), оставить единственный блок |

#### Неблокирующие замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:286-287` | Устаревший комментарий: «lake cells stay part of the water mask (ocean/shelf above)» — противоречит новой логике (lake ячейки объединяются с land-регионом) | Неверная документация | Обновить комментарий: lake ячейки присоединяются к enclosing land-региону с internal-water маркером |
| Наблюение: inland-water ячейки без объёмлющего land-предка молча отбрасываются (`if target is None: continue`) | На поле [[5000,5000,5000]] с wm=True все ячейки inland, объёмлющего land нет → n_domains=0, ячейки не попадают ни в один домен | Требование не определяет поведение; молинное отбрасывание может потерять воду | Принять решение: либо явно документировать отбрасывание, либо добавить домен/обработку |

### Проверенные факты повторной проверки (V2-R1R2)

- git show --stat HEAD (b9697e1): только `docs/reviews/V2-F2-fixes.md`, `docs/reviews/V2-R1-relief-builder-review.md`, `vector_regions/__init__.py`, `vector_regions/relief_builder.py`, `tests/test_vector_relief_builder.py`; production (climate/, hydro.py, isobands.py, field.py, vector.py, solver/wind/moisture/ocean/mesh_pipeline/sampling/regions) не изменены.
- Тесты: `test_vector_relief_builder.py` → "ALL VEC-V2 TESTS OK", rc=0 (включает test_inland_water_joined_to_land, test_deep_shallow_classification, test_high_inland_water_not_shelf).
- Планет (seed=1, 24x12, node-grid 13x25, nx=24, ny=12): validate ok; Σarea_rel_error=0.0 (≤ AREA_REL_TOL=1e-9); соседства симметричны; рёбра a<b, length_m>0, shared_length_m>0; centroid/xyz конечны, |xyz|=1.0; kinds {'highland','land','ocean','shelf'}; n_domains=5, n_edges=10; ни один домен не пересекает sea_level.
- Lake (seed=1): find_lakes → 3 ячейки [(5,6),(6,6),(6,7)]; они присоединены к domain id=2 (kind=land), domain 2 polygon pieces 19 (16 land + 3 lake); internal_water_domains=[2]; params internal_water_cells {'2': [[5,6],[6,6],[6,7]]}.
- Регрессии classification: field [[-5000,-100]] → kinds {ocean, shelf}; field [[5000,5000,5000]] wm=True → kinds {} (нет shelf/ocean/lake).

### Вердикт повторной проверки

`доработать` — закрыты оба блокера V2-R1R (водная классификация + lake-фolding в основном), миноры vestigial 'lake' и __init__-экспорт закрыты; осталось: internal_water/water_cells маркер отсутствует на Domain (блокер), дублирующийся блок land_groups и устаревший комментарий (миноры).

## V2-R1R3 — подтверждающая проверка (коммит cf5ebe2)

Дата: 2026-12-20
Проверка независимая: grep/read по реальному коду + точечные прогоны (план seed=1; только test_vector_relief_builder не обязателен, фиксер+лид уже прогнали). heavy climate_mesh/relief не запускались. pip/сеть/Q:\ сканы не использовались.

### Статус пунктов V2-R1R2

| Пункт | Статус |
|---|---|
| 1) Domain internal_water/internal_water_cells | **закрыто** — `domain_graph.py:35-36` (`internal_water: bool = False`, `internal_water_cells: list = field(default_factory=list)`); relief_builder.py:~453-456 заполняет их; vector_regions_schema.py:32-33 (to_dict) и :88-89 (from_dict) сериализуют с дефолтами; round-trip проверен (iw domain: internal_water=True, cells == params mirror; validate ok после from_dict) |
| 2) Дублирующийся блок land_groups | **закрыто** — осталась 1 конструкция `land_groups = {}` (grep: 1 совпадение) |
| 3) Устаревший комментарий | **частично закрыто** — старый комментарий («lake cells stay part of the water mask (ocean/shelf above)») удалён; но комментарий блока «Fold inland-water cells…» продублирован (строки 286-292: дважды повторён, во второй копии осталась устаревшая отсылка к `params['internal_water_cells']`, хотя маркер теперь на Domain |
| 4) Fallback для inland-water без объёмлющего land | **частично закрыто** — `water_fallback_count` диагностика есть (params; тест asserts >0 для no-land case); но fallback использует Manhattan distance (`min(..., key=Manhattan)`), а не BFS/centroid distance как требовалось; путь Manhattan-fallback (inland-ячейка без 4-соседа land, но есть другие land-клетки) не покрыт тестом |

### Остающиеся замечания

| Место | Дефект | Основание | Что исправить |
|---|---|---|---|
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:290-292` | Дублирующийся комментарий: строки 290-292 повторяют 286-289 и упоминают `params['internal_water_cells']`, хотя маркер теперь хранится в Domain (`internal_water`/`internal_water_cells`) | Неверный/противоречащий комментарий | Оставить один комментарий, ссылающийся на Domain-поля |
| `tools/planet-gen/planetgen/vector_regions/relief_builder.py:315-318` | Fallback по Manhattan distance (`min(all_land_cells, key=lambda c: abs(c[0]-j)+abs(c[1]-i))`) вместо требуемого BFS/centroid distance | Требование V2-R1R3: «соседство/BFS, иначе centroid distance» | Реализовать BFS (соседство) с фолбэком к минимальному Manhattan/centroid distance; покрыть тестом path Manhattan-fallback |
| Наблюение: cells без объёмлющего land всё равно отбрасываются (`if target is None: continue`), но учитываются в `water_fallback_count` | Поиск не дал target, когда land нет совсем | Принято (диагностика есть); при желании явно задокументировать |

### Проверенные факты (V2-R1R3)

- Domain (план seed=1): iw domain id=2 — internal_water=True, internal_water_cells == [[5,6],[6,6],[6,7]]; остальные domain'ы internal_water=False, cells=[]; to_dict/from_dict round-trip сохраняет поля; validate ok после from_dict.
- land_groups: 1 конструкция (дедупликация закрыта).
- Регрессии classification подтверждены ранее (deep/shallow → {ocean, shelf}; high inland wm=True → без domain'ов, water_fallback_count=3).
- git show --stat HEAD (cf5ebe2): только docs/V2-F3-fixes.md, docs/V2-R1-relief-builder-review.md, domain_graph.py, relief_builder.py, vector_regions_schema.py, test; production не изменены.

### Вердикт повторной проверки

`доработать` — пункт 1 (Domain internal-water) закрыт; пункт 2 закрыт; пункт 3 частично (комментарий продублирован, вторая копия устарела); пункт 4 частично (диагностика есть, но алгоритм fallback — Manhattan, не BFS/centroid; path Manhattan-fallback не покрыт тестом.

## V2-R1R4 — подтверждающая проверка (коммит d530f90)

Дата: 2026-12-20
Проверка только оставшихся пунктов V2-R1R3 (grep/read + точечный запуск двух новых тестов через `W:/Python/Python311/python.exe`).

### Статус

| Пункт | Статус |
|---|---|
| 1) Дублирующийся комментарий Fold inland-water (~286-292) | **закрыто** — осталась 1 конструкция (`grep -c "Fold inland-water cells"` → 1); комментарий актуален, ссылается на Domain-поля `internal_water` / `internal_water_cells`; hole-полигоны озёр — deferred V3 |
| 2) Fallback inland-water без 4-соседнего land | **закрыто** — код: 4-соседа land → 8-neighbour BFS (`_bfs_nearest_land`) → nearest by great-circle (`nearest_land_by_centroid`, haversine на cell centers); ячейка назначается land region id (не молча отбрасывается, когда land существует); `water_fallback_count` диагностика; тесты `test_nearest_land_by_centroid`, `test_fallback_count` прогнаны точечно (rc=0) |

### Проверенные факты

- grep: "Fold inland-water cells" встречается 1 раз; устаревший вариант с `params['internal_water_cells']` удалён.
- `_bfs_nearest_land`: BFS по 8 соседям; `_nearest_land_by_centroid`: haversine через `EARTH_RADIUS_M` на cell centers.
- Точечно: `test_nearest_land_by_centroid` → "nearest land centroid ok (2, 2)"; `test_fallback_count` → "fallback count ok 3".
- git show --stat HEAD (d530f90): только docs/V2-F4-fixes.md, docs/V2-R1-relief-builder-review.md, relief_builder.py, tests/test_vector_relief_builder.py; production не изменены.

### Вердикт

`pass` — V2 relief-anchored vector domain builder ACCEPTED для волны V3.
