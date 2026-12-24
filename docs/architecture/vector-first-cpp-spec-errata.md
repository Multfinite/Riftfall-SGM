# Errata / decisions: vector-first C++ (P0: M1–M4, M10-prep)

**Статус:** сводный документ errata/decisions/open-questions для владельца, ПВУ и АВУ.
**База:** `docs/architecture/vector-first-cpp-spec-v2.md` (spec v2.0, коммит `00d273d`) и
owner decisions Q1–Q4; реализация — `include/riftfall/sgm/**`, тесты — `tests/test_*.cpp`,
срезы W0–W12 и fix-срезы Fix-R1…R14 на ветке `agent/l1-l3-work` (HEAD `8f13dd4`;
Fix-R14 — правки в рабочем дереве поверх `8f13dd4`, не закоммичены на момент
составления этого документа).

Документ фиксирует:

1. owner decisions Q1–Q4 (что владелец решил иначе, чем буквально написано в spec);
2. spec errata — расхождения реализации с spec v2.0;
3. `[G]`-решения — места, где spec оставляла свободу/неоднозначность и решение принято
   и задокументировано в шапках соответствующих заголовков;
4. **границу P0-среза vs полный M1–M10** (что явно ВНЕ P0 и запланировано W13+) — §2.1;
5. открытые вопросы к владельцу/ПВУ/АВУ;
6. честный статус тестов и сборки;
7. таблицу коммитов/срезов.

Все утверждения ниже сверены с шапками кода (`bake.hpp`, `shm_layout.hpp`,
`chunk_gen.hpp`, `rbf.hpp`, `flow_graph.hpp`, `connect_flow.hpp`, `connect_graph.hpp`,
`cylinder_voronoi.hpp`, `plate_tectonics.hpp`, `noise_stack_compiler.hpp`,
`noise_validator.hpp`, `noise_evaluator.hpp`, `curl.hpp`, `gabor.hpp`, `perlin.hpp`,
`stage.hpp`, `types.hpp`) и с `git log`.

---

## 1. Owner decisions Q1–Q4 (override spec)

### Q1 — `yaml_hash`: FNV-1a 64-bit вместо sha256

- **Spec (§4.3, §6.7, §7):** `uint64_t yaml_hash` с комментарием «sha256 от
  канонизированного merged YAML».
- **Решение владельца Q1:** `yaml_hash = fnv1a64` (64-bit FNV-1a, `noise_hash.hpp`),
  **не sha256**.
- **Реализация:** вход — каноническая сериализация **merged** `MapConfig`
  (`riftfall.noise_stack.canonical/2` + `param-canon/2`: отсортированные ключи,
  length-prefixed строки, bit-exact IEEE-754 binary64 hex-токены, `-0.0 -> +0.0`,
  `noise_types` отсортированы по имени, порядок слоёв сохранён). `generator_seed`
  в `yaml_hash` не входит и переносится отдельно (`CompiledPlan.generator_seed` /
  `NOISE_STACK_HASH.generator_seed`).

### Q2 — `FlowEdge` без flecs entity: `connect_id` u64 + `medium_type` u8

- **Spec (§4.3 erDiagram):** `FLOW_EDGE` с `connectEdgeId` u32 и ссылкой на flecs
  entity.
- **Решение владельца Q2:** `FlowEdge` не содержит flecs entity. Поля:
  `connect_id` (`uint64_t`) = flecs entity id CONNECTS-сущности, `medium_type`
  (`uint8_t`: `0` surface, `1` subterranean, `2` portal), плюс
  `polylineOffset`/`polylineLen` (общая секция `POLYLINE_POINT`, `0/0` если
  геометрии нет).
- **SHM:** `FLOW_EDGE` хранит `connect_id` u64 (не u32, как в spec §4.3).
- **B3:** surface-рёбра обязаны иметь `connect_id == 0` и `medium_type == 0`;
  subterranean/portal — `connect_id != 0` и `medium_type in {1, 2}`. Уникальность
  id не гарантируется между разными порядками создания сущностей/flecs-версиями
  (`connect_graph.hpp [G] 9`).

### Q3 — `flow_direction` из высот при bake + пиннится

- **Spec:** направление `SUBTERRANEAN`/`PORTAL` CONNECTS-рёбер не задано однозначно.
- **Решение владельца Q3:** если `ConnectFlow.direction` не задан (`0`), направление
  выводится из высот TIN: выше -> ниже; при равных высотах направляет меньший
  vertex id. Выведенное значение **пиннится** записью `ConnectFlow.direction` на
  сущности; повторные вызовы возвращают закреплённое значение даже после изменения
  высот. Явно заданное направление wins и не пересчитывается. `setFlowDirection(e, 0)`
  снимает пин (следующий вызов выведет заново).

### Q4 — sparse TIN

