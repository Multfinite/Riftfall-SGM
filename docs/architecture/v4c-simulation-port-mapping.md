# V4b/V4c Python «production clone» → C++ vector-first mapping (W27 inventory)

Дата: 2026-12-26. Слот: `exec-w27b` (HYAI/Executor/Executor, team `vector-native-core`).
Тип: read-only инвентарь; единственный создаваемый файл — этот документ.

## 1. Source, target, session

- Source repo: `\workstation\e\Sessions\service_sim_topology\repos\Riftfall-SGM-clone`
- Source commit: `32e19b4d0fc0b3c95439b6f5a196f37b47c1344b` (ветка `main`)
- Source session: `ses_d868c244dffeYozIKjYhWEZFjA`
- Spec base commit (errata): `00d273d`
- Целевой workdir (клон): `\workstation\e\Sessions\service_sim_topology\work\Riftfall-SGM-clone`
- Целевой HEAD: `a978044e131df080f4afa2eabdc4fb2bb2253aef`
- C++ reference (errata): базовый коммит W22 `13931a8` (ветка `agent/l1-l3-work`), текущее рабочее дерево — `a978044e`
- Цель: создать `docs/architecture/v4c-simulation-port-mapping.md` в workdir; других файлов не создавать/изменять; git-операции запрещены.

## 2. Scope

Прочитаны: весь Python inventory source repo (`tools/planet-gen`, `tools/world-sim`), все `docs/reviews/*` V4b/V4c, `docs/architecture/vector-first-cpp-spec-v2.md`, `docs/architecture/vector-first-cpp-spec-errata.md`, каркас C++ workdir (`include/riftfall/sgm/**`, `tests/`).

В объём задачи входят: vector pipeline/writers/cli, shared climate (polygons/sampling/ebalance/state_export/field_export/overlays/cache), vector sea-ice, legacy grid purge, world-sim map_import/plan_export, тесты и аудиты. Остальное (web/Playwright/ops/browser/screenshots/pkl, legacy grid/old CLI plumbing, внеобъёмные world-sim модули) внесено в SKIP / Not covered.

## 3. Volume (V4b/V4c)

### 3.1 vector pipeline (путь: `tools/planet-gen/planetgen/vector_regions/`)

