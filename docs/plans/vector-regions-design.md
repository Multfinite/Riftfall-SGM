---
id: plans.vector-regions-design
title: "Дизайн/план: vector-first климат по рельеф-якорным полигонам (VEC-0)"
type: plan
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-19"
question: "Как перевести климат planet-gen на произвольные векторные полигоны, якоренные рельефом суши/океана, сохранив mesh/grid как адаптеры и не ломая существующие контракты?"
reader: "ПУО/КУО/КВУ, исполнители V1-V4, владелец"
source: "docs/research/vector-regions-study.md [И/Г]; docs/contracts/climate-mesh-contract.md [А]; docs/contracts/climate-map-format.md [А]; docs/plans/landforms-design.md [А/Г]; tools/planet-gen/planetgen/climate/mesh.py,solver.py,regions.py,polygons.py,wind.py,moisture.py,ocean.py,mesh_pipeline.py,sampling.py [И]; tools/planet-gen/planetgen/field.py,hydro.py,isobands.py,vector.py [И]"
---

# VEC-0 дизайн/план: vector-first климат

Метки: `[А]` контракт/решение, `[И]` факт кода, `[Г]` проектное предложение, `[?]` открытый вопрос.

## 0. Статус и рамки

- Документ — дизайн/план (`draft`, `authority: none`). Код/контракты не меняются в VEC-0. `approved` не ставится.
- **Тектоническая симуляция запрещена**: нет движения плит, нет генерации/эволюции плит во времени, нет solver'а тектоники. Используются только итоговые/заданные рельефные поля и их геометрия (высота, берег, вода, бассейны/шельф, хребты) `[ограничение задачи]`.
- Mesh/grid в VEC-0/V1 не удаляются: остаются адаптерами/reference/comparison и read-only baseline для паритета; vector-regions — целевой владелец по D1, физическое удаление старого кода — финальный шаг V4 (§11).

## 1. Семантическая цель

Целевой владелец семантики — **произвольный векторный домен** (полигон/мультиполигональный кусок) с физико-географическим смыслом, а не ячейка регулярной сетки/соты.

Якоря домена (приоритет):
1. Береговая линия / вода-суша (`sea_level`, ocean mask, lakes) `[И hydro.py]`.
2. Высотные пояса/изолинии (`isobands`/contours) `[И isobands.py]`.
3. Рельефные формы: хребты, бассейны/впадины, шельф, плато, крупные склоны (через height/slope/landform_class) `[Г, landforms-design]`.
4. Климатическая неоднородность (опционально, поздняя волна) — только как вторичное разбиение, не первичный владелец `[Г]`.

## 2. Честная модель «FVM без регулярной сетки»

**Нельзя** обещать «без дискретизации вообще». Честная формулировка:

> Климат считается по произвольным векторным доменам. Регулярная сетка/соты не являются владельцами смысла. Для консервативного переноса тепла/влаги/импульса/поверхностных течений используется finite-volume дискретизация по доменам: состояние хранится в домене, поток считается через общую границу соседних доменов по нормали. Это vector-first дискретизация; `planet.climate-mesh/1` и raster grid — адаптеры/референсы сравнения.

Минимальные численные сущности (переиспользуют `solver.py` инварианты):
- `Domain` (TO-BE V1): `id`, `area_m2`, `centroid_lon/lat`, `representative_xyz`, `polygon`/`multipolygon pieces`, `kind` (ocean/land/lake/shelf/etc), `elevation_*`, `landform_class`, `neighbors`. В текущем `Cell` (`climate/mesh.py:61`) есть только `id, center_lon, center_lat, area_m2, polygon, neighbors`; остальные поля — новые сущности VEC-0/V1.
- `BoundaryEdge` (TO-BE V1): `a<b`, `shared_length_m`, `length_m` (centroid distance), `normal`/azimuth a→b, `kind` (coast/ridge/isoband/internal). В текущем `Edge` (`climate/mesh.py:86`) есть только `a, b, length_m, shared_length_m`; остальные — новые сущности VEC-0/V1.
- Инварианты: `Σ area = 4πR²` (в пределах допуска), симметрия соседства, `a<b`, неотрицательные длины/площади, валидные полигоны после antimeridian-safe split `[Г, по образцу mesh.validate]`.

