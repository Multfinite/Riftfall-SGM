---
id: audits.a-lf3-landforms-implementation-audit
title: "A-LF3 — финальный аудит АВУ полной реализации landforms (W-LF1..W-LF7)"
type: audit
status: final
verdict: rejected
authority: audit
visibility: internal
version: "1.0.0"
updated: "2026-12-19"
auditor: "auditor-lf3 (HYAI/Auditor/General)"
model: "commandcode/crux-alpha:free (fallback после исчерпания квоты opencode/deepseek-v4.1-flash-free)"
task: "task_mxtgtdmy_003f_s8ve5b (LF-A3, high)"
sources:
  - "planetgen/landforms/ (registry, adapter, classifier, schema, context, forms/* 14 форм)"
  - "planetgen/field.py, planetgen/params.py, planetgen/climate/{terrain_flow,wind,mesh_pipeline}.py"
  - "plugins/plateau.py, plugins/volcano.py"
  - "tests/test_landforms{,_classifier,_forms}.py, test_mesh_landforms.py, test_terrain_wind{,_registry}.py, test_plugins.py, test_relief.py, test_fullsphere.py"
  - "docs/reviews/V-LF1..V-LF7 (+R), LF-F1W1/LF-F2/LF-F5 fixes; docs/audits/A-LF1/A-LF1R/A-LF2"
  - "независимый зонд АВУ: Q:/Temp/Multfinite/opencode/lf3_coast_probe.py"
---

# A-LF3 — финальный аудит реализации landforms W-LF1..W-LF7

## Вердикт: **REJECTED** (узкие блокирующие замечания; код форм в целом годный)

Реализация landforms архитектурно целостна, независимо ревьюена по волнам (все
отделовые ревью и перепроверки — `pass`/`принято`), детерминирована, не содержит
тектоники, сохраняет legacy plateau/volcano и имеет runtime-provenance. Однако
финальные ворота АВУ **не пройдены** по двум причинам уровня релиза/интеграции:

- **B1 (блокер, тест/регрессия + продуктовое решение).** В итоговом дереве **красный**
  committed-тест `tests/test_fullsphere.py`: `coast_max=83.1536 < 85`. АВУ независимо
  установил причину (зонд ниже): это **не** регрессия обрезки векторов и **не** поломка
  legacy-миграции, а ожидаемое совокупное изменение рельефа из-за 12 новых форм,
  включённых по умолчанию; при этом хрупкий seed-зависимый порог `coast_max > 85`
  остался без решения владельца, а V-LF7 ошибочно закрыл это как «pre-existing / не
  W-LF7». Красный сторож на финальном дереве + не закрытое решение об эталоне/гейтинге
  не позволяют объявить задачу готовой.
- **B2 (блокер, provenance/VCS).** Вся реализация W-LF1..W-LF7, новые тесты, ревью и
  фиксы **не закоммичены** в основном репо (`??`/` M`); HEAD `d54b36a`/`508264f` —
  только docs. Runtime-provenance реализован, но VCS-provenance/пин принятого
  изменсета отсутствует: нет коммита, тега и возможности воспроизвести/откатить
  ревьюированное состояние.

После закрытия B1 (решение + фикс теста/гейтинга) и B2 (коммит/пин) требуется узкая
повторная проверка АВУ. Переработка 14 форм, registry, classifier, mesh/terrain-flow
**не требуется** — по ним замечаний нет.

> Частичная независимость аудитора: crux-alpha **не был исполнителем** W-LF1..W-LF7,
> но был фиксером **LF-F2** (блокер node→cell classifier W-LF2 + minor V-LF3
> mojibake/`max_drag_fraction`). Это самоотзыв по зоне W-LF2/W-LF3; митигация —
> независимая перепроверка V-LF2R (`opencode-go/iceman-contributor-free`, модель ≠
> crux) со статусом `pass`, плюс в этом аудите classifier/node→cell, terrain-flow и
> field-wiring перепроверены заново свежим взглядом и независимым зондом. Оригинальное
> требование задачи — модель независимая от crux (deepseek-v4.1-flash-free); после
> исчерпания её квоты КВУ явно переключил аудит на crux-alpha:free с отметкой о
> частичной независимости. W-LF1, W-LF4..W-LF7 и их фиксы/ревью crux не исполнял
> (LF-F1W1 — flint, LF-F5 — iceman; ревью — отдельные модели).

---

## Основание вердикта (проверенные материалы и факты)

### Независимый зонд АВУ по `test_fullsphere.py` (B1)

