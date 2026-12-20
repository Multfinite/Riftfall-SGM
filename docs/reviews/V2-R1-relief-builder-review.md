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