## 3. Целевой контракт (проектно, НЕ вводится в VEC-0)

Имя: `planet.vector-regions/1` (draft). Совместимость: `planet.climate-mesh/1` остаётся валидным адаптером; raster grid — debug/reference.

| Поле | Тип | Смысл |
|---|---|---|
| `schema` | str | `planet.vector-regions/1` |
| `strategy` | str | `relief-anchored` (не `icosphere-hex-dual`) |
| `radius_m` | float | радиус сферы |
| `domains[]` | list | произвольные домены (id, centroid, area_m2, kind, elevation stats, polygon/multipolygon, neighbors) |
| `edges[]` | list | границы/интерфейсы (a,b,shared_length_m,length_m,normal_azimuth_deg_a_to_b,boundary_kind) |
| `anchors` | dict | происхождение: sea_level, contour_levels, landform_sources, coastline_source |
| `provenance` | dict | seed/inputs digest/build params/versions |
| `validate` | dict | площади/соседство/рёбра/покрытие/дыры/перекрытия |

`climate-map-format` в будущем получает source=`vector-regions`; текущие поля koppen/biomes/precipitation становятся dissolve по доменным атрибутам, а не по mesh cell pieces `[Г]`.

## 4. Переиспользование / адаптация / замена

| Компонент | Файл:строки (якорь) | Решение | План |
|---|---|---|---|
| Mesh data model | `climate/mesh.py:61` (Cell), `:86` (Edge), `:102` (Mesh) | **Адаптировать** | Выделить общий интерфейс `DomainGraph` (domains+edges+area/centroid/neighbors). Mesh остаётся реализацией. Поля Cell/Edge в коде: id, center_lon/lat, area_m2, neighbors, polygon; edges a<b, length_m, shared_length_m. Остальные (centroid_xyz, kind, elevation_*, landform_class, normal_azimuth) — TO-BE V1. |
| Icosahedral builder | `climate/mesh.py:1136` (`build_mesh`) | **Оставить адаптером** | Не владелец. Использовать для reference/comparison/fallback. |
| Mesh validate/index | `climate/mesh.py:325` (`Mesh.validate`), `:1404` (`_build_lookup_index`), `:148` (`cell_index`), `:181` (`nearest_center_index`) | **Переиспользовать/обобщить** | Вынести проверку графа/площадей/рёбер; polygon index обобщить на arbitrary polygons. A1: length_m>0, shared_length_m>0 (строго). |
| FVM solver | `climate/solver.py:278-712` (divergence 278, edge_difference 290, edge_gradient 299, gradient 308, weighted_laplacian 322, poisson_solve 381, project_flux 517, _edge_geometry 578, velocity_to_flux 602, flux_to_velocity 638, project_velocity 686) | **Переиспользовать напрямую** | Уже работает по generic edges/cells/neighbors/area_m2. Нужен thin adapter `domain_graph -> solver input`. |
| WIND | `climate/wind.py:483` (zonal_mean_cells), `:587` (apply_terrain_flow_mesh), `:736` (_mesh_wind_core), `:914` (thermal_wind_cells), `:984` (thermal_wind_mesh) | **Адаптировать** | Сохранить математику; заменить `mesh`/lat bins на domain graph + latitude of centroid; terrain influence брать из height/slope/class. phi остаётся pre-terrain Helmholtz potential (LF-TD/E). |
| MOISTURE | `climate/moisture.py` | **Адаптировать** | Edge-flux transport/CFL уже подходит; источник flux — generic edge flux. Уточнить CFL по min domain scale. |
| OCEAN | `climate/ocean.py` | **Адаптировать** | Аналогично moisture/wind: по edge graph + water mask домена. |
| Regions | `climate/regions.py:217` (`build_regions`) | **Заменить семантику** | Для vector-first домены УЖЕ регионы-якоря; `build_regions` остаётся для mesh-adapter/классовой агрегации. |
| Polygons export | `climate/polygons.py:82` (categorical_collection), `:138` (banded_collection), `:198` (_clip_ring_half), `:243` (_antimeridian_safe_pieces), `:267` (_precip_band_step), `:291` (mesh_regions_collection) | **Заменить/адаптировать** | В vector mode feature geometry = dissolved domain polygon (или сам домен), не список cell pieces. Dissolve/union по `(layer,code)` обязателен. |
| Mesh pipeline | `climate/mesh_pipeline.py:483` (`run_pipeline_mesh`, 483-1411) | **Адаптировать** | Развести `build_domain_graph()` и `run_climate_on_graph()`. Mesh path вызывает тот же climate core через adapter. |
| Sampling raster→mesh | `climate/sampling.py:545` (sample_inputs, 545-591), `:592` (inverse_check, 592-725), `:765` (conservation_report) | **Адаптировать** | Нужен `sample_inputs_to_domains` (centroid sampling + area-weighted aggregation / raster stats per polygon). |
| Relief anchors | `field.py:565` (build_field), `hydro.py:49` (ocean_mask), `:84` (priority_flood), `:117` (find_lakes), `isobands.py:26` (build_bands), `vector.py:13/69/192/268` | **Переиспользовать как источник** | Из height+water строить берег/изопояса/бассейны → candidate polygons. Без тектоники. |
| Landforms | `landforms/*` (план) | **Интегрировать** | class/slope/roughness домена = вход wind/moisture/orography rules. |