Воспроизведён точный вызов теста (`solve_planet(0x5EED, 360, 180, PlanetParams(
plates_min=12, plates_max=12, grid=(120,60), band_step_m=1000.0, land_fraction=0.32),
"pcg32")`, coastline + `clamp 90`). Моно-патч `load_landforms` **в процессе**, без
мутаций git/файлов репо (`Q:/Temp/Multfinite/opencode/lf3_coast_probe.py`):

| Сценарий | Применено форм | `coast_max` | Порог >85 |
|---|---|---|---|
| A: реальный лоадер, все 14 builtin | 14 | **83.1536** | FAIL |
| A2: повтор A (детерминизм) | 14 | 83.1536 | FAIL, идентично A (Δ<1e-9) |
| B: `load_landforms -> []` (без форм) | 0 | **89.8853** | PASS |
| C: только legacy plateau+volcano через новый registry/adapter/shim | 2 | **89.8853** | PASS |

Applied в A: `abyssal_hills, canyon, depression_basin, dune_field, hills,
impact_crater, mid_ocean_ridge, mountain_range, plateau, ridge, rift, shelf, trench,
volcano`.

Выводы зонда:

1. **Legacy-миграция W-LF1 не виновата.** plateau/volcano через новый
   registry/adapter/shim (`plugins/plateau.py` ре-экспорт из
   `planetgen.landforms.forms.plateau`; adapter `from_legacy_relief_plugin`) дают тот
   же максимум широты берега, что и без форм (89.8853); legacy-тесты зелёные.
2. **Падение — от 12 новых форм по умолчанию** (дельта A−C): совокупные
   геометрические модификации рельефа/батиметрии (особенно океанские shelf/trench/
   mid_ocean_ridge/abyssal_hills/rift + прибрежные hills) сдвигают zero-crossing
   берега в высоких широтах для данного seed. Это ожидаемое следствие новых
   terrain-modifying фич, а не дефект конкретной формы.
3. **Это не регрессия обрезки/векторов FULLSPHERE-01.** Полный прогон
   `tests/test_fullsphere.py`: **18 ok, 1 FAIL** — падает только строка
   `test_fullsphere.py:93` (`coast_max > 85.0`). Все остальные инварианты зелёные:
   clamp(90) no-op, `coast == raw_coast` (обработанное и сырое поле), `coast_max <= 90`,
   пояса/hillshade достигают ровно ±90, cap-диск/гратикула/валидатор манифеста — ok.
   То есть искусственной обрезки по ±85° нет; для конкретной сгенерированной планеты
   после landforms просто нет берега выше ~83°.
4. **Диагностика V-LF7 «pre-existing / не W-LF7» неточна на уровне фичи.** Отказ не
   связан с двумя формами W-LF7 (impact_crater/dune_field) изолированно, но он
   landforms-caused в целом (новые default-on формы; B=89.89 без них). На HEAD до
   landforms (`plugin_dir="plugins"`, старый `load_plugins` только plateau/volcano)
   сторож был зелёным; params.py/field.py вне landforms-логики не меняли поведение
   (diff params — только аддитивные `terrain_flow_*` поля/валидация/report; diff
   field.py — только `_run_plugins` + classifier wiring).

### Целостность реализации (подтверждено, замечаний нет)

- **Пакет и 14 форм.** `planetgen/landforms/`: `registry.py` (BUILTIN из 14:
  abyssal_hills, canyon, depression_basin, dune_field, hills, impact_crater,
  mid_ocean_ridge, mountain_range, plateau, ridge, rift, shelf, trench, volcano),
  `adapter.py`, `classifier.py`, `schema.py`, `context.py`, `forms/base.py` + 14
  модулей форм. `forms/__init__.py` экспортирует все 14; импорт пакета и
  `test_landforms.py` RC=0.
- **Registry/loader/provenance.** `load_landforms(directory, overrides,
  include_builtin=True)` (`registry.py:79-115`); falsy `directory` (None/`""`) не
  трактуется как CWD (`registry.py:95-97`, фикс LF-F1W1, перепроверено V-LF1R);
  external dir перекрывает одноимённый builtin; `apply_landforms` (`:118-132`)
  пишет provenance applied/skipped/error; adapter provenance
  (`adapter.py:56-69`), manifest id `lithosphere.relief.<name>`, reads/writes
  `relief.height`.
- **Legacy совместимость.** `plugins/plateau.py`, `plugins/volcano.py` — тонкие
  shim'ы ре-экспорта канонических форм; legacy NAME/PARAMETERS/activate/apply
  сохранены (`forms/plateau.py`), RNG изолирован `random.Random(2718)`;
  `LandformContext` + alias `PluginContext` (`context.py`).
