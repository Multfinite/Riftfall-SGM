# VEC-V3a-R1: ревью агрегации растровых входов на домены (domain_aggregation)

Дата: 2026-12-21
Автор: Reviewer | Executor (Flint 1.1, free)
Вход: VEC-V3a (task commit `848aebc` — «feat(vector): V3a domain aggregation bridge»), дизайн волна V3 (`docs/plans/vector-regions-design.md` §«Волны V1–V4» и пункт 4 «V3 (перенос): sample_inputs_to_domains (area-weighted raster stats)»), отчёт исполнителя `docs/reviews/V3a-domain-aggregation.md`, код `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py`, `tools/planet-gen/tests/test_vector_domain_aggregation.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, источники `tools/planet-gen/planetgen/climate/sampling.py` (_raster_area_weights, raster_values_at, _prepare_grid, _assert_finite), V2 `relief_builder.py`, `domain_graph.py`, `spherical_ops.py`.

## Входные артефакты

- `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py` (новый, 672 строки)
- `tools/planet-gen/tests/test_vector_domain_aggregation.py` (новый)
- `tools/planet-gen/planetgen/vector_regions/__init__.py` (добавлены экспорты)
- `docs/reviews/V3a-domain-aggregation.md` (отчёт исполнителя)
- `tools/planet-gen/planetgen/climate/sampling.py`, `tools/planet-gen/planetgen/vector_regions/relief_builder.py`, `domain_graph.py`, `spherical_ops.py` (reuse, без правок)

## Вердикт

`доработать` (fail). Есть 3 блокирующих дефекта (мутация входного graph, пустой граф молча возвращает пустой результат, скрытый nearest-centroid fallback, искажающий назначение ячеек). Плюс миноры по API-пробелам, весам консервации и покрытию тестов.

## Таблица пунктов

| № | Пункт проверки | Сходится | Замечание |
|---|---|---|---|
| 1 | Area-weighted агрегация: веса `climate.sampling._raster_area_weights`, пересечение ячейка/домен через `spherely.contains`, нормировка (per-domain mean = Σ w·v / Σ w по назначенным ячейкам) | частично | Математика ячеек верна (проверено: глобальный mean совпал с raster global mean, rel_diff ~1e-16). Но назначение ячеек нарушено fallbackом (см. блокер 3). |
| 2 | spherely.contains/intersection честность; sampling-аппроксимация явно документирована; нет молчащего самодельного spherical union/overlay | нет | `spherely.contains(geography, point)` работает на полигонах билдера (проверено: точка внутри/вне квадрата даёт True/False); `intersection` не используется и это документировано. Но fallback nearest-centroid молча назначает ячейки, не попавшие ни в один полигон, ближайшему центроиду — скрытая самодельная политика (блокер 3). |
| 3 | NaN/inf во входных растров → ValueError | да | Проверено: NaN в height, inf в slope, inf в water_mask → ValueError («values must be finite»). lat/lon центры валидируются через `_prepare_grid`. |
| 4 | Пустые домены → диагностика `no_raster_cells` / skip; `strict=True` → ValueError | частично | Домен без ячеек: entry со статистикой None + диагностика `no_raster_cells`; strict поднимает ValueError (проверено). Но пустой граф (0 доменов) молча возвращает `{}` вместо ValueError (блокер 2). |
| 5 | Детерминизм | да | `r1 == r2` на тестовой сетке; `_weighted_mode` детерминирован (макс. суммарный вес, при равенстве — меньший код). |
| 6 | Без мутаций входных mesh/domain/raster | нет | Входные rasters/height/water не мутируют (проверено), Domain неизменяется. НО при передаче `radius_m=` код перезаписывает `graph.radius_m` входного DomainGraph (блокер 1). |
| 7 | ADDITIVE-границы (только новые vector_regions файлы + __init__ export + тест + отчёт) | да | `git show --stat HEAD` (848aebc): только `docs/reviews/V3a-domain-aggregation.md`, `__init__.py`, `domain_aggregation.py`, `tests/test_vector_domain_aggregation.py`. Production climate, legacy vector.py, V2 relief_builder не тронуты. Transport (V3b) и export (V3c) вне scope и не переписаны. |
| 8 | Тесты не вакуумные; регрессии зелёные | нет | Новый тест файл прогоняется rc=0; `test_vector_foundation.py`, `test_vector_relief_builder.py`, `test_climate_sampling.py` rc=0 (як запущены; тяжёлые `test_climate_mesh.py`/`test_relief.py` не запускались по инструкции). Но `test_empty_graph_raises` проходит не по заявленной причине (растра 1x1 падает раньше), нет покрытия блокеров. |

## Блокеры

| # | Место | Дефект | Основание | Что исправить |
|---|---|---|---|---|
| B1 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:583-584` | `if radius_m is not None: graph.radius_m = float(radius_m)` перезаписывает атрибут входного объекта DomainGraph | Требование «без мутаций входных mesh/domain/raster»; DomainGraph — входной объект домена. Проверено: `g.radius_m` меняется с 6371000.0 на переданное значение. | Не присваивать `graph.radius_m`. Локально: `radius = float(radius_m) if radius_m is not None else float(graph.radius_m)` и передавать `radius` в `_haversine_m(...)` (вызов в `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:285`, где сейчас `float(graph.radius_m)`). Добавить тест: передача `radius_m=` не меняет `g.radius_m`. |
| B2 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:560-594` (нет проверки) и `tools/planet-gen/tests/test_vector_domain_aggregation.py:139-146` | Пустой граф (DomainGraph с `domains=[]`) + валидный 2x2 растр возвращает `{}` без ошибки; отчёт исполнителя (V3a-domain-aggregation.md:77) это неверно | Заявленный API: «Пустой граф доменов → ValueError». Проверено: `da.sample_inputs_to_domains(DomainGraph(radius_m=1.0), [[1.0,2.0],[3.0,4.0]])` возвращает `{}` без исключения. Тест `test_empty_graph_raises` проходит не из-за этого: растра `[[1.0]]` (1x1) падает в `_validate_rasters` (ny>=2) раньше проверки графа. | В `sample_inputs_to_domains` после `_as_graph` добавить: `if not graph.domains: raise ValueError("domain graph has no domains")`. Поправить тест: использовать валидный 2x2 растер, иначе AssertionError не сработает. |
| B3 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:277-292` (fallback), `:364`, `:463-473` | Ячейки, не contained ни в один домен, молча назначаются ближайшему по haversine центроиду домена; `unassigned_raster_cells` всегда 0, блок `:463-473` недостижим | Проверено на доменах с полигоном lon[-175,-165] (ячейки с центрами lon=-135/-45/45/135): домен с «чужим» полигоном получал ячейки через fallback. Это скрытая самодельная политика, противодоказанная docstring модуля (строки 13-16: «raster cells are assigned to the domain polygon that contains their centre») и отчётом (V3a-domain-aggregation.md:61-62, где утверждение «fallback ... с диагностикой unassigned_raster_cells» неверно). | Убрать fallback или явно его документировать и делать диагностикой. Варианты: (а) ячейка без домна → остаётся unassigned: `unassigned_raster_cells>0`, диагностика, статистики не включают её; или (б) fallback явно задокументировать как отдельный метод с меткой в диагностике. Рекомендую (а) + diagnostic, т.к. требование: «пересечение raster-ячейка/домен», диагностика `unassigned_raster_cells`. |