## 5. Две стратегии перехода

### Стратегия A — эволюция (историческая альтернатива, не выбрана)

Суть: вводим `vector-regions` как новый domain graph рядом с mesh/grid; climate core работает по общему графовому интерфейсу; mesh остаётся adapter/reference.

Плюсы: низкий риск, сравнимость с mesh (golden diff), обратная совместимость контрактов, можно включать по флагу/режиму.
Минусы: временно две геометрии и адаптерный слой.

### Стратегия B — радикальная замена (выбрана владельцем D1, см. §11)

Суть (D1): vector-regions — единственный целевой владелец семантики/расчёта/экспорта; mesh/grid — режим debug/reference, физическое git-удаление старого кода — финальный шаг V4 после паритета (read-only baseline до удаления).

Плюсы: нет двойной семантики.
Минусы: высокий риск регрессий/стоимости; ломает ожидания `planet.climate-mesh/1`; трудно валидировать физику без baseline.

### Рекомендация

**Выбрана стратегия B (§11 D1)**: `vector-regions` — единственный целевой владелец семантики/расчёта/экспорта; mesh/grid — режим `debug/reference` и read-only baseline до V4 (физическое удаление старого кода — финальный шаг V4 после паритета и подтверждения владельца). Стратегия A сохраняется как не выбранная историческая альтернатива (эволюция через общий DomainGraph); она не является production-путём и не означает равноправие mesh/grid. Причины: существующий FVM/transfer уже работает на mesh graph (`solver/wind/moisture/ocean`) `[И]`; проблема в владельце геометрии/регионов, а не в transport math.

## 6. Волны V1–V4

| Волна | Цель | Выход | Зависимости | Риск |
|---|---|---|---|---|
| V1 | DomainGraph adapter + контракт-драфт | `planet.vector-regions/1` draft, общий интерфейс для solver/transfer, mesh adapter реализует интерфейс | VEC-0, climate-mesh-contract | низкий |
| V2 | Relief-anchored domain builder (MVP) | построение доменов из берег+высотных поясов+крупных бассейнов; area/edges/neighbors; validate | V1, field/hydro/isobands/landforms | средний (геометрия/швы) |
| V3 | Climate-on-domains + export | sampling/stats на домены; wind/moisture/ocean/classify по graph; dissolved polygons export | V1,V2 | средний (CFL/качество) |
| V4 | Сравнение, переключение ownership, cleanup semantics | A/B diff mesh-vs-vector, perf/quality gates, режим по умолчанию по решению владельца; mesh/grid как adapters | V3 | средний |

## 7. План реализации (без кода в VEC-0)

