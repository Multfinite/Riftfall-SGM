---
id: plans.world-split-gen-sim
title: "����: ���������� ��������� ���� � ��������� ���� (2 ����������� ������)"
type: plan
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-09"
question: "��� ����������� ��������� ��������� ������� � ���-��������� ���� ������������� ���������"
reader: "��������, ������������, ������������ planet-gen/world-sim"
source: "���������� ��������� 2026-12-09; docs/climate-spec7-plan.md; tools/planet-gen/planetgen/plugins.py; tools/planet-gen/planetgen/pipeline.py"
---

# ����������: ��������� ���� vs ��������� ����

## ������� ��������������� (������)

| ������ | ������ | ���� | ����� | ����� |
| --- | --- | --- | --- | --- |
| **GEN-0 ��������� ����** | ����� ��� ��� � ������ ������? | seed + PlanetParams + inputs | `planet.state/1` ������ `t=0` (static + initial + diagnostic) + manifest/report/export | ���� �������, ��� �������� |
| **SIM-0 ��������� ����** | ��� ����� �� ��������� ����? | `planet.state/1` (`t`) + `dt` + ��������� ��������� + �������/������� ������� | `planet.state/1` (`t+dt`) + fluxes/events/budget report + snapshot/export | ��� `t -> t+dt` |

�������������:
- GEN-0 **��** ������� �� ���� ����������; ��������� � ����������� state `t=0`.
- SIM-0 **��** ������� �� ����������; ����� ���������� � fixture/������������ `t=0`.
- ����� ���� ������ **��������� + plugin ABI/registry spec** (C0). ����� C0 ������ ���� �����������.


## Уточнение владельца (2026-12-09): рельеф обязателен в потоках/переносах

- Ветер/потоки атмосферы и иные переносы обязаны учитывать рельеф: горы, высокогорье, холмы, впадины/котловины, хребты, склоны.
- Формы рельефа оформляются как отдельные сущности/плагины домена topography/lithosphere (регистрация как у всех явлений), а не hardcode-ветвления в расчётах.
- Для каждой сущности: параметры + контракт влияния (drag/blocking/deflection/channeling/roughness/orographic effects) + диагностика.
- Применение: GEN (ветер/осадки/климат) и SIM (плагины ветра/переноса), общий контракт через registry.

## C0 � ����������� ���� (��������, �� ������������ ����������)

| ID | ������ | �������� | ��������� | ����������� |
| --- | --- | --- | --- | --- |
| C0.1 | �������� `planet.state/1` (static/initial/diagnostic, grid, units, masks, dt, versioning) | `docs/contracts/planet-state-contract.md` | A1, B1 | �� |
| C0.2 | �������� ��������� ������� ������� (registry, lifecycle, hooks, provenance, overrides) | `docs/contracts/phenomenon-plugin-system.md` | A8, B2 | �� |
| C0.3 | �������� ��������/������/������ (energy/water/mass/ice) | `docs/contracts/world-sim-budgets.md` | A9, B9 | �� |
| C0.4 | ������ ���������/�������� (`tools/world-sim`, shared contracts) | �������� + README | B1 | ����� C0.1-3 |

������� C0 (�����������): ���������� (C0.1/4) + ����������� ��������� (C0.2) + QA/�������� (C0.3).

## ������������ ����������: ��������� ������� ������� (��� �����)

���� � ������������ ������� `tools/planet-gen/planetgen/plugins.py` (`NAME`, `PARAMETERS`, `activate`, `apply`, ���. `modify_isolines`, �������� Python/native, overrides `plugin.<name>.<key>=value`, ����������������� ������� �� �����, ������ ������� �� ������ ������).

���������� ��� ��������� � ���������:

### API ������� (�������/�������)

```python
NAME = "clouds"
VERSION = "0.1.0"
SPHERE = "atmosphere"                 # atmosphere|hydrosphere|cryosphere|surface|lithosphere|biosphere|energy|observability
PHASES = {"generation_initial", "simulation_tick"}
DEPENDS_ON = ["solar_insolation"]     # ids ��������/�����������
PROVIDES = ["cloud_fraction", "precipitation_modifier"]
PARAMETERS = {...}

def activate(ctx) -> bool: ...        # ������� ������������
def init_state(ctx) -> None: ...       # ��������� t=0 (���.)
def step(ctx) -> None: ...             # ��� ��������� (���.)
def diagnostics(ctx) -> dict: ...      # �������/�������/�������� (���.)
```