- `vector_pipeline.py` — оркестратор; стадии (STAGE_MAP): `relief_graph` (relief_builder), `transport_enrich` (transport), `aggregation` (domain_aggregation), `energy` (domain_energy), `wind` (domain_wind), `ocean` (domain_ocean), sea-ice Stage 6b (`domain_ocean.sea_ice_fields_domains` → `climate/ice.py:326-412`), `moisture` (domain_moisture), `water_transport` (domain_transport), `classify` (domain_climate), `export` (vector_export, опционально). Результат: DomainGraph + per-domain поля (temperature, precip, u/v wind, ocean u/v, moisture W, sea_ice, koppen/biomes) + polygons/provenance/diagnostics/meta. `NOT-COMPARABLE` к legacy/mesh климата.
- `vector_cli.py` — CLI-адаптер: `run_pipeline_vector_cli` / `vector_result_to_cli_climate`; проецирование domain-результата в grid-shaped climate dict (ближайший домен по сферическому расстоянию); строгая проекция sea-ice (без silent resize); диагностика `engine=vector`, `projection=nearest-domain-centroid-to-grid (CLI adapter; NOT-COMPARABLE)`.
- `vector_writers.py` — vector-native writers: `write_vector_pipeline_artifacts` (climate polygon GeoJSON, `wind-field.json` (planet.wind/1, `grid.type=vector-domains`, points), `wind-arrows.geojson`, `currents-lines.geojson` (domain centroids, слой `currents.lines`), `climate/temperature-annual.json` (planet.temperature/1, 72x37, nearest-domain sampling для compat), `maps/overlays.json` (planet.overlays/1, полный манифест: skeleton hillshade/coast/meridians/parallels + vector layers), `maps/layers.json` (planet.layers/1).
- `vector_export.py` — прямой dissolved vector-экспорт GeoJSON (FeatureCollection из DomainGraph + коды, dissolve в MultiPolygon, без сетки).
- `relief_builder.py` — `build_relief_domain_graph` (grid/field → DomainGraph).
- `transport.py` — `enrich_boundary_edges` и операторы гранич (shared lengths, normal azimuth, gradient/laplacian/poisson, flux projection).
- `domain_aggregation.py` — `sample_inputs_to_domains`, `centroid_sample_to_domains`, `area_weighted_sample_to_domains`, conservation report.
- `domain_energy.py` — `energy_balance_domains`, `seasonal_energy_balance_domains`, энергетический транспорт, mass balance, divergence checks.
- `domain_wind.py` — `thermal_wind_domains`, `wind_transport_step`.
- `domain_ocean.py` — `ocean_circulation_domains`, `thermohaline_flux`, `sea_ice_fields_domains` (hook Stage 6b), `flow_mask`, `ice_bridge_mask_domains`, `ice_fraction_domains`, divergence/flux checks.
- `domain_moisture.py` — `moisture_budget_domains`, orographic, wind flux, monthly drivers.
- `domain_transport.py` — `run_water_transport`, CFL substeps, upwind mass flux, mass balance.
- `domain_climate.py` — `classify_domains` (Koppen/biome per domain).
- `domain_graph.py` — DomainGraph/Domain и валидация.
- `mesh_adapter.py` — `mesh_to_domain_graph` (Mesh → DomainGraph).
- `spherical_ops.py` — геометрия многоугольников (union/intersection/centroid/boundary/length, `antimeridian_safe_pieces`).
- `dissolve.py` — `dissolve_pieces`, `dissolve_geographies`, area conservation.
- `coverage.py` — `validate_coverage`, `validate_topology`, `remove_duplicate_edges`, `clean_edges`.
- `policy.py` — `CoveragePolicy`, `DissolvePolicy`.
- `vector_regions_schema.py` — схема `planet.vector-regions/1` (`to_dict`/`from_dict`).

### 3.2 shared climate (путь: `tools/planet-gen/planetgen/climate/`) — сохранены как shared library (V4c-a аудит: KEEP)

- `solver.py`, `sampling.py`, `moisture.py`, `ebalance.py`, `wind.py`, `ocean.py`, `ice.py`, `classify.py`, `insolation.py`, `albedo.py`, `weather.py`, `mesh.py`, `polygons.py`, `regions.py`, `terrain_flow.py`, `point.py`
- Удалены (purge V4c-b2c1): `climate/pipeline.py`, `climate/mesh_pipeline.py`, `climate/artifacts.py`, `climate/currents_lines.py`, `tests/test_currents_lines.py`.

### 3.3 I/O/export/cache/CLI

- `tools/planet-gen/planetgen/state_export.py` — `planet.state/1`; layers `static`/`initial`/`diagnostic`/`event`/`history`; ice semantics (proxy vs real).
- `tools/planet-gen/planetgen/field_export.py` — `planet.field/1` registry; unavailable semantics для vector (ice.* без реального льда; vector-unavailable поля не пишутся).
- `tools/planet-gen/planetgen/overlays.py` — `planet.overlays/1` skeleton (hillshade, coast, meridians, parallels; EXCLUDED: relief, plates, water, axis, spin).
- `tools/planet-gen/planetgen/cache_store.py` — `cache.pkl` (climate preview / climate_full), `report.json`.
- `tools/planet-gen/planetgen/cli.py` — CLI entry (vector default; generate/export_only; orbit-ice отчёты).

### 3.4 world-sim (путь: `tools/world-sim/worldsim/`)

- `map_import.py` — L1 `planet.topology-l1/1`, L2 `planet.map-plan-l2/1`, L3 `planet.projection-l3/1`; `cell_grid_shape`, `_elev_cell_grid` (node (ny+1,nx+1) → cell (ny,nx) усреднение 4 углов), `import_state_to_l1`, `build_chunk_plan` (16x16 mod-планы); `terrain_classes` (mountain_m=1500, hill_m=300, depression_m=-50); 4-connected components; refs `SGM/Topo/{kind}/{n}`.
- `plan_export.py` — `export_plans`: `c<cx>_<cz>.json` на чанк + `world.json` (meta schema `planet.map-plans/1`).
- Остальные модули worldsim (state, field_export, delta*, plugins, runtime, world_store, gplates_convert, plate_history, world_dsl) — вне объёма W27.

### 3.5 Тесты и аудиты

- Тесты planet-gen: `tools/planet-gen/tests/test_vector_*` (pipeline, writers, cli_vector_engine, climate_export, domain aggregation/energy/moisture/ocean/transport/wind/relief, sea_ice_normalization, field_export*, state_export*, climate_polygons/sampling/ebalance/wind/ocean/moisture/classify/insolation/albedo/mesh/weather/solver, landforms, hillshade, geojson, geo, progress, plates, plugins, orbit/ice, pole, surface, terrain_wind, native_kernels, fullsphere, field_viewer).
- Тесты world-sim: `test_map_import_grid`, `test_map_l1_l3`, `test_plan_export_contract`, `test_real_climate_gen_to_sim_e2e`, `test_delta*`, `test_field_export`, `test_world_store`, `test_plugins_registry`, `test_plate_history*`, и др.
- Документы: `docs/reviews/V4c-*`, `V4b-*`, `FINAL-vector-first-audit.md`, `VEC-*`.

## 4. Правила классификации

- **PORT** — симуляционные алгоритмы и векторные данные: перенос на C++ без изменения семантики (справка: Python reference не портируется буквально; решения владельца из errata фиксируются как контракты C++).
- **ADAPT** — I/O/export/cache/CLI-обвязки: целиком заменяются C++ SHM/bake/runtime контрактами (RFVSGMA2, SoA, секции `PLATE`, `PLATE_BOUNDARY`, `TIN_VERTEX`, `TIN_FACE`, `FLOW_NODE`, `FLOW_EDGE`, `RIVER_REACH`, `POLYLINE_POINT`, `EROSION_POINT`, `NOISE_STACK_HASH`) и JSON/GeoJSON контрактами; Python/pkl/`state.latest.json` не являются целевой персистентностью.
- **SKIP** — web/Playwright/ops/browser/screenshots/pkl/legacy grid/old CLI plumbing (включая уже удалённые legacy-модули).

## 5. Таблица фич (feature table)

### 5.1 vector_regions

| Модуль | Суть (входы → выходы) | Детерминность | Форматы | Verdict | Обоснование |
|---|---|---|---|---|---|
| `vector_pipeline.py` | relief graph → transport_enrich → aggregation → energy → wind → ocean → sea-ice (Stage 6b) → moisture → water_transport → classify → export (опционально) | Детерминированный порядок стадий (`STAGE_MAP`), детерминированные дефолты/прокси | in-memory DomainGraph + per-domain массивы; `NOT-COMPARABLE` | PORT | Симуляционные алгоритмы и векторные данные |
| `vector_cli.py` | проецирование vector-результата в grid-shaped climate dict для legacy writers; ближайший домен; строгая проекция sea-ice | Детерминированный nearest-domain индекс (сферическое расстояние, вес cos(lat)) | climate dict (version, climate_engine, nx, ny, lat, lon, height_m, is_water, temperature_c, wind, moisture, ocean, classify, precip_month, ice, surface, weather_model…) | ADAPT | I/O/CLI-адаптер (`NOT-COMPARABLE`); целиком заменяется runtime-контрактом C++ |
| `vector_writers.py` | записи climate polygon GeoJSON, `wind-field.json` (planet.wind/1, grid.type=vector-domains), `wind-arrows.geojson`, `currents-lines.geojson`, `climate/temperature-annual.json` (planet.temperature/1, 72x37), `maps/overlays.json` (planet.overlays/1), `maps/layers.json` (planet.layers/1) | Детерминированные правила округления (координаты 3-4 знака) | JSON/GeoJSON, schema id | ADAPT | I/O/export → C++ export-модуль (SHM/bake/runtime контракты) |
| `vector_export.py` | dissolved vector-экспорт GeoJSON из DomainGraph + коды (MultiPolygon, без сетки) | Детерминированный dissolve policy | GeoJSON | ADAPT | Экспорт (I/O) |
| `relief_builder.py` | grid/field → DomainGraph | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `transport.py` | `enrich_boundary_edges`, shared lengths, normal azimuth, gradient/laplacian/poisson, flux projection | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_aggregation.py` | агрегация raster → domains (centroid/area-weighted/nearest), conservation report | Детерминировано | in-memory массивы | PORT | Симуляционные алгоритмы |
| `domain_energy.py` | energy balance (сpectral/belt, seasonal), энергетический транспорт, mass balance | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_wind.py` | thermal wind per domain, wind transport step | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_ocean.py` | ocean circulation (wind stress, salinity/density, Poisson friction, streamfunction, thermohaline), sea_ice hook (`sea_ice_fields_domains`), flow/ice masks | Детерминировано | in-memory | PORT | Симуляционные алгоритмы; sea-ice normalization (S1) — часть контракта |
| `domain_moisture.py` | moisture budget (saturation, condensation/evaporation, orographic, wind flux) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_transport.py` | water transport (CFL substeps, upwind mass flux, mass balance) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_climate.py` | classify_domains (Koppen/biome per domain) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `domain_graph.py` | DomainGraph/Domain, валидация | Детерминировано | in-memory структуры | PORT | Симуляционные алгоритмы |
| `mesh_adapter.py` | Mesh → DomainGraph | Детерминировано | in-memory | ADAPT | Адаптер (I/O-геометрия) |
| `spherical_ops.py` | геометрия многоугольников (union/intersection/centroid/boundary/length, antimeridian) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы/геометрия |
| `dissolve.py` | dissolve pieces/geographies, area conservation | Детерминировано | in-memory геометрии | PORT | Симуляционные алгоритмы |
| `coverage.py` | validate_coverage, validate_topology, remove_duplicate_edges, clean_edges | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `policy.py` | CoveragePolicy, DissolvePolicy (политики покрытия/сливания) | — | — | PORT | Симуляционные алгоритмы |
| `vector_regions_schema.py` | сериализация DomainGraph (`to_dict`/`from_dict`) | Детерминировано | JSON (schema `planet.vector-regions/1`) | ADAPT | Contract |

### 5.2 shared climate

| Модуль | Суть | Детерминность | Форматы | Verdict | Обоснование |
|---|---|---|---|---|---|
| `solver.py` | project_flux, flux_to_velocity, velocity_to_flux, conductance, edge/poisson операторы | Детерминировано | in-memory | PORT | Симуляционные алгоритмы (общая численная база для vector domain-модулей) |
| `sampling.py` | `raster_values_at` (nearest/bilinear), `sample_raster/nearest/bilinear/water_mask`, inverse_check, conservation_report, area weights | Детерминировано | in-memory/растер | PORT | Симуляционные алгоритмы |
| `moisture.py` | saturation_vapor_pressure, saturation_mixing_ratio, saturation_water_mm, condensation_rates, evaporation_rate, relative_humidity, cloudiness, orographic_rate, moisture_budget | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `ebalance.py` | effective_heat_capacity, wavenumber_squared, energy_balance, seasonal_energy_balance, belt index | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `wind.py` | thermal_wind_cells, apply_terrain_flow_mesh, helpers | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `ocean.py` | wind_stress, stress_vorticity, density_water, streamfunction, thermohaline_current, advect_temperature, ocean_circulation (grid/mesh) | Детерминировано | in-memory/меш | PORT | Симуляционные алгоритмы |
| `ice.py` | SeaIceConfig, sea_ice_fields, ice_bridge_mask, grid_adjacency | Детерминировано | in-memory | PORT | Симуляционные алгоритмы (физика sea-ice; hook `domain_ocean.sea_ice_fields_domains`) |
| `classify.py` | classify, classify_cells, classify_mesh, koppen/biome legends | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `insolation.py` | daily/monthly/annual mean flux, tidal locked, orbit variants | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `albedo.py` | ice_weight, surface_albedo, effective_albedo, smooth, albedo_cells/mesh/grid | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `weather.py` | build_weather_model, build_weather_model_mesh | Детерминировано | in-memory (grid) | ADAPT | Зависимость vector_cli (CLI-адаптер); целевой — runtime weather contract C++ |
| `mesh.py` | Mesh/Cell/Edge, build_mesh, сферическая геометрия (icosahedron, refine, point-in-polygon) | Детерминировано | in-memory/меш | PORT | Симуляционные алгоритмы/геометрия |
| `polygons.py` | categorical_collection, banded_collection, mesh_regions_collection, node_grid; `_antimeridian_safe_pieces`; grid polygon writer функции | Детерминировано | GeoJSON/JSON | PORT | Геометрия (grid writer части — legacy-compat, смотр. ADAPT/SKIP) |
| `regions.py` | build_regions (mesh regions из кодов ячеек) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `terrain_flow.py` | terrain flow registry/impl | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |
| `point.py` | climate_at (точковые запросы) | Детерминировано | in-memory | PORT | Симуляционные алгоритмы |

### 5.3 I/O/export/cache/CLI

| Модуль | Суть | Детерминность | Форматы | Verdict | Обоснование |
|---|---|---|---|---|---|
| `state_export.py` | документ `planet.state/1`: layers static/initial/diagnostic/event/history; elevation_m (nodeGrid), masks, scalar слои; ice semantics (real block vs temperature proxy) | Детерминировано | JSON | ADAPT | I/O/export → C++ bake/runtime контракты; state JSON совместимость по owner-решениям |
| `field_export.py` | registry полей `planet.field/1` (temperature.annual, precipitation.*, moisture.*, wind.*, surface.*, ice.*, currents.*, …); unavailable semantics для vector | Детерминировано | JSON | ADAPT | I/O/export → C++ export-модуль |
| `overlays.py` | манифест `planet.overlays/1` (skeleton hillshade, coast, meridians, parallels; EXCLUDED: relief, plates, water, axis, spin); graticule writers | Детерминировано | JSON/GeoJSON | ADAPT | I/O/export → C++ export-модуль |
| `cache_store.py` | cache.pkl (climate preview / climate_full), report.json | — | pkl/JSON | SKIP | pkl; персистентность заменяется SHM/JSON |
| `cli.py` (planetgen) | CLI entry: vector default, generate/export_only, orbit-ice отчёты | Детерминировано | артефакты/maps | ADAPT | CLI plumbing (I/O) |

### 5.4 world-sim

| Модуль | Суть | Детерминность | Форматы | Verdict | Обоснование |
|---|---|---|---|---|---|
| `map_import.py` | planet.state/1 → L1/L2/L3; cell_grid_shape; node→cell elevation averaging (4 угла); terrain classes; components | Детерминировано | JSON (schema id) | ADAPT | I/O → C++ worldsim-модуль (chunk-grid + mod contract) |
| `plan_export.py` | чанковые планы `c<cx>_<cz>.json` + `world.json` (planet.map-plans/1); mod contract: elevation_m (float 16x16), ocean_mask/river_mask, surface_class/koppen/biome_id (int 16x16, default -1), sea_ice_fraction (flat → 16x16 или null) | Детерминировано | JSON | ADAPT | I/O/export → C++ worldsim-модуль |

### 5.5 SKIP (с причиной)

| Модуль | Причина SKIP |
|---|---|
| `cache_store.py` (pkl) | pkl; персистентность заменяется SHM/JSON (RFVSGMA2/SoA) |
| `field_viewer.py`, `graph_viz.py`, hillshade PNG writers (`write_hillshade_png`, pole hillshade), `capvector.py` | web/HTML/HTTP/скриншоты/ops/browser |
| Удалённые legacy-модули: `climate/pipeline.py`, `climate/mesh_pipeline.py`, `climate/artifacts.py`, `climate/currents_lines.py`, `tests/test_currents_lines.py` | Уже удалены (purge V4c-b2c1); не восстанавливать |
| Старый CLI plumbing: `--climate-mesh`, `mesh_mode`, reference-ветки `run_pipeline`/`mesh_pipeline` | Уже удалены/не используется (vector default) |
| Остальные world-sim модули (state, field_export, delta*, plugins, runtime, world_store, gplates_convert, plate_history, world_dsl) | Вне объёма W27 |



## 6. Детали PORT (контракты, которые фиксируются для C++)

1. **Sea-ice normalization (V4c-s1, S1)** — единственная нормализация annual в Stage 6b (`vector_pipeline.py`): annual отсутствует / неверной длины / non-finite / весь нулевой (`max(abs)<=1e-9`) → `sea_ice_result=None`, diag `fallback=no_sea_ice` (или `all_zero`), stage `sea_ice` присутствует. Валидный annual с ненулевым льдом → реальный dict (proxy=False). В hot сценарии (нет льда) потребители идут по температурному proxy (`climate["ice"]=None`).
2. **Строгая проекция в `vector_cli._proj1/_proj12`** — длина должна быть ровно `n_domains`; иначе компонент пропускается (без resize/truncation).
3. **Законы B4 (вариант C)**: равное деление массы на исходящие рёбра при out-degree > 1; `k <= 1` — literal Stage 4. B4 (Σ Ocean == |V|) выполняется безусловно для DAG с `allReachOcean`.
4. **Q3 (flow pin)**: если `direction == 0`, выводится из высот TIN (выше→ниже, tie — меньший vertex id) и пиннится в `ConnectFlow.direction`; явно заданное wins; `setFlowDirection(e, 0)` снимает пин.
5. **Q4 (Sparse/Full)**: Sparse по умолчанию хранит только exception-вершины (`erosionDelta != 0` или `kind != Regular`), `TIN_FACE` пуст, `tin_storage = 0`, runtime пересобирает через `TinRebuilder`; Full — полный TIN; `tin_vertex_total` всегда = исходное число вершин; знаменатель — `tin_vertex_total` (строго `nonzero * 10 < tinVertexTotal`).
6. **Q1**: `yaml_hash` = FNV-1a 64 over canonical merged MapConfig (`riftfall.noise_stack.canonical/2` + `param-canon/2`).
7. **Q2**: `FlowEdge.connect_id` — `uint64_t`; `medium_type` — `uint8_t`: 0 surface, 1 subterranean, 2 portal; surface edges `connect_id == 0`.
8. **structureSeed** (W22): явный сид структуры плит (sites/motions/baseElev/boundaries/convergence/маски), независимый от noise `generator_seed`; «same structure» проверяется на геометрии плит.
9. **W23 (warp границ)**: `PlateBoundary.polyline` = прообраз `warp^{-1}`(VoronoiEdge) в p-space (resample `max(boundarySamples,17)`, fixed-point inverse); query-модель `plateAt(p)=Voronoi(warp(p))`; convergence по warped-нормали.
10. **Polar caps (W26 spec)**: lon ∈ [0, 2π), lat ∈ [-π/2, π/2]; полилиния непрерывна на seam.
11. **Particle erosion (W25/W26)**: `particleCount` (uint32, 0 = no-op), `threadCount` (0 = hardware_concurrency, 1 = последовательный путь с побитовой совместимостью); детерминированный мультипоточный путь: фиксированные батчи по particle index (`batchSize = max(1, particleCount/(threadCount*4))`), батч-снапшот, per-particle delta буферы, редукция в порядке particle index/vertex; повторные прогоны bit-identical.

## 7. Детали ADAPT (I/O/export/cache/CLI → C++ SHM/bake/runtime контракты)

- Сохранение контрактов: `planet.wind/1` (wind-field.json), `planet.temperature/1` (72x37 compat, nearest-domain sampling), `planet.overlays/1`, `planet.layers/1`, `planet.state/1`, `planet.field/1`, `planet.topology-l1/1`, `planet.map-plan-l2/1`, `planet.projection-l3/1`, `planet.map-plans/1`, GeoJSON climate polygons / wind arrows / currents lines / climate points.
- Пояснения: `vector_cli` projection NOT-COMPARABLE (nearest-domain-centroid-to-grid) — это адаптерный контракт, не parity target.
- `state.latest.json` / pkl — не целевые персистентности; C++ персистентность — SHM (RFVSGMA2, 10 секций: PLATE, PLATE_BOUNDARY, TIN_VERTEX, TIN_FACE, FLOW_NODE, FLOW_EDGE, RIVER_REACH, POLYLINE_POINT, EROSION_POINT, NOISE_STACK_HASH; LE, magic, 24-байтный заголовок + таблица 10×24) + bake/runtime контракты; SoA-массивы.
- Mod plan contract (16x16): `elevation_m` float, `ocean_mask`/`river_mask` (truthy > 0.5), `surface_class`/`koppen`/`biome_id` int (default -1), `sea_ice_fraction` flat → 16x16 или null; `BLOCKS_PER_CELL = 16`; `_elev_cell_grid` усредняет 4 угла для node (ny+1,nx+1) → cell (ny,nx).
- Sea-ice в state/field: ice fields unavailable, если нет реального льда; при температурном proxy — `proxy=true`, доля из proxy.

## 8. Маппинг на существующие C++ модули и отсутствующие

Существующие (workdir `include/riftfall/sgm/`): `core` (cyl_coord, result, stage, types), `noise` (+`noise/plugins`: gabor, simplex, perlin, ridged_simplex, curl, value; yaml_subset, map_config_loader, plugin_params_adapter, seed_resolver, noise_hash), `plate` (plate_tectonics, cylinder_voronoi, plate_types), `tin` (in, in_adaptive, in_synthetic, flow_graph), `flow` (connect_flow, connect_graph), `river` (river_network, streamlines), `erosion` (thermal, stream_power, particle_erosion, sedimentation), `bake` (bake, shm_layout), `runtime` (chunk_gen, rbf), `pipeline` (h1). Плюс top-level sgm-заголовки: cli, http_server, json_codecs, observatory_ui, projection_router, projection, save_store, service_bootstrap, shm_vector_writer, topology.

Соответствия (кратко):
- noise stack / plugins / yaml_hash / structureSeed / warped boundaries / RFVSGMA2 → существующие `noise/*`, `plate/*`, `pipeline/h1.hpp`, `bake/shm_layout.hpp`.
- TIN / flow / river / erosion (thermal, stream power, particle, sedimentation) → существующие `tin/*`, `flow/*`, `river/*`, `erosion/*`.
- Stage 6b sea-ice, domain aggregation/ocean/moisture/wind/energy/transport, classify/insolation/albedo/sampling/solver/ebalance, state/field/overlay/cache, vector CLI projection, vector writers, world-sim map_import/plan_export → **отсутствующие**, предлагаемые пути:
  - `include/riftfall/sgm/climate/` — shared climate physics (solver, sampling, moisture, ebalance, wind, ocean, ice, classify, insolation, albedo, weather) + grid/mesh геометрия.
  - `include/riftfall/sgm/vector_regions/` — DomainGraph, relief_builder, boundary transport, domain aggregation/energy/wind/ocean/moisture/transport/climate domain-обёртки, sea-ice hook, spherical ops/dissolve/coverage, mesh_adapter.
  - `include/riftfall/sgm/export/` — vector writers (wind-field.json, temperature-annual.json, climate polygons GeoJSON, wind arrows, currents lines, overlays.json, layers.json), state_export/field_export JSON, vector CLI projection (nearest-domain sampling contracts).
  - `include/riftfall/sgm/worldsim/` — map_import (L1/L2/L3, cell_grid_shape, node→cell elevation averaging), plan_export (chunk plans, mod contract 16x16).
- Тесты: существующий набор (`tests/test_cyl_coord`, `test_sgm_noise_core`, `test_noise_plugins_builtin`, `test_noise_stack_compiler`, `test_noise_validator`, `test_noise_evaluator`, `test_noise_stack_fixtures`, `test_tin_flow`, `test_plate_voronoi`, `test_flow_connects`, `test_bake_shm`, `test_runtime`, `test_river_stream_power`, `test_thermal_particle_erosion`, `test_streamlines_sedimentation`, `test_adaptive_tin_h1`, `test_yaml_loader`, `test_full_pipeline` — 18 offline-сьюты) остаются; добавляются сьюты для climate/vector_regions/export/worldsim.

## 9. Owner-решения, которые нужно учесть (уже зафиксированы в errata; C++ обязаны их соблюдать)

Q1 (`yaml_hash` = FNV-1a 64), Q2 (`FlowEdge.connect_id` u64, `medium_type` u8: 0 surface, 1 subterranean, 2 portal; surface edges connect_id==0), Q3 (flow_direction из высот TIN, tie — меньший vertex id, затем pinned), Q4 (Sparse TIN по умолчанию), B4 (вариант C), structureSeed, W23 (warp^{-1}), polar caps (lon∈[0,2π), lat∈[-π/2,π/2], seam continuity), particle multithread (threadCount, batchSize, bit-identical), а также: vector climate ≠ mesh-equivalent (паритет не доказан; precip 773.8 vs 463.2 mm/yr ~40%, Köppen overlap 0.1565 < 0.70, 4 land-id mask mismatch); Python reference не портируется буквально.

## 10. Owner-вопросы (открытые)

1. Финальный статус b2c: retire legacy writers (`climate/artifacts.py`, `climate/currents_lines.py`) и legacy grid polygon writer path; подтвердить vector_writers как default.
2. Форматы экспорта: какой набор JSON/GeoJSON/SHM контрактов обязателен (wind-field.json, temperature-annual.json, climate polygons, currents lines, overlays, layers, state, field, mod plans).
3. Совместимость state/JSON (`planet.state/1`, `planet.field/1`, map plans) — подтверждение обязательного сохранения (без pkl/`state.latest.json`).
4. Физическая модель климата vs упрощённая: подтвердить, что vector (domain-based) — отдельная модель, не parity с mesh.
5. Real vector sea-ice end-to-end (domain_ocean V3b-5d hooks) — deferred; подтвердить wiring.
6. Monthly/flow-coupled ocean/ice (V06 M3).
7. T14 streamline seeding/seed-step parity для vector currents (vector_writers хранит seed-step metadata, но не реализует интеграцию).
8. Viewer/overlay contract (overlays/layers/currents).
9. Диагностика неверно-размерных elevation/ocean в map_import (D8).
10. test_climate_ocean.py — pre-existing численная tolerance failure (max|div| 1.12e-06 vs tol 4.3e-06) — решить отдельно.

## 11. Not covered

- Web/Playwright/ops/browser/screenshots/pkl/legacy grid/old CLI plumbing.
- Остальные world-sim модули (state, field_export, delta*, plugins, runtime, world_store, gplates_convert, plate_history, world_dsl).
- Manual tail: случайные VEC/V2 docs в архиве `Riftfall-Topology-Planet`.

## 12. Волны W28+

- **W28** — shared climate (solver, sampling, moisture, ebalance, wind, ocean, ice, classify, insolation, albedo, weather) + mesh/polygons/regions геометрия как C++ `include/riftfall/sgm/climate/`; базовые unit-тесты.
- **W29** — vector domain stage 1 (relief graph, boundary enrich, aggregation, energy, wind) + domain ocean/moisture/transport/climate (с sea-ice normalization по S1); C++ `include/riftfall/sgm/vector_regions/`.
- **W30** — vector CLI projection (nearest-domain contracts) + vector writers (wind-field, temperature-annual, climate polygons, wind arrows, currents lines, overlays, layers) → C++ `include/riftfall/sgm/export/`; текущий T14 (streamlines) явно не реализуем.
- **W31** — world-sim map_import/plan_export (cell_grid_shape, node→cell averaging, mod plan contract) → `include/riftfall/sgm/worldsim/`; state/field export JSON контракты.
- **W32** — сквозной e2e (vector pipeline stage order с sea-ice normalization + export + mod plans) и детерминизмные гейты (bit-identical повторы).

## 13. Зависимости и риски

- Vector путь зависит от shared climate модулей (solver, sampling, moisture, ebalance, wind, ocean, ice, classify, insolation, albedo, weather) — физический удаление их сломает default path (рекомендация V4c-a: вынести в neutral shared без изменения формул).
- `vector_cli` projection NOT-COMPARABLE: не является parity целем; контракт nearest-domain-centroid-to-grid фиксировать как адаптерный.
- Sea-ice: реальный vector sea-ice не wired (deferred); до wiring — proxy обязателен и метки `proxy=true` обязательны.
- `test_climate_ocean.py` — pre-existing failure (не блокер V4c, но красный тест в наборе).
- Устаревшие/неполные тесты (test_currents_lines с пустыми currents при малом прогоне) — ожидания нужно согласовать с контрактом (currents.lines может быть пустым FeatureCollection).
- Большой объём legacy тестов (mesh/pipeline/orbit-ice/integration) — при retire даст массовый красный CI без миграции.

## 14. Карта тестов

Существующие C++ тесты (18 offline-сьюты, counts в errata): test_cyl_coord, test_sgm_noise_core, test_noise_plugins_builtin, test_noise_stack_compiler, test_noise_validator, test_noise_evaluator, test_noise_stack_fixtures, test_tin_flow, test_plate_voronoi, test_flow_connects, test_bake_shm, test_runtime, test_river_stream_power, test_thermal_particle_erosion, test_streamlines_sedimentation, test_adaptive_tin_h1, test_yaml_loader, test_full_pipeline.

Исходные Python-тесты, покрывающие объём: `tools/planet-gen/tests/test_vector_pipeline.py`, `test_vector_writers.py`, `test_cli_vector_engine.py`, `test_sea_ice_normalization.py`, `test_vector_climate_export.py`, `test_vector_foundation.py`, `test_vector_domain_aggregation.py`, `test_vector_energy_transport.py`, `test_vector_wind_transport.py`, `test_vector_ocean_transport.py`, `test_vector_moisture_transport.py`, `test_vector_water_transport.py`, `test_vector_relief_builder.py`, `test_vector_transport_bridge.py`, `test_field_export.py`, `test_field_export_ice.py`, `test_field_export_vector_unavailable.py`, `test_state_export.py`, `test_state_export_ice.py`, `test_climate_polygons.py`, `test_climate_sampling.py`, `test_climate_ebalance.py`, `test_climate_weather_mesh.py`, `test_climate_ocean_mesh.py`, `test_climate_moisture_mesh.py`, `test_climate_wind_mesh.py`, `test_climate_classify_mesh.py`, `test_climate_insolation.py`, `test_climate_albedo.py`, `test_climate_albedo_ice.py`, `test_ice.py`, `test_sea_ice_normalization.py`; world-sim: `test_map_import_grid.py`, `test_map_l1_l3.py`, `test_plan_export_contract.py`, `test_real_climate_gen_to_sim_e2e.py`.

## 15. Итоговые счётчики

- PORT: 30 (vector_regions 15, shared climate 15)
- ADAPT: 12 (vector_regions 5, shared climate 1, I/O 4, world-sim 2)
- SKIP: 1 (`cache_store.py`, pickle) + уже удалённые legacy-модули (pipeline.py, mesh_pipeline.py, artifacts.py, currents_lines.py) и внеобъёмные компоненты.

Сводка по группам:

| Группа | Модулей | PORT | ADAPT | SKIP |
|---|---|---|---|---|
| vector_regions | 20 | 15 | 5 | 0 |
| shared climate | 16 | 15 | 1 | 0 |
| I/O/export/cache/CLI | 5 | 0 | 4 | 1 |
| world-sim | 2 | 0 | 2 | 0 |
| **Итого** | **43** | **30** | **12** | **1** |

(точные числа сверены по таблицам раздела 5; cache_store.py единственный SKIP среди присутствующих.)

## 16. Статус выполнения W27–W32 (реализовано в C++)

Волны W28–W32 закрыты в `work/Riftfall-SGM-clone` (ветка `agent/l1-l3-work`):
header-only C++20, std-only, offline; namespace `riftfall::sgm::{climate,vector_regions,exporters,worldsim}`.
Все 43 offline-сьюта (18 старых + 25 новых) проходят в WSL g++ 14.2
(`-std=c++20 -O1 -Wall -Wextra -Wpedantic -Werror`) и MSVC offline `ctest` (43/43 Passed).

Дополнение (второй проход W28): после первого закрытия волны в shared climate оставались
непортированные `mesh.py`/`regions.py`/`point.py`/`weather.py` и отсутствовал `surface.py`
(и orbit-варианты insolation). Они закрыты отдельными слотами на ротации бесплатных моделей
(`commandcode/beam-contributor:free`, `opencode/iceman-free`,
`opencode-go/iceman-contributor-free`; `synthetic/hf:openai/gpt-oss-120b` отказался,
`synthetic/hf:zai-org/GLM-4.7-Flash` дал брак по surface — переписан на beam).

### 16.1 Новые модули

| Каталог | Файлы |
|---|---|
| `include/riftfall/sgm/climate/` | `common.hpp` (lead inline, HYAI-DEL-01: `CellGraph`, `Vec3`, константы, `lonLatToXyz`/`haversineM`/`wrapLonDeg`), `ice.hpp`, `albedo.hpp`, `insolation.hpp`, `insolation_orbit.hpp`, `orbit.hpp`, `moisture.hpp`, `ebalance.hpp`, `solver.hpp`, `sampling.hpp`, `classify.hpp`, `terrain_flow.hpp`, `wind.hpp`, `ocean.hpp`, `polygons.hpp`, `surface.hpp`, `mesh.hpp`, `regions.hpp`, `point.hpp`, `weather.hpp` |
| `include/riftfall/sgm/vector_regions/` | `domain_graph.hpp`, `policy.hpp`, `spherical_ops.hpp`, `dissolve.hpp`, `coverage.hpp`, `mesh_adapter.hpp`, `hydro.hpp`, `relief_builder.hpp`, `transport.hpp`, `domain_aggregation.hpp`, `domain_energy.hpp`, `domain_wind.hpp`, `domain_ocean.hpp`, `domain_moisture.hpp`, `domain_transport.hpp`, `domain_climate.hpp`, `vector_export.hpp`, `vector_pipeline.hpp` |
| `include/riftfall/sgm/export/` | `sha256.hpp`, `vector_regions_schema.hpp`, `vector_cli.hpp`, `state_export.hpp`, `field_export.hpp`, `overlays.hpp`, `vector_writers.hpp` |
| `include/riftfall/sgm/worldsim/` | `json_lite.hpp` (std-only JSON parse/dump, порядок ключей сохраняется; переиспользуется export-слоем), `map_import.hpp`, `plan_export.hpp` |

### 16.2 Новые offline-сьюты и counts (WSL g++ 14.2)

| Сьют | cases | assertions |
|---|---|---|
| `test_climate_ice_albedo_insolation` | 21 | 3364 |
| `test_climate_moisture_ebalance` | 15 | 1755 |
| `test_climate_solver_sampling` | 7 | 1003 |
| `test_climate_classify` | 18 | 48 |
| `test_climate_wind` | 6 | 62 |
| `test_climate_ocean` | 7 | 199 |
| `test_climate_surface` | 26 | 163 |
| `test_climate_mesh` | 11 | 31835 |
| `test_climate_regions` | 17 | 342 |
| `test_climate_point` | 7 | 57 |
| `test_climate_weather` | 18 | 134 |
| `test_climate_insolation_orbit` | 11 | 320 |
| `test_climate_headers_tu` | 1 | 6 |
| `test_vector_domain_graph_geometry` | 12 | 366 |
| `test_vector_relief_aggregation` | 18 | 1220 |
| `test_vector_transport_energy` | 22 | 1040 |
| `test_vector_wind_transport` | 9 | 113 |
| `test_vector_ocean_transport` | 18 | 386 |
| `test_vector_transport_moisture` | 16 | 116 |
| `test_vector_climate_export` | 24 | 143 |
| `test_export_vector_cli` | 11 | 159 |
| `test_export_state_field` | 21 | 457 |
| `test_export_vector_writers` | 8 | 57 |
| `test_worldsim_map_import_plan_export` | 12 | 83 |
| `test_vector_pipeline` | 5 | 117 |

### 16.3 Решения и упрощения [G] (перенос V4c → C++)

1. **`climate/mesh.py`** (icosahedral mesh, 2054 строки) портирован в `climate/mesh.hpp`
   (`W28m`): `Cell`/`Edge`/`Mesh`, `buildMesh` (40962 cells / 122880 edges, golden первой
   ячейки совпадает с Python), `validate()`, `cellIndex`/`nearestCenterIndex`,
   `pointInRingXyz`, JSON `saveMesh/loadMesh/saveFields/loadFields`, `Mesh::toCellGraph()`
   для `vector_regions/mesh_adapter.hpp`. Legacy grid/mesh writers остаются вне объёма.
2. **`weather.py`** портирован в `climate/weather.hpp` (`W28w`, усилен `W28w2`):
   `WeatherModel` (`from_stages`/`sample`/`sample_mesh`), `build_weather_model[_mesh]`,
   `weather_fields_mesh`, `classify_monsoon[_cells]`, `mesh_cache_grid`/`mesh_artifacts_grid`,
   `project_mesh_field_to_grid`, `cache_climate_fields_mesh`/`weather_model_from_cache`
   (RNG из `planetgen/rng.py`; cache — `worldsim::JsonValue` вместо pickle). Численно
   сверено с Python — расхождений нет. `vector_cli` по-прежнему отдаёт минимальный
   placeholder `weather_model` (CLI-адаптер, цель — runtime-контракт).
3. **`state_export.build_geology_scaffold`** (plates/faults/basins/resources) не портируется
   в W30b1 ([G], вне climate/vector-объёма); state JSON содержит climate-срез
   (`planet.state/1`: meta/grid/layers/climate/provenance), ice semantics real vs proxy
   сохранены буквально.
4. **Сферическая геометрия** (`spherical_ops`/`dissolve`/`relief_builder`) — собственная
   сферическая реализация (great-circle/сферические площади/центроиды) вместо Python
   `spherely`; golden-числа Python (area/centroid/shared_length до 1e-9) не воспроизводятся
   бит-в-бит. Тесты проверяют инварианты (validate().ok, сумма площадей = 4πR², симметрия
   соседей, representative_xyz нормирован, отсутствие seam-jump) и golden, пересчитанные от
   C++-геометрии (допуск 1e-1 для значений, полученных из сферических координат).
5. **`vector_regions_schema`/`vector_cli`/`vector_export`** — группировка/слияние достаточны
   для контракта GeoJSON; строгая проекция sea-ice (`_proj1`/`_proj12`: только точная длина,
   без resize/truncation) и S1-нормализация (`no_sea_ice`/`all_zero`, `max|annual| <= 1e-9`)
   сохранены буквально.
6. **`json_lite`** (worldsim): std-only JSON; числа хранятся как `double`, порядок ключей
   сохраняется; cache key — raw composite (не SHA-256); `std::round` half-away-from-zero;
   sha256 для producer.inputsDigest/block bytes реализован в `export/sha256.hpp`.
7. **`overlays`/`vector_writers`** — graticule (`maps/graticule/{meridians,parallels}.geojson`)
   генерируется из реестра (шаг/цвет #9fb3c8); skeleton hillshade/coast файлы создаёт
   вызывающий (контракт Python); `currents.lines` присутствует даже при 0 features;
   `wind-field.json` — `planet.wind/1` с `grid.type="vector-domains"`.
8. **W32 e2e** — `runPipelineVector` повторяет порядок стадий Python (`STAGE_MAP`):
   aggregation → energy → energy_transport → wind → ocean → sea_ice → moisture →
   water_transport → classify → export; sea-ice S1 нормализация встроена; детерминизм
   bit-identical между двумя прогонами проверен тестом; точные численные значения
   отличаются от Python из-за сферической геометрии [G] (см. п.4) — сравниваются
   n_domains/структура/диапазоны.
9. **T14 streamlines для vector currents** не реализуется (как зафиксировано в §11).
10. **ODR-унификация** (W32, интегральная сборка): `climate/classify.hpp` —
    `DEFAULT_BELTS` → `kClassifyDefaultBelts`; в `vector_regions` оставлены канонические
    `divergence`/`antisymmetryCheck`/`antisymmetry_check`/`fluxResidualSum`/`conductance`
    (guarded aliases), доменные варианты переименованы (`transport*`, `energy*`,
    `wind*`, `ocean*`, `waterMassBalance`).
11. **MSVC-совместимость** (lead-регрессия): `M_PI` guard в `test_climate_classify.cpp`;
    идентификаторы `near`/`far` переименованы (`approx`, `far_piece`, `near_vals`) в новых
    тестах (конфликт с макросами `windef.h`); `ifstream::close()` перед
    `remove`/`remove_all` в Windows-тестах; tie-aware проверка `landform_class` при
    центроиде ровно на границе ячейки (libm ulp GCC vs MSVC).
12. **Второй проход W28 (закрытые хвосты shared climate)**:
    - `climate/surface.hpp` (`W28s`): coast distance (Dijkstra 2D/edges/mesh),
      seasonality fraction/amplitude, monthly temperatures, surface corrections (grid/
      cells/mesh/monthly).
    - `climate/regions.hpp` (`W28r`): `buildRegions`/`mergeRegions`, `regionLabels`,
      polygon merge, `min_cells`, `toJson`; `climate/point.hpp` (`W28p`): `loadPoints`,
      `climateAt` (grid + mesh `cell_index`/nearest-center), banker's rounding,
      `formatAnswer`.
    - `climate/orbit.hpp` + `climate/insolation_orbit.hpp` (`W28o`): `OrbitConfig`,
      kepler, `monthBoundariesDays`/`monthWeights`, `monthlyMeanFlux`,
      `monthly/annualFluxCellsOrbit`, `insolationCellsOrbit`, `insolationMeshOrbit`.
    - `test_climate_headers_tu.cpp`: single-TU guard — все climate-заголовки компилируются
      вместе (ODR-константы: `surface.hpp` `SURFACE_MONTH*`; `weather.hpp`
      `WEATHER_YEAR_S`/`WEATHER_EARTH_RADIUS_M`/`WEATHER_RHO_AIR`/`WEATHER_MESH_MONTHS`;
      прочие модули держат константы в nested-namespace `::insolation`/`::orbit`/`::ocean`).
13. **Не портировано/отложено (осознанно, [G])**:
    - `polygons.py`: `mesh_regions_collection`, `mesh_points_doc`, `write_climate_points_mesh`,
      `_mesh_points_grid_doc` (legacy mesh-export путь, не покрыт Python-тестами) и
      grid-writers `write_climate_polygons`/`write_climate_points` (legacy-compat,
      заменены `export/vector_writers` + `overlays`).
    - `ocean.py`: grid/FFT-ветка `ocean_circulation` (+ `stress_vorticity`,
      `thermohaline_current`, `advect_temperature`) не портирована — C++ `ocean.hpp`
      реализует mesh-путь (`oceanCirculationCells/Mesh`) и чистые формулы (см. [G] в шапке).
    - `solver.clear_cache` (внутренний кэш Python), `terrain_flow.default_registry`
      (свёрнут в `defaultTerrainFlowPlugins`), `planetgen/cli.py` (CLI-plumbing заменён
      runtime-контрактами), `climate/weather.py` cache-pkl (заменён JsonValue).
    - real vector sea-ice wiring (deferred), T14 streamlines, `cache_store.py` (pkl, SKIP),
      просмотрщики/PNG/веб.

## 17. Статус W33: картографический слой planetgen (`gen/`) и C++-генератор

Волна W33 закрывает перенос самого генератора V4c (эталон
`repos/Riftfall-SGM-clone/tools/planet-gen/planetgen`, ревизия 2026-12-25) в
header-only C++20, std-only, offline; namespace `riftfall::sgm::gen`, каталог
`include/riftfall/sgm/gen/`. Растр (PNG) не портировался по решению владельца:
генератор пишет SVG/GeoJSON/JSON. Прежняя запись в §16.3 п.13 про
`planetgen/cli.py` («заменён runtime-контрактами») снята: `generate()` портирован
(`W33run`).

### 17.1 Модули `include/riftfall/sgm/gen/`

| Группа | Файлы |
|---|---|
| Базис | `rng.hpp`, `params.hpp`, `torus.hpp`, `vector.hpp` |
| Плиты/рельеф | `plates.hpp`, `landforms.hpp`, `landforms_schema.hpp`, `landforms_core.hpp`, `landforms_forms.hpp`, `hydro.hpp`, `isobands.hpp`, `bands.hpp` |
| Пайплайн/поле | `field.hpp`, `artifacts.hpp`, `generate.hpp`, `preset.hpp` |
| Карты/экспорт | `svgout.hpp`, `geojson.hpp`, `palette.hpp`, `hillshade.hpp`, `capvector.hpp`, `velocity.hpp`, `spin.hpp`, `maps.hpp` |
| Отчёт | `report.hpp` |

Исполняемый файл: `tools/gen_main.cpp` → цель CMake `riftfall_sgm_gen`
(offline-блок `RIFTFALL_BUILD_NOISE_OFFLINE`). CLI:
`--seed --out --grid NX NY --rng --export-fields --field-format --plates
--land-fraction --band-step --set NAME=VALUE --dump-params`.

### 17.2 Offline-сьюты W33

| Сьют | cases | assertions |
|---|---|---|
| `test_gen_torus_vector` | 17 | 142 |
| `test_gen_params_rng` | 12 | 43 |
| `test_gen_landforms` | 8 | 268 |
| `test_gen_geojson_relief` | 8 | 173 |
| `test_gen_hydro` | 13 | 1090 |
| `test_gen_plates_svg` | 9 | 3654 |
| `test_gen_hillshade` | 10 | 181 |
| `test_gen_velocity` | 6 | 128 |
| `test_gen_capvector` | 8 | 36 |
| `test_gen_maps` | 10 | 49 |
| `test_gen_field` | 10 | 669 |
| `test_gen_report` | 13 | 104 |
| `test_gen_artifacts` | 3 | 75 |
| `test_gen_generate` | 3 | 576 |
| `test_gen_preset` | 4 | 51 |

### 17.3 Решения и упрощения [G] (W33)

1. **PNG/растр** (`write_png`, `plate_png`, hillshade PNG, pole caps PNG,
   `write_cap_relief`, preview) — не портированы (решение владельца: только
   SVG/GeoJSON/JSON). PNG-блоки отчёта (`hillshade`/`poleHillshade`/`poleCoast`)
   отсутствуют; `hillshadeVector`, `poleRelief.vectors` (GeoJSON-векторы) есть.
2. **`progress`/`checkpoint`/`cache_store.pkl`** — no-op; `report.json` без
   wall-clock `seconds`, детерминизм байт-в-байт между прогонами.
3. **`phenomenon_plugins`** (python-импорт) — отключены:
   `provenance.phenomenonPlugins=[]`, `phenomenonResults=[]`,
   `report.phenomenonPlugins=[]`.
4. **`field_export`**: поля, недоступные в vector-контексте (декомпозиция осадков,
   `moisture.rh/qsat/wsat/es`, `wind.psi/geopotential/tAnomaly`,`currents.psi/zetaTau`,
   часть ice/surface), честно попадают в `fieldsSkipped`/`fieldsSkippedReasons`
   (`unavailable in current context`), а не фабрикуются нулями. Векторные поля
   (28 при `annual`) пишутся в `maps/fields/*.json` с sha256.
5. **`geojson.hpp`**: числа форматируются как Python (`py_round_dec` —
   `snprintf`+`strtod`, `_json_number` — `std::to_chars` shortest round-trip);
   plates/plate-poles/relief/coast/water GeoJSON совпадают с Python golden
   байт-в-байт; hillshade-вектор отличается на 3 байта в одном tie-значении
   координат (ulp-libm).
6. **`climatePipeline`**: диагностика упрощена (`engine`, `projection`,
   `nDomains`, `nEdges`); структура Python `diagnostics` не дублируется [G].
7. **`inputsDigest`** считается по C++ `canonical_json` (int/float в `JsonValue`
   не различаются) — стабилен в C++, может побайтово отличаться от Python.
8. **MSVC-совместимость** (lead-регрессия): идентификаторы `near`/`nearby`
   переименованы (legacy-ключевое слово MSVC), `Polygon` квалифицирован /
   алиасирован (конфликт с `wingdi.h`), `-rot` заменён на `0u - rot` (C4146),
   `normalizeOutDir` в тесте учитывает JSON-экранированные Windows-пути.

### 17.4 Верификация

- WORKSTATION VM (Windows): MSVC 19.51.36257 (VS 18 BuildTools), offline CMake/Ninja
  (`E:\Sessions\service_sim_topology\work\Riftfall-SGM-clone-build-offline`,
  `-DRIFTFALL_BUILD_STAGE1=OFF -DRIFTFALL_BUILD_NOISE_OFFLINE=ON`): сборка всех целей,
  включая `riftfall_sgm_gen.exe`, успешна; `ctest` — **58/58 Passed** (21.73 с).
- E2E прогон `riftfall_sgm_gen --seed 0x5eed --out ... --grid 144 72 --plates 12
  --land-fraction 0.3 --band-step 1000 --export-fields annual`: 21.7 с, записаны
  `maps/*.svg` (tectonics/relief/water), `maps/*.geojson` (plates, plate-poles,
  relief, coast, water, relief-hillshade, pole-*, velocity-arrows, currents-lines,
  climate/*), `maps/spin.json`, `velocity-field.json`, `wind-field.json`,
  `overlays.json`, `layers.json`, `graticule/*`, `state.t000000.json`,
  `state.latest.json`, `budget-report.json`, `maps/fields/*.json` (28 полей),
  `run-manifest.json`, `report.json`.

### 17.5 Тестовый пресет `stress-large` и baseline

Для отслеживания изменений генератора сохранён тестовый пресет:

- `tests/data/planetgen/stress-large.json` (schema `planet.preset/1`):
  grid `240×120`, `plates_min=96`, `plates_max=140`, `plate_points 5..60`,
  `plate_area_spread 0.02..50` (requested), фактический разброс через
  `plate_radius_min_deg=2`, `plate_radius_max_deg=26`, `plate_radius_weight=4`,
  `land_fraction=0.35`, `band_step_m=1000`, seed `0x5eed`, `exportFields=annual`.
- `tests/data/planetgen/stress-large.baseline.json` — снимок метрик первого
  прогона (schema `planet.baseline/1`): `plateCount=113`,
  `plateAreaSpread.achievedRatio=2911.821`, `landFraction=0.3518`,
  `relief` 20 bands / 558 polygons, `water` 78 lakes / 216 rivers,
  `hillshadeVector` 12 levels / 154155 bytes, `climateVector` 5 domains /
  10 edges, `fieldsCount=28`, `fieldsDigest`, `inputsDigest`, `testParams`.
- `include/riftfall/sgm/gen/preset.hpp` + `tests/test_gen_preset.cpp`:
  загрузчик пресетов (`load_preset`/`parse_preset`/`apply_preset_document`,
  конвертация scalar → `set_field`); CLI `riftfall_sgm_gen --preset FILE.json`
  (последующие флаги CLI переопределяют пресет).
- `tools/compare_gen_report.py <out_dir> [--update]`: извлекает метрики из
  `report.json`/`run-manifest.json`, сравнивает с baseline (exit 1 при
  расхождениях) или обновляет baseline (`--update`).

Запуск и проверка:

```powershell
& Q:\Temp\riftfall-build-offline\riftfall_sgm_gen.exe `
  --preset tests\data\planetgen\stress-large.json `
  --out Q:\Temp\gen_stress_large
python tools\compare_gen_report.py Q:\Temp\gen_stress_large
```

Фактический прогон `stress-large` в WORKSTATION VM (240×120, 113 плит, spread 2911.8×):
**358.8 с** (MSVC 19.51 Release), результат —
`E:\Sessions\service_sim_topology\work\gen_stress_large` (все SVG/GeoJSON/JSON +
28 field-документов, 20 честно skipped); `compare_gen_report.py` — **OK** (метрики
совпадают с baseline). Замечание по
производительности: `runPipelineVector` на сеточном `field_nested` масштабируется
сверхлинейно по числу ячеек — 144×72 ~20 с, 240×120 ~7.5 мин; прогон 360×180 был
остановлен после >20 мин без результата (кандидат на оптимизацию flood-fill /
relief graph в vector-пайплайне).
