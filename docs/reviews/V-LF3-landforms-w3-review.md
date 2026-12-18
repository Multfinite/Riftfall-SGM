---
id: reviews.v-lf3-landforms-w3
title: "V-LF3 review - W-LF3 terrain-flow registry/config (wave 3)"
type: review
status: final
authority: review
visibility: internal
version: "1.0.0"
updated: "2026-12-18"
reviewer: "reviewer-lf3 (HYAI/Reviewer/Executor)"
model: "opencode-go/iceman-contributor-free"
task: "task_mxt9worm_002o_eyruxj (V-LF3)"
source: "working tree (W-LF3, uncommitted): planetgen/climate/terrain_flow.py, planetgen/climate/wind.py, planetgen/field.py, planetgen/params.py, plugins/plateau.py, plugins/volcano.py, planetgen/landforms/*, tests/test_terrain_wind_registry.py (+ regressions test_terrain_wind.py, test_landforms.py, test_landforms_classifier.py)"
---

# V-LF3 — ревью W-LF3 (terrain-flow registry/config, wave 3)

## Вердикт

**`принято`** (блокирующих дефектов не найдено; 2 minor замечания, 1 заметка по унификации).

Реализация закрывает заявленный объём W-LF3: реестр terrain-flow плагинов с фиксированным порядком, конфиг с дефолтами/валидацией/`from_params`, привязка 5 плагинов к `landform_class` (опционально, backward compatible), поля `terrain_*` в `PlanetParams` (+ `to_dict` + `validate`), hook в `wind.apply_terrain_flow`/`thermal_wind`, тест T-LF-06 и регрессии проходят. Default-поведение сохранено, детерминизм подтверждён, тектоники в изменённом контуре нет.

## Проверено (факты / свидетельства)

- Рабочее дерево (факт): изменены `tools/planet-gen/planetgen/climate/terrain_flow.py`, `climate/wind.py`, `planetgen/field.py`, `planetgen/params.py`, `plugins/plateau.py`, `plugins/volcano.py`; untracked `planetgen/landforms/*`, `tests/test_landforms.py`, `tests/test_landforms_classifier.py`, `tests/test_terrain_wind_registry.py`.
- Тесты выполнены (локально, `python <test>` из `tools/planet-gen`):
  - `tests/test_terrain_wind_registry.py` (T-LF-06) — **OK** (`Итог: все ок`, 35 проверок).
  - `tests/test_terrain_wind.py` — **OK** (регрессия, 5 проверок, прежний контракт mountain/depression).
  - `tests/test_landforms.py` — **OK** (18 проверок, T-LF-01..04,08 + LF-F1W1).
  - `tests/test_landforms_classifier.py` — **OK** (8 проверок, T-LF-05).
- Grep по `climate/terrain_flow.py`, `climate/wind.py`: упоминаний `tecton`/`plate_`/`lithosphere` нет.

## Соответствие заявленному объёму

| Требование | Статус | Основание |
|---|---|---|
| Terrain-flow registry/config | PASS | `TerrainFlowRegistry` (register/get/ids/build, защита от дубля id и от отсутствия `from_config`) + `default_registry()` с фиксированным порядком 5 плагинов (`terrain_flow.py:365-431`). `TerrainFlowConfig` frozen dataclass, дефолты = прежние константы, валидация, `from_params` (dict/объект, fallback на дефолт), `to_dict` (`terrain_flow.py:116-208`). |
| Привязка 5 плагинов к `landform_class` (backward compatible None) | PASS | 5 плагинов: `MountainBarrier`, `HillSlopeDrag`, `DepressionBasinChanneling`, `LowLevelBlocking`, `OrographicGravityWaveDrag`; у каждого `landform_classes` и `landform_class_gate(...)`. При `landform_class is None` gate возвращает `None` и эффект не гейтируется (ветка `if gate is not None` меняет только gated-случай). `apply_terrain_flow_plugins` нормализует класс только при `landform_class is not None and class_binding` (`terrain_flow.py:60-88, 211-363, 448-516`). |
| PlanetParams `terrain_*` поля | PASS | Поля `terrain_flow_enabled/class_binding/block_height_m/drag_coeff/slope_coeff/channel_coeff/stability_n/gwd_coeff/blocking_coeff/gwd_max_drag_fraction` с дефолтами, совпадающими с прежними (`params.py:298-315`). Валидация конечности/диапазонов (`params.py:520-539`). Сериализация в `to_dict()` как блок `terrainFlow` (`params.py:750-761`). |
| wind.py hook | PASS | `wind.apply_terrain_flow` принимает `landform_class`, `terrain_config`, `registry`; строит конфиг из legacy-kwargs при `terrain_config is None` (сохраняет старый API), собирает плагины через registry, передаёт `class_binding` (`wind.py:271-319`). `thermal_wind` принимает `landform_class`, `terrain_params`, строит `TerrainFlowConfig.from_params` и прокидывает в `apply_terrain_flow` (`wind.py:327-429`). |
| Тесты T-LF-06 + регрессии | PASS | `test_terrain_wind_registry.py` покрывает реестр/порядок/дубль id/подмножество, config defaults+override+enabled=False+валидацию, эквивалентность default None для всех 5 плагинов, mountain ridge снижение/none=no-effect/binding off, classFraction/детерминизм, эквивалентность registry-build старым явным плагинам. Регрессия `test_terrain_wind.py` проходит без изменений. |