1. **V1 (контракт+адаптер):** специфицировать `DomainGraph`/`vector-regions` schema; обернуть `Mesh` как adapter; smoke: текущий mesh pipeline работает через adapter без изменения чисел.
2. **V2 (геометрия):** извлечь anchor polygons: ocean/land by `ocean_mask+sea_level`, height bands by `isobands` (coarse), lake basins by `priority_flood/find_lakes`; упростить/нормализовать полигоны, построить соседство по shared boundary.
3. **V2b (атрибуты):** для каждого домена посчитать area, centroid, min/max/mean elevation, slope proxy, water fraction, landform_class majority.
4. **V3 (перенос):** `sample_inputs_to_domains` (area-weighted raster stats); запустить wind/moisture/ocean через edge graph; классификацию по domain attributes.
5. **V3b (экспорт):** categorical/numeric export = dissolve domains by class/band (одна геометрия на region), antimeridian-safe; сохранить points-table режимы.
6. **V4 (валидация):** сравнить с mesh reference на фиксированных seed'ах (energy/water balance, koppen distribution, coastline consistency, perf).

## 8. Риски

- **Сферическая геометрия полигонов:** площадь/пересечение/общая граница на сфере сложнее planar `[?]`. Митигация: начать с существующих antimeridian-safe утилит + сферические формулы/триангуляция по сфере; валидировать `Σarea`.
- **CFL/малые домены:** узкие шельфы/хребты дают маленькие `length_m/area` и дорогой moisture transport `[И moisture CFL]`. Митигация: min-area merge, лимит aspect ratio, substeps cap + диагностика.
- **Швы antimeridian/полюса:** текущий экспорт уже режет куски `[И polygons.py]`. Митигация: канонический split/normalize до построения graph.
- **Неоднозначность dissolve:** берег+изопояса могут давать сложные multipolygon. Митигация: deterministic simplify/snap policy, topology checks.
- **Числовая сопоставимость:** vector domains изменят разрешение → климат не будет бит-в-бит. Митигация: сравнение по инвариантам/распределениям, не по exact arrays.
- **Контрактный дрейф:** `climate-mesh-contract.md` strategy фиксирован `[А]`. Митигация: новый schema version + adapter, без silent reuse старого schema.

## 9. План проверок / acceptance

A1. **Граф валиден:** `Σarea == 4πR²` (AREA_REL_TOL=1e-9), соседство симметрично, `length_m > 0`, `shared_length_m > 0`, no NaN; покрытие без дыр/перекрытий формулируется как требование тирангуляции/неперекрытия доменов (для произвольных полигонов), а не как свойство произвольного edge graph.
A2. **FVM инварианты:** `Σ_i A_i div_i = 0` (solver.py:278-287), `divergence(gradient(phi))` совпадает с `weighted_laplacian` (solver.py:308-322), `project_flux` даёт бездивергентный flux (div ≈ 0). Global conservation для moisture/heat при нулевых источниках — цель V3/V4, не существующий факт (grep "conserv" в moisture.py/ocean.py пуст; тестов нет) `[Г]`.
A3. **Determinism:** одинаковый input+seed → одинаковый domain graph и поля.
A4. **Parity (эволюция):** mesh-adapter через новый интерфейс даёт эквивалент по инвариантам/распределениям (не по exact arrays) на фиксированном кейсе; точное совпадение массивов не требуется (риск §8).
A5. **Vector export:** koppen/biomes/precip дают осмысленное число polygons (без 12022 внутренних швов на feature; lead-зонд 2026-12-20: koppen=10, biomes=12, precip=8 features; 12022 rings/155848 points; отдельный koppen 5/63/779), geometry валидна.
A6. **Anchor correctness:** домены уважают берег/sea_level и высотные пояса (no land/ocean mixing inside domain for V2 MVP).
A7. **Perf:** V3 не хуже грубого mesh baseline по бюджету на reference case; CFL substeps/edge count в диагностике.

## 10. Открытые вопросы владельцу

1. Что первичный якорь MVP: **берег + высотные пояса** или сразу также **хребты/бассейны/шельф** отдельными доменами?
2. Допустима ли потеря мелких форм при упрощении полигонов (min area / tolerance)? Какой приоритет: географическая точность или производительность?
3. Должен ли vector-first режим стать default после V4, или оставаться opt-in рядом с mesh?
4. Нужна ли совместимость с текущим `climate-points` grid output как обязательная, или vector-regions может иметь native point/region query?
5. Как трактовать озёра/эндорейные бассейны в MVP: отдельные домены water или часть суши с water-mask?
6. Можно ли в V2 использовать planar/spherical approximation от текущих geo utils, или нужен строгий spherical topology backend (новая зависимость, только по решению владельца)?