���������� registry:
- ����-����������� (Python + ���. native C ABI v2), ����� �����������, enable/disable;
- ����������������� �������: topological sort �� `DEPENDS_ON`, tie-break �� `id`;
- overrides �� CLI/config: `plugin.<id>.<key>=value` (���������� � ������� ��������);
- provenance: id/version/sphere/phase/params hash/�����/������/diagnostics/�����;
- �������� ������: ������� ������� ���������� � �������� � report; �������� `fail|skip|quarantine` ������� �������� (default ��� generation � skip � ������� � report, ��� simulation � fail-fast � debug, skip � tolerant-������).
- ��������� ������: ������ ��������� `reads`/`writes` ���� state; registry ��������� ��������� ������.

### ����� � ������� ��������

| ����� | ������� �������/�������� | ���� |
| --- | --- | --- |
| `atmosphere` | `clouds`, `thunderstorms`, `toxic_rain`, `acid_rain`, `storms`, `cyclones`, `anticyclones`, `aerosols_radiation` | init + tick |
| `surface` | `land_surface`, `rock_weathering`, `soil_bucket`, `snow_cover`, `ice_cover`, `albedo_surface` | init + tick |
| `hydrosphere` | `rivers`, `lakes`, `groundwater`, `runoff`, `ocean_mixed_layer`, `hydrothermal_vents` | init + tick |
| `cryosphere` | `sea_ice`, `snowpack`, `glacier_mass_balance` (���. �����) | init + tick |
| `energy` | `solar_insolation`, `geothermal_flux`, `volcanic_heat`, `volcanic_aerosols` | provider/init/tick |
| `biosphere` | `vegetation_cover` (����������), `biome_feedback`, `population_service_adapter` (������� ������ ���������) | init + tick |
| `lithosphere` | `volcanism`, `tectonic_uplift` (������ generation/slow tick) | init / slow tick |

������� ��������: **����������� ������� ������� ������**. ������ ���� ������ �������-������ � ���������� (pull/population state, push impacts/constraints), �������/���/����������.

## Задача A (GEN-0) — Генерация мира / начальные условия

**Цель:** построить физически согласованный стартовый `planet.state/1` (`t=0`) для симулятора.  
**Кодовая зона:** `tools/planet-gen/` (основная), `docs/contracts/`, `docs/specs/`, тесты.  
**Не делает:** эволюцию по тикам, runtime очереди событий симуляции, внешние популяции.

### Декомпозиция A

| ID | Трек | Что сделать | Артефакты | Зависимости | Параллель |
| --- | --- | --- | --- | --- | --- |
| A1 | State контракт/экспорт | Разделить поля на `static/initial/diagnostic`; собрать `state/t0` builder; расширить `run-manifest`/export/state snapshot; валидатор схемы | `planetgen/state/*`, `cli.py`, manifest/state json | C0.1 | старт |
| A2 | Криосфера init | Начальные `snow_water_equivalent`, `sea_ice_fraction`, `sea_ice_thickness`, `land_ice_mask` (минимум) из T/precip/ocean mask | плагин(ы) + поля + тесты | A1,A8 | да |
| A3 | Гидросфера init | `soil_moisture`, `groundwater_storage` proxy, `lake_storage_level`, `river_discharge_initial`, runoff routing hooks | плагин(ы) + поля + тесты | A1,A8 | да |
| A4 | Океан init | `sst/mixed_layer_temp`, `mixed_layer_depth`, `salinity_state`, freshwater hooks (E-P, runoff, ice) | плагин(ы) + поля + тесты | A1,A8 | да |
| A5 | Атмосфера init | `precipitable_water_state`, `cloud_fraction_low/high` или единое cloud state, radiation diagnostics | плагин(ы) + поля + тесты | A1,A8 | да |
| A6 | Поверхность/биосфера init | `surface_class`, `vegetation_cover`, albedo params; адаптер `population_service_adapter` (контракт/stub, no ownership) | плагин(ы) + boundary contract | A1,A8 | да |
| A7 | Энергия providers | `solar_insolation`, `geothermal_flux`, `volcanic_heat/aerosols` как provider plugins (initial fields/forcings) | плагин(ы) + registry metadata | A1,A8 | да |
| A8 | Plugin runtime generation | Обобщить текущий `plugins.py` в явленческий registry/hooks; адаптер для существующих relief plugins; provenance/overrides/enable-disable | `planetgen/plugins/*` или `plugins_runtime.py` + compat | C0.2 | старт |
| A9 | Бюджеты/интеграция/QA | Budget report `t=0` (energy/water/mass), smoke `generate --export-fields full`, детерминизм, contract tests | тесты + отчёт | A2-A7 | финал |