- **Classifier / grid class+mask.** `schema.py:30-164`: enum `LandformClass` 0..14
  (NONE + 14 классов), `LANDFORM_CLASS_NAMES/VALUES/BY_NAME`, маски `is_*`,
  `IS_MASKS`, `is_landform` с KeyError-перечислением валидных имён. Единственный
  writer `topography.landform_classifier` пишет `topography.landform_class/id`
  (`schema.py:25-27`, `classifier.py:311-343`). Выход всегда cell `[ny][nx]`;
  node→cell явный через `input_is_node=True` + 4-угловое среднее
  (`classifier.py:66-101,201-235`); field wiring extras-only
  (`field.py:1019-1023`). `label_components` — детерминированный 4-соседний
  flood-fill, lon wrap (`classifier.py:278-308`). Это зона LF-F2 (crux);
  перепроверено V-LF2R (iceman) `pass` и свежим чтением АВУ.
- **Mesh path (W-LF4).** `climate/mesh_pipeline.py`: nearest/категориальный
  перенос `landform_class` на ячейки Mesh `(N,)` с валидацией dtype/отрицательных
  кодов (`:224-306`), `landform_fields`/classifier на mesh (`:283-306,729-732`),
  проброс в wind (`:858,982,1331,1389`); `test_mesh_landforms.py` RC=0; V-LF4 pass.
- **Terrain-flow grid+mesh (W-LF3).** `climate/terrain_flow.py`:
  `landform_class_gate`/`normalize_landform_class` с валидацией формы/dtype/NaN/
  отрицательных (`:55-92`), 5 плагинов с привязкой к `landform_classes` и
  обратной совместимостью (class=None → прежняя привязка по height/slope);
  `wind.py` принимает legacy `max_drag_fraction`; mesh terrain influence
  drag/blocking/GWD с ограничением |V| и diagnostics. Параметры/override:
  `params.py:300-316` (`terrain_flow_enabled`, `terrain_flow_class_binding`,
  коэффициенты), валидация `:522-540`, report `terrainFlow` `:752-764`;
  `parse_overrides` → legacy. Тесты `test_terrain_wind.py`,
  `test_terrain_wind_registry.py` RC=0; V-LF3/V-LF4 pass.
- **Детерминизм.** Зонд A==A2 (83.1536, Δ<1e-9); формы используют локальные
  засеянные RNG (plateau 2718, impact_crater 9011, dune_field 10037), глобальное
  состояние `random` не мутирует (V-LF7 getstate); label scan детерминирован.
- **Отсутствие тектоники.** Grep по `plate_velocity|subduction|spreading_rate|
  tectonic|mantle_convection|seismic` в `planetgen/landforms/` — только
  docstring-отрицания («no tectonics»); формы — геометрические height/mask
  модификаторы, без плит/субдукции/спрединга/удара/ветровой симуляции.
- **Тесты/регрессии (быстрые).** Из `tools/planet-gen` RC=0: test_landforms,
  test_landforms_classifier, test_landforms_forms, test_mesh_landforms,
  test_terrain_wind, test_terrain_wind_registry, test_plugins, test_relief.
  Stale-count test_landforms (12 vs 14 builtins) был исправлен follow-up
  (журнал, строки 34-38); сейчас зелёный.
- **Контракты/дизайн.** Имена `lithosphere.relief.*` / `topography.*`,
  READS/WRITES `relief.height`, cell vs node (design §4.1/Q-LF4), enum Q-LF1
  owner-approved (impact_crater=9, dune_field=10), sphere naming Q-LF5
  (lithosphere/topography) синхронизированы коммитом d54b36a; design-финал
  A-LF2 `accepted` (после A-LF1 rejected → LF-F1 → A-LF1R accepted).

### Таблица «Утверждение · Источник · Статус»