---

## 11. Решения владельца (2026-12-20) — имеют приоритет над рекомендациями VEC-0

Зафиксированы явные ответы владельца на вопросы §10 и выбор стратегии. Эти решения снимают ограничения «mesh/grid не удалять как владельца» и «без новых зависимостей», действовавшие на этапе VEC-0 как рамка планировщика.

- **D1 — Стратегия: B, радикальный vector-first (целевая архитектура).** `vector-regions` — единственный целевой владелец семантики, расчёта и экспорта климата; регулярный растр и икосаэдрический mesh перестают быть равноправными production-путями. Сразу после готовности vector-стадий владение и дефолт переезжают на vector, mesh/grid — режим `debug/reference`.
  - **Инженерное условие лида (не изменяет цель B):** физическое `git`-удаление старого mesh/grid/raster кода выполняется финальным шагом **V4 после достижения паритета/валидации** и отдельного подтверждения владельца. До этого старый путь сохраняется в репозитории как **read-only baseline** — без него радикальный реврайт нечем валидировать (это главный риск стратегии B по §8/§9). Новые функции на mesh/grid не добавляются; только поддержка reference-паритета.
- **D2 — Якоря V2 MVP: полный набор.** Берег/вода (sea_level, ocean mask, lakes) + высотные пояса/изолинии + хребты, бассейны/впадины, шельф, плато/крупные склоны (из `field.py`, `hydro.py`, `isobands.py`, landforms class/slope). Тектоническую симуляцию (движение/эволюцию плит) по-прежнему не вводим — используются только итоговые рельефные/водные поля и их геометрия.
- **D3 — Геометрический бэкенд: разрешён строгий spherical topology backend (новая внешняя зависимость).** V1 включает dependency-spike: выбрать и доказать установку/работу spherical union/dissolve/топологии/антимеридиана/полюсов (кандидаты: `spherely`/s2geometry; `shapely` planar — только если antimeridian-safe обёртка доказана тестами). Если нативный spherical backend не провизится в окружении (сеть/колёса/совместимость) — **стоп и эскалация владельцу**, а не молча откат на самодельный dissolve. Инварианты: `Σarea=4πR²`, симметрия соседства, валидные сферические полигоны, antimeridian/полюса/дыры воды.

Рекомендуемые значения мелких вопросов §10 (приняты лидом, если владелец не уточнит иное; не блокируют V1/V2):
- Q2 min-area/упрощение: разрешить параметризованный dissolve/simplify с сохранением береговой линии и крупных форм; пороги в параметрах, по умолчанию — лёгкие GeoJSON без потери макроформ.
- Q3 default после V4: vector — единственный production default; mesh/grid остаются debug/reference (согласовано с D1/B).
- Q4 climate-points grid output: сохранить как опциональный совместимый экспорт/режим, наряду с нативным region/климат-запросом.
- Q5 озёра/эндорейные бассейны: в MVP — часть суши с water-маской (как сейчас); отдельные water-домены — поздняя волна.

- **D4 (lead-резолюция V1a-R1R, 2026-12-20): словарь provenance `strategy`.** Значение `relief-anchored` (контракт §3) зарезервировано для целевых vector-regions продуктов V2, построенных рельефно-якорным builder. Legacy `MeshDomainAdapter` — debug/reference граф и честно маркирует источник `mesh-adapter` (с `source_schema`/`source_strategy`/`source_params` в `params`), не заявляя relief-anchor происхождение икосаэдрической геометрии. Тест `test_vector_foundation` намеренно закрепляет `mesh-adapter` provenance адаптера. Это не рассогласование контракта, а два разных производителя: V2 target builder (`relief-anchored`) и legacy reference adapter (`mesh-adapter`). Неиспользуемые импорты vector_regions-пакета — отложенный lint V1b (не блокер).

Порядок работ после VEC-R1 (независимое ревью VEC-0): закрыть блокеры ревью в документации, затем V1 (контракт `planet.vector-regions/1`, DomainGraph, spherical dependency spike, mesh — read-only reference adapter) и V2 (полный рельефно-якорный builder + топология/dissolve). Реализация — через исполнительные слоты команды с ревью/аудитом; лид не исполняет код волн сам.