### Команда A (максимальная параллельность)

- A-Lead (интегратор): только C0->A1/A8 склейка, общие контракты/CLI.
- A-Platform: A8 (plugin registry/runtime/compat).
- A-State: A1 (state schema/builder/export/manifest).
- A-Cryo: A2.
- A-Hydro: A3.
- A-Ocean: A4.
- A-Atmos: A5.
- A-BioSurface: A6.
- A-Energy: A7.
- A-QA: A9 (параллельно пишет тесты на контракты, финальная интеграция).

Максимум одновременно после A1/A8: **6 исполнителей по сферам + QA**.

## Задача B (SIM-0) — Симуляция мира / тик `t -> t+dt`

**Цель:** детерминированно эволюционировать `planet.state/1` по тикaм с бюджетами и плагинами явлений.  
**Кодовая зона:** `tools/world-sim/` (новый), `docs/contracts/`, тесты, опц. bridge в `tools/planet-gen` только для чтения state.  
**Не делает:** генерацию начального мира с нуля (только импорт `t=0`).

### Декомпозиция B

| ID | Трек | Что сделать | Артефакты | Зависимости | Параллель |
| --- | --- | --- | --- | --- | --- |
| B1 | Sim runtime | loader `t=0`, tick loop, `dt`, scheduler фаз, RNG, checkpoint/resume, snapshots/export | `worldsim/runtime/*`, CLI | C0.1,C0.4 | старт |
| B2 | Plugin runtime sim | registry/hooks для `simulation_tick`, topo-order, enable/disable, overrides, event bus, provenance | `worldsim/plugins/*` | C0.2 | старт |
| B3 | Энергия | radiation budget + land/ocean heat inertia (mixed layer), solar/geothermal/volcanic forcings | energy plugins + tests | B1,B2 | да |
| B4 | Атмосфера | влагозапас/облака/осадки/ветер-перенос параметризация; плагины storms/cyclones/anticyclones/thunderstorms/acid_rain | atmosphere plugins + tests | B1,B2 | да |
| B5 | Криосфера/поверхность | snow/sea-ice accumulation-melt, albedo feedback, ice/water/soil/rock surface state | cryo/surface plugins + tests | B1,B2 | да |
| B6 | Гидросфера суши | soil bucket, infiltration, ET, runoff, river discharge, lake/groundwater update, vents hook | hydro plugins + tests | B1,B2 | да |
| B7 | Океан | mixed-layer heat update, E-P-runoff-ice freshwater/salinity, currents proxy update, sea-ice coupling hooks | ocean plugins + tests | B1,B2 | да |
| B8 | Биосфера boundary | vegetation response (простая внутр.), `population_service_adapter` (pull/push, timeout/cache/fallback), без владения популяциями | biosphere adapter + tests | B1,B2 | да |
| B9 | Бюджеты/наблюдаемость/QA | budget/conservation checks per tick, drift alerts, progress/graph-viz bridge, golden/regression tests | QA + reports | B3-B8 | финал |

### Команда B (максимальная параллельность)

- B-Lead (интегратор): B1 стыковка, контракт state, release.
- B-Platform: B2 (plugin runtime/event bus/provenance).
- B-Energy: B3.
- B-Atmos: B4.
- B-CryoSurface: B5.
- B-Hydro: B6.
- B-Ocean: B7.
- B-BioBoundary: B8 (внешний сервис популяций).
- B-QA/Obs: B9 (progress, budgets, регрессия).

Максимум одновременно после B1/B2: **6 исполнителей по сферам + QA**.

## Матрица параллельности (кто кого не ждёт)

- Параллельно целиком: **A и B** после C0.
- Внутри A параллельно: A2-A7 (после A1+A8).
- Внутри B параллельно: B3-B8 (после B1+B2).
- Последовательно только: C0 -> (A1,A8,B1,B2) -> сферные треки -> (A9,B9) -> E2E.

## E2E-приёмка (общая)

1. GEN-0 выдаёт валидный `planet.state/1` (`t=0`) + `run-manifest` + budget report.
2. SIM-0 загружает `t=0` без доступа к генератору и делает N тиков.
3. На каждом тике: нет NaN/Inf, бюджеты в допуске, provenance плагинов записан.
4. Биосфера-популяции работает через адаптер (mock service в тестах), деградация безопасна.
5. Export/graph-viz показывает прогресс и для генерации, и для симуляции.