- **Решение владельца Q4:** в `Sparse`-режиме (по умолчанию) `TIN_VERTEX` содержит
  **только** exception-вершины (`erosionDelta != 0` ИЛИ `kind != Regular`),
  `TIN_FACE` пуст, `tin_storage = 0`. Runtime детерминированно пересобирает базовый
  TIN из seed/параметров/исключений через инъектируемый `TinRebuilder`.
- `Full` (fallback) хранит все `TIN_VERTEX` и все `TIN_FACE`, `tin_storage = 1`;
  runtime восстанавливает TIN по записям verbatim (callback игнорируется).
- Оба режима пишут `tinVertexTotal` = число вершин исходного TIN (знаменатель B7,
  см. §2/B7).

---

## 2. Spec errata (расхождения с spec v2.0)

1. **§6.4 `europa_ice` gabor (BakeOnly) на runtime нарушает §6.7 rule 8.**
   Оригинальный пример §6.4 ставит `new_ice_detail` = `europa_ice` (gabor,
   `BakeOnly`) со `stage: runtime` — это нарушение rule 8
   (`allowed_stages().contains(stage)`). Фикстура
   (`tests/fixtures/noise/europa_noise_stack.yaml`) вводит `europa_detail` =
   `perlin` (`Both`) и использует его для `new_ice_detail`. Оригинальный вариант
   сохранён как негативный C++-тест («spec errata: original §6.4 …»), compile и
   validate падают с диагностикой rule 8.

2. **§6.3 `terrace` без `min`/`max`.** В примере §6.3 у `terrace` только
   `steps: 8, weight: 0.3`. Реализация evaluator требует явные `min`/`max`
   (высотный масштаб; дефолта `[0,1]` нет — `[G]`, Fix-R4 M1); без них
   `NoiseStackEvaluator::create()` падает. Фикстура добавляет `min: 0, max: 4000`
   (шаг террасы 500 на 0..4000).

3. **§6.1 «`stage: bake` и `stage: both`».** Spec говорит о слоях со `stage: both`.
   В реализации `core::Stage` — только `Bake | Runtime`; `Both` — это capability
   плагина (`StageMask::Both` = Bake|Runtime), а не значение `stage` слоя.
   `evaluate_bake` идёт по слоям `stage == Bake`, `evaluate_full_stack` — по всем
   слоям в порядке плана.

4. **B4 (Σ Ocean accum == |V|) vs Stage 4 literal accumulate — OPEN.**
   `FlowGraph::accumulate` (W8, буквальный Stage 4, W9 не менял) сбрасывает
   накопление в 1.0 и добавляет **полное** накопление по каждому исходящему ребру.
   При ветвлении (out-degree > 1, например cave entrance на склоне сохраняет
   surface-ребро и получает Subterranean-ребро) масса дублируется, и сумма по
   Ocean превышает `|V|` (тесты честно наблюдают 9/8 и 11/8). B4 выполняется для
   **functional routing** (out-degree <= 1). Открытый вопрос владельцу/ПВУ:
   квалифицировать B4 (scoped to functional routing) или изменить accumulate
   (делить массу между ветвями) в следующей волне; `massConserved()`,
   `allNonOceanSingleOut()`, `branchingNodes()` — диагностические помощники.

5. **B7 literal `count(erosionDelta != 0) < 0.1 * |TIN_VERTEX|` incoherent с Q4
   sparse.** В Sparse-режиме `TIN_VERTEX` содержит только исключения, поэтому
   буквальный знаменатель теряет исходный размер. `[G]`: знаменатель — число
   вершин исходного TIN, для обоих режимов хранится в заголовке арены
   (`tin_vertex_total`), проверка строгая в целочисленной форме
   `nonzero * 10 < tinVertexTotal` (bake и `validateArenaInvariants` падают при
   >= 10%, без исключения для Full).

6. **B1 literal недостижим после breaching.** Буквальный B1
   (`kind == Regular => steepestDescent(v) != v OR kind in {Ponor, Ocean}`) на Tin
   недостижим: breaching не меняет рельеф, а `Tin::steepestDescent` — чистая
   функция `baseElevation`. `[G]`: B1 проверяется на уровне маршрута на FlowGraph —
   `allNonOceanRouted()` (каждый узел не из `{Ocean, Ponor}` имеет исходящее
   ребро) и `allReachOcean()` (B2); `Tin::steepestDescent` остаётся чистым.
   Нюанс Ponor: шаг 1 steepest-descent маршрутизирует все не-Ocean узлы, поэтому
   TIN-kind Ponor с более низким соседом получает обычное surface-ребро;
   breaching Ponor не трогает (не intermediate/target и не reorient); W9
   классифицирует Ponor как sink только если нет surface-ребра и есть >= 1
   Subterranean-исходящее.

7. **SHM `connectEdgeId` u32 (spec §4.3) vs Q2 u64.** В реализации и на проводе —
   `connect_id` u64 (см. Q2); это осознанное расхождение с erDiagram спецификации.