## Миноры

| # | Место | Дефект | Что исправить |
|---|---|---|---|
| M1 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:154-162`, `:166-176` | Неизвестные ключи в контейнерах (`inputs={"height_m": h, "bogus": h}`) и неизвестные kwargs (`bogus=h`) принимаются, валидируются как растра и молча игнорируются (не входят в `field_present`) | Пробелы API: по условию — finding/raise. Добавить `raise ValueError(f"unknown raster field: {k}")` для ключей вне `FIELD_ALIASES` (кроме уже известных alias). |
| M2 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:169-183`, `:202-205` | Мёртвые опции: `on_empty`, `return_diagnostics`, `include_minmax`, `mode`, `strategy` собраны в opts, но нигде не используются; `strict` не применяется в `_centroid_aggregate` (строка 475, параметр `strict` не читается внутри) | Удалить мёртвые опции из списка или реализовать; `strict` в centroid-пути либо применить (но в centroid нет концепции «пустого домена»), либо убрать параметр. |
| M3 | `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py:629-641` (вес `area_m2` на строку 637: `num += float(area) * float(val)`) | `domain_conservation_report` агрегирует domain mean с весами `area_m2` (полигонные площади из Domain), тогда как агрегация посчитана с весами ячеек (`area_weight_sum`). Идентичность domain_mean == raster_mean гарантируется только когда `area_m2` == Σ assigned cell weights; на геометриях, где это не так, сходство не следует из построения. | Использовать собственные веса результата: `num += info["area_weight_sum"] * val; den += info["area_weight_sum"]` (с fallback на area_m2), либо явно проверять/диагностировать расхождение `area_m2` vs Σ cell weights. |
| M4 | `tools/planet-gen/tests/test_vector_domain_aggregation.py:139-146` | `test_empty_graph_raises` проходит из-за 1x1 растра (см. блокер B2); нет покрытия: `strict=True` + домен без ячеек, unassigned/fallback, неизвестные ключи, мутация graph при `radius_m=` | Добавить тесты: пустой граф с валидным 2x2 растер → ValueError (после исправления B2); домен без ячеек + strict=True → ValueError; ячейка вне всех полигонов → unassigned (после исправления B3); `inputs={"height_m": h, "bogus": h}` → ValueError (после M1); `radius_m=` не меняет `g.radius_m`. |
| M5 | `tools/planet-gen/planetgen/vector_regions/__init__.py:15-22` | Экспорт из `__init__` неполный: из `domain_aggregation.__all__` отсутствуют `conservation_report`, `conservation_report_domains`, `sample_inputs_to_domain_graph`, `aggregate_domain_inputs`, `build_domain_attributes` | Добавить недостающие имена в `from .domain_aggregation import (...)` и `__all__`, либо не заявлять их алиасами. |
| M6 | `docs/reviews/V3a-domain-aggregation.md:61-62, :77, :118-119` | Отчёт исполнителя содержит неверные утверждения: «fallback ... с диагностикой unassigned_raster_cells» (код так не работает), «Пустой граф доменов → ValueError» (код так не работает), утверждения `test_climate_mesh.py`/`test_relief.py` rc=0 (ревьюер по инструкции не запускал тяжёлые тесты) | Поправить отчёт: fallback без диагностики unassigned; пустой граф возвращает {} (до исправления B2); тяжёлые регрессии не проверялись ревьюером. |