| Утверждение | Источник | Статус |
|---|---|---|
| 14 встроенных форм зарегистрированы и импортируются | `registry.py:19-52`, `forms/__init__.py`; test_landforms RC=0 | подтверждено |
| Legacy plateau/volcano сохранены через shim/adapter | `plugins/{plateau,volcano}.py`, `adapter.py`, `forms/plateau.py`; зонд C=89.8853 | подтверждено |
| landform_class/id — cell `[ny][nx]`, node→cell явный, single writer | `classifier.py:66-101,201-343`, `schema.py:25-27`; V-LF2R pass | подтверждено (независимо перепроверено; зона LF-F2) |
| Mesh перенос class/mask `(N,)` + terrain influence | `mesh_pipeline.py:224-306,729-982`; test_mesh_landforms RC=0; V-LF4 | подтверждено |
| Terrain-flow grid+mesh, class-gate backward compatible, params/overrides | `terrain_flow.py:55-294`, `wind.py`, `params.py:300-316,522-540,752-764`; V-LF3/V-LF4 | подтверждено |
| Детерминизм (повтор = идентично, изолированные RNG) | зонд A vs A2 = 83.1536; V-LF7 getstate | подтверждено |
| Нет тектонического/impact/wind-симуляционного движка | grep landforms/ — только docstring-отрицания; V-LF5/V-LF6/V-LF7 token scan | подтверждено |
| Runtime provenance форм | `adapter.py:56-69`, `registry.py:118-132`, `field.py:1082-1086`; extras.landformProvenance (зонд: 14 applied) | подтверждено |
| `test_fullsphere.py` падает из-за обрезки ±85 / поломки legacy | test 18 ok/1 FAIL; зонд B/C=89.89, A=83.15; `coast==raw`, clamp no-op | **опровергнуто**: обрезки/legacy-регрессии нет |
| Падение — landforms-caused (12 новых default-on форм), а не pre-existing до фичи | зонд A/B/C; diff field.py (снят ранний `if not directory: return []`, `include_builtin=True`); `plugin_dir="plugins"` | подтверждено |
| Реализация W-LF1..7 закоммичена и имеет VCS-provenance | `git status`: `?? landforms/`, 5 новых тестов, ревью/фиксы `??`; 8 файлов ` M`; HEAD docs-only | **опровергнуто (B2)** |

---

## Блокирующие замечания (ответственные и уровни)

### B1 — красный `test_fullsphere.py` + не закрытое решение об эталоне/дефолте
- **Уровень:** интеграция/релиз; решение — ПУО отдела + владелец (КВУ); фикс —
  executor/fixer; повторная приёмка — АВУ.
- **Факт:** `coast_max=83.1536 < 85` на итоговом дереве; зонд показал 89.8853 без
  новых форм и 89.8853 для legacy-only; реальный инвариант FULLSPHERE-01 (нет
  обрезки ±85) зелёный. V-LF7 (`docs/reviews/V-LF7-...md`, строки про
  test_fullsphere) отметил отказ как pre-existing/не W-LF7 — эта формулировка
  неточна: относительно landforms-ветки изменение вызвано новыми default-on
  формами (дельта A−C), хотя и не двумя формами W-LF7 изолированно.
- **Что закрыть (на выбор, явно):**
  1. **Эталон/тест.** Сторож `coast_max > 85` — seed-зависимый географический
     коинциденс, а не стабильный инвариант. Признать ожидаемое изменение рельефа
     и сделать проверку no-clipping робастной: синтетическое поле с гарантированным
     берегом за ±85° для проверки проводки clamp/coastlines либо seed/params с
     известным полярным берегом; порог/seed менять **только** с явным
     owner-approved эталоном (молча подгонять 83.15 под 85 нельзя — это скроет
     реальную обрезку).
  2. **Либо гейтинг дефолта.** Если старый дефолтный baseline (только
     plateau/volcano из `plugins/`) должен сохраниться, а 12 новых форм — opt-in,
     нужен флаг/политика включения (например `landforms_enabled` /
     per-form activate / `include_builtin` policy) в `_run_plugins`
     (`field.py:1055-1087`) и params; сейчас все 14 builtin активны без общего
     выключателя (`include_builtin=True`, формы activate по умолчанию истинны,
     напр. `hills.py:34-35`).
- После фикса — повтор `python tests/test_fullsphere.py` (ожидание: зелёный либо
  owner-новый эталон) и быстрых landforms/terrain/mesh наборов; узкая перепроверка
  АВУ.

### B2 — отсутствие VCS-коммита/пина принятого изменсета
- **Уровень:** КУО/lead + executor; повторная фиксация — АВУ по факту коммита.
- **Факт:** `git status --short`: `?? tools/planet-gen/planetgen/landforms/`,
  `?? tests/test_landforms{,_classifier,_forms}.py`, `test_mesh_landforms.py`,
  `test_terrain_wind_registry.py`, все `docs/reviews/V-LF*.md`, `LF-F*-fixes.md`;
  ` M` field.py, params.py, climate/{mesh_pipeline,terrain_flow,wind}.py,
  plugins/{plateau,volcano}.py, docs/plans/landforms-journal.md. HEAD
  `d54b36a`/`508264f` — только docs/контракты; рантайм-код landforms в истории
  отсутствует (`git show HEAD:.../landforms/registry.py` → not in HEAD).