8. **W11 wire format `[G]` RFVSGMA2.** Канонический little-endian (LE) формат:
   magic `"RFVSGMA2"`, version 2, `tin_storage` u8, flags, reserved, section_count
   10, `tin_vertex_total` u32; заголовок 24 байта + таблица 10×24 = 264 байта;
   10 секций в фиксированном порядке (`PLATE`, `PLATE_BOUNDARY`, `TIN_VERTEX`,
   `TIN_FACE`, `FLOW_NODE`, `FLOW_EDGE`, `RIVER_REACH`, `POLYLINE_POINT`,
   `EROSION_POINT`, `NOISE_STACK_HASH`), packed без выравнивания; `decode()` —
   строго структурный.

9. **§7 gate: `yaml_hash` + `generator_seed` (+ `map_id` — дополнительная
   проверка W12 `[G]`).** `verifyNoiseHash` проверяет наличие
   `NOISE_STACK_HASH`, `version == 2`, совпадение `yaml_hash` и `generator_seed`.
   Runtime `ChunkGen::create()` дополнительно требует совпадение `arena.map_id`
   с `plan.map_id` (gate §7 называет только два поля; это защита идентичности
   плана и арены).

10. **h-композиция W12 `[G]`.**
    ```
    h_bake   = evaluator.evaluate_bake(p)      (только Bake-слои)
    h_rbf    = SparseRBF::evaluate(p)          (EROSION_POINT[])
    h_detail = evaluator.evaluate_runtime(p)   (= full - bake)
    h_pre    = h_bake + h_rbf + h_detail       (float, слева направо, §7)
    h_post   = evaluator.apply_stack_post(h_pre)  (stack.post ОДИН раз)
    h        = h_post + sparseExceptionDelta(id)
    ```
    `evaluate_runtime := evaluate_full_stack - evaluate_bake`; B16
    (`bake + runtime == full`) выполняется с точностью до финального float
    округления. `stack.post` применяется один раз (не внутри `evaluate_*`).
    Последний член — точная per-vertex поправка из `TIN_VERTEX.erosionDelta`
    (в Sparse — по exception-записям, в Full — по совпадающему id, иначе 0).
    `[G]` W12: `RBF(EROSION_POINT[])` входит в `h_pre` **до** `stack.post`, а
    точный per-vertex `TIN_VERTEX.erosionDelta` добавляется **после** post
    **один раз** (sparse per-vertex exact correction on top of the RBF field);
    W11 хранит оба источника независимо (`EROSION_POINT[]` и
    `TIN_VERTEX.erosionDelta` не выводятся один из другого). Открытый вопрос
    q4 spec §7 (выбор ядра/радиуса RBF: Shepard/Гаусс/multiquadric) остаётся за
    владельцем/ПВУ — см. §2.11.

11. **RBF: Shepard IDW `[G]`.** Spec §7 допускает Shepard/Гаусс/мультиквадрику.
    Выбран нормированный inverse-distance weighting:
    `w_i = 1 / (d_i^2 + eps^2)`, `RBF(p) = Σ w_i·ΔZ_i / Σ w_i`, метрика —
    `CylCoord::distanceTo` (wrap по lon); `epsilon` > 0 (по умолчанию 1e-3),
    `supportRadius` 0 = без ограничения. Сэмплы сортируются канонически
    `(lon, lat, deltaZ)` — результат не зависит от порядка входа и бит-точен при
    перестановках; координаты нормализуются `CylCoord::wrap()` (B5).
    Fix-R12 F1 `[G]`: `epsilon` ограничен диапазоном `[1e-150, 1e150]` (чтобы
    `eps^2` и `1/eps^2` были конечными нормальными double; `1e-200`/`1e200`
    отвергаются build); `supportRadius` не возводится в квадрат — допустим любой
    конечный `>= 0` (0 = без ограничения). Выбор ядра/радиуса остаётся открытым
    вопросом q4 spec §7 для владельца/ПВУ.

12. **Stage 0 warp границ — OPEN.** `PlateBoundary.polyline` хранится в
    **unwarped** геометрии site'ов; `warp(p)` применяется только к query
    (`warpPoint(p)`), Voronoi/`h_tect` считаются в warped-координатах. При
    нетривиальном curl-warp сохранённые контуры границ (W11/SHM) и области
    `plateAt` могут расходиться; вопрос «искривлять ли границы `warp(p)` при
    записи в SHM» (spec §246/§248) оставлен открытым решением W11/W12/SHM.

13. **W3-seam: curl периодизирован, остальные W3-плагины — нет (OPEN
    W3-follow-up).** `curl` после Fix-R4 использует цилиндрическое вложение
    (`x = cos(lon)·f`, `y = sin(lon)·f`, `z_axial = (lat+z)·f`) и непрерывен на
    seam × 2π. `gabor` (`u = lon·cosα + lat·sinα`), `simplex`, `value`,
    `perlin`, `ridged_simplex` пока используют `lon * frequency` напрямую —
    разрыв на seam `lon = 0/2π` остаётся; исправление отложено (W3-follow-up).