## Проверенные факты

- Area-weighted математика ячеек верна: per-domain mean = Σ w_cell·v / Σ w_cell по назначенным ячейкам (веса из `_raster_area_weights`); на тестовой сетке varied grid глобальный domain mean совпал с raster global mean (abs_diff ~4.4e-16, rel_diff ~1.2e-16).
- `water_fraction` ∈ [0,1] (взвешенная доля 0/1 по назначенным ячейкам); `is_water = (water_fraction >= 0.5)`; `landform_class` = модa с максимальной суммарной весом, при равенстве — меньший код (детерминированно).
- Путь `centroid`: continuous (`height_m`, `slope`, `temperature`, `precipitation`) — bilinear через `climate.sampling.raster_values_at`; categorical (`water_mask`, `landform_class`) — nearest; точка сэмплируется в (представитель / центроид) домена; `cell_count=0`, `height_min=height_max=sampled value`.
- NaN/inf во всех полях (height/slope/temperature/precipitation/water_mask/landform_class) → ValueError через `_assert_finite`; сами lat/lon центры валидируются в `_prepare_grid`.
- Домен без назначенных ячеек: entry со статистикой None + диагностика `no_raster_cells`; `strict=True` → ValueError (`domain {id}: no raster cells assigned (empty domain)`).
- Детерминизм: повторный вызов на той же сетке дал идентичный результат (`r1 == r2`).
- Входные rasters (height/water списки) после вызова не изменились (проверено); Domain (frozen dataclass) не изменялся.
- `spherely.contains(geography, point)` корректен на полигонах билдера (проверено: точка внутри квадрата [-50,50]² → True, (-135,45) → False); `spherely.create_point(lon, lat)` — порядок аргументов lon,lat соблюден (get_x=lon, get_y=lat); `spherely.intersection`/`area` не используются в V3a (документировано как intentionally-исключено).
- Scope/additive: коммит 848aebc затрагивает только `docs/reviews/V3a-domain-aggregation.md`, `planetgen/vector_regions/__init__.py`, `planetgen/vector_regions/domain_aggregation.py`, `tests/test_vector_domain_aggregation.py`; production climate, legacy vector.py, V2 relief_builder не тронуты; V3b (transport) и V3c (export) не переписаны.
- Регрессии, запущенные ревьюером: `tests/test_vector_domain_aggregation.py`, `tests/test_vector_foundation.py`, `tests/test_vector_relief_builder.py`, `tests/test_climate_sampling.py` — rc=0, без Traceback. Тяжёлые `test_climate_mesh.py`/`test_relief.py` не запускались (по инструкции).

## От кого адресована доработка

Доработка от исполнителя (Executor | Executor, зона «Сам») по результатам Reviewer | Executor: блокеры B1–B3 в `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py` (+ поправка теста `tests/test_vector_domain_aggregation.py`), миноры M1–M5 в том же файле/`__init__.py`, исправление отчёта `docs/reviews/V3a-domain-aggregation.md`.

## V3a-R1R (повторная проверка после V3a-F1, commit bb150dc)

Повторная независимая проверка результатов после фикса V3a-F1 (коммит bb150dc «fix(vector): V3a-F1 review blockers — no graph mutation, empty-graph ValueError, real unassigned diagnostics»). Входные артефакты: `tools/planet-gen/planetgen/vector_regions/domain_aggregation.py`, `tools/planet-gen/tests/test_vector_domain_aggregation.py`, `tools/planet-gen/planetgen/vector_regions/__init__.py`, `docs/reviews/V3a-F1-fixes.md`, `docs/reviews/V3a-domain-aggregation.md`.