- **Что закрыть:** закоммитить реализацию + тесты + ревью/фиксы (или явный пин
  изменсета/ветки), записать в коммите/журнале вердикт A-LF3 и B1-решение;
  обеспечить воспроизводимость и откат. Runtime provenance
  (`extras.landformProvenance`, manifest'ы, id) уже есть — речь о VCS provenance.

---

## Миноры (не блокируют архитектуру; закрыть по возможности)

- **M1 (кодировка, новый код).** `planetgen/landforms/registry.py:131`:
  `print(f"?????? {landform.name} ??: {error}")` — кириллица безвозвратно
  деградировала в литеральные ASCII `?` (байты `3F`; контраст с валидным UTF-8 в
  `adapter.py:41`). Поправить сообщение (русский как в `plugins.py` либо английский);
  на функциональность provenance/status="error" не влияет. Единственное место с
  `?{3,}`-порчей в пакете и изменённых climate-файлах (скан АВУ).
- **M2 (документация).** `docs/plans/landforms-journal.md:19-38` — TAB/`\t`-порча и
  съеденные первые буквы (`	ask_...`, `	ools/...`, `	ests/...`, `	pply_...`);
  V-LF7 MIN-04 отмечал, не закрыто. Привести журнал к чистому markdown/UTF-8.
- **M3 (доска задач).** Оригинальная задача W-LF5 `task_mxt5kvqq_0026_l45ica`
  остаётся `[pending]`, хотя работа фактически выполнена и принята под
  респавн-id `task_mxtcgy2j_002v_vb80wq` (`[completed]`, exec-lf5 → V-LF5 → LF-F5 →
  V-LF5R pass). Сверить/закрыть осиротевший pending-id на доске.
- **M4 (заметки/отложенные follow-up, не дефекты).**
  - Дублирование `LandformClass` в `climate/terrain_flow.py` vs `landforms/schema.py`
    — сознательное для развязки волн (NOTE V-LF3/V-LF2R); запланировать унификацию.
  - V-LF6 MIN-01..04 / V-LF7 MIN-01..03,05: усилить pole-invariant assertions для
    ridge/canyon/impact_crater/dune_field и защиту от `cos(lat)≈0` на полюсах
    (сейчас `collapse_poles` это компенсирует; early-return формы уже восстанавливают
    pole-row после LF-F5). Тест-харден, не блокер.
  - V-LF7 MIN-06: classifier не выдаёт IMPACT_CRATER(9)/DUNE_FIELD(10) из
    height/slope (коды зарезервированы; формы — геометрические proxy). Отложенный
    follow-up классификатора; не блокер волны форм.

---

## Перечень проверенных материалов

- Код: `planetgen/landforms/{__init__,registry,adapter,context,classifier,schema}.py`,
  `forms/{base,plateau,volcano,hills,mountain_range,depression_basin,abyssal_hills,
  mid_ocean_ridge,trench,rift,shelf,ridge,canyon,impact_crater,dune_field}.py`;
  `field.py` (solve_planet `:949-1029`, `_run_plugins :1055-1087`), `params.py`
  (`:295,300-316,522-540,752-764`), `climate/terrain_flow.py`, `climate/wind.py`,
  `climate/mesh_pipeline.py`; shim'ы `plugins/plateau.py`, `plugins/volcano.py`.
- Тесты (запуск из `tools/planet-gen`, Python 3.11.9): 8 быстрых наборов RC=0;
  `test_fullsphere.py` — 18 ok / 1 FAIL (`coast_max=83.1536<85`).
- Независимый зонд АВУ: `Q:/Temp/Multfinite/opencode/lf3_coast_probe.py`
  (A=83.1536, A2=83.1536, B=89.8853, C=89.8853; applied/skipped provenance).
- Ревью/фиксы: V-LF1 + LF-F1W1 + V-LF1R; V-LF2 + LF-F2 + V-LF2R; V-LF3; V-LF4;
  V-LF5 + LF-F5 + V-LF5R; V-LF6; V-LF7. Дизайн: A-LF1 (rejected) → LF-F1 →
  A-LF1R (accepted) → A-LF2 (accepted).
- Состояние VCS: `git status --short`, `git log --oneline -20`,
  `git show HEAD:.../landforms/registry.py` (not in HEAD), `git diff --stat HEAD`.

**Итог:** реализация landforms W-LF1..W-LF7 по существу принята на уровне кода,
но финальный вердикт АВУ — **rejected** до закрытия B1 (красный fullsphere-стороже +
owner-решение об эталоне/гейтинге дефолта) и B2 (VCS-коммит/пин изменсета).