14. **CONNECTS corner cases `[G]`.**
    - Дубли CONNECTS flow-сущностей, разрешающиеся в одну **ту же направленную
      пару** `(from, to)`, схлопываются в одно `FlowEdge` (connect_id и
      medium_type — от сущности с меньшим flecs id; сами дубли в flecs остаются).
    - Flow-сущность CONNECTS, чей разрешённый FROM — Ocean, — **ошибка сборки**
      (Ocean не имеет исходящих рёбер; входящие в Ocean разрешены).
    - «Сухой» TIN-kind Ponor (surface-sink без Subterranean-исхода) не
      подвергается breaching и остаётся без исходящего ребра; итоговая проверка
      `allReachOcean()` (B2) честно валит сборку (W9 даёт Ponor выход через
      subterranean-ребро).

15. **W10 границы — per-component.** `boundaries()` (и секция `PLATE_BOUNDARY`)
    содержит по записи на каждую компоненту Voronoi-ребра (`plateA < plateB`);
    near-antipodal пара может владеть двумя дугами (2 записи), тогда как
    `edges()`/`neighbors()` хранят уникальные неупорядоченные пары. Нормаль,
    convergence и вклад `h_tect` считаются независимо для каждой компоненты;
    `|dm|·K_tect` использует MAX по сходящимся компонентам (не сумму).

16. **W12 — full macro result, без chunkCoord/grid.** §7 не определяет
    разбиение на чанки; `generate()` возвращает полный macro-результат (весь TIN),
    без изобретённых `chunkCoord`/сетки (streaming/разбиение — M10 remainder).
    Адаптивная триангуляция по кривизне (M2/M3, `TinRebuilder`) — также
    remainder: в тестах rebuilder — детерминированный синтетический TIN W8.

17. **C1/B1 YAML-адаптер отсутствует (P1, вне P0 → W13+).** `yaml-cpp`/`fkYAML`
    нет в std-only зависимостях; `parse_params(const YAML::Node&)` в плагинах —
    честные заглушки, возвращающие ошибку «requires yaml-cpp adapter»; реальный
    адаптер не пишется в P0. Фикстуры `tests/fixtures/noise/*.yaml`
    (`base.yaml`, `europa.yaml` и др.) — это **данные/эталон** для будущего
    C1/B1; тесты их не парсят (только строковые инварианты/drift-чек через
    `ifstream`), а семантические проверки идут на точных C++-эквивалентах
    `MapConfig` (AST, с учётом errata) через полный конвейер W4/W5/W6. Когда
    появится C1/B1 (W13+), адаптер обязан прочитать те же файлы и прогнать те же
    проверки/эталоны паритета. См. §2.1.

18. **Широтный допуск `canonicalLat` `[G]`.** `bake.hpp` принимает широту в
    `[-π/2 − kLatEps, +π/2 + kLatEps]` с `kLatEps = 1e-12`: узкий допуск
    поглощает fp-округление на полюсах, входы за пределами `±(π/2 + 1e-12)`
    отвергаются (буквальный B5 применяется modulo этот eps; без silent wrap).
    Закрыто в cleanup-батче по R11 LOW.

---

## 2.1 P0 scope vs full M1–M10 (что ВНЕ P0-среза → W13+)

Ниже — явный перечень того, что **НЕ входит** в P0-срез и запланировано на
следующие волны W13+. P0 закрывает: M1 (AST/компилятор/валидатор/evaluator на
C++-эквивалентах), M2-prep (синтетический цилиндрический TIN), M3/M4 на **уровне
FlowGraph** (surface routing + breaching + CONNECTS mixed graph), M10-prep (SHM
wire + runtime ChunkGen). Перечисленное ниже — remainder, а не дефект P0.

- **Stage 5 RiverNetwork extraction — ВНЕ P0 (W13+).** Извлечение речной сети
  (порог `A_crit`, порядки Strahler, полилинии, mixed-маршрут
  Surface→Ponor→Sub→Spring→Surface) не реализовано. Критерий M3/M4 «речная сеть
  извлечена» в P0 **НЕ закрыт**: `bakeToArena` (W11) принимает **синтетические**
  `RiverReachInput` (upstream/downstream FLOW_NODE id, polyline на universal
  cover, strahler, kind), которые фикстуры/тесты подают вручную; `RIVER_REACH`
  в SHM пишется как есть.
- **M5–M9 (Stage 6–10) — ВНЕ P0 (W13+).**
  - M5 stream power (Stage 6);
  - M6 thermal erosion (Stage 7);
  - M7 particle hydraulic (Stage 8);
  - M8 streamlines + meanders (Stage 9);
  - M9 sedimentation (Stage 10).
  В P0 есть только транспорт/хранение результата эрозии: `EROSION_POINT[]`
  (RBF, W12), `TIN_VERTEX.erosionDelta` (W11 SHM bake) и секции
  `RIVER_REACH`/`POLYLINE_POINT`; сами физические стадии не считаются.