## Проверка ключевых инвариантов (по задаче)

| Инвариант | Статус | Основание |
|---|---|---|
| Default-поведение побитово прежнее | PASS (по коду и тестам) | Дефолты `TerrainFlowConfig` = прежним константам (`block_height_m=3000.0, drag_coeff=0.35, slope_coeff=0.15, channel_coeff=0.10, stability_n=0.012, gwd_coeff=0.015, blocking_coeff=0.8, max_drag_fraction=0.6`). `wind.apply_terrain_flow` без `terrain_config` строит тот же конфиг из тех же kwargs-дефолтов. `default_registry().build()` создаёт те же 5 плагинов с теми же параметрами; T-LF-06 явно сравнивает `registry build = прежние явные плагины` (array_equal u/v) и `default None = прежнее поведение` для каждого плагина. `thermal_wind` по умолчанию (`landform_class=None`, `terrain_params=None`) идёт по старой ветке. Регрессия `test_terrain_wind.py` зелёная. |
| Детерминизм | PASS | Нет RNG/времени/IO/глобального состояния в расчёте; порядок плагинов фиксирован списком регистрации; T-LF-06 проверяет идентичность двух одинаковых прогонов (u/v/summary). |
| Отсутствие тектоники | PASS | В `terrain_flow.py`/`wind.py` нет обращений к тектонике/плитам/литосфере (grep). Входы только height/slope/gradients/lat/опциональный class; выход — модифицированные u/v и диагностика. |
| Дублирование LandformClass (унификация с W-LF2 schema) | NOTE (не блокер) | В `terrain_flow.py` есть собственный `LandformClass(IntEnum)` с теми же кодами 0..14 и именами, что и `planetgen.landforms.schema.LandformClass` (плоские int-константы). Комментарий в коде прямо фиксирует причину: «Terrain-flow держит собственную копию кодов, чтобы волна W-LF3 не зависела от параллельной W-LF2; унификация — при интеграции волн». Числовые значения совпадают (проверено визуально по обоим файлам). Это задокументированный временный дубль; на интеграции волн стоит унифицировать на один источник истины (предпочтительно schema/общий enum), чтобы исключить будущий дрейф. |

## Замечания

| ID | Severity | Место | Дефект | Основание | Что исправить | Кому |
|---|---|---|---|---|---|---|
| V-LF3-MIN-01 | minor | `tools/planet-gen/planetgen/climate/terrain_flow.py` (docstrings/сообщения исключений/комментарии, напр. строки около 365-448, 452-516) | Текстовые строки (русские комментарии/docstring/ValueError messages) в исходнике повреждены кодировкой (mojibake; в файле нет UTF-8 кириллицы, размер/байты подтверждают нечитаемые последовательности). В консольном выводе тестов это тоже видно. | Читаемость/поддерживаемость: сообщения об ошибках и контрактные комментарии в реестре/`apply_terrain_flow_plugins` нечитаемы в исходнике. На runtime не влияет, тесты проходят. | Пересохранить файл в UTF-8 и восстановить читаемые русские строки (или заменить на ASCII). Аналогично проверить `tests/test_terrain_wind_registry.py` (там тоже видны повреждённые литералы). | fixer-lf* / exec-lf3 (косметика) |
| V-LF3-MIN-02 | minor | `tools/planet-gen/planetgen/climate/wind.py:271-319` (`apply_terrain_flow`) | Старый kwarg-путь не позволяет задать `max_drag_fraction` (параметра нет в сигнатуре), тогда как новый `terrain_config/terrain_params` путь — позволяет. | Небольшая асимметрия API: два способа конфигурации, один неполный. Не ломает совместимость (новый параметр раньше не существовал), но может удивить при ручном вызове legacy-kwargs. | Либо задокументировать, что тонкая настройка — только через `terrain_config/terrain_params`, либо добавить опциональный kwarg `max_drag_fraction` в legacy-сигнатуру (с дефолтом 0.6) и пробросить в `TerrainFlowConfig`. | fixer-lf* (по желанию) |

## Ограничения ревью

- Не запускался полный набор тестов `tools/planet-gen/tests/` и не выполнялся end-to-end рендер/генерация; проверка ограничена целевыми тестами W-LF3 и ближайшими регрессиями/landforms-тестами.
- Сравнение «побитово прежнее» подтверждено эквивалентностью конфигов/реестра и array-equality на тестовых кейсах + прохождением регрессии; byte-identical артефакт полного пайплайна не снимался.
- Untracked пакет `planetgen/landforms/*` и изменения `field.py`/wrappers плагинов выглядят относящимися к волнам W-LF1/W-LF2 (уже есть V-LF1/V-LF1R) — не переаудировались, кроме подтверждения, что их наличие не ломает регрессии.

## Итог

W-LF3 соответствует заявленному контракту: registry/config/5-plugin class-binding/hook/params реализованы, backward compatible по умолчанию, детерминированы и без тектоники. К слиянию/интеграции волн замечаний-блокеров нет; миноры — кодировка строк и неполнота legacy-kwargs для `max_drag_fraction`.