### Перечерок B1–B3, M1–M6

| № | Проверка | Статус | Доказательство |
|---|---|---|---|
| B1 | Нет мутации graph при `radius_m=` | fixed | grep: нет `graph.radius_m = ` / setattr; `radius = float(radius_m) if radius_m is not None else float(graph.radius_m)` (domain_aggregation.py:597-599); test_no_mutation_graph проверяет, что `g.radius_m` и `g.params` не изменились после вызова с `radius_m=999.0`. |
| B2 | Пустой DomainGraph → ValueError до обработки растра | fixed | `if not getattr(graph, "domains", None): raise ValueError("domain graph has no domains")` (domain_aggregation.py:588-589) стоит до `_validate_rasters`; test_empty_graph_raises переписан: валидная 2x2 растра + пустой граф → ValueError с «no domains». |
| B3 | Ячейки вне всех полигонов остаются unassigned | fixed | `_assign_cells_to_domains` (domain_aggregation.py:262-280) не присваивает ячейки без домна (остаются -1); `unassigned = int(np.sum(cell_domain < 0))` (строка 355); opt-in `fallback="nearest"` присваивает ячейки ближайшему центроиду и помечает диагностикой `fallback=nearest`; test_unassigned_cells. |
| M1 | Неизвестные inputs/kwargs → ValueError | fixed | неизвестные ключи контейнеров/kwargs → `raise ValueError(f"unknown raster field: {k!r}")` (строки 161, 178); лишние kwargs → `raise ValueError(f"unknown argument(s): {sorted(kwargs)}")` (строка 206); test_unknown_input_raises. |
| M2 | Мёртвые опции удалены; strict работает | частично | on_empty/return_diagnostics/include_minmax/mode/strategy удалены; strict реально работает в area_weighted (пустой домен + strict=True → ValueError); но параметр strict функции `_centroid_aggregate` (строка 485) не используется — остаточный минор R1. |
| M3 | conservation report весит по area_weight_sum | fixed | domain_conservation_report использует `info.get("area_weight_sum")` с валидацией (w>0, finite), fallback на area_m2 только при отсутствии area_weight_sum (строки 651-661). |
| M4 | Тесты закрывают B1-B3, M1 | fixed | test_empty_graph_raises исправлен (2x2 растра, проверка «no domains»); добавлены test_no_mutation_graph, test_unassigned_cells, test_unknown_input_raises, test_strict_empty_domain_raises. |
| M5 | __init__ экспортирует алиасы | fixed | `conservation_report`, `conservation_report_domains`, `sample_inputs_to_domain_graph`, `aggregate_domain_inputs`, `build_domain_attributes` добавлены в импорт и `__all__`; импорт проверен без ImportError. |
| M6 | Отчёт V3a правдив | fixed | V3a-domain-aggregation.md обновлён: unassigned_raster_cells>0; опциональный fallback='nearest' помечен диагностикой `fallback=nearest`; «Пустой граф доменов → ValueError» теперь соответствует реальному поведению. |

### Остаточные миноры (не блокирующие)

| # | Место | Дефект | Что исправить |
|---|---|---|---|
| R1 | domain_aggregation.py:485 | параметр strict не используется в `_centroid_aggregate` | убрать параметр или применить (в centroid нет концепции «пустого домена»). |
| R2 | domain_aggregation.py:1-29 | модульный docstring не документирует незапасные ячейки и opt-in fallback='nearest' | дополнить docstring. |
| R3 | domain_aggregation.py:357 | опция fallback не валидируется (любое значение, отличное от nearest, молча эквивалентно none) | добавить проверку допустимых значений (none/nearest). |
| R4 | domain_aggregation.py:262 | параметр radius не используется в `_assign_cells_to_domains` | убрать параметр. |
| R5 | domain_aggregation.py:431, :477-480 | при fallback='nearest' unassigned_raster_cells по-прежнему сообщает исходный счёт (до применения fallback), хотя сами ячейки присвоены | пересчитать unassigned после применения fallback или явно задокументировать семантику. |

### Проверено повторно

- `tools/planet-gen/tests/test_vector_domain_aggregation.py` — rc=0 (все тесты, включая новые: no mutation, unassigned, fallback nearest, unknown input, strict empty domain).
- `tools/planet-gen/tests/test_vector_foundation.py` — rc=0.
- `tools/planet-gen/tests/test_climate_sampling.py` — rc=0 (ранее; sampling в V3a-F1 не менялся).
- Тяжёлые `test_climate_mesh.py`/`test_relief.py` не запускал (по инструкции).

### Вердикт

`pass` — V3a domain aggregation ACCEPTED для волны V3b.