- **Adaptive TIN (Stage 2) — ВНЕ P0 (W13+).** Плотность триангуляции
  пропорционально кривизне `h1_bake` не реализована. P0 использует синтетический
  цилиндрический TIN (`tin_synthetic.hpp`, W8) и runtime `TinRebuilder` (W12,
  M2/M3 remainder): в тестах rebuilder — детерминированный синтетический TIN W8.
- **C1/B1 YAML-адаптер — ВНЕ P0 (W13+).** `yaml-cpp`/`fkYAML` нет в std-only
  зависимостях. P0 компилирует C++ AST-эквиваленты `MapConfig`; файлы
  `tests/fixtures/noise/base.yaml`, `europa.yaml` — эталон/данные, тесты их не
  парсят как YAML (см. §2.17).
- **gabor/simplex minimal kernels (M1-B smoke) — remainder; решает owner/PVU.**
  `include/riftfall/sgm/noise/plugins/gabor.hpp` в шапке прямо заявляет «NOT
  production Gabor model» (минимальное oriented Gabor-like ядро: нет
  impulse-based Gabor convolution/impulse sampling, surface noise, per-impulse
  phase/amplitude/width distributions); `simplex.hpp` — «NOT final production
  simplex» (детерминированный std-only gradient noise). Это осознанные M1-B
  smoke-ядра с точным `NoisePlugin` ABI; замена на канонические ядра spec v2.0 —
  W13+. Открытый вопрос: принять текущие ядра для P0 или заменить (см. §3 п.8).

---

## 3. Открытые вопросы (owner / PVU / AVU)

| # | Вопрос | Кому | Текущее состояние |
|---|---|---|---|
| 1 | B4 vs Stage 4 literal `accumulate`: квалифицировать B4 (functional routing, out-degree <= 1) или делить массу при ветвлении | owner / PVU | OPEN; W9 сохраняет буквальный accumulate, тесты наблюдают 9/8 и 11/8 для ветвления |
| 2 | Хранение границ под warp: `polyline` unwarped + warp только query vs искривление границ `warp(p)` при записи/SHM (§246/§248) | owner / PVU / W11-W12 | OPEN (см. §2.12) |
| 3 | W3-seam для `gabor`, `simplex`, `value`, `perlin`, `ridged_simplex`: периодизация по lon как у curl | PVU / W3-follow-up | OPEN; разрыв на seam остаётся |
| 4 | C1/B1 YAML-адаптер (`yaml-cpp` в зависимостях, `parse_params` + `YAML::Node`) | owner / PVU | P1, вне P0 → W13+; заглушки и фикстуры-эталон готовы |
| 5 | M10 chunk streaming/grid и M2/M3 адаптивная триангуляция (`TinRebuilder`) | PVU | remainder W13+; W12 отдаёт полный macro-результат, адаптивный TIN использует синтетику |
| 6 | CMake/MSVC offline build M1-D2 (offline CMake-путь на MSVC) | PVU / AVU | CLOSED (Fix-R13): MSVC 19.42.34436 (VS 2022 Community, NMake Makefiles, `-DRIFTFALL_BUILD_STAGE1=OFF -DRIFTFALL_BUILD_NOISE_OFFLINE=ON -DRIFTFALL_DEPS_DIR=E:/Sessions/service_sim_topology/deps`) — 12/12 suite собраны, flecs auto-detected (`flow_connects`, `bake_shm`, `runtime`); `ctest` 12/12 PASS. Full stage1 CMake path (contracts/FetchContent) не проверялся — вне P0/M1-D2 offline |
| 7 | Подтвердить объём M3/M4: принять FlowGraph-level (surface routing + breaching + CONNECTS mixed graph + синтетические rivers в SHM) как закрытие M3/M4 в P0 или требовать Stage 5 RiverNetwork extraction (`A_crit`, Strahler, полилинии, mixed Surface→Ponor→Sub→Spring→Surface) уже в P0 | owner / PVU | OPEN; P0-код считает M3/M4 закрытым на FlowGraph-level, Stage 5 запланирован W13+ (см. §2.1) |
| 8 | gabor/simplex минимальные ядра M1-B (шапки: «NOT production Gabor model» / «NOT final production simplex»): принять для P0 или заменить каноническими ядрами spec v2.0 | owner / PVU | OPEN; текущие ядра — M1-B smoke-путь с точным `NoisePlugin` ABI, замена W13+ (см. §2.1) |

---

## 4. Честность тестов и сборки

- **WSL Debian, g++ 14.2.0**, флаги
  `-std=c++20 -O1 -Wall -Wextra -Wpedantic -Werror -I include -I <doctest>`
  (flecs — амальгама `flecs.c`/`flecs.h` для flecs-сьютов `flow_connects`,
  `bake_shm`, `runtime`). После cleanup-батча и Fix-R12/Fix-R13 все 12 сьютов
  PASS; счётчик `bake_shm` обновлён прогоном Fix-R14 (новая проверка
  FLOW_NODE↔TIN alignment):

  | Сьют | test cases | assertions |
  |---|---|---|
  | `test_cyl_coord` | 8 | 188 |
  | `test_sgm_noise_core` | 17 | 272 |
  | `test_noise_plugins_builtin` | 16 | 471 |
  | `test_noise_stack_compiler` | 24 | 594 |
  | `test_noise_validator` | 22 | 603 |
  | `test_noise_evaluator` | 62 | 857 |
  | `test_noise_stack_fixtures` | 19 | 939 |
  | `test_tin_flow` | 39 | 3941 |
  | `test_plate_voronoi` | 45 | 34486 |
  | `test_flow_connects` | 31 | 4262 |
  | `test_bake_shm` | 39 | 4653 |
  | `test_runtime` | 38 | 7208 |

  Счётчики 12 сьютов сверены по фактическому выводу (WSL g++ 14.2.0 и MSVC
  19.42.34436 offline CMake build — числа совпадают). Прирост относительно
  W12-базы: `noise_stack_fixtures` 18/808 → 19/939
  (control-тест изоляции `new_ice_detail`, count/drift-инварианты, README),
  `tin_flow` 38/3920 → 39/3941 (тест TIN-Ponor с нормальным surface-next),
  `plate_voronoi` 45/33407 → 45/34486 (oracle kb ∈ [-2,2], m ∈ [-5,5], N=13/16/20/24),
  `bake_shm` 37/4601 → 38/4623 (тест широтного допуска ±1e-12) → 39/4653 (Fix-R14:
  test case FLOW_NODE/TIN alignment: size/id/pos/elevation mismatch + seam-wrap ok),
  `runtime` 33/6018 → 38/7208 (W12 runtime ChunkGen suite).
  `noise_evaluator` 62/857 — счётчики без изменений после rename `near` → `approxEq`.
  Fix-R14 точечно перепроверен на WSL g++ 14.2.0 (-O1 -Wall -Wextra -Wpedantic
  -Werror): `test_bake_shm` 39/4653 PASS, `test_runtime` 38/7208 PASS,
  `test_flow_connects` 31/4262 PASS; `bake.hpp` компилируется standalone TU без
  flecs (`-I include`, без `flecs.o`).

- **MSVC:** rename идентификаторов `near`/`far` в тестах (`test_noise_evaluator.cpp`,
  `test_noise_stack_fixtures.cpp`, `test_runtime.cpp`: `near` → `approxEq`;
  `test_plate_voronoi.cpp`: локальная `far` → `farPoint`) выполнен в
  cleanup-батче (R11), чтобы макросы `near`/`far` из `windows.h` (через
  flecs/doctest/win headers) не ломали компиляцию. Подтверждено реальным
  прогоном Fix-R13 (см. M1-D2 ниже): все 12 сьютов компилируются и проходят
  под MSVC 19.42.34436; в наших заголовках/тестах предупреждений нет (C4244
  `double`→`float` в `test_noise_evaluator.cpp` закрыт явными
  `static_cast<float>`; остаётся только third-party `flecs.h` C4127, не
  трогался).
- **CMake/MSVC offline build M1-D2 (Fix-R13):** offline CMake configure+build
  выполнен под MSVC 19.42.34436 (VS 2022 Community, NMake Makefiles,
  `-DRIFTFALL_BUILD_STAGE1=OFF -DRIFTFALL_BUILD_NOISE_OFFLINE=ON
  -DRIFTFALL_DEPS_DIR=E:/Sessions/service_sim_topology/deps`, build dir
  `Q:\Temp\riftfall-build-offline`, source — UNC
  `\\workstation\e\...\Riftfall-SGM-clone`): 12/12 suite собраны, flecs
  auto-detected (`flow_connects`, `bake_shm`, `runtime`), сборка exit 0;
  `ctest --output-on-failure` — 12/12 Passed, exit 0 (счётчики — таблица выше).
  В рамках Fix-R13 закрыт MSVC-специфичный дефект `fixtureRoot()` в
  `tests/test_noise_stack_fixtures.cpp`: MSVC отдаёт UNC `__FILE__` с одним
  ведущим `\` (`\workstation\e\...`), и `std::filesystem` трактует его как
  root-relative; добавлена восстановленная UNC-форма кандидата (`\\workstation\e\...`)
  с проверкой обоих вариантов (ветка только для строки, начинающейся с ровно
  одного `\`, POSIX не затрагивается). Full stage1 CMake path
  (contracts/FetchContent) не проверялся — вне P0/M1-D2 offline.
- **Header standalone:** заголовки `bake/bake.hpp`, `bake/shm_layout.hpp`,
  `tin/flow_graph.hpp`, `runtime/chunk_gen.hpp` — header-only/std-only;
  компилируются отдельным TU без flecs-включений (проверено в данной чистке:
  `include` без `-Iflecs_distr` и без flecs.o; повторно подтверждено после
  Fix-R14 для `bake/bake.hpp`).
- **Cleanup-батч (non-blocking findings R6/R9/R10/R11):** без изменения
  production-поведения закрыты — R11 LOW широтный допуск (документирован `[G]` +
  тест), R9 P3-1/P3-4 cwd-robust `fixtureRoot` + custom `main(argv)` + опечатка
  README, R9 P3-2 count/drift-инварианты (комментарий-независимые) и негативные
  проверки, R9 P3-3 изоляция runtime-вклада `new_ice_detail` контрольной
  конфигурацией, R6 F4 устаревший комментарий warp, R6 F1 сужение формулировки
  Ponor, R10 O1/O2 расширение oracle (kb ∈ [-2,2], m ∈ [-5,5], N=13..24), R11
  rename `near`/`far` для MSVC.

---

## 5. Срезы/коммиты P0 (ветка `agent/l1-l3-work`)

Актуальные хеши из `git log --oneline` (HEAD `8f13dd4`; Fix-R14 — правки в
рабочем дереве поверх `8f13dd4`, не закоммичены):

| Срез | Коммит | Содержание |
|---|---|---|
| Spec v2.0 | `00d273d` | `docs(spec): restore full C++ v2.0 specification verbatim (B2 closed)` |
| W0 | `6bb8970` | `build(cmake): additive offline std-only noise/generator test path (P0 W0 / M1-D2)` |
| W1 | `45ac56c` | `feat(core): CylCoord, Result<T>, StageMask, NodeKind/FlowEdgeKind (P0 W1)` |
| W2 | `479a23e` | `feat(noise): W2 plugin interface 6.2/seed resolver 6.5 on core types + gabor/simplex spec params` |
| W3 | `48959de` | `feat(noise): W3 builtin plugins value/ridged_simplex/perlin/curl + builtin suite` |
| W4 | `caa4ee9` | `feat(noise): W4 NoiseStack AST + header-only compiler (6.3-6.4/6.7, yaml_hash fnv1a64)` |
| Fix-R1 | `ae417a5` | `docs/test: close Rev R1 minors - stage.hpp stale comment and vector include (P0 Fix-R1)` |
| W5 | `6503690` | `feat(noise): W5 core validator (11 rules 6.7, plugin.validate, Annex B harness)` |
| Fix-R2 | `dbe892d` | `fix(noise): close Rev R2 findings - strict parse hook, parent version, rule10 map, canonical/2 (P0 Fix-R2)` |
| Fix-R3 | `f876a5a` | `fix(noise): close Rev R3 findings on W5 validator (P0 Fix-R3)` |
| W6 | `7d09839` | `feat(noise): W6 NoiseStackEvaluator (bake/runtime routing, masks, apply, post, warp, B16)` |
| W7 | `789fde5` | `test(fixtures): W7 noise stack fixtures 6.3-6.4 + end-to-end fixture suite` |
| W8 | `730e6f8` | `feat(tin): W8 cylindrical TIN + synthetic builder + surface FlowGraph (breaching, topo, accumulate)` |
| Fix-R4 | `cb8ece2` | `fix(noise): close Rev R4 findings - terrace range, periodic curl, guards (P0 Fix-R4)` |
| Fix-R5 | `41d9510` | `fix(tin): close Rev R5 findings - full lon span, Ponor breaching exemption, tests (P0 Fix-R5)` |
| W9 | `9ebd82f` | `feat(flow): W9 CONNECTS (flecs v4.0.4) + subterranean/portal flow, Ponor/Spring, mixed buildFlowGraph` |
| W10 | `60ff5c4` | `feat(plate): W10 M2-native cylindrical Voronoi plates (Delaunay on universal cover, boundaries, h_tect)` |
| Fix-R7 | `0240baf` | `fix(flow): close Rev R7 findings - TIN Ocean, ConnectGraph safety, connect_id contract, B4 note (P0 Fix-R7)` |
| Fix-R8 | `557eb0e` | `fix(plate): close blocking Delaunay multi-lift/multi-component bug + oracle sweeps (P0 Fix-R8)` |
| W11 | `b6ea53a` | `feat(bake): W11 SHM bake 4.3 - SoA VectorArena, canonical LE wire, NOISE_STACK_HASH gate` |
| W12 | `ac3b3a9` | `feat(runtime): W12 runtime ChunkGen - hash gate, sparse/full TIN, RBF + h composition, rivers/caves` |
| P0 Cleanup | `6ba8377` | `docs/test: P0 cleanup - close R6/R9/R10/R11 non-blocking findings + spec-errata doc`; non-blocking findings R6 (F1/F4), R9 (P3-1..P3-4), R10 (O1/O2), R11 (LOW lat tol, near/far rename), этот документ; **без изменения production-поведения** (комментарии/доки/тесты + rename) |
| Fix-R12 | `50d2249` | `fix(runtime): close Rev R12 findings - RBF eps guard, TinRebuilder validation, cached metadata (P0 Fix-R12)`; **меняет production/runtime-поведение** (RBF eps guard, TinRebuilder validation, cached metadata) |
| Fix-R13 | `8f13dd4` | `test/docs: Fix-R13 - MSVC UNC __FILE__ fixtureRoot, C4244 casts, errata M1-D2 (ctest 12/12)` |
| Fix-R14 | рабочее дерево поверх `8f13dd4` (не закоммичен) | закрытие findings aud-dept-p0: errata F1–F3 (P0 scope vs M1–M10 в §2.1, gabor/simplex remainder, HEAD/commit sync), F4 FLOW_NODE↔TIN alignment (`bake/bake.hpp` `[G]` 6 + `detail::kFlowNodePosTol=1e-9`/`kFlowNodeElevTol=1e-4f`, тесты в `test_bake_shm`), stale comment `connect_graph.hpp`; **меняет production-hardening** (bake проверяет alignment), для согласованных входов формат/результат не меняются |

Примечания к таблице:

- Отдельного коммита `Fix-R6` в истории нет: R6-замечания были non-blocking
  (косметика/документация) и закрыты в P0 Cleanup (`6ba8377`) вместе с R9–R11.
- Таблица упорядочена по логическим срезам W0–W12 + Fix-R1…R14; фактический
  линейный `git log --oneline` (новые сверху) на HEAD `8f13dd4`: Fix-R13
  (`8f13dd4`), Fix-R12 (`50d2249`), P0 Cleanup (`6ba8377`), W12 (`ac3b3a9`),
  W11 (`b6ea53a`), Fix-R8 (`557eb0e`), W7 (`789fde5`), Fix-R7 (`0240baf`),
  W10 (`60ff5c4`), W9 (`9ebd82f`), Fix-R5 (`41d9510`), Fix-R4 (`cb8ece2`),
  W8 (`730e6f8`), W6 (`7d09839`), Fix-R3 (`f876a5a`), Fix-R2 (`dbe892d`),
  W5 (`6503690`), Fix-R1 (`ae417a5`), W4 (`caa4ee9`), W3 (`48959de`),
  W2 (`479a23e`), W1 (`45ac56c`), W0 (`6bb8970`), spec v2.0 (`00d273d`).
  До `00d273d` есть до-P0 история (в таблицу не входит).
- P0 Cleanup (`6ba8377`) не меняет production-поведение; Fix-R12 (`50d2249`)
  меняет runtime-поведение; Fix-R13 (`8f13dd4`) — тесты/доки MSVC; Fix-R14 —
  hardening `bakeToArena` (alignment) + доки/тесты.
- Устаревшие формулировки «рабочее дерево» для Cleanup сняты: cleanup и
  Fix-R12/R13 — реальные коммиты; в рабочем дереве поверх HEAD только Fix-R14
  (in-place, без commit по регламенту Fix-R14).

---

## 6. Ссылки (источники истины в коде)

- `include/riftfall/sgm/bake/bake.hpp` — `[G]` 1–12 (входы, Q2/Q4, B3/B5/B6/B7/
  B8/B18, `kLatEps`, `verifyNoiseHash`, FLOW_NODE↔TIN alignment: `kFlowNodePosTol`
  = 1e-9 rad seam-aware, `kFlowNodeElevTol` = 1e-4f).
- `include/riftfall/sgm/bake/shm_layout.hpp` — `[G]` 1–10 (wire `RFVSGMA2`, поля
  Q2, `tin_vertex_total`, `map_id`).
- `include/riftfall/sgm/runtime/chunk_gen.hpp` — `[G]` 1–9 (gate, Q4 rebuild,
  h-композиция, rivers/caves, полный macro-result).
- `include/riftfall/sgm/runtime/rbf.hpp` — `[G]` 1–6 (Shepard IDW).
- `include/riftfall/sgm/tin/flow_graph.hpp` — `[G]` 1–9 (surface routing,
  breaching, Ponor exclusion, B1 tension, B4 helper).
- `include/riftfall/sgm/flow/connect_flow.hpp`, `flow/connect_graph.hpp` — `[G]`
  Q2/Q3, классификация Ponor/Spring, duplicate-collapse, Ocean-outgoing fail,
  B4 caveat.
- `include/riftfall/sgm/plate/cylinder_voronoi.hpp`,
  `plate/plate_tectonics.hpp` — `[G]` Delaunay на universal cover, per-component
  границы, warp hook (OPEN).
- `include/riftfall/sgm/noise/noise_stack_compiler.hpp`,
  `noise/noise_validator.hpp`, `noise/noise_evaluator.hpp`, `noise/plugins/*.hpp`,
  `core/stage.hpp` — Q1, parser hook/C1, правила 1–11, стадии, B16, seam curl.
- `tests/fixtures/noise/README.md` — данные/эталон фикстур и errata §6.3/§6.4.
