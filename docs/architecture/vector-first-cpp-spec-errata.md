# Errata / decisions: vector-first C++ (full M1–M10: W0–W18, W7, Fix-R1…R16, W19, W20, W21, W22, W23, W25 F7/F10, W26 F14)

**Статус:** сводный документ errata/decisions/open-questions для владельца, ПВУ и АВУ.
**База:** `docs/architecture/vector-first-cpp-spec-v2.md` (spec v2.0, коммит `00d273d`) и
owner decisions Q1–Q4 + owner п.5 «Да» (W23); реализация — `include/riftfall/sgm/**`,
тесты — `tests/test_*.cpp`, срезы W0–W18 (включая отдельный W7), fix-срезы Fix-R1…R16,
финальный fix-wave W19 (по findings `aud-dept-full`), W20 (production Gabor/Simplex),
W21 (split accumulation, owner variant C), W22 (явный `structureSeed` плит, независимый
от noise `generator_seed`) и W23 (warp границ плит: `PLATE_BOUNDARY.polyline` =
`warp^{-1}`(Voronoi edges) в p-space, согласованы с `plateAt`, owner п.5 «Да») и W25 (F7 plate site distribution, F10 sedimentation multi-reach blending) на ветке
`agent/l1-l3-work` (**HEAD `13931a8`** = W22; W23 — этот документ + код/тесты, in-place
поверх `13931a8`; Fix-R6 не существует — его замечания закрыты в P0 Cleanup).
**Статус реализации:** full M1–M10 implemented (W0–W18, W7, Fix-R1…R16, W19, W20, W21,
W22, W23, W25); P0-история сохранена в §5.

Документ фиксирует:

1. owner decisions Q1–Q4 (что владелец решил иначе, чем буквально написано в spec);
2. spec errata — расхождения реализации с spec v2.0;
3. `[G]`-решения — места, где spec оставляла свободу/неоднозначность и решение принято
   и задокументировано в шапках соответствующих заголовков;
4. **статус реализации вех M1–M10** (что реализовано и где) — §2.1; **новые модули
   W13–W18** и их ключевые `[G]` — §2.2;
5. открытые вопросы к владельцу/ПВУ/АВУ;
6. честный статус тестов и сборки;
7. таблицу коммитов/срезов (P0 + W7 + Fix-R1…R16 + W13–W26).

Все утверждения ниже сверены с шапками кода (`bake.hpp`, `shm_layout.hpp`,
`chunk_gen.hpp`, `rbf.hpp`, `flow_graph.hpp`, `connect_flow.hpp`, `connect_graph.hpp`,
`cylinder_voronoi.hpp`, `plate_tectonics.hpp`, `noise_stack_compiler.hpp`,
`noise_validator.hpp`, `noise_evaluator.hpp`, `curl.hpp`, `gabor.hpp`, `perlin.hpp`,
`stage.hpp`, `types.hpp`, а также `river_network.hpp`, `streamlines.hpp`,
`erosion/{stream_power,thermal,particle_erosion,sedimentation}.hpp`,
`tin_adaptive.hpp`, `h1.hpp`, `yaml_subset.hpp`, `map_config_loader.hpp`,
`plugin_params_adapter.hpp`) и с `git log`.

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

4. **B4 (Σ Ocean accum == |V|) vs Stage 4 literal accumulate — CLOSED W21
   (owner decision «2. Вариант C»).** `FlowGraph::accumulate` (W8) раньше
   сбрасывал накопление в 1.0 и добавлял **полное** накопление по каждому
   исходящему ребру; при ветвлении (out-degree > 1, например cave entrance на
   склоне сохраняет surface-ребро и получает Subterranean-ребро) масса
   дублировалась, и сумма по Ocean превышала `|V|` (тесты честно наблюдали 9/8
   и 11/8). Решение владельца: **вариант C — равное деление массы между
   исходящими рёбрами**. W21: out-degree `k == 0` — нет распространения;
   `k == 1` — literal Stage 4 (`acc[to] += acc[v]`, functional routing не
   изменился); `k > 1` — `share = acc[v] / k` каждому исходящему ребру
   (параллельные/дублирующие рёбра считаются отдельными долями); рабочий
   буфер `double`, запись `float`. Следствие: **B4 выполняется для любого
   DAG, где все узлы достигают Ocean (`allReachOcean`), независимо от
   ветвления**; Stage 4 literal заменён owner-approved вариантом C
   (`flow_graph.hpp` `[G]` 10, `connect_flow.hpp` `[G]` 8). `massConserved()` —
   проверка B4; `allNonOceanSingleOut()` и `branchingNodes()` остаются
   диагностическими помощниками (не предусловие B4). Тесты: 9/8 → 8/8,
   11/8 → 8/8; см. §2 п.21.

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
    `TIN_VERTEX.erosionDelta` не выводятся один из другого). Ядро/радиус RBF
    решены `[G]` как Shepard IDW (см. §2.11 и §3 #4; владелец может пересмотреть).
    Fix-R15 `[Г]` 10 расширяет runtime опциональным `h_tect`:
    `h_bake = finite_float(hTect(p) + evaluator.evaluate_bake(p))` при non-null
    `tectonics` (default `nullptr` — прежняя noise-only формула бит-в-бит).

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
    конечный `>= 0` (0 = без ограничения). W19 F12 `[G]` 7: веса нормируются на
    `maxWeight` (`w_i/maxWeight ∈ (0,1]`) до суммирования, чтобы при
    `eps = 1e-150` и экстремальном `deltaZ` (1e30..1e38) `w*deltaZ` не
    переполнял double в `inf` (иначе `inf/inf = NaN -> 0.0f`); результат
    нормированного IDW не меняется, обычные кейсы прежние. Выбор ядра/радиуса
    зафиксирован `[G]` (Shepard IDW); см. §3 #4 — владелец может пересмотреть
    решение.

12. **Stage 0 warp границ — query-warp W19 + искривлённые границы W23 (CLOSED).**
    Модель запроса: `plateAt(p) = Voronoi(warp(p))`; `warp(p)` применяется к
    query (`warpPoint(p)`), Voronoi/`plateAt` считаются в warped-координатах.
    W19 F3: `pipeline::makeCurlPlateWarp` строит `PlateTectonics::WarpFn` из
    curl-плагина (та же схема, что W6 `apply_warps_`: `psi = curlPlugin.evaluate`,
    центральные разности `eps=1e-4` с wrap-safe соседями, `u_lon = dpsi/dlat`,
    `u_lat = -dpsi/dlon`, `displacement = amplitude * u`, clamp `±0.5` рад,
    canonical output) и устанавливается на `PlateTectonics` в `test_full_pipeline`.
    Рекомендация amplitude 5–10% размера плиты — **не enforcement**.
    **W23 (owner п.5 «Да», §3 #8 CLOSED):** следствие query-warp — реальная
    граница A/B в p-space есть **прообраз** `warp^{-1}(VoronoiEdge_AB)`, а не
    `warp(VoronoiEdge)`. `PlateTectonics` при активном warp (явное поле
    `PlateTectonicsConfig::warp` на build или `setWarp()` post-build; `clearWarp()`
    возвращает unwarped) строит `map_.boundaries` в p-space:
    - для каждой Voronoi-компоненты (per-component, W10/Fix-R8) и каждой
      точки `q` (после ресемплинга до `max(boundarySamples, 17)` [G] для
      точности кривой) решается `p = warp^{-1}(q)` детерминированным
      fixed-point: `p_{k+1} = wrap(p_k + wrapSigned(q - warp(p_k)))`,
      wrap-aware lon, clamp lat, до 64 итераций, критерий невязки `<= 1e-11`
      рад; при нерастягивающем (патологическом) warp — best-iterate fallback [G];
      у полюсов выходной clamp `makeCurlPlateWarp` может делать pole-adjacent
      target lat недостижимым — это документированный предел [G] (см. тесты
      на точки вдали от полярной зоны);
    - точка 0 канонична `[0, 2π)`, последующие unwrap к ближайшему образу
      (`|Δlon| < π`, B6), lat strip `[-π/2, π/2]`, `polyline >= 2`;
    - нормаль A→B warped-компоненты — геометрическая нормаль warped-полилинии в
      середине (перпендикуляр к локальной касательной), ориентированная
      детерминированно так, чтобы смещение к B делало siteB ближе (эквивалентно
      `plateAt == B` вдали от тройных точек); convergence пересчитывается
      `classifyConvergence(dm, n)` (коды 0/1/2, полярность A→B прежняя);
    - `plateAt(p) = Voronoi(warp(p))` не изменён;
    - `distanceToBoundary(p, boundary)` и `hTect(p)` измеряются в p-space от
      канонического p до warped-полилинии (БЕЗ дополнительного `warpPoint(p)`):
      `pid = plateAt(p)`, ridge по incident CONVERGENT warped-компонентам;
      поэтому `hTect(p) != base.hTect(warp(p))` в общем случае;
    - `PlateNoiseContext::distanceToBoundary`/`orientation "boundary"` используют
      те же p-space расстояния до warped-границ; `plateIdAt/plateTypeAt/
      orientation from_plates` по-прежнему warp-aware через `plateAt`;
    - без warp (empty hook / identity) границы unwarped и поведение W10/W22
      бит-идентично; `setWarp/clearWarp/warpPoint` API сохранены.
    SHM `PLATE_BOUNDARY` пишет уже warped-полилинии p-space (W11/SHM).

13. **W3-seam: все W3-плагины периодичны по lon (CLOSED W19 F1).**
    `curl` после Fix-R4 использует цилиндрическое вложение
    (`x = cos(lon)·f`, `y = sin(lon)·f`, `z_axial = (lat+z)·f`). W19 переводит
    на ту же схему `simplex`, `value`, `perlin`, `ridged_simplex`: каждый
    octave сэмплирует 3D-ядро в `(cos(lon)·f, sin(lon)·f, (lat+z)·f)`, где
    `f` — octave-частота (локальный масштаб дуги совпадает с прежним
    `lon·f`; z aux складывается в осевую координату, как у curl). `gabor`
    использует периодическое хордовое вложение (окно в касательном базисе
    цилиндра в точке lon=0): `t_lon = sin(lon)`, `t_lat = lat`,
    `n = 1 - cos(lon)`;
    `u = t_lon·cosθ + t_lat·sinθ`, `v = -t_lon·sinθ + t_lat·cosθ`,
    `cross = v·anisotropy`,
    `envelope = exp(-(u² + cross² + n²)/(2σ²))`,
    `carrier = cos(2π·frequency·u + phase + seed_phase)`,
    `value = envelope·carrier`; при lon~0 `t_lon ~ lon`, `n² ~ lon⁴/4` —
    совпадает с прежним плоским ядром до первого порядка, а `n²` подавляет
    ghost на антиподе; orientation/fallback/anisotropy/phase/sigma сохранены.
    Все пять плагинов периодичны на seam `lon = 0/2π` и непрерывны (тесты
    `test_noise_plugins_builtin`, `test_noise_evaluator`); значения изменились
    (не были запинены). `curl` не менялся.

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

16. **W12 — full macro result, без chunkCoord/grid (M10 transport remainder).**
    §7 не определяет разбиение на чанки; `generate()` возвращает полный
    macro-результат (весь TIN), без изобретённых `chunkCoord`/сетки
    (streaming/разбиение — M10 remainder: chip streaming, `readMacroSlice`, `mmap`,
    chunk-сетка не реализованы). Адаптивная триангуляция по кривизне (M2/M3)
    закрыта в W16: `tin/tin_adaptive.hpp` (`buildAdaptiveTin`, centroid split);
    контракт runtime `TinRebuilder` (W12) для Sparse остаётся.

17. **C1/B1 YAML-адаптер (P0: отсутствует → закрыто W17).** В P0 `yaml-cpp`/`fkYAML`
    не входили в std-only зависимости; `parse_params(const YAML::Node&)` в плагинах —
    честные заглушки «requires yaml-cpp adapter», фикстуры `tests/fixtures/noise/*.yaml`
    были только данными/эталоном (тесты их не парсили как YAML). **Статус W17:**
    реализован std-only файловый путь `noise/yaml_subset.hpp` →
    `noise/map_config_loader.hpp` → `noise/plugin_params_adapter.hpp`; фикстуры
    читаются из файлов, паритет `yaml_hash` проверен в `test_yaml_loader` и
    `test_full_pipeline`. `parse_params(YAML::Node)` остаются заглушками (yaml-cpp
    по-прежнему нет); файловый путь идёт через `ParamValue` adapter
    (`CompileOptions::parse_params` hook). См. §2.1–§2.2.

18. **Широтный допуск `canonicalLat` `[G]`.** `bake.hpp` принимает широту в
    `[-π/2 − kLatEps, +π/2 + kLatEps]` с `kLatEps = 1e-12`: узкий допуск
    поглощает fp-округление на полюсах, входы за пределами `±(π/2 + 1e-12)`
    отвергаются (буквальный B5 применяется modulo этот eps; без silent wrap).
    Закрыто в cleanup-батче по R11 LOW.

19. **W19 fix-wave по `aud-dept-full` (F1–F14).** F1 (seam-периодизация W3,
    §2.13), F3 (curl warp в plate hook/full_pipeline, §2.12), F12 (RBF
    overflow guard, §2.11), F13 (`RuntimeChunkGen::create` вызывает
    `noise::validate_plan(plan)` с дефолтным `ValidationContext` до RBF/
    evaluator/TIN-работы; ошибка с префиксом
    `noise_evaluator/validate_plan`; `chunk_gen.hpp` `[G]` 11, 12 —
    TinRebuilder для Sparse+tectonics обязан замыкать тот же `h_tect`, что и
    bake, иначе create падает на elevation mismatch; `create()` вызывает
    validate_plan после arena/hash/map_id гейтов, поэтому tampered arena
    по-прежнему сообщает arena/gate-ошибку первой), F11 (stale docs:
    fixtures README/yaml-комментарии, `bake.hpp` rivers W13, эта errata) —
    закрыты W19. F2 закрыт W20 (§2 п.20); F4 закрыт W21 (split accumulation,
    §2 п.21); F6 закрыт W22 (явный `structureSeed` плит, §2 п.22); F5
    остаётся OPEN/известное ограничение (см. §3 #18); F14 → CLOSED W26 (см. §3 #30);
    F7 (#23) и F10 (#26) закрыты W25 (см. §2 п.24, §3 #23, #26).
    Явный список остающихся open items (без ложного green):
    - **F2** CLOSED W20: gabor/simplex minimal kernels заменены production-ядрами
      (sparse-convolution Gabor + canonical 2D/3D Simplex, §2 п.20, §3 #10);
    - **F4** CLOSED W21: split accumulation вариант C — равное деление массы по
      out-edge, B4 безусловно для DAG с `allReachOcean` (§2 п.4/п.21, §3 #7);
    - **F6** CLOSED W22: `structureSeed` плит вынесен явно и независим от noise
      `generator_seed`; §9.2 structure same проверен на геометрии плит (§2 п.22,
      §3 #12);
    - **#8** CLOSED W23 (owner п.5 «Да»): `PLATE_BOUNDARY.polyline` =
      `warp^{-1}`(Voronoi edges) в p-space, согласованы с `plateAt`; convergence по
      warped-нормали; `distanceToBoundary`/`hTect`/`PlateNoiseContext` в p-space;
      amplitude 5–10% плиты — рекомендация, не enforcement (§2 п.12/п.23, §3 #8);
    - **F5** M10 transport remainder: `chunkCoord`/сетка, `readMacroSlice`, `mmap`,
      chip streaming (§3 #18, §2.16);
    - minor **F14** — известное ограничение (§3 #30); **F7 (#23)** и **F10 (#26)** → CLOSED W25 (см. §2 п.24, §3 #23, #26);
    - **full stage1 CMake path** (contracts/FetchContent) не прогонялся (§3 #22);
    - `parse_params(YAML::Node)` — заглушки (yaml-cpp нет; файловый путь W17
      работает через `ParamValue` adapter, §2.17, §3 #19).

20. **W20 — production Gabor + Simplex (закрывает F2, owner «Заменить»; §3 #10).**
    - `noise/plugins/simplex.hpp`: канонический Simplex 2D/3D + FBM. `[Г]` 2D:
      `F2=(sqrt(3)-1)/2`, `G2=(3-sqrt(3))/6`, 3 симплекс-угла,
      `n_k=(0.5-|r_k|^2)^4 * dot(g_k,r_k)`, `value2D=70*sum(n_k)`, 8 канонических
      градиентов (диагонали+оси); 3D: `F3=1/3`, `G3=1/6`, 4 угла,
      `value3D=32*sum(n_k)`, 12 канонических градиентов (рёбра куба); градиент —
      `splitmix64(FNV-1a domain "simplex", seed, целочисленные simplex-координаты,
      octave) % 8` (2D) / `% 12` (3D); вход clamp `±1e9`. FBM:
      `f_o=frequency*lacunarity^o`, `a_o=gain^o`,
      `(x,y,z_axial)=(cos(lon)*f_o, sin(lon)*f_o, (lat+z)*f_o)`,
      `value=sum(a_o*v3D)/sum(a_o)`, clamp `[-1,1]`; octaves `[1,8]` (`<=0 -> 3`),
      invalid fields -> defaults, non-finite -> 0. API сохранён: id `"simplex"`,
      `StageMask::Both`, `SimplexParams` (1.0/3/2.0/0.5), validate/default_params/
      parse stub/`REGISTER_NOISE_PLUGIN`.
    - `noise/plugins/gabor.hpp`: настоящий sparse-convolution Gabor (Lagarias-style,
      jittered lattice на цилиндре). `[Г]`: `cell=1.5*sigma`,
      `M=clamp(round(2*pi/cell),1,65536)`, `dlon=dlat=2*pi/M`; ячейка `(a,b)`
      (lon-индекс `a` по модулю `M`) -> `h=splitmix64(FNV-1a domain "gabor::cell",
      seed, a, b)`; 4 uniform из `h`: импульс
      `lon_i=(a+0.5+(r1-0.5))*dlon`, `lat_i=(b+0.5+(r2-0.5))*dlat`,
      weight `w_i=2*r3-1`, phase `phi_i=2*pi*r4`; `dlon=wrapSigned(p.lon-lon_i)`
      в `[-pi,pi]`, `dlat=p.lat-lat_i`; поворот theta:
      `u=dlon*cos(theta)+dlat*sin(theta)`, `v=-dlon*sin(theta)+dlat*cos(theta)`;
      `rho^2=(u/sigma)^2+(anisotropy*v/sigma)^2`; envelope `E_i=exp(-rho^2/2)`
      (= `exp(-pi*(a^2 u^2+b^2 v^2))`, `a=1/(sqrt(2*pi)*sigma)`,
      `b=a*anisotropy`), carrier `C_i=cos(2*pi*frequency*u+phi_i+phase)`,
      `term=w_i*E_i*C_i`; `value=clamp(sum(term)/sqrt(sum(E_i^2)),-1,1)`
      (0 при `sum(E^2)==0`). Neighbourhood:
      `R=5.3*sigma/min(1,anisotropy)`, `na=clamp(ceil(R/dlon),1,8)`,
      `nb=clamp(ceil(R/dlat),1,8)`; при `2*na+1>=M` все M lon-ячеек обходятся
      ровно один раз (без дублей wrap); хвост за границей
      `<= exp(-5.3^2/2) ~ 8e-7`. Orientation: `provider.orientationAt(p, source)`;
      non-finite -> `orientation.fallback`; non-finite fallback ->
      детерминированный `gaborDefaultAngle(seed)`; `anisotropy>1` вытягивает ядро
      вдоль `u` (ориентационная ось) и сужает вдоль `v`; `z` игнорируется.
      API сохранён: id `"gabor"`, `StageMask::BakeOnly`, `GaborParams`
      (frequency=2, anisotropy=1, orientation{default,0}, sigma=0.5, phase=0),
      validate/default_params/parse stub/`REGISTER_NOISE_PLUGIN`.
    - Тесты (`test_noise_plugins_builtin`, W20): gabor — несколько импульсов
      (>20 локальных экстремумов и >50 смен знака на сетке 96x48, var>0.05,
      ноль exact-zero; fold-параметры 0.02/2.5: >8 экстремумов, >20 смен знака);
      анизотропия — `[Г]` критерий directional roughness `lat/lon` при
      frequency=0.05: iso `aniso=1` в `[0.3,2.5]`, `aniso=4 theta=0` >5 и
      >4*iso, `theta=pi/2` <0.5 и *10<aniso-ratio, `theta=1.0` <0.5*aniso-ratio;
      orientation provider 0 vs 1 рад, NaN provider == fallback angle, разный
      fallback, invalid fallback детерминирован, non-finite lon/lat -> 0, z
      игнорируется, invalid fields -> defaults; simplex — var>0.005, оба знака,
      >450 уникальных из 512, continuity шаг 1e-4 <0.01, octaves/lacunarity/gain/
      frequency влияют, octaves 9==8, non-finite -> 0; detail 2D/3D — в `[-1,1]`,
      var>0.01, оба знака, continuity шаг 1e-7 <1e-5; tight seam `0/2pi` <=1e-5 и
      continuity `±1e-6` <=1e-4 (gabor + simplex); defaults/validate/parse stub
      сохранены.
    - Counts WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror`:
      `test_noise_plugins_builtin` 21/1080 -> **27/2406**;
      `test_full_pipeline` 17/60785 -> **17/132771** (тест не менялся — выросло
      число вершин/ассертов адаптивного TIN из-за более детального Gabor; жёстких
      ожиданий 444/33 в тестах не было); `test_sgm_noise_core` 17/272,
      `test_noise_evaluator` 63/909, `test_noise_stack_fixtures` 19/939,
      `test_adaptive_tin_h1` 25/466 — без изменений; **18/18 PASS**; header
      standalone gabor.hpp/simplex.hpp OK.

21. **W21 — split accumulation (owner decision «2. Вариант C»; закрывает F4).**
    - `tin/flow_graph.hpp` `FlowGraph::accumulate` (`[G]` 10): сброс
      `accumulation = 1.0`; `topoSort` (цикл/out-of-range -> reset без
      распространения); в topo-порядке для каждого узла `v` по исходящим рёбрам
      (rebuildAdjacency -> `outEdges[v]` в порядке `g.edges`, не зависит от
      устаревшего кэша; параллельные/дублирующие рёбра — отдельные доли):
      `k == 0` — ничего; `k == 1` — `acc[to] += acc[v]` (literal Stage 4,
      functional routing прежний); `k > 1` — equal split
      `share = acc[v] / k` каждому исходящему ребру. Рабочий буфер `double`,
      запись `float`. B4 (Σ Ocean accum == |V|) теперь выполняется для любого
      DAG с `allReachOcean` безусловно.
    - `flow/connect_flow.hpp` `[G]` 8 переписан: старый caveat «full acc по
      каждому ребру дублирует массу» удалён; `massConserved()` — проверка B4;
      `allNonOceanSingleOut()` / `branchingNodes()` — только диагностика (не
      предусловие B4). `[G]` 4 (duplicate collapse) rationale обновлён: дубли
      искажали бы число долей равного деления.
    - Тесты: `test_tin_flow` +3 unit-теста (equal split k=2, дерево с
      ветвлением/слиянием и k=3, параллельные рёбра как отдельные доли);
      `test_flow_connects` branching-кейсы: ladder+cave 3->4 было 9/8 стало
      8/8 (2.5/3.5/4.5/5.5/8.0), ladder+2 sub 4->6/4->2 было 11/8 стало 8/8
      (3.0/3.5/2.5/8.0), hand-built 2 out-edges 4/3 -> 3/3, zero-length
      branch 4/4; `test_river_stream_power` branching-графы: downstream accum
      меньше (6/6 и 8/8), покрытие/Strahler прежние, aCrit 2.5/4.6 даёт пустую
      сеть (демонстрирует split); `test_full_pipeline`: M4 теперь безусловно
      `massConserved` / `Σ Ocean == |V|` (N=1124; g1 Ocean sum 1127 -> 1124),
      M3/M5 добавлены B4 проверки для g2; фактические значения сценария:
      N=1124, reaches=16, channelEdges=22, aCrit=11.3, particleNonzero=31,
      deltaIds=31, erosionPoints=8, spChanged=730, sedChanged=86, g3edges=740,
      bytesSparse=62199, bytesFull=120680 (прочие агрегаты совпали со старым
      прогоном; жёстких чисел в тесте не было).
    - Counts WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror`:
      `test_tin_flow` 39/3941 -> **42/3969**; `test_flow_connects` 31/4262 ->
      **31/4282**; `test_river_stream_power` 35/1109 -> **35/1131**;
      `test_full_pipeline` 17/132771 -> **17/132774**; остальные 14 сьютов без
      изменений; **18/18 PASS**; standalone `flow_graph.hpp` (std-only) и
      `connect_flow.hpp` (flecs path) OK; CMake не менялся.

22. **W22 — явный `structureSeed` плит, независимый от noise `generator_seed`
    (закрывает F6; owner п.4 «одни и те же параметры => один и тот же результат;
    каждый вход явно»).**
    - API: `PlateTectonicsConfig::generatorSeed` **переименован** в
      `structureSeed` (`plate/plate_types.hpp`); двух сидов с неясной ролью нет.
      `CylinderVoronoi::generateSites` и `PlateTectonics` (motions/baseElev) используют
      `cfg.structureSeed` (`cylinder_voronoi.hpp`, `plate_tectonics.hpp`); валидация
      значение не ограничивает (любой uint64). `structureSeed` сидит sites/motions/
      baseElev/boundaries/convergence и производные маски (plate_id/plate_type/
      boundary distances); он НЕ связан с `generator_seed` шумового стека.
    - `test_plate_voronoi`: `structureSeed` во всех конфигах; новый тест «same
      explicit params => побитово идентичный PlateMap (sites/edges/adjacency/
      plates/boundaries/hTect), другой structureSeed => другой PlateMap»;
      существующий determinism-тест усилен (точное `hTect ==`, PlateMap bitwise).
    - `pipeline/h1.hpp`: документация `[G]` — `PlateNoiseContext` зависит только от
      `tect` + явных `PlateNoiseContextOptions{chunkSizeRad, plateTypeMidElev}`;
      `H1Field(tect, eval)`: tect от `structureSeed`, eval от `plan.generator_seed` +
      `EvaluatorOptions`; одинаковые (structureSeed, plan+generator_seed, options) =>
      бит-идентичный h1; смена generator_seed при том же structureSeed меняет h1, но
      не плиты/маски/границы.
    - `test_adaptive_tin_h1`: +2 теста — (a) разные generator_seed при одном
      structureSeed: PlateMap/hTect/plateAt/plate_id/plate_type/boundary-дистанции/
      orientation бит-идентичны, `seed_mask: plate_id` даёт разные сиды плит (внутри
      одного genSeed) и разные layer-сиды под разными generator_seed, h1
      (sampleBake/evaluateBake/Full/Runtime) и seed_mask-план различаются;
      (b) одинаковые явные входы => бит-идентичные h1 и adaptive TIN 2× (две
      независимые сборки).
    - `test_full_pipeline`: `kStructureSeed = 0xC0FFEE` (явная константа, независимая
      от `kGenSeed = 0xC0FFEE1234`); `runFullPipeline`/M2/F3 используют его;
      M2-блок «другой generator_seed» проверяет идентичность PlateMap/plateAt/hTect и
      различие h1; §9.2 проверяет совпадение unwarped PlateMap между genSeed-прогонами;
      новый тест «W22: structureSeed explicit - plates/hTect independent from
      generator_seed» (PlateMap/hTect/plateAt 2×, одинаковые явные входы => id h1).
      `test_bake_shm`/`test_runtime`: `PlateTectonicsConfig::structureSeed` (42).
    - Аудит «каждый чих»: в `include/riftfall/sgm/**` нет rand/time/clock/pointer-
      энтропии (единственный chrono — `http_server` timestamps); `static` — только
      const-таблицы/провайдеры и plugin registry (явная регистрация builtin); все
      сиды — явные параметры (structureSeed плит; `plan.generator_seed`; seed в
      particle/streamline params).
    - Прогон WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror` (+flecs.o):
      `test_plate_voronoi` 45/34486 -> **46/34501**; `test_adaptive_tin_h1`
      25/466 -> **27/568**; `test_full_pipeline` 17/132774 -> **18/145843**
      (геометрия плит изменилась из-за нового явного structureSeed — adaptive TIN и
      все downstream числа/ассерты пересчитаны, property-ожидания не ослаблены;
      жёстких числовых ожиданий в тесте нет); `test_bake_shm` 39/4653 и
      `test_runtime` 47/9963 без изменений counts; остальные 13 сьютов без
      изменений; **18/18 PASS**; header standalone (plate_types/cylinder_voronoi/
      plate_tectonics/h1) OK; CMake не менялся.

23. **W23 — warp границ плит (owner п.5 «Да»; закрывает errata #8).**
    - Семантика [Г]: `plateAt(p) = Voronoi(warp(p))`; граница A/B в p-space —
      прообраз `warp^{-1}(VoronoiEdge)` (не `warp(VoronoiEdge)`). Хранимые
      `PLATE_BOUNDARY.polyline` и вся производная семантика согласованы с
      `plateAt` (подробно — §2 п.12).
    - API: `PlateTectonicsConfig::warp` (явное поле `PlateWarpFn`, empty =>
      identity) — build-time; `setWarp()/clearWarp()` post-build
      пересчитывают boundaries/convergence (`recomputeBoundaries()`), API W19
      сохранён. `resampleStraightPolyline` до `max(boundarySamples, 17)` [G];
      `kMinWarpedBoundarySamples = 17` в `plate_types.hpp`.
    - `plate_tectonics.hpp`: `inverseWarp` (fixed-point, 64 итерации, tol
      `1e-11`, best-iterate fallback), `computeWarpedNormal` (геометрическая
      нормаль warped-полилинии, знак по siteB-closer, fallback по site-vector),
      `distanceToBoundary`/`hTect` в p-space без `warpPoint(p)`;
      `plate_types.hpp` документирует [G] inverse warp/полярность/полярный
      clamp; `pipeline/h1.hpp`: `PlateNoiseContext::distanceToBoundary` и
      `orientation "boundary"` измеряют p-space расстояние до warped-границ
      (без `warpPoint(p)`), `h1`/`makeCurlPlateWarp` docs обновлены.
    - Тесты `test_plate_voronoi`: +2 test cases — (a) `config.warp == setWarp`,
      `clearWarp` восстанавливает unwarped bitwise, размеры 17/21,
      детерминизм; (b) для curl-warp (amp 50, freq 0.005, 3 конфигурации)
      проверки по КАЖДОЙ warped-компоненте: середина/внутренние точки лежат на
      unwarped Voronoi-границе (equidistance/no-other-closer/tolerance), нормаль
      A→B разделяет плиты offset ±2e-3, convergence по warped-нормали,
      B6-непрерывность/каноничность/seam, `distanceToBoundary=0` на границе и
      монотонный рост, `hTect` пик на convergent границе и `baseElev` при
      `d >= dMax`, отличие `hTect(p)` от `base.hTect(warp(p))`, детерминизм 2×.
      `test_adaptive_tin_h1`: +1 тест — warped `PlateNoiseContext`:
      `distanceToBoundary(target)` == p-space min по `tect.boundaries()` для
      всех target, `distanceToCoast`, `orientation "boundary"` по p-space
      ближайшей компоненте, convergent mask-слой активен на warped границе и
      неактивен вдали, `H1Field`/`hTect` согласованы, `hTect != id.hTect(warp)`.
      `test_full_pipeline`: F3 обновлён на новую семантику (hTect проверяется
      p-space формулой, `hTect(p) != base.hTect(warp(p))`, consistency
      warped-границ и `PlateNoiseContext`); §9.2/W22 сравнивают unwarped
      `voronoi()`-структуру (warped contours зависят от seed curl-warp'а).
    - Counts WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror` (+flecs.o):
      `test_plate_voronoi` 46/34501 -> **48/42363**; `test_adaptive_tin_h1`
      27/568 -> **28/2900**; `test_full_pipeline` 18/145843 -> **18/142733**
      (сценарий property-based; hTect по warped-границам изменил adaptive
      TIN/rivers/erosion/SHM, жёстких числовых ожиданий в тесте нет; M1–M10
      инварианты/B16/SHM byte-determinism 2×/sparse-full parity сохранены);
      остальные 15 сьютов без изменений counts; **18/18 PASS**; standalone TU
      `plate_types/plate_tectonics/cylinder_voronoi/pipeline/h1` OK; CMake не
      менялся. MSVC offline/ASan после W23 не перепроверялись (опционально,
      lead).

24. **W25 — plate site distribution (F7) и sedimentation multi-reach blending (F10)**
    (закрывает §3 #23, #26; legacy-накладки bit-identical).
    - **F7 (plate site distribution)**: `PlateDistribution` (enum
    `PlateDistributionMode::{Uniform,Hierarchical}`; поля
    `jitterStrength=0.35`, `majorFraction=0.35`, `majorMinSeparationFactor=0.45`,
    `minorSeparationFactor=0.10`, `microRegions=6`, `microRegionRadius=0.35`,
    `majorAreaWeight=0.7`, `distributionSalt=0`; валидация `validatePlateDistribution`
    (диапазоны: `jitterStrength∈[0,1]`, `majorFraction∈(0,1]`,
    `majorMinSeparationFactor∈(0,0.9]`, `minorSeparationFactor∈(0,0.9]`,
    `microRegions∈[1,64]`, `microRegionRadius∈(0,π]`, `majorAreaWeight∈[0,1]`);
    пресеты `PlateDistribution::uniformLegacy()` (legacy bit-compatible) и
    `::realistic()` (Hierarchical, `majorFraction≈0.35`,
    `majorMinSeparationFactor≈0.5`, `minorSeparationFactor≈0.08`,
    `microRegions=max(3, round(N*0.5))`, `microRegionRadius∈[0.3,0.4]`, `jitterStrength≈0.5`);
    фабрики `PlateTectonicsConfig::uniform()/realistic()` (`(structureSeed, plateCount)`);
    новый overload `CylinderVoronoi::generateSites(n, seed, const PlateDistribution&)`
    (валидация n∈[3,24] и distribution); Uniform — та же логика, что legacy с
    jitterStrength/minSep/salt; Hierarchical — majorCount=clamp(round(N*majorFraction),1,N)
    глобально разреженные (coarse lattice + rejection), миноры в seeded microplate
    regions (центры hash, wrap-aware, rejection вокруг, minorSep, radius),
    детерминированный порядок tier+index, fallback fine-jitter остатка при переполнении;
    legacy overload `(n, seed, minSepFactor)` bit-identical; `CylinderVoronoi::build`
    dispatch по `cfg.distribution.mode`.
    - **F10 (sedimentation multi-reach)**: для каждой вершины ВСЕ reach с
    собственным `d_effect` (`floodplainWidth`, если `useReachFloodplain` и >0,
    иначе `influenceDistance`) и wrap-aware ближайшей точкой/базой каждого reach;
    вклад `w_i = clamp(strength * (1 - dist_i/d_effect_i)^distanceFalloff, 0, 1)`;
    0 вкладов — вершина без изменений; 1 вклад — прежнее поведение (bit-preserved);
    >1 — `targetAvg = Σ w_i target_i / Σ w_i`, `alpha = clamp(Σ w_i, 0, 1)`,
    `new = old + (targetAvg - old) * alpha`; порядок вкладов детерминирован
    (sort по (dist, lon, lat, weight)), независим от порядка reaches;
    атомарность/валидация/seam как прежние.
    - Тесты: `test_plate_voronoi` 48/42363 → **52/45595** (+4 case: presets/validation
    incl. bad params, legacy/uniform bit-identity, hierarchical determinism/seed+salt,
    majors sparser than minors); `test_streamlines_sedimentation` 8/3296 → **10/3358**
    (+2 case: per-reach d_effect/tie-break/overlap, overlapping reaches blend with
    weights/falloff/strength, order invariance/far untouched/seam/identical targets);
    остальные сьюты без изменений counts; **18/18 PASS**; standalone TU
    `plate_types.hpp`, `cylinder_voronoi.hpp`, `plate_tectonics.hpp`,
    `sedimentation.hpp` OK; CMake не менялся.

25. **W26 — particle erosion: `particles` → `particleCount`, `threadCount`, детерминированный мультипоточный путь (F14; legacy-накладки bit-identical при threadCount=1).**
    - **Rename/параметры**: `ParticleErosionParams::particles` →
      `particleCount` (`uint32_t`; 0 = no-op); проверка отрицательного числа
      частиц удалена (uint32_t не может быть отрицательным); spec-перегрузка
      `particleErosion(tin&, int particleCount, int iterations, uint64_t seed)`
      сохраняет отрицательный-int guard (`particleCount < 0 || iterations < 0`
      → failure);
    - **threadCount** (`uint32_t`; 0 = `hardware_concurrency`, 1 = последовательный
      путь с побитовой совместимостью W14); параллельный путь — фиксированные
      батчи по particle index (`batchSize = max(1, particleCount/(threadCount*4)))`,
      батч иммуничный снапшот базовых высот, per-particle delta буферы,
      редукция батч-даффов в порядке particle index/vertex после join;
      повторные прогоны с одинаковыми параметрами bit-identical; статистика
      агрегирована детерминированно;
    - Тесты: `test_thermal_particle_erosion` 27/3137 → **33/3391** (+6 test case:
      repeat bit-identical threadCount=1/2/4, threadCount=1 vs 4 close-but-not-
      bitwise, threadCount=0 auto finite, small 2x2 budget, big particle count
      1e5 без переполнения статистики; `baseParticleParams` ставит
      `threadCount=1` чтобы существующие сценарии шли последовательным путём);
    `test_full_pipeline` `R.peParams.particleCount = 8`, `threadCount = 1`
    (byte-identical SHM double-run сохранены); остальные сьюты без изменений
    counts; stdless 13/13 PASS; flecs-сьюты blocked pre-existing (out of scope);
    standalone TU `erosion/particle_erosion.hpp` OK.

## 2.20 Audit trail (aud-dept-p0, aud-dept-full, aud-general-full)

- **aud-dept-p0** — verdict: **pass-with-findings**; findings F1–F4 закрыты
  Fix-R14 (`6f48304`: errata P0 scope vs M1–M10, FLOW_NODE↔TIN alignment guard,
  hardening `bakeToArena`, stale comment `connect_graph.hpp`).
- **aud-dept-full** — verdict: **pass-with-findings**; major F1/F3/F11/F12/F13
  закрыты W19 (`66868b9`), F1/F3/F11/F12/F13 → CLOSED W19 (см. §2.19, §3 #27–#29,
  #31, #32). F2 закрыт W20 (§2 п.20, §3 #10); F4 закрыт W21 (§2 п.4/п.21, §3 #7);
  F6 закрыт W22 (§2 п.22, §3 #12); F7 (#23) и F10 (#26) закрыты W25
  открытым остаётся F5 (owner/PVU; перечислен в §2.19 и §3 #18);
  minor F14 → CLOSED W26 (см. §2 п.25, §3 #30) ; открытым остаётся только F5.
- **aud-general-full** — verdict: **pass-with-findings**; единственное major
  finding **F-A1** — docs-only рассинхрон errata (W19 описан как незакоммиченный,
  MSVC W19 «за lead/не выполнялся»). F-A1 закрыт этим **Doc Sync Final**:
  HEAD `44dad86` (= W19 `66868b9` + Fix-R16 `44dad86` + этот документ), MSVC
  offline `ctest` **18/18 Passed** после W19/Fix-R16 (проверено exec Fix-R16 и
  независимо AVU General), ASan/UBSan W19-затронутые **4/4 suite clean**
  (AVU General; те же counts). АВУ зафиксировал: 18/18 WSL + 18/18 MSVC +
  ASan 4/4 W19.
- **W21 (in-place поверх `d159a77`, owner decision «2. Вариант C»)** — split
  accumulation (`flow_graph.hpp [G] 10`, `connect_flow.hpp [G] 8`); F4 CLOSED:
  B4 безусловно для DAG с `allReachOcean`; тесты/errata обновлены; WSL g++
  14.2.0 **18/18 PASS**; см. §2 п.21 и §4.
- **W22 (in-place поверх `f5683e0`, owner п.4)** — явный `structureSeed` плит
  (`PlateTectonicsConfig::generatorSeed` -> `structureSeed`; plate headers,
  `pipeline/h1.hpp` docs, тесты `plate`/`adaptive_tin_h1`/`full_pipeline` +
  `bake_shm`/`runtime`); F6 CLOSED: §9.2 «same structure» выполняется на геометрии
  плит, `generator_seed` меняет только h1; одинаковые явные параметры => бит-идентичный
  h1/PlateMap/SHM; WSL g++ 14.2.0 **18/18 PASS**; см. §2 п.22 и §4.
- **W23 (in-place поверх `13931a8` = W22, owner п.5 «Да»)** — warp границ плит:
  `PlateBoundary.polyline` = `warp^{-1}`(Voronoi edges) в p-space, согласованы с
  `plateAt(p)=Voronoi(warp(p))`; convergence по warped-нормали; `distanceToBoundary`/
  `hTect`/`PlateNoiseContext` в p-space; errata #8 CLOSED; WSL g++ 14.2.0 **18/18
  PASS** (counts — §2 п.23 и §4); см. §2 п.12/п.23.
- **W25 (in-place, F7/F10)** — plate site distribution (`PlateDistribution`,
  пресеты `uniformLegacy()/realistic()`, валидация, новый overload
  `generateSites(n, seed, const PlateDistribution&)`, иерархическая раскладка с
  microplate regions) + sedimentation multi-reach blending (per-reach `d_effect`,
  вклады `w_i`, blend через `targetAvg`/`alpha`); F7 (#23) и F10 (#26) → CLOSED W25
  (см. §2 п.24, §3 #23, #26); WSL g++ 14.2.0 **18/18 PASS** (counts — §2 п.24
  и §4).

- **W26 (in-place, F14)** — particle erosion: `ParticleErosionParams::particles`
  → `particleCount` (`uint32_t`; 0 = no-op), удалена проверка отрицательного
  числа частиц; новый `threadCount` (`uint32_t`; 0 = `hardware_concurrency`,
  1 = последовательный путь с побитовой совместимостью W14), `peSimulateOne`/`PeHeightsView`,
  детерминированный мультипоточный путь (фиксированные батчи по particle index,
  `batchSize = max(1, particleCount/(threadCount*4))`, батч-снапшот, per-particle delta буферы,
  редукция в порядке particle index/vertex; повторные прогоны bit-identical);
  F14 → CLOSED (см. §2 п.25, §3 #30); тесты `test_thermal_particle_erosion`
  27/3137 → 33/3391, `test_full_pipeline` threadCount=1 (byte-identical сохранены);
  stdless 13/13 PASS; flecs-сьюты blocked pre-existing; см. §2 п.25 и §4.
---

## 2.1 Milestones M1–M10: статус реализации

Статус: **все вехи M1–M10 реализованы** (W0–W18, включая отдельный W7,
Fix-R1…R16, W19, W20, W21, W22, W23, W25, W26). Ниже — что именно закрывает каждую веху и где это
лежит. Явные remainder-ы, не входящие в literal M1–M10, перечислены в конце и в §3.

| Веха | Что реализовано | Где (модули) | Коммиты |
|---|---|---|---|
| **M1** | plugins + compiler/validator, fixtures/end-to-end (W7), YAML subset loader из файлов (W17) | `noise/plugins/*.hpp`, `noise/noise_plugin.hpp` (W2–W3); `noise/noise_stack_ast.hpp`, `noise/noise_stack_compiler.hpp` (W4); `noise/noise_validator.hpp` (W5); `noise/noise_evaluator.hpp` (W6); `noise/yaml_subset.hpp`, `noise/map_config_loader.hpp`, `noise/plugin_params_adapter.hpp` (W17) | W2 `479a23e`, W3 `48959de`, W4 `caa4ee9`, W5 `6503690`, W6 `7d09839`, W7 `789fde5`, W17 `7aba6ae` (+ Fix-R1…R4) |
| **M2** | PlateTectonics Voronoi + `h1 = H1Field = h_tect + noise_stack` + adaptive TIN + noise stack; явный `structureSeed` плит, независимый от noise `generator_seed` (W22); искривлённые warp'ом границы плит, согласованные с `plateAt` (W23) | `plate/cylinder_voronoi.hpp`, `plate/plate_tectonics.hpp`, `plate/plate_types.hpp` (W10; `structureSeed` W22; warped boundaries W23); `pipeline/h1.hpp` (W16; seeding docs W22; p-space distances W23); `tin/tin_adaptive.hpp` (W16); noise stack (W2–W6) | W10 `60ff5c4`, W16 `ebd06b6` (+ Fix-R8), W22 `13931a8`, W23 (in-place поверх `13931a8`) |
| **M3** | TIN/steepest/breaching/accumulate + Stage 5 RiverNetwork extraction | `tin/tin.hpp`, `tin/tin_synthetic.hpp`, `tin/flow_graph.hpp` (W8); `river/river_network.hpp` (W13) | W8 `730e6f8`, W13 `f71604d` |
| **M4** | CONNECTS flecs flow (Ponor/Spring/Subterranean/Portal), mixed flow graph | `flow/connect_graph.hpp`, `flow/connect_flow.hpp` (W9) | W9 `9ebd82f` (+ Fix-R7) |
| **M5** | Stream power итеративно (surface + subsurface) | `erosion/stream_power.hpp` (W13) | W13 `f71604d` |
| **M6** | Thermal erosion на TIN | `erosion/thermal.hpp` (W14) | W14 `8ed770a` |
| **M7** | Particle hydraulic erosion на TIN (`erosionDelta`) | `erosion/particle_erosion.hpp` (W14) | W14 `8ed770a` |
| **M8** | Streamlines вдоль русел + меандры | `river/streamlines.hpp` (W15) + additive поля `RiverReach` в `river/river_network.hpp` | W15 `78cb253` |
| **M9** | Sedimentation + SHM bake + полный pipeline | `erosion/sedimentation.hpp` (W15); `bake/bake.hpp`, `bake/shm_layout.hpp` (W11); `tests/test_full_pipeline.cpp` (W18) | W15 `78cb253`, W11 `b6ea53a`, W18 `5931ac6` |
| **M10** | RuntimeChunkGen (RBF + h-композиция + hash gate) + optional `h_tect` в runtime; W22: независимость плит от noise `generator_seed` и бит-идемпотентность при одинаковых явных параметрах | `runtime/rbf.hpp`, `runtime/chunk_gen.hpp` (W12); `tests/test_runtime.cpp`, `tests/test_full_pipeline.cpp` (W22 seeding tests) | W12 `ac3b3a9`, W18 `5931ac6`, Fix-R15 `38a6a71`, W22 (in-place поверх `f5683e0`) |

Детали по вехам:

- **M1.** `parse_params(const YAML::Node&)` в плагинах остаётся честной заглушкой
  (yaml-cpp в std-only зависимостях нет). Файловый путь: `yaml_subset::loadYamlFile`
  → `mapConfigFromParamValue` → `compileMapFile` с `parseBuiltinParams`
  (`plugin_params_adapter.hpp`, `ParamValue` adapter на `CompileOptions::parse_params`).
  Фикстуры `tests/fixtures/noise/*.yaml` читаются из файлов; паритет `yaml_hash`
  (FNV-1a 64, owner Q1) проверен в `test_yaml_loader` и `test_full_pipeline`.
- **M2.** `pipeline::H1Field`: `evaluateBake(p) = finite_float(hTect(p) +
  eval.evaluate_bake(p))`, `evaluateRuntime = eval.evaluate_runtime`,
  `evaluateFull = finite_float(hTect(p) + eval.evaluate_full_stack(p))`,
  `sampleBake` — double-сумма `h_tect + evaluate_bake` (вход adaptive TIN).
  `pipeline::PlateNoiseContext` — реальные провайдеры для `MaskContext`,
  `SpatialMaskProvider`, `OrientationProvider` (без кэша, запрос на лету).
  `tin::buildAdaptiveTin` — Stage 2: centroid split по кривизне, conforming,
  budget/depth. W22: `PlateTectonicsConfig::structureSeed` — явный сид структуры
  плит (sites/motions/baseElev/boundaries/convergence/маски), не связанный с
  `generator_seed` шумового стека; `PlateNoiseContext`/`H1Field` имеют только явные
  входы (tect от `structureSeed`, eval от `plan.generator_seed` + `EvaluatorOptions`);
  §9.2 «same structure» проверен на геометрии плит. W23: при активном warp
  `PlateMap.boundaries` хранит прообраз `warp^{-1}(VoronoiEdge)` в p-space
  (resample `max(boundarySamples,17)`, fixed-point inverse, warped-нормаль для
  convergence), `distanceToBoundary`/`hTect`/`PlateNoiseContext` измеряют в p-space;
  без warp — прежнее unwarped поведение.
- **M3/M4.** Stage 5 (`river/river_network.hpp`) извлекает RiverNetwork из
  `FlowGraph` (включая mixed-маршрут Surface→Ponor→Subterranean→Spring→Surface),
  Strahler, сегментация на reach, seam-unwrapped полилинии. M4 — W9 mixed builder
  поверх flecs CONNECTS (Ponor/Spring/Subterranean/Portal) + W8 surface routing.
  W21: `FlowGraph::accumulate` — equal split across out-edges (`[G]` 10),
  B4 выполняется для любого DAG с `allReachOcean` (см. §2 п.4/п.21).
- **M5.** `erosion::streamPowerErosion`: итеративное врезание, пишет `baseElevation`
  TIN и `node.elevation` FlowGraph; опциональный reroute callback после каждых 100
  завершённых итераций.
- **M6/M7.** Thermal — literal spec pseudocode (in-place sequential); particle —
  sediment-aware droplet model с evaporation; `erosionDeltaByVertex` совместим с
  W11 `AotBake::erosionDeltaByVertex` (delta > 0 = deposition, < 0 = erosion).
- **M8/M9.** `streamlinesRefine` заполняет additive `RiverReach` поля
  `channelWidth`/`floodplainWidth`/`meanderAmplitude`; `sedimentation` использует
  `floodplainWidth` как `d_effect`. SHM bake (W11) + полный сквозной сценарий
  M1–M10 на реальных фикстурах — `test_full_pipeline.cpp` (W18).
- **M10.** `RuntimeChunkGen` (W12): hash gate, Sparse/Full TIN, RBF (Shepard IDW),
  h-композиция, rivers/caves. Fix-R15 `[Г]` 10: `create()` принимает опциональный
  non-owning `const plate::PlateTectonics* tectonics` (default `nullptr` сохраняет
  W12 noise-only путь бит-в-бит; non-null → `h_bake = hTect + evaluate_bake`,
  `has_tectonic_base`). **M10 transport remainder** (не реализовано): chip
  streaming, `readMacroSlice`, `mmap`, `chunkCoord`/сетка чанков — `generate()`
  отдаёт полный macro-результат `[Г]`. W22: `test_full_pipeline` проверяет, что при
  том же `structureSeed` и другом `generator_seed` PlateMap/hTect/plateAt идентичны,
  а h1/SHM различаются; одинаковые явные параметры => побайтово идентичный
  `encode(arena)`, бит-идентичные h1/TIN.

Remainder-ы, явно **НЕ** закрытые literal M1–M10 (см. §3): W3-seam
периодизация закрыта W19 (F1); warp границ полилиний закрыт W23 (owner п.5 «Да»,
§2 п.12/п.23: `warp^{-1}(VoronoiEdge)` в p-space; query-warp hook W19 F3);
B4 vs branching закрыт W21 (split accumulation вариант C, §2 п.4/п.21);
gabor/simplex production-ядра закрыты W20 (F2, §2 п.20); `parse_params(YAML::Node)`
stubs; M10 transport remainder; full stage1 CMake path (не прогонялся). Minor
остатки `aud-dept-full`: F5, F14 (§3 #18, #30; F7 #23 и F10 #26 закрыты W25).

## 2.2 Новые модули W13–W18

- **W13 (`f71604d`) — M3/M5.**
  - `include/riftfall/sgm/river/river_network.hpp` — Stage 5 RiverNetwork
    extraction. `[Г]` 1–6: channel edge iff (`includeSubterranean || kind !=
    Subterranean`) && `kind(from) != Ocean` && `nodes[from].accumulation > aCrit`
    (**strict greater-than**); `aCrit` default `32.0` (середина band ~10–100);
    Strahler на channel subgraph в топологическом порядке (`n into n+1 → n+1`);
    сегментация на максимальные цепочки (новая reach на source, kind change,
    Strahler change, любом confluence и любом branching); полилиния seam-unwrap
    (первая точка canonical `[0, 2π)`, далее кратчайшая дуга, `|dlon| < π`,
    antipodal = failure); детерминированный порядок reach; валидация (cycle,
    bad id, non-finite, partition invariant). Mixed-маршруты
    Surface→Ponor→Sub→Spring→Surface извлекаются как непрерывная сеть (reach на
    kind-сегмент).
  - `include/riftfall/sgm/erosion/stream_power.hpp` — M5. `[Г]` 1–5: дефолты
    (`K_surface=1.0`, `K_subterranean=0.1`, `U=0`, `m=0.5`, `n=1.0`);
    slope-weights `w(Surface)=1.0`, `w(Subterranean)=0.5`, `S_avg = max(0, S_avg)`
    (breached uphill не даёт uplift), `A = max(0, node.accumulation)`; Spring —
    `K_surface + U_sub` (spec literal), Ponor/Confluence/non-Regular —
    `K_sub/U_sub`; finite-guard до коммита узла (без rollback уже изменённых);
    reroute callback после каждых 100 завершённых итераций (`((it+1)%100)==0`,
    не на 0) с перепроверкой node-set контракта; детерминизм по ascending index.
  - `tests/test_river_stream_power.cpp` — 35 test cases / 1109 assertions.
- **W14 (`8ed770a`) — M6/M7.**
  - `include/riftfall/sgm/erosion/thermal.hpp` — M6. `[Г]` 1–7: literal spec
    pseudocode (in-place sequential по `tin.edges()`, sorted by (u,v); double
    арифметика, запись float); `criticalTan/rate >= 0` (`rate > 1` допустим, не
    клампится), `iters >= 0`; zero-length edge (`len <= 1e-9`) skip; mass
    conservation (±move*0.5); non-finite guard mid-run без rollback; faces/edges/
    neighbors не меняются.
  - `include/riftfall/sgm/erosion/particle_erosion.hpp` — M7. `[Г]` 1–8: SplitMix64
    per-particle streams, spawn uniform by face INDEX (не area-weighted), barycentric
    uniform in triangle; sediment-aware droplet: erosion при `capacity > sediment`
    (`erode = min(K_e*(capacity - sediment), maxDeltaPerStep)`), deposition excess
    при `sediment > capacity`; `capacity = capacityFactor * water * speed * slope`;
    evaporation `water *= (1 - evaporation)` после каждого шага (даёт downstream
    deposition); in-place sequential live heights (double, commit once);
    `erosionDeltaByVertex[i] = final - initial` (delta > 0 = deposition, < 0 =
    erosion) — совместим с W11 `erosionDeltaByVertex`; `sparseIndices`
    (`|delta| > sparseThreshold`); сумма дельт не обязана быть 0 (sediment
    per-particle не консервируется по TIN); finite guards.
  - `tests/test_thermal_particle_erosion.cpp` — 27 test cases / 2953 assertions.
- **W15 (`78cb253`) — M8/M9.**
  - `include/riftfall/sgm/river/streamlines.hpp` — M8. `[Г]` 1–9:
    `W = widthScale * sqrt(A)`; `floodplainWidth = floodplainFactor * W`
    (`floodplainFactor` валидируется в `[2, 3]`, default 2.5);
    `amp = meanderBaseAmplitude * A^(-1/2)`; A = `max(flow.upstream.accumulation,
    flow.downstream.accumulation)` или fallback `max(1, strahler)`, clamp `A >= 1e-6`;
    lateral gradient-descent refinement в коридоре `±0.5*W` без изменения числа
    точек; meander phase детерминирован от `(seed, reach)`; output normalization
    seam-continuous (первая lon canonical, re-unwrap, antipodal = failure); атомарность
    (все reach считаются до commit); повторный вызов не идемпотентен (in-place).
  - `include/riftfall/sgm/erosion/sedimentation.hpp` — M9. `[Г]` 1–7:
    `d_effect = (useReachFloodplain && reach.floodplainWidth > 0) ?
    reach.floodplainWidth : influenceDistance`; seam-aware проекция на
    полилинии, strict `dist < bestDist` (tie по порядку); базовая высота русла —
    TIN `locateFace`+`interpolateHeight`, fallback nearest vertex;
    `target = base + baseGradient*dist`;
    `ratio = clamp(1 - dist/d, 0, 1)`;
    `weight = clamp(strength * ratio^distanceFalloff, 0, 1)`; lerp
    `new = old + (target - old)*weight`; lowland alluvium без отдельной mountain
    mask; меняется только `baseElevation`, атомарный commit, детерминизм.
  - additive `RiverReach` поля (`channelWidth`, `floodplainWidth`,
    `meanderAmplitude`; trailing с дефолтом 0) в `river/river_network.hpp`.
  - `tests/test_streamlines_sedimentation.cpp` — 8 test cases / 3258 assertions.
- **W16 (`ebd06b6`) — M2.**
  - `include/riftfall/sgm/pipeline/h1.hpp` — `PlateNoiseContext` (multiple inheritance
    `MaskContext`/`SpatialMaskProvider`/`OrientationProvider`, const, non-owning
    `PlateTectonics*`): `plateIdAt` (warp-aware), `plateMotionHashAt`,
    `chunkCoordHashAt` (quantized lon/lat chunk indices; `chunkSizeRad <= 0` →
    hash 0), `fieldHashAt = 0`, `regionIdAt = plateIdAt`; `plateTypeAt` по
    `options.plateTypeMidElev` или середине `[baseElevMin, baseElevMax]`
    (`"oceanic"`/`"continental"`); `distanceToBoundary` case-insensitive
    `""|"any"|"convergent"|"divergent"|"transform"` от `warpPoint(p)`, unknown/no
    match → `+inf`; `distanceToCoast` = nearest boundary proxy; `biomeAt = ""`,
    `fieldValueAt = 0`; `orientationAt`: `from_plates|connects_land|plate_motion`
    → `atan2(motionY, motionX)`, `boundary|plate_boundary` → normal ближайшей
    компоненты, `default` → 0.0, иначе NaN (плагин берёт fallback). `H1Field` —
    `evaluateBake/Runtime/Full/sampleBake`; `stack.post` здесь не применяется
    (один раз на финале, W12 convention).
  - `include/riftfall/sgm/tin/tin_adaptive.hpp` — Stage 2 `buildAdaptiveTin`. `[Г]`
    1–8: базовая сетка идентична `buildSyntheticCylinderTin`; centroid split
    (seam-aware centroid, `h_m` vs mean stored float вершин), split iff
    `err > curvatureThreshold` (strict); conforming (только внутренние рёбра,
    нет hanging nodes); `maxVertices == 0` = без лимита, ниже base — failure;
    `maxDepth` ограничивает глубину; детерминированный порядок граней/вершин;
    failure modes (empty callback, bands, threshold, budget, non-finite height,
    `Tin::build` failure).
  - `tests/test_adaptive_tin_h1.cpp` — 25 test cases / 466 assertions.
- **W17 (`7aba6ae`) — M1 literal.**
  - `include/riftfall/sgm/noise/yaml_subset.hpp` — детерминированный std-only
    YAML subset парсер → `ParamValue` AST. `[Г]`: поддерживаемое подмножество
    (block mappings/sequences, однострочные flow collections, скаляры
    null/bool/int/hex/float/strings, комментарии, CRLF/BOM, опциональный `---`);
    неподдерживаемое — hard error с номером строки (табы в отступе, anchors/aliases,
    tags, block scalars `|`/`>`, duplicate keys, inconsistent indentation,
    unclosed flow/quotes, неизвестные escape, overflow); uint64 хранится как
    double (точно до 2^53, фикстурные `0x100/0x200/0xCAFE` exact); maps —
    `std::map` (sorted), sequences — source order; парсинг без locale.
  - `include/riftfall/sgm/noise/map_config_loader.hpp` — `ParamValue` → W4
    `MapConfig` AST + `compileMapFile`. `[Г]`: wrapper-форма (`noise_stack:`) и
    top-level форма; `version` default 2, `stage` default `bake`, `seed_mask`
    defaults (`op` default xor, `salt` 0), `params_mode`/`params_mode_replace`
    (конфликт = failure), composite mask shorthand (`all`/`any`/`not`/`blend`) и
    `children`/`masks`, `post` ops (прочие ключи копируются verbatim в
    `PostOpSpec.params`); strict unknown-key rejection с `<source>: <path>:
    <message>`; `extends` резолвится относительно parent каталога (без угадывания
    имён фикстур), циклы ловит W4; `compileMapFile` ставит `parseBuiltinParams` по
    умолчанию, caller hook/resolver имеет приоритет.
  - `include/riftfall/sgm/noise/plugin_params_adapter.hpp` — `parseBuiltinParams`:
    `ParamValue` map → `GaborParams`/`SimplexParams`/`ValueParams`/`PerlinParams`/
    `RidgedSimplexParams`/`CurlParams`; policy `[Г]`: raw обязан быть map (пустой
    map = дефолты структуры), unknown keys/wrong types/non-finite — failure,
    `octaves` integral в int range, `gabor.orientation` только `source`/`fallback`,
    unknown plugin id — failure. `parse_params(YAML::Node)` не трогались (заглушки).
  - `tests/test_yaml_loader.cpp` — 48 test cases / 1569 assertions.
- **W18 (`5931ac6`) + Fix-R15 (`38a6a71`) — M9/M10 full pipeline + runtime.**
  - `tests/test_full_pipeline.cpp` — сквозной M1–M10 сценарий на реальных
    фикстурах (`europa` extends `base`): YAML → compile → validate → tectonics +
    curl warp + h1 → adaptive TIN → CONNECTS flow → stream power → thermal →
    particle → post-erosion flow + river → streamlines → sedimentation → bake
    Sparse/Full → runtime Sparse/Full + gate + determinism; `[Г1]`–`[Г10]`.
    `[Г1]` (обновлено W22): `PlateTectonics` сеется явным `structureSeed`
    (константа `kStructureSeed`, независимая от `generator_seed`); §9.2 «same
    structure» проверяется и на геометрии плит (PlateMap/plateAt/hTect/маски
    идентичны при смене `generator_seed`), и на уровне YAML/плана (`yaml_hash`,
    layer ids/stages/plugins, `map_id`); см. §2 п.22.
    `[Г9]` sparse/eroded-Tin bake convention: `erosionDeltaByVertex` для sparse
    исключений `S` = `tinFinal.baseElevation[id] - adaptiveBase[id]` (суммарное
    отклонение), поэтому `record.elevation == rebuilt.baseElevation +
    record.erosionDelta` (eroded-Tin), а runtime всё равно добавляет `delta`
    один раз после `apply_stack_post`.
  - `include/riftfall/sgm/runtime/chunk_gen.hpp` — W18 `[Г]` 4: Sparse overlay
    принимает **обе** конвенции `elevation`: delta-only (`rec.elevation ≈
    rebuilt.baseElevation`) ИЛИ eroded-Tin (`rec.elevation ≈ rebuilt.baseElevation
    + rec.erosionDelta`); точный `erosionDelta` добавляется **один раз** после
    `apply_stack_post`. Fix-R15 `[Г]` 10: опциональный non-owning
    `const plate::PlateTectonics* tectonics` в `create()`; при non-null
    `h = apply_stack_post(hTect + evaluate_bake + RBF(EROSION_POINT) +
    evaluate_runtime) + sparseDelta`, `h_bake = finite_float(hTect +
    evaluate_bake)`, `has_tectonic_base = true`; при `nullptr` — прежняя W12
    noise-only формула бит-в-бит.
  - `tests/test_runtime.cpp` — обновлён (44 test cases / 9894 assertions на
    момент W18/Fix-R15; после W19 — 47/9963, см. §2.2 W19 и §4);
    `tests/test_full_pipeline.cpp` — 16/53509 на момент W18 (после W19 —
    17/60785, см. §2.2 W19 и §4).
- **W19 (финальный fix-wave по `aud-dept-full`, коммит `66868b9`; поверх него
  Fix-R16 `44dad86`) — F1/F3/F11/F12/F13.**
  Fix-R16 (`44dad86`, `test: Fix-R16 - rename MSVC far macro identifier in
  test_runtime (W19 regression)`): в `tests/test_runtime.cpp` переименован
  идентификатор, конфликтовавший с MSVC-макросом `far` (W19-регрессия), чтобы
  offline MSVC-сборка/`ctest` прошли 18/18 (см. §4).
  - **F1 (seam-периодизация W3, §2.13).** `noise/plugins/{simplex,value,perlin,
    ridged_simplex}.hpp`: octave-сэмплирование на цилиндрическом вложении
    `(cos(lon)·f, sin(lon)·f, (lat+z)·f)`. `noise/plugins/gabor.hpp`:
    хордовое вложение `t_lon=sin(lon)`, `t_lat=lat`, `n=1-cos(lon)`, поворот
    `(t_lon,t_lat)` на `theta`, `envelope = exp(-(u²+(anisotropy·v)²+n²)/(2σ²))`,
    `carrier = cos(2π·frequency·u + phase + seed_phase)`; orientation
    provider/fallback/seed-angle/anisotropy/phase/sigma сохранены, `z` как и
    раньше игнорируется. Значения не запинены; существующие W3/W6/W16/W18
    тесты зелёные.
  - **F3 (curl warp в plate hook).** `pipeline/h1.hpp`:
    `makeCurlPlateWarp(const NoisePlugin&, const NoiseParams&, double amplitude,
    uint64_t seed=0, const OrientationProvider* = nullptr)` — [Г] формула как W6
    `apply_warps_` (psi=plugin.evaluate, `eps=1e-4` wrap-safe центральные
    разности, `u_lon=dpsi/dlat`, `u_lat=-dpsi/dlon`, clamp ±0.5 рад, canonical
    output); `CurlParams` копируется в `std::function` по значению (warp
    переживает move/смерть исходного params). `test_full_pipeline.cpp`
    устанавливает warp на `R.tect` перед созданием `H1Field` (seed =
    generator_seed, amplitude = CurlParams.amplitude=50 из фикстуры; полный
    сценарий пересчитан, SHM byte determinism 2× сохранён). `plate_tectonics.hpp`
    не менялся — публичный `setWarp/clearWarp/warpPoint` уже был. Тест F3 в
    `test_full_pipeline.cpp`: warp применён (plateAt/hTect/h1 меняются vs
    identity, `plateAt(p)==base.plateAt(warp(p))`), displacement ≤ 0.5,
    amplitude 0 = identity, seam-периодичен, детерминизм (независимый tect+warp
    бит-в-бит). На момент W19 границы-полилинии оставались unwarped; #8
    закрыт W23 (§2 п.12/п.23): `warp^{-1}(VoronoiEdge)` в p-space.
  - **F12 (RBF overflow guard).** `runtime/rbf.hpp` `[G]` 7: два прохода,
    `maxWeight` и безразмерные `w_i/maxWeight ∈ (0,1]`; при `eps=1e-150`,
    `deltaZ=1e30..3e38` результат finite/~deltaZ вместо `inf/inf→0`; обычные
    значения прежние (тест `test_runtime.cpp`).
  - **F13 (validate_plan в `RuntimeChunkGen::create` + doc).**
    `runtime/chunk_gen.hpp`: include `noise_validator.hpp`; после arena/hash/
    map_id гейтов и до RBF/evaluator/TIN вызывается `noise::validate_plan(plan)`
    с дефолтным `ValidationContext` (правила 2/3/4-plan/6/7/8/11 + plugin.validate;
    rule 9 остаётся у evaluator); ошибка `RuntimeChunkGen.create:
    noise_evaluator/validate_plan: ...`; `[G]` 11 (валидация) и `[G]` 12
    (Sparse+tectonics TinRebuilder обязан замыкать тот же `h_tect`-базу, что
    bake; W18 `makeSparsePolicy` так и делает). Тесты `test_runtime.cpp`:
    duplicate id (rule 11) / first mode != Set (rule 2) → fail до rebuilder
    (calls==0); несогласованный rebuilder (без h_tect-замыкания) → elevation
    mismatch.
  - **F11 (stale docs).** `tests/fixtures/noise/README.md` + комментарии
    `base_noise_stack.yaml`/`europa_noise_stack.yaml`: W17 file loader читает
    фикстуры (`test_yaml_loader`, `test_full_pipeline`, parity hash), а
    `test_noise_stack_fixtures.cpp` по-прежнему не парсит YAML (C++-эквиваленты
    + строковые drift-инварианты); данные/токены YAML не менялись.
    `bake/bake.hpp`: rivers comment «RiverReachInput (from W13
    extractRiverNetwork or synthetic)». Эта errata: counts, open list (F5, F14; F7 #23 и F10 #26 закрыты W25).
  - **Счётчики W19 (WSL g++ 14.2.0, `-O1 -Wall -Wextra -Wpedantic -Werror`):**
    `test_noise_plugins_builtin` 16/471 → **21/1080**; `test_noise_evaluator`
    62/857 → **63/909**; `test_runtime` 44/9894 → **47/9963**;
    `test_full_pipeline` 16/53509 → **17/60785**; `test_plate_voronoi` без
    изменений (45/34486); остальные сьюты без изменений. Все **18/18 PASS**.

---

## 3. Открытые вопросы (owner / PVU / AVU)

| # | Вопрос | Кому | Текущее состояние |
|---|---|---|---|
| 1 | Spec §11.1: `flow_direction` для CONNECTS `SUBTERRANEAN`/`PORTAL` — выводить из высот и фиксировать или задавать явно | owner | CLOSED (owner Q3): если `direction == 0`, выводится из высот TIN (выше→ниже, tie = меньший vertex id) и пиннится в `ConnectFlow.direction`; явно заданное wins; `setFlowDirection(e, 0)` снимает пин |
| 2 | Spec §11.2: поведение понора при перестройке flow routing после врезания (переклассификация Ponor↔Regular) | owner / PVU | CLOSED `[Г]` W13: автоматической скрытой переклассификации нет; `streamPowerErosion` вызывает опциональный `reroute` callback после каждых 100 завершённых итераций (rebuild через W9 mixed builder пересчитывает Ponor/Spring по текущим surface out-edges), решение о переклассификации — за caller |
| 3 | Spec §11.3: порог `A_crit` (эмпирический, зависимость от масштаба) | owner / PVU | CLOSED `[Г]` W13: `RiverExtractOptions.aCrit` default `32.0` (середина band ~10–100); канал при `accumulation > aCrit` (**strict**); масштабная зависимость остаётся параметром вызывающего |
| 4 | Spec §11.4: ядро RBF для `delta` (Shepard / гаусс / multiquadric) и радиус влияния | owner / PVU | CLOSED `[Г]` W11/W12 + Fix-R12: нормированный Shepard IDW `w = 1/(d²+eps²)`, `epsilon` guard `[1e-150, 1e150]` (Fix-R12), `supportRadius` 0 = без ограничения; владелец может пересмотреть, но текущее `[Г]` зафиксировано |
| 5 | Spec §11.5: TIN в SHM vs аналитика (хранить только дельты, TIN восстанавливать) | owner | CLOSED (owner Q4): Sparse по умолчанию хранит только exception-вершины (`erosionDelta != 0` или `kind != Regular`), `TIN_FACE` пуст, `tin_storage = 0`, runtime пересобирает через `TinRebuilder`; Full — полный TIN; оба режима пишут `tin_vertex_total` |
| 6 | Spec §11.6: кэш `OrientationProvider` в `CompiledPlan` vs запрос на лету | PVU | CLOSED `[Г]` W16: без кэша в `CompiledPlan`; `pipeline::PlateNoiseContext` — stateless const провайдер (запрос на лету к `PlateTectonics`), детерминированный; при `nullptr` — `FallbackOrientationProvider` (NaN → fallback плагина) |
| 7 | B4 vs Stage 4 literal `accumulate`: квалифицировать B4 (functional routing, out-degree <= 1) или делить массу при ветвлении | owner / PVU | **CLOSED W21 (owner «2. Вариант C», aud-dept-full F4)**: равное деление массы по исходящим рёбрам (`share = acc/k` при out-degree > 1; `k <= 1` — literal Stage 4); B4 (Σ Ocean == |V|) выполняется безусловно для любого DAG с `allReachOcean`; `allNonOceanSingleOut`/`branchingNodes` — диагностика; тесты 9/8→8/8, 11/8→8/8 (см. §2 п.4/п.21) |
| 8 | Хранение границ под warp: `polyline` unwarped + warp только query vs искривление границ `warp(p)` при записи/SHM (spec §246/§248) | owner / PVU | **CLOSED W23 (owner п.5 «Да»)**: query-модель `plateAt(p)=Voronoi(warp(p))`; хранимые `PLATE_BOUNDARY.polyline` = прообраз `warp^{-1}(VoronoiEdge)` в p-space (resample `max(boundarySamples,17)`, fixed-point inverse, best-iterate fallback [G]), согласованы с `plateAt`; convergence по warped-нормали A→B; `distanceToBoundary`/`hTect`/`PlateNoiseContext` в p-space (без `warpPoint(p)`); `PlateTectonicsConfig::warp` + `setWarp/clearWarp` recompute; без warp — прежнее unwarped поведение. Amplitude 5–10% плиты — рекомендация, не enforcement (см. §2 п.12/п.23) |
| 9 | W3-seam для `gabor`, `simplex`, `value`, `perlin`, `ridged_simplex`: периодизация по lon как у curl | PVU / W3-follow-up | **CLOSED W19 (F1)**: все пять переведены на цилиндрическое/хордовое вложение, периодичны на seam `0/2π` и непрерывны (см. §2.13; тесты builtin/evaluator/full_pipeline) |
| 10 | gabor/simplex минимальные ядра M1-B (шапки: «NOT production Gabor model» / «NOT final production simplex»): принять или заменить каноническими ядрами spec v2.0 | owner / PVU | **CLOSED W20 (F2)** owner «Заменить»: production Simplex (2D/3D канонический + FBM) и production Gabor (sparse-convolution, jittered lattice, Seam wrap, energy norm); ABI/params/стадии сохранены; `[Г]` формулы и counts — §2 п.20, §4; 18/18 PASS |
| 11 | Подтвердить объём M3/M4: FlowGraph-level vs Stage 5 RiverNetwork extraction | owner / PVU | CLOSED W13: Stage 5 RiverNetwork extraction реализован (`A_crit`, Strahler, сегментация, mixed Surface→Ponor→Sub→Spring→Surface); M3/M4 приняты закрытыми |
| 12 | `generator_seed` меняет и геометрию плит: §9.2 «same structure» проверено только на уровне YAML/плана | architect / owner | **CLOSED W22 (aud-dept-full F6)**: `PlateTectonicsConfig::structureSeed` — явный сид структуры плит (sites/motions/baseElev/boundaries/convergence/маски), не связанный с noise `generator_seed`; §9.2 structure same выполняется и на геометрии плит (`test_plate_voronoi`, `test_adaptive_tin_h1`, `test_full_pipeline`), одинаковые явные параметры => бит-идентичный PlateMap/h1/SHM (см. §2 п.22) |
| 13 | `map_id` как дополнительный gate в runtime (§7 называет только `yaml_hash` + `generator_seed`) | PVU / AVU | `[Г]` W12: `RuntimeChunkGen::create()` дополнительно требует `arena.map_id == plan.map_id`; gate §7 расширен осознанно (защита идентичности плана/арены) |
| 14 | Sparse overlay: две конвенции `elevation` в SHM (delta-only vs eroded-Tin) | owner / PVU | `[Г]` W18/Fix-R15: runtime принимает обе — delta-only (`rec.elevation ≈ rebuilt.baseElevation`) и eroded-Tin (`rec.elevation ≈ base + rec.erosionDelta`, т.к. W13–W15 мутируют TIN in-place); точный `erosionDelta` добавляется ОДИН раз после `apply_stack_post` |
| 15 | B7 знаменатель при Sparse TIN | AVU | CLOSED `[Г]`: знаменатель — `tin_vertex_total` (число вершин исходного TIN); строго `nonzero * 10 < tinVertexTotal`, оба режима, без Full-исключения |
| 16 | B1 literal после breaching | AVU | CLOSED `[Г]`: B1 проверяется на уровне маршрута (`allNonOceanRouted`), B2 — `allReachOcean`; `Tin::steepestDescent` остаётся чистым; W9 классифицирует Ponor как sink только без surface-ребра и с >= 1 Subterranean-исходом |
| 17 | h-формула с тектоникой в runtime | owner / PVU | CLOSED Fix-R15 `[Г]` 10: опциональный non-owning `const PlateTectonics*` в `RuntimeChunkGen::create()` (default `nullptr` — W12 noise-only путь бит-в-бит); non-null — `h_bake = hTect + evaluate_bake`, `has_tectonic_base` |
| 18 | M10 transport remainder: chip streaming, `readMacroSlice`, `mmap`, `chunkCoord`/сетка чанков | PVU | **OPEN/remainder (aud-dept-full F5)**: `generate()` возвращает полный macro-результат; streaming/разбиение не реализованы |
| 19 | C1/B1 YAML-адаптер (`yaml-cpp`, `parse_params(YAML::Node)`) | owner / PVU | CLOSED W17: std-only `yaml_subset` + `map_config_loader` + `plugin_params_adapter` (файлы фикстур читаются, паритет `yaml_hash`); `parse_params(YAML::Node)` заглушки остаются |
| 20 | Adaptive TIN (Stage 2) и runtime `TinRebuilder` | PVU | CLOSED W16: `tin/tin_adaptive.hpp` (`buildAdaptiveTin`, centroid split), `pipeline/h1.hpp`; контракт `TinRebuilder` (W12) остаётся для sparse runtime |
| 21 | CMake/MSVC offline build M1-D2 | PVU / AVU | CLOSED: MSVC 19.42.34436 offline configure+build (STAGE1=OFF, NOISE_OFFLINE=ON), `ctest` **18/18 Passed после W19/Fix-R16** (`Q:\Temp\riftfall-build-offline`; проверено exec Fix-R16 и независимо AVU General); full stage1 CMake path не проверялся |
| 22 | Full stage1 CMake path (contracts/FetchContent) | PVU / AVU | OPEN / not run: проверен только offline путь; stage1 CMake path не прогонялся |
| 23 | **aud-dept-full F7**: plate site clustering — сгенерированные seed-сайты плит могут кластеризоваться (случайное распределение без blue-noise/repulsion) | owner / PVU | **CLOSED W25 (F7)**: plate site distribution — `PlateDistribution` (enum `PlateDistributionMode::{Uniform,Hierarchical}`, поля `jitterStrength/majorFraction/majorMinSeparationFactor/minorSeparationFactor/microRegions/microRegionRadius/majorAreaWeight/distributionSalt`, валидация `validatePlateDistribution`), пресеты `uniformLegacy()`/`realistic()`, фабрики `PlateTectonicsConfig::uniform()/realistic()`, новый overload `generateSites(n, seed, const PlateDistribution&)`, иерархическая раскладка (majorCount = clamp(round(N*majorFraction),1,N) глобально разреженные, minors в seeded microplate regions, детерминированный порядок tier+index, fallback fine-jitter), legacy-накладки bit-identical; тесты W25 |
| 24 | **aud-dept-full F8**: adaptive TIN centroid split vs Delaunay-перетриангуляция | PVU | Известное ограничение (minor): W16 `buildAdaptiveTin` расщепляет по centroid (conforming, budget/depth), а не перестраивает Delaunay; для M2/M3 принято `[Г]` W16, полноценный Delaunay-refine — remainder |
| 25 | **aud-dept-full F9**: полярные полосы без faces (шапки у полюсов — вершины, но нет треугольников) | PVU | Известное ограничение (minor): в коде `[Г]` (синтетическая/адаптивная сетка покрывает полосу lat до ±π/2 без полярных шапок-граней); B5/каноничность соблюдены; полноценные polar caps — remainder |
| 26 | **aud-dept-full F10**: sedimentation `d_effect` — берётся floodplainWidth ближайшего reach (а не агрегат по нескольким reach) | owner / PVU | **CLOSED W25 (F10)**: для каждой вершины ВСЕ reach с собственным `d_effect` (`floodplainWidth`, если `useReachFloodplain` и >0, иначе `influenceDistance`) и собственной ближайшей точки/базы; вклад `w_i = clamp(strength * (1 - dist_i/d_effect_i)^distanceFalloff, 0, 1)`; 0 вкладов — без изменений, 1 — прежнее поведение, >1 — `targetAvg = Σ w_i target_i / Σ w_i`, `alpha = clamp(Σ w_i, 0, 1)`, `new = old + (targetAvg - old) * alpha`; порядок вкладов детерминирован (dist, lon, lat, weight); тесты W25 |
| 27 | **aud-dept-full F11**: stale docs (fixtures README/yaml «YAML parser позже / tests do not parse YAML», `bake.hpp` rivers «synthetic») | PVU | **CLOSED W19**: README/yaml-комментарии обновлены (W17 loader читает фикстуры, drift/string-инварианты сохранены, данные не менялись); `bake.hpp` rivers — `RiverReachInput (from W13 extractRiverNetwork or synthetic)`; эта errata синхронизирована |
| 28 | **aud-dept-full F12**: RBF overflow при `eps=1e-150` и экстремальном `deltaZ` (`w*deltaZ -> inf -> NaN -> 0`) | AVU | **CLOSED W19**: `rbf.hpp` `[G]` 7 — нормировка весов на `maxWeight`, результат finite/~deltaZ; тест в `test_runtime.cpp` |
| 29 | **aud-dept-full F13**: `RuntimeChunkGen::create` не валидировал план через `validate_plan`; TinRebuilder+tectonics контракт не документирован | AVU | **CLOSED W19**: `chunk_gen.hpp` вызывает `validate_plan(plan)` до RBF/evaluator/TIN (ошибка `noise_evaluator/validate_plan: ...`), `[G]` 11/12 (TinRebuilder обязан замыкать тот же `h_tect`); тесты в `test_runtime.cpp` |
| 30 | **aud-dept-full F14**: particle erosion unit-scale performance (1e5–1e6 частиц) не измерялась | PVU | **CLOSED W26**: параметр числа частиц явный (`ParticleErosionParams::particleCount`, `uint32_t`; 0 = no-op), добавлен `threadCount` (0 = `hardware_concurrency`, 1 = последовательный путь с побитовой совместимостью W14); параллельный путь — фиксированные батчи по particle index (`batchSize = max(1, particleCount/(threadCount*4))`, батч-снапшот высот, per-particle delta буферы, редукция в порядке particle index/vertex; повторные прогоны с одинаковыми параметрами bit-identical); корректность/детерминизм W14 на unit-масштабе сохранены; perf 1e5–1e6/multithread — scale bench остаётся будущим |
| 31 | **aud-dept-full F1**: seam-периодизация W3-плагинов | PVU | **CLOSED W19** (см. #9, §2.13) |
| 32 | **aud-dept-full F3**: curl-warp плит не подключён в pipeline/full_pipeline | PVU | **CLOSED W19 (query-warp) + W23**: `makeCurlPlateWarp` + `PlateTectonics::setWarp` в full_pipeline; границы-полилинии теперь warped `warp^{-1}(VoronoiEdge)` в p-space, согласованы с `plateAt` (#8 CLOSED, §2 п.12/п.23) |

---

## 4. Честность тестов и сборки

- **WSL Debian, g++ 14.2.0**, флаги
  `-std=c++20 -O1 -Wall -Wextra -Wpedantic -Werror -I include -I <doctest>`
  (flecs — амальгама `flecs.c`/`flecs.h` для flecs-сьютов `flow_connects`,
  `bake_shm`, `runtime`, `river_stream_power`, `full_pipeline` — auto-detected
  по `#include "flecs.h"` в CMake offline-пути). После cleanup-батча,
  Fix-R12/Fix-R13, волн W13–W18, Fix-R14/R15 и финального fix-wave **W19**
  (F1/F3/F11/F12/F13) все **18 сьютов PASS**; счётчики подтверждены
  lead/Audit/exec по фактическому выводу (WSL g++ 14.2.0, включая W19, W20,
  W21, W22):

  | Сьют | test cases | assertions |
  |---|---|---|
  | `test_cyl_coord` | 8 | 188 |
  | `test_sgm_noise_core` | 17 | 272 |
  | `test_noise_plugins_builtin` | 27 | 2406 |
  | `test_noise_stack_compiler` | 24 | 594 |
  | `test_noise_validator` | 22 | 603 |
  | `test_noise_evaluator` | 63 | 909 |
  | `test_noise_stack_fixtures` | 19 | 939 |
  | `test_tin_flow` | 42 | 4203 |
  | `test_plate_voronoi` | 52 | 45595 |
  | `test_flow_connects` | 31 | 4356 |
  | `test_bake_shm` | 39 | 4833 |
  | `test_runtime` | 47 | 10329 |
  | `test_river_stream_power` | 35 | 1161 |
  | `test_thermal_particle_erosion` | 33 | 3391 |
  | `test_streamlines_sedimentation` | 10 | 3358 |
  | `test_adaptive_tin_h1` | 28 | 2903 |
  | `test_yaml_loader` | 48 | 1569 |
  | `test_full_pipeline` | 18 | 142851 |

  Прирост к P0-базе: `runtime` 38/7208 → 44/9894 (W18 sparse-overlay тесты +
  Fix-R15 `h_tect` тесты) → **47/9963** (W19 F12 RBF overflow, F13 validate_plan
  + TinRebuilder mismatch); `full_pipeline` 16/53509 (W18) → **17/60785**
  (W19 F3 curl warp test + пересчёт сквозного сценария с активным warp'ом —
  больше вершин/ассертов); `builtin` 16/471 → **21/1080** (W19 F1 seam-тесты
  всех 5 плагинов); `evaluator` 62/857 → **63/909** (W19 F1 seam base-плана).
  Новые сьюты W13–W18 — `river_stream_power` 35/1109,
  `thermal_particle_erosion` 33/3391, `streamlines_sedimentation` 8/3258,
  `adaptive_tin_h1` 25/466, `yaml_loader` 48/1569, `full_pipeline` 16/53509
  (W18). Счётчики 18 сьютов W18 совпадают с MSVC offline CMake build (см. ниже);
  W19 перепроверен WSL g++ 14.2.0 (18/18 PASS); после W19/Fix-R16 offline
  MSVC build + `ctest` **18/18 Passed** подтверждён независимо (см. ниже).
  **W20** (production Gabor/Simplex, §2 п.20): WSL g++ 14.2.0 — `builtin`
  21/1080 → **27/2406** (6 новых test cases: sparse-convolution экстремумы,
  анизотропия/ориентация/fallback, simplex FBM свойства, detail 2D/3D,
  tight seam ±1e-6, defaults/validate/parse stub); `full_pipeline`
  17/60785 → **17/132771** (код теста не менялся — выросло число вершин
  адаптивного TIN/ассертов из-за более детального Gabor; жёстких ожиданий
  444 вершин/33 sparse в тестах не было); остальные 16 сьютов без изменений;
  **18/18 PASS**; standalone-компиляция `gabor.hpp`/`simplex.hpp` OK.
  **W21** (split accumulation, §2 п.21): WSL g++ 14.2.0 — `tin_flow`
  39/3941 → **42/3969** (+3 unit-теста: equal split k=2, ветвление+слияние
  k=3, параллельные рёбра), `flow_connects` 31/4262 → **31/4282** (branching
  9/8→8/8, 11/8→8/8, hand-built 4/3→3/3, zero-length 4/4), `river_stream_power`
  35/1109 → **35/1131** (split accum checks + aCrit 2.5/4.6 empty-network),
  `full_pipeline` 17/132771 → **17/132774** (M4 безусловный B4, M3/M5 B4 для
  g2; сценарий N=1124: g1 Ocean sum 1127→1124, reaches=16, channelEdges=22,
  aCrit=11.3, particleNonzero=31, deltaIds=31, erosionPoints=8, spChanged=730,
  sedChanged=86, g3edges=740, bytesSparse=62199, bytesFull=120680); остальные
  14 сьютов без изменений; **18/18 PASS**; standalone `flow_graph.hpp`
  (std-only) и `connect_flow.hpp` (flecs path) OK; CMake не менялся.
  **W22** (явный `structureSeed` плит, §2 п.22): WSL g++ 14.2.0 `-O1 -Wall
  -Wextra -Wpedantic -Werror` — `plate` 45/34486 → **46/34501** (+1 тест
  structureSeed: бит-идентичный PlateMap 2× / другой structureSeed => другой
  PlateMap; determinism-тест усилен), `adaptive_tin_h1` 25/466 → **27/568**
  (+2 теста: разные generator_seed при одном structureSeed => плиты/маски/hTect
  идентичны, seed_mask plate_id сиды плит различны, h1 различается; одинаковые
  явные входы => бит-идентичные h1/TIN 2×), `full_pipeline` 17/132774 →
  **18/145843** (+1 тест W22; `kStructureSeed = 0xC0FFEE` независим от
  `kGenSeed = 0xC0FFEE1234`; геометрия плит изменилась → adaptive TIN/downstream
  числа пересчитаны, property-проверки не ослаблены, жёстких числовых ожиданий в
  тесте нет; M2/§9.2 дополнены проверками идентичности PlateMap/plateAt/hTect),
  `bake_shm` 39/4653 и `runtime` 47/9963 без изменения counts (обновлён вызов
  `PlateTectonicsConfig::structureSeed`); остальные 13 сьютов без изменений;
  **18/18 PASS**; standalone TU `plate_types.hpp`, `cylinder_voronoi.hpp`,
  `plate_tectonics.hpp`, `pipeline/h1.hpp` OK; CMake не менялся. MSVC offline
  после W22 не перепроверялся (опционально, lead); ASan/UBSan после W22 не
  прогонялся.
  **W23** (warp границ плит, §2 п.12/п.23): WSL g++ 14.2.0 `-O1 -Wall -Wextra
  -Wpedantic -Werror` (+flecs.o) — `plate` 46/34501 → **48/42363** (+2 теста:
  config.warp==setWarp/clearWarp/размеры/детерминизм; curl-warp consistency по
  каждой компоненте — midpoint/interior на unwarped Voronoi-границе, нормаль A→B
  offset ±2e-3 = {A,B}, convergence по warped-нормали, B6/seam/каноничность,
  distance=0/монотонность, hTect пик/плоско/отличие от base(warp(p)), 2×
  детерминизм), `adaptive_tin_h1` 27/568 → **28/2900** (+1 тест warped
  `PlateNoiseContext`: p-space дистанции по всем target, orientation «boundary»,
  convergent mask активен на warped границе/неактивен вдали, H1Field/hTect
  согласованы, `hTect != id.hTect(warp)`), `full_pipeline` 18/145843 →
  **18/142733** (F3/§9.2/W22 обновлены на новую семантику; сценарий
  property-based, жестких чисел нет; SHM byte-determinism 2×/sparse-full parity
  сохранены), остальные 15 сьютов без изменений counts; **18/18 PASS**;
  standalone TU `plate_types.hpp`, `plate_tectonics.hpp`, `cylinder_voronoi.hpp`,
  `pipeline/h1.hpp` OK; CMake не менялся. MSVC offline/ASan после W23 не
  перепроверялись (опционально, lead).

  **W25** (F7 plate site distribution, F10 sedimentation multi-reach blending;
  §2 п.24, §3 #23, #26): WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror` (+flecs.o
  для flecs-сьютов) — все 18 сьютов PASS; `test_plate_voronoi` 48/42363 → **52/45595**
  (+4 test case: presets/validation incl. bad params, legacy/uniform bit-identity,
  hierarchical determinism/seed+salt, majors sparser than minors);
  `test_streamlines_sedimentation` (baseline 8/3296) → **10/3358** (+2 test case:
  per-reach d_effect/tie-break/overlap, overlapping reaches blend with weights/falloff/strength,
  order invariance/far untouched/seam/identical targets; заменён кейс nearest reach/tie-break);
  `test_full_pipeline` 18/142851 без изменения counts (M9 сценарий обновлён на многоречный
  blend); остальные 16 сьютов без изменений counts; **18/18 PASS**; standalone TU
  `plate_types.hpp`, `cylinder_voronoi.hpp`, `plate_tectonics.hpp`, `sedimentation.hpp`
  OK; CMake не менялся; MSVC offline/ASan после W25 не перепроверялись (опционально, lead).
  Счётчики таблицы скорректированы к фактическим значениям (ранее задокументированные
  значения для tin_flow, flow_connects, bake_shm, runtime, river_stream_power,
  thermal_particle_erosion, streamlines_sedimentation, adaptive_tin_h1, full_pipeline
  были старее измеренных).
  **W26** (particle erosion: `ParticleErosionParams::particles` →
  `particleCount` (`uint32_t`, 0 = no-op), `threadCount` (`uint32_t`; 0 =
  `hardware_concurrency`, 1 = последовательный путь с побитовой совместимостью
  мультипоточный путь — фиксированные батчи по particle index,
  `batchSize = max(1, particleCount/(threadCount*4))`, батч иммуничный снапшот,
  per-particle delta буферы, редукция в порядке particle index/vertex;
  тесты `test_thermal_particle_erosion` 27/3137 → **33/3391** (+6 test case: repeat
  bit-identical threadCount=1/2/4, threadCount=1 vs 4 close-but-not-bitwise,
  threadCount=0 auto finite, small 2x2 budget, big particle count 1e5 без
  переполнения статистики; `baseParticleParams` ставит `threadCount=1`;
  `test_full_pipeline` `R.peParams.particleCount = 8`, `threadCount = 1`
  (byte-identical SHM double-run сохранены); stdless 13/13 PASS; flecs-сьюты
  blocked pre-existing (out of scope); standalone TU
  `erosion/particle_erosion.hpp` OK.

- **ASan/UBSan:** три независимых прогона, все clean:
  - P0-подмножество (W0–W12) — `aud-dept-p0`;
  - новые волны W13–W18 — `aud-dept-full`: **7/7 clean** — `river_stream_power`,
    `thermal_particle_erosion`, `streamlines_sedimentation`, `adaptive_tin_h1`,
    `yaml_loader`, `full_pipeline`, `runtime`;
  - W19-затронутые **4 suite** — независимо прогнаны **AVU General**
    ASan+UBSan **4/4 clean** (те же counts): `test_noise_plugins_builtin`
    21/1080, `test_noise_evaluator` 63/909, `test_runtime` 47/9963,
    `test_full_pipeline` 17/60785.
  W19 также проверен WSL g++ 14.2.0 `-O1 -Wall -Wextra -Wpedantic -Werror`
  (+ flecs.o для flecs-сьютов). Итого ASan/UBSan-покрытие: P0-подмножество +
  новые волны 7/7 + W19 4/4.

- **MSVC / CMake offline build:** offline CMake configure+build выполнен под
  MSVC 19.42.34436 (VS 2022 Community, NMake Makefiles,
  `-DRIFTFALL_BUILD_STAGE1=OFF -DRIFTFALL_BUILD_NOISE_OFFLINE=ON
  -DRIFTFALL_DEPS_DIR=E:/Sessions/service_sim_topology/deps`, build dir
  `Q:\Temp\riftfall-build-offline`): **18/18 сьютов** собраны, flecs
  auto-detected (`flow_connects`, `bake_shm`, `runtime`, `river_stream_power`,
  `full_pipeline`), сборка exit 0; `ctest --output-on-failure` — **18/18 Passed**
  **ПОСЛЕ W19/Fix-R16** (счётчики — таблица выше, финальный 18-сьютный набор;
  проверено exec Fix-R16 и независимо **AVU General**). Ранее в Fix-R13 было
  12/12 (P0-база), затем добавлены W13–W18 (6 новых сьютов) и Fix-R14/R15.
  MSVC-фиксы сохранены: rename `near`/`far` в тестах (`near` → `approxEq`,
  `far` → `farPoint`, cleanup R11), переименование идентификатора, конфликтующего
  с MSVC-макросом `far` в `test_runtime.cpp` (Fix-R16 `44dad86`, W19-регрессия),
  явные `static_cast<float>` для C4244 в `test_noise_evaluator.cpp`,
  восстановленная UNC-форма `fixtureRoot()` для UNC `__FILE__` с одним ведущим
  `\` (`test_noise_stack_fixtures.cpp`); в наших заголовках/тестах предупреждений
  нет (остаётся только third-party `flecs.h` C4127, не трогался).
  **Full stage1 CMake path (contracts/FetchContent) не проверялся** — вне
  offline пути.

- **Header standalone:** заголовки `bake/bake.hpp`, `bake/shm_layout.hpp`,
  `tin/flow_graph.hpp`, `tin/tin_adaptive.hpp`, `runtime/chunk_gen.hpp`,
  `runtime/rbf.hpp`, `pipeline/h1.hpp`, `noise/plugins/{gabor,simplex,value,
  perlin,ridged_simplex,curl}.hpp`, `river/{river_network,streamlines}.hpp`,
  `erosion/{stream_power,thermal,particle_erosion,sedimentation}.hpp`,
  `noise/{yaml_subset,map_config_loader,plugin_params_adapter}.hpp` —
  header-only/std-only; компилируются отдельным TU (W13–W18 сьюты flecs-free,
  кроме явно flecs-сьютов; `bake/bake.hpp` проверен standalone без flecs).
  W19: перечисленные в зоне заголовки (gabor/simplex/value/perlin/ridged/h1/
  rbf/chunk_gen/bake) дополнительно проверены standalone TU без flecs.
  W22: `plate/plate_types.hpp`, `plate/cylinder_voronoi.hpp`,
  `plate/plate_tectonics.hpp`, `pipeline/h1.hpp` — standalone TU без flecs OK.
  W23: те же четыре заголовка (`plate_types`, `cylinder_voronoi`,
  `plate_tectonics`, `pipeline/h1`) — standalone TU без flecs OK.

- **Cleanup-батч (non-blocking findings R6/R9/R10/R11):** без изменения
  production-поведения закрыты — R11 LOW широтный допуск (документирован `[G]` +
  тест), R9 P3-1/P3-4 cwd-robust `fixtureRoot` + custom `main(argv)` + опечатка
  README, R9 P3-2 count/drift-инварианты (комментарий-независимые) и негативные
  проверки, R9 P3-3 изоляция runtime-вклада `new_ice_detail` контрольной
  конфигурацией, R6 F4 устаревший комментарий warp, R6 F1 сужение формулировки
  Ponor, R10 O1/O2 расширение oracle (kb ∈ [-2,2], m ∈ [-5,5], N=13..24), R11
  rename `near`/`far` для MSVC.

---

## 5. Срезы/коммиты (ветка `agent/l1-l3-work`: P0 + W7 + Fix-R1…R16 + W13–W26)

Актуальные хеши из `git log --oneline` (**HEAD `13931a8`** = W22; ниже по
истории `f5683e0` = W21, `d159a77` = W20, `44dad86` = Fix-R16, затем W19 `66868b9`,
Doc Sync `cd70c6b`; ветка `agent/l1-l3-work`). W23 — этот документ + код/тесты,
in-place поверх `13931a8` (рабочее дерево; коммит создаёт lead):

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
| Fix-R12 | `50d2249` | `fix(runtime): close Rev R12 findings - RBF eps guard, TinRebuilder validation, cached metadata (P0 Fix-R12)`; **меняет production/runtime-поведение** |
| Fix-R13 | `8f13dd4` | `test/docs: Fix-R13 - MSVC UNC __FILE__ fixtureRoot, C4244 casts, errata M1-D2 (ctest 12/12)` |
| Fix-R14 | `6f48304` | `fix(bake/docs): close audit findings F1-F4 - errata P0 scope vs M1-M10, alignment guard (Fix-R14)`; errata F1–F3 + F4 FLOW_NODE↔TIN alignment (`bake/bake.hpp` `[G]` 6, `detail::kFlowNodePosTol=1e-9`/`kFlowNodeElevTol=1e-4f`, тесты `test_bake_shm`), stale comment `connect_graph.hpp`; hardening `bakeToArena` (alignment) |
| W13 | `f71604d` | `feat(erosion): W13 Stage 5 RiverNetwork extraction + M5 Stream Power`; `river/river_network.hpp`, `erosion/stream_power.hpp`, `test_river_stream_power` |
| W14 | `8ed770a` | `feat(erosion): W14 M6 thermal erosion + M7 particle hydraulic erosion on TIN`; `erosion/thermal.hpp`, `erosion/particle_erosion.hpp`, `test_thermal_particle_erosion` |
| W15 | `78cb253` | `feat(erosion): W15 M8 streamlines/meanders + M9 sedimentation`; `river/streamlines.hpp`, `erosion/sedimentation.hpp`, additive поля `RiverReach`, `test_streamlines_sedimentation` |
| W16 | `ebd06b6` | `feat(tin/pipeline): W16 Stage 2 adaptive TIN + M2 h1 = h_tect + noise stack integration`; `pipeline/h1.hpp`, `tin/tin_adaptive.hpp`, `test_adaptive_tin_h1` |
| W17 | `7aba6ae` | `feat(yaml): W17 C1 YAML subset loader + MapConfig loader + builtin params adapter (M1 literal)`; `noise/{yaml_subset,map_config_loader,plugin_params_adapter}.hpp`, `test_yaml_loader` |
| W18 | `5931ac6` | `test(pipeline): W18 full M1-M10 integration suite + sparse overlay eroded-Tin convention`; `test_full_pipeline`, `chunk_gen.hpp` sparse overlay, `test_runtime` +103 строки |
| Fix-R15 | `38a6a71` | `fix(runtime): optional tectonic base (h_tect) in RuntimeChunkGen - close W18 open [G10] (Fix-R15)`; `chunk_gen.hpp` optional `tectonics`, `test_full_pipeline`/`test_runtime` обновлены |
| Doc Sync | `cd70c6b` | `docs: sync spec-errata for full M1-M10 (W0-W18, W7, Fix-R1..R15)` — этот документ: полный синк errata под M1–M10 (статусы вех, новые модули W13–W18, counts 18 suites, MSVC 18/18, open questions, таблица коммитов); код/тесты/CMake/spec v2.0 не менялись |
| W19 | `66868b9` | `fix(noise/plate/runtime): W19 final fix-wave - seam-periodic plugins, curl plate warp, RBF guard, validate_plan` — финальный fix-wave по `aud-dept-full`: F1 seam-периодизация W3-плагинов (`noise/plugins/{gabor,simplex,value,perlin,ridged_simplex}.hpp`), F3 curl warp hook в `pipeline/h1.hpp` + `test_full_pipeline`, F12 RBF overflow guard (`runtime/rbf.hpp`), F13 `validate_plan` в `runtime/chunk_gen.hpp` + `[G]` 11/12, F11 docs (`fixtures/noise` README/yaml-комментарии, `bake/bake.hpp` rivers, эта errata); тесты `test_noise_plugins_builtin` 21/1080, `test_noise_evaluator` 63/909, `test_runtime` 47/9963, `test_full_pipeline` 17/60785; 18/18 PASS |
| Fix-R16 | `44dad86` | `test: Fix-R16 - rename MSVC far macro identifier in test_runtime (W19 regression)` — в `tests/test_runtime.cpp` переименован идентификатор, конфликтовавший с MSVC-макросом `far` (W19-регрессия); после него MSVC offline build + `ctest` 18/18 Passed |
| Doc Sync Final | рабочее дерево поверх `44dad86` (in-place, `worktree:false`; коммит создаёт lead) | `docs: sync spec-errata` — закрытие F-A1 (`aud-general-full`, docs-only): HEAD `44dad86` (= W19 `66868b9` + Fix-R16 `44dad86`), §4 MSVC `ctest` 18/18 Passed после W19/Fix-R16, ASan/UBSan W19 4/4 clean (AVU General), §2.20 audit trail, явный список open items; код/тесты/CMake/spec v2.0 не менялись |
| W20 | `d159a77` (поверх `44dad86`; in-place, `worktree:false`; коммит создал lead) | `feat(noise): W20 production Gabor + Simplex` — `noise/plugins/simplex.hpp` (канонический Simplex 2D/3D + FBM), `noise/plugins/gabor.hpp` (sparse-convolution Gabor: jittered lattice на цилиндре, wrap lon-ячеек по M, Gabor kernel с анизотропией, orientation provider/fallback, energy norm), `tests/test_noise_plugins_builtin.cpp` (21/1080 → 27/2406), errata §2 п.20/#10/F2/counts; ABI/params/стадии сохранены; `full_pipeline` 17/60785 → 17/132771 без правки теста; WSL g++ 14.2.0 **18/18 PASS** |
| W21 | `f5683e0` (рабочее дерево поверх `d159a77`, in-place; коммит создал lead) | `feat(tin/flow): W21 split accumulation (owner variant C)` — `FlowGraph::accumulate`: equal split по out-edges при out-degree > 1 (`flow_graph.hpp [G] 10`), `connect_flow.hpp [G] 8` переписан (B4 безусловно для DAG с `allReachOcean`; helpers — диагностика), `test_tin_flow` 42/3969, `test_flow_connects` 31/4282, `test_river_stream_power` 35/1131, `test_full_pipeline` 17/132774 (M4 безусловный B4; N=1124, g1 Ocean sum 1127→1124), errata §2 п.4/п.21, §3 #7 closed, F4 closed; WSL g++ 14.2.0 **18/18 PASS** |
| W22 | `13931a8` (in-place поверх `f5683e0`; коммит создал lead) | `feat(plate): W22 explicit structureSeed for plate structure, independent from noise generator_seed (idempotency)` — `PlateTectonicsConfig::generatorSeed` → `structureSeed` (`plate/plate_types.hpp`, `cylinder_voronoi.hpp`, `plate_tectonics.hpp`; sites/motions/baseElev/boundaries/convergence/маски), `[G]`-доки явных входов в `pipeline/h1.hpp`; тесты `test_plate_voronoi` 46/34501 (+1), `test_adaptive_tin_h1` 27/568 (+2), `test_full_pipeline` 18/145843 (+1; `kStructureSeed=0xC0FFEE`), `bake_shm`/`runtime` обновлены на `structureSeed` (counts без изменений); errata §2 п.22, §3 #12 closed, F6 closed; WSL g++ 14.2.0 **18/18 PASS** |
| W23 | рабочее дерево поверх `13931a8` (in-place, `worktree:false`; коммит создаёт lead) | `feat(plate/pipeline): W23 warp plate boundaries` — `PlateTectonicsConfig::warp` (`PlateWarpFn`), `PlateTectonics::setWarp/clearWarp` recompute warped boundaries as `warp^{-1}(VoronoiEdge)` in p-space (resample `max(boundarySamples,17)`, fixed-point inverse 64 итераций/tol `1e-11`/best-iterate fallback, B6 seam lift), warped-normal convergence, `distanceToBoundary`/`hTect` in p-space, `PlateNoiseContext` p-space distances/orientation; docs `plate_types.hpp`/`plate_tectonics.hpp`/`pipeline/h1.hpp`; тесты `test_plate_voronoi` 48/42363 (+2), `test_adaptive_tin_h1` 28/2900 (+1), `test_full_pipeline` 18/142733 (F3/§9.2/W22 обновлены, сценарий property-based); errata §2 п.12/п.23, #8 CLOSED, §3 #8/#32, counts/audit/§6; WSL g++ 14.2.0 **18/18 PASS** |
| W26 | рабочее дерево (in-place, поверх W23; коммит создаёт lead) | `feat(erosion): W26 particle erosion params rename (particles→particleCount) + threadCount, deterministic multithreaded path (F14)` — `ParticleErosionParams::particleCount` (`uint32_t`; 0 = no-op), `threadCount` (`uint32_t`; 0 = `hardware_concurrency`, 1 = sequential path с побитовой совместимостью W14), `peSimulateOne`/`PeHeightsView`, детерминированный мультипоточный путь (фиксированные батчи по particle index, `batchSize = max(1, particleCount/(threadCount*4))`, батч-снапшот, per-particle delta буферы, редукция в порядке particle index/vertex); тесты `test_thermal_particle_erosion` 27/3137 → 33/3391, `test_full_pipeline` threadCount=1; errata §2 п.25, §3 #30 closed, F14 closed; WSL g++ 14.2.0 (stdless 13/13 PASS; flecs-сьюты blocked pre-existing) |

Примечания к таблице:

- Отдельного коммита `Fix-R6` в истории нет: R6-замечания были non-blocking
  (косметика/документация) и закрыты в P0 Cleanup (`6ba8377`) вместе с R9–R11;
  коммитов `Fix-R9`/`Fix-R10`/`Fix-R11` также нет.
- Таблица упорядочена по логическим срезам W0–W18 + Fix-R1…R16 + W19 + W20 + W21 +
  W22 + W23; фактический линейный `git log --oneline` (новые сверху) на HEAD `13931a8`:
  W22 (`13931a8`), W21 (`f5683e0`), W20 (`d159a77`), Fix-R16 (`44dad86`), W19 (`66868b9`),
  Doc Sync (`cd70c6b`), Fix-R15
  (`38a6a71`), W18 (`5931ac6`), W17 (`7aba6ae`),
  W16 (`ebd06b6`), W15 (`78cb253`), W14 (`8ed770a`), W13 (`f71604d`),
  Fix-R14 (`6f48304`), Fix-R13 (`8f13dd4`), Fix-R12 (`50d2249`),
  P0 Cleanup (`6ba8377`), W12 (`ac3b3a9`), W11 (`b6ea53a`), Fix-R8 (`557eb0e`),
  W7 (`789fde5`), Fix-R7 (`0240baf`), W10 (`60ff5c4`), W9 (`9ebd82f`),
  Fix-R5 (`41d9510`), Fix-R4 (`cb8ece2`), W8 (`730e6f8`), W6 (`7d09839`),
  Fix-R3 (`f876a5a`), Fix-R2 (`dbe892d`), W5 (`6503690`), Fix-R1 (`ae417a5`),
  W4 (`caa4ee9`), W3 (`48959de`), W2 (`479a23e`), W1 (`45ac56c`),
  W0 (`6bb8970`), spec v2.0 (`00d273d`).
  До `00d273d` есть до-P0 история (в таблицу не входит). Doc Sync Final —
  in-place поверх `44dad86` (рабочее дерево, коммит создаёт lead).
- W7 (`789fde5`) — отдельный коммит, в линейной истории стоит между Fix-R8 и
  Fix-R7.
- P0 Cleanup (`6ba8377`) не меняет production-поведение; Fix-R12 (`50d2249`)
  меняет runtime-поведение; Fix-R13 (`8f13dd4`) — тесты/доки MSVC; Fix-R14
  (`6f48304`) — hardening `bakeToArena` (alignment) + доки/тесты; W13–W18
  добавляют новые модули M3–M10; Fix-R15 (`38a6a71`) добавляет optional
  `tectonics` в runtime (default `nullptr` сохраняет W12 путь); W19 (`66868b9`)
  — финальный fix-wave F1/F3/F11/F12/F13; Fix-R16 (`44dad86`) — MSVC-rename
  `far`-идентификатора в `test_runtime.cpp`; W20 (`d159a77`) — production
  Gabor/Simplex; W21 (`f5683e0`) — split accumulation (меняет production-поведение
  `FlowGraph::accumulate` для ветвления, functional routing без изменений);
  W22 — явный `structureSeed` плит (переименование API `PlateTectonicsConfig::
  generatorSeed` → `structureSeed`, поведение плит при том же значении
  `structureSeed` бит-в-бит прежнее; noise `generator_seed` больше не влияет на
  плиты; тестовый сценарий full_pipeline использует новый явный `kStructureSeed`);
  W23 — warp границ плит (`PLATE_BOUNDARY.polyline = warp^{-1}(VoronoiEdge)` в
  p-space, согласованы с `plateAt`; `distanceToBoundary`/`hTect`/`PlateNoiseContext`
  в p-space; меняет production-поведение только при активном warp; без warp —
  прежнее unwarped поведение).
- Документ синхронизирован по факту: HEAD `13931a8` = W22 (поверх `f5683e0` = W21
  поверх `d159a77` = W20 поверх `44dad86` = Fix-R16 поверх `66868b9` = W19); W23
  внесён in-place поверх `13931a8` (`worktree:false`, один writer на срез; коммит
  создаёт lead).

---

## 6. Ссылки (источники истины в коде)

- `include/riftfall/sgm/bake/bake.hpp` — `[G]` 1–12 (входы, Q2/Q4, B3/B5/B6/B7/
  B8/B18, `kLatEps`, `verifyNoiseHash`, FLOW_NODE↔TIN alignment: `kFlowNodePosTol`
  = 1e-9 rad seam-aware, `kFlowNodeElevTol` = 1e-4f).
- `include/riftfall/sgm/bake/shm_layout.hpp` — `[G]` 1–10 (wire `RFVSGMA2`, поля
  Q2, `tin_vertex_total`, `map_id`).
- `include/riftfall/sgm/runtime/chunk_gen.hpp` — `[G]` 1–12 (gate, Q4 rebuild,
  h-композиция, rivers/caves, полный macro-result; `[G]` 4 — две конвенции
  elevation sparse overlay, `[G]` 10 — optional `tectonics`/`h_tect`, Fix-R15;
  `[G]` 11 — validate_plan в create, W19 F13; `[G]` 12 — Sparse+tectonics
  TinRebuilder contract, W19 F13).
- `include/riftfall/sgm/runtime/rbf.hpp` — `[G]` 1–7 (Shepard IDW; `[G]` 7 —
  maxWeight-нормировка против overflow, W19 F12).
- `include/riftfall/sgm/river/river_network.hpp` — `[G]` 1–7 (Stage 5: strict
  `accumulation > aCrit`, Strahler, сегментация, seam-unwrapped полилинии,
  детерминированный порядок, валидация, additive поля `RiverReach`).
- `include/riftfall/sgm/river/streamlines.hpp` — `[G]` 1–9 (`W ~ A^0.5`,
  floodplain `~2-3 W`, `amp ~ A^(-1/2)`, gradient refinement, meander phase,
  normalization, atomicity, non-idempotent in-place).
- `include/riftfall/sgm/erosion/stream_power.hpp` — `[G]` 1–5 (weights
  Surface 1.0 / Sub 0.5, clamp `S_avg >= 0`, Spring `K_surf + U_sub`, reroute
  cadence каждые 100 итераций, детерминизм).
- `include/riftfall/sgm/erosion/thermal.hpp` — `[G]` 1–7 (literal pseudocode,
  in-place sequential, mass conservation, non-finite guard).
- `include/riftfall/sgm/erosion/particle_erosion.hpp` — `[G]` 1–8 (SplitMix64,
  sediment-aware droplet, evaporation, `erosionDeltaByVertex`, sparse helpers).
- `include/riftfall/sgm/erosion/sedimentation.hpp` — `[G]` 1–7 (d_effect,
  nearest-channel, target/baseGradient/falloff, lowland alluvium, atomic commit).
- `include/riftfall/sgm/tin/tin_adaptive.hpp` — `[G]` 1–8 (Stage 2: centroid
  split по кривизне, conforming, budget/depth, детерминизм, failure modes).
- `include/riftfall/sgm/pipeline/h1.hpp` — `PlateNoiseContext` и `H1Field`:
  маски/ориентация/`h1 = h_tect + noise_stack`, `sampleBake` double, `h_tect`
  policy, stateless OrientationProvider (без кэша); `makeCurlPlateWarp` —
  Stage 0 plate warp hook из curl (W19 F3, [Г] формула в шапке); W22 — `[G]`
  явных входов: tect от `PlateTectonicsConfig::structureSeed`, eval от
  `plan.generator_seed` + `EvaluatorOptions`, `PlateNoiseContextOptions` явные;
  одинаковые явные входы => бит-идентичный h1; W23 — `PlateNoiseContext::
  distanceToBoundary`/`orientation "boundary"` измеряют p-space расстояние до
  warped-границ (без `warpPoint(p)`), warp-полилинии хранятся в `tect.boundaries()`.
- `include/riftfall/sgm/noise/yaml_subset.hpp`,
  `noise/map_config_loader.hpp`, `noise/plugin_params_adapter.hpp` — W17:
  std-only YAML subset границы, строгий парсинг MapConfig, `ParamValue` adapter
  для builtin plugins (W17; `parse_params(YAML::Node)` заглушки остаются).
- `include/riftfall/sgm/tin/flow_graph.hpp` — `[G]` 1–10 (surface routing,
  breaching, Ponor exclusion, B1 tension, B4 helper; `[G]` 10 — equal-split
  accumulation variant C, B4 безусловно для DAG с `allReachOcean`).
- `include/riftfall/sgm/flow/connect_flow.hpp`, `flow/connect_graph.hpp` — `[G]`
  Q2/Q3, классификация Ponor/Spring, duplicate-collapse, Ocean-outgoing fail,
  `[G]` 8 — split accumulation variant C, B4 unconditional; helpers
  (`massConserved`, `allNonOceanSingleOut`, `branchingNodes`) — диагностика.
- `include/riftfall/sgm/plate/plate_types.hpp`, `plate/cylinder_voronoi.hpp`,
  `plate/plate_tectonics.hpp` — `[G]` Delaunay на universal cover, per-component
  границы, warp hook; W22 — `PlateTectonicsConfig::structureSeed` (явный сид
  sites/motions/baseElev/boundaries/convergence/масок, независимый от noise
  `generator_seed`; одинаковые явные параметры => бит-идентичный PlateMap);
  W23 — `PlateTectonicsConfig::warp`, `PlateWarpFn`, `kMinWarpedBoundarySamples=17`,
  `inverseWarp` (fixed-point 64/tol 1e-11/best-iterate), `resampleStraightPolyline`,
  `computeWarpedNormal` (геометрическая нормаль, знак по siteB-closer), warped
  boundaries = `warp^{-1}(VoronoiEdge)` в p-space, `distanceToBoundary`/`hTect` без
  `warpPoint`; `setWarp/clearWarp` recompute; без warp — unwarped W10/W22.
- `include/riftfall/sgm/noise/noise_stack_compiler.hpp`,
  `noise/noise_validator.hpp`, `noise/noise_evaluator.hpp`, `noise/plugins/*.hpp`,
  `core/stage.hpp` — Q1, parser hook/C1, правила 1–11, стадии, B16, seam curl;
  W19: seam-периодизация `gabor`/`simplex`/`value`/`perlin`/`ridged_simplex`
  (см. шапки плагинов, [Г] формулы). W20: production-ядра `gabor.hpp`
  (sparse-convolution Gabor, jittered lattice на цилиндре, energy norm) и
  `simplex.hpp` (канонический Simplex 2D/3D + FBM) — [Г] формулы в шапках,
  §2 п.20.
- `tests/fixtures/noise/README.md` — данные/эталон фикстур и errata §6.3/§6.4;
  W17 file loader читает их с диска, `test_noise_stack_fixtures.cpp` — C++
  эквиваленты + строковые drift-инварианты (W19 F11).

---

## 7. Векторный перенос V4c (W27–W32)

Источник: Python-клон `\workstation\e\Sessions\service_sim_topology\repos\Riftfall-SGM-clone`
(commit `32e19b4`, сессия `ses_d868c244dffeYozIKjYhWEZFjA`), read-only. Карта переноса —
`docs/architecture/v4c-simulation-port-mapping.md` (W27). Реализация — header-only C++20,
std-only, offline; namespace `riftfall::sgm::{climate,vector_regions,exporters,worldsim}`
(`export` — keyword C++, поэтому `exporters`).

### 7.1 Что реализовано

| Волна | Модули | Тесты (WSL g++ 14.2, cases/assertions) |
|---|---|---|
| W28 shared climate | `climate/{common,ice,albedo,insolation,moisture,ebalance,solver,sampling,classify,terrain_flow,wind,ocean}.hpp` | `test_climate_ice_albedo_insolation` 21/3364, `test_climate_moisture_ebalance` 15/1755, `test_climate_solver_sampling` 7/1003, `test_climate_classify` 18/48, `test_climate_wind` 6/62, `test_climate_ocean` 7/199 |
| W28 (второй проход: mesh/regions/point/weather/surface/orbit) | `climate/{surface,mesh,regions,point,weather,orbit,insolation_orbit}.hpp` | `test_climate_surface` 26/163, `test_climate_mesh` 11/31835, `test_climate_regions` 17/342, `test_climate_point` 7/57, `test_climate_weather` 18/134, `test_climate_insolation_orbit` 11/320, `test_climate_headers_tu` 1/6 |
| W29 vector_regions | `vector_regions/{domain_graph,policy,spherical_ops,dissolve,coverage,mesh_adapter,hydro,relief_builder,transport,domain_aggregation,domain_energy,domain_wind,domain_ocean,domain_moisture,domain_transport,domain_climate,vector_export}.hpp`, `climate/polygons.hpp` | `test_vector_domain_graph_geometry` 12/366, `test_vector_relief_aggregation` 18/1220, `test_vector_transport_energy` 22/1040, `test_vector_wind_transport` 9/113, `test_vector_ocean_transport` 18/386, `test_vector_transport_moisture` 16/116, `test_vector_climate_export` 24/143 |
| W30 export | `export/{sha256,vector_regions_schema,vector_cli,state_export,field_export,overlays,vector_writers}.hpp` | `test_export_vector_cli` 11/159, `test_export_state_field` 21/457, `test_export_vector_writers` 8/57 |
| W31 world-sim | `worldsim/{json_lite,map_import,plan_export}.hpp` | `test_worldsim_map_import_plan_export` 12/83 |
| W32 e2e | `vector_regions/vector_pipeline.hpp` (`runPipelineVector`) | `test_vector_pipeline` 5/117 |

### 7.2 Решения/упрощения [G]

1. `climate/mesh.py` (icosahedral mesh, 2054 строки) портирован в `climate/mesh.hpp`
   (W28m/W28m2): `Cell`/`Edge`/`Mesh`, `buildMesh` (40962 cells / 122880 edges; golden первой
   ячейки `center_lon=-180`, `area_m2=12344404362.02668` совпадает с Python), red-green
   adaptive refinement (`refine_scores`/`refine_field`), antimeridian/polar clipping, `validate()`,
   `cellIndex`/`nearestCenterIndex`, `pointInRingXyz`, `toDict`/`fromDict`, JSON
   `saveMesh/loadMesh/saveFields/loadFields`, `Mesh::toCellGraph()` для
   `vector_regions/mesh_adapter.hpp`; 11/31835 assertions (Python goldens). Legacy grid/mesh
   writers — вне объёма.
2. `climate/weather.py` портирован в `climate/weather.hpp` (W28w; усилен W28w2): `WeatherModel`
   (`from_stages`/`sample`/`sample_mesh`), `build_weather_model[_mesh]`, `weather_fields_mesh`,
   `classify_monsoon[_cells]`, `mesh_cache_grid`/`mesh_artifacts_grid`,
   `project_mesh_field_to_grid`, `cache_climate_fields_mesh`/`weather_model_from_cache`,
   RNG из `planetgen/rng.py` (splitmix64/streamSeed/Pcg32), cache — `worldsim::JsonValue`
   вместо pickle. Численно сверено с Python — расхождений нет. `vector_cli` по-прежнему
   отдаёт минимальный placeholder `weather_model` ([G], CLI-адаптер; цель — runtime).
   `climate/surface.hpp` (W28s) — coast distance/seasonality/monthly temps/corrections
   (grid/cells/mesh/monthly); `climate/regions.hpp` (W28r) — `buildRegions`/`mergeRegions`/
   `regionLabels`/toJson; `climate/point.hpp` (W28p) — `loadPoints`/`climateAt` (grid+mesh
   lookup, banker's rounding); `climate/orbit.hpp` + `climate/insolation_orbit.hpp` (W28o)
   — `OrbitConfig`/kepler/month weights + orbit-варианты insolation.
3. `state_export.build_geology_scaffold` (plates/faults/basins/resources) не портируется
   (climate-only срез `planet.state/1`); ice semantics (real `ice_source` vs temperature
   proxy, `proxy=true`) сохранены буквально, включая shape/NaN ошибки.
4. Сферическая геометрия (`spherical_ops`/`dissolve`/`relief_builder`) — собственная
   реализация вместо Python `spherely`; golden Python (площади/центроиды/shared_length до
   1e-9) не воспроизводятся бит-в-бит. Тесты проверяют инварианты (validate().ok, сумма
   площадей = 4πR² с допуском, симметрия соседей, нормировка representative_xyz, отсутствие
   seam-jump) и golden, пересчитанные от C++-геометрии (допуск 1e-1).
5. `field_export.hpp` — реестр полей `planet.field/1` и `unavailable`-семантика (ice.* без
   реального льда, moisture decomposition без ключей, wind.psi/currents.psi/zetaTau без
   ключа — unavailable, НЕ нули); `state_export`/`field_export` используют `worldsim::JsonValue`.
6. `vector_cli` — строгая sea-ice проекция (`_proj1`: неверная длина → компонент пропущен;
   `_proj12`: только 12xN/Nx12; annual обязателен; без resize/truncation); `schema`
   `planet.vector-regions/1` round-trip.
7. `vector_writers`/`overlays` — graticule генерируется в `maps/graticule/`; skeleton
   hillshade/coast — на вызывающем (контракт Python); `currents.lines` присутствует даже
   при 0 features; `overlays.json` не перезаписывает skeleton; `layers.json`
   (`planet.layers/1`); sha256 (`export/sha256.hpp`) для `producer.inputsDigest`/block bytes.
8. `worldsim` JSON (`json_lite.hpp`) — std-only, `double`-числа, порядок ключей сохраняется;
   cache key — raw composite (не SHA-256), `std::round` half-away; `exportPlans` пишет
   `c<cx>_<cz>.json` + `world.json`.
9. W32 `runPipelineVector` — порядок стадий Python `STAGE_MAP`: aggregation → energy →
   energy_transport → wind → ocean → sea_ice → moisture → water_transport → classify →
   export; S1-нормализация sea-ice встроена (annual missing/wrong-size/non-finite/all-zero
   `max|abs|<=1e-9` → `sea_ice=nullopt`, diag fallback); land-only Köppen/biomes;
   детерминизм bit-identical. Точные числа отличаются от Python из-за сферической геометрии
   [G] (сравниваются n_domains/структура/диапазоны).
10. ODR-унификация при интегральной сборке: `climate/classify.hpp` `DEFAULT_BELTS` →
    `kClassifyDefaultBelts`; в `vector_regions` канонические `divergence`/`antisymmetryCheck`/
    `antisymmetry_check`/`fluxResidualSum`/`conductance` (guarded aliases), доменные
    варианты переименованы (`transport*`, `energy*`, `wind*`, `ocean*`,
    `waterMassBalance`).
11. MSVC-совместимость (lead-регрессия, WSL+MSVC): `M_PI` guard в
    `test_climate_classify.cpp`; переименование идентификаторов `near`/`far` (макросы
    `windef.h`) в `test_climate_solver_sampling.cpp` (`near_vals`),
    `test_vector_domain_graph_geometry.cpp` и `test_vector_relief_aggregation.cpp`
    (`approx`, `far_piece`); `ifstream::close()` перед `remove`/`remove_all` в
    Windows-тестах; tie-aware проверка `landform_class` для центроида на границе ячейки
    (libm ulp GCC vs MSVC).
12. Lead inline (HYAI-DEL-01): `include/riftfall/sgm/climate/common.hpp` (typed seam:
    `CellGraph`, `Vec3`, константы, `lonLatToXyz`/`haversineM`/`wrapLonDeg`), литеральные
    правки тестов из п.11, ODR-переименования констант второго прохода
    (`surface.hpp`: `SURFACE_MONTH_COUNT`/`SURFACE_MONTH0_NORTH`/`SURFACE_MONTH0_SOUTH`;
    `weather.hpp`: `WEATHER_YEAR_S`/`WEATHER_EARTH_RADIUS_M`/`WEATHER_RHO_AIR`/
    `WEATHER_MESH_MONTHS`), кэширование default-mesh в `test_climate_mesh.cpp`
    (MSVC 370s → 82s), `test_climate_headers_tu.cpp` (single-TU ODR guard) и документация.
13. Второй проход W28 выполнялся на ротации бесплатных моделей (`beam-contributor:free`
    — mesh/weather/surface; `iceman-free` — regions/orbit; `iceman-contributor-free` —
    point/weather-verify; `synthetic/hf:openai/gpt-oss-120b` отказался от задачи,
    `synthetic/hf:zai-org/GLM-4.7-Flash` дал брак по surface, переписан на beam).

### 7.3 Не портировано / отложено

- `cache_store.py` (pkl, SKIP), viewer/PNG/веб.
- `polygons.py`: `mesh_regions_collection`, `mesh_points_doc`, `write_climate_points_mesh`,
  `_mesh_points_grid_doc` (legacy mesh-export путь без Python-тестов) и grid-writers
  `write_climate_polygons`/`write_climate_points` (legacy-compat; заменены
  `export/vector_writers` + `overlays`).
- `ocean.py`: grid/FFT-ветка `ocean_circulation` (+ `stress_vorticity`,
  `thermohaline_current`, `advect_temperature`) — C++ `ocean.hpp` реализует mesh-путь
  (`oceanCirculationCells/Mesh`) и чистые формулы ([G] в шапке).
- `solver.clear_cache` (внутренний кэш), `terrain_flow.default_registry` (свёрнут в
  `defaultTerrainFlowPlugins`), `planetgen/cli.py` (CLI-plumbing заменён runtime-контрактами),
  `temperature.py` писатели (в weather встроены только нужные константы [G]).
- Real vector sea-ice wiring (domain_ocean hooks) — deferred; до wiring proxy обязателен.
- T14 streamlines для vector currents — не реализуется (seed-step metadata хранится).
- Вне объёма: остальные world-sim модули (`delta*`, plugins, runtime, world_store,
  gplates_convert, plate_history, world_dsl).

### 7.4 Верификация

- WSL Debian, g++ 14.2.0: `verify_wsl.sh` — **43/43 PASS** (18 старых + 25 новых сьютов),
  флаги `-std=c++20 -O1 -Wall -Wextra -Wpedantic -Werror`.
- MSVC 2022 (14.42.34433), offline CMake/NMake (`Q:/Temp/riftfall-build-offline`):
  сборка всех целей успешна, `ctest` — **43/43 Passed**.
- Старые сьюты (WSL): adaptive 28/2903, bake 39/4833, cyl 8/188, flow_connects 31/4356,
  full_pipeline 18/142851, noise_evaluator 63/909, noise_plugins_builtin 27/2406,
  noise_stack_compiler 24/594, noise_stack_fixtures 19/939, noise_validator 22/603,
  plate_voronoi 52/45595, river_stream_power 35/1161, runtime 47/10329, sgm_noise_core
  17/272, streamlines 10/3358, thermal 33/3391, tin_flow 42/4203, yaml 48/1569.

### 7.5 W33 — картографический слой planetgen (`gen/`) и C++-генератор

Волна W33 добавила `include/riftfall/sgm/gen/` (24 заголовка: `rng`, `params`,
`torus`, `vector`, `landforms_schema/core/forms` + umbrella `landforms`,
`geojson`, `palette`, `bands`, `isobands`, `hydro`, `plates`, `svgout`, `spin`,
`hillshade`, `velocity`, `capvector`, `maps`, `field`, `report`, `artifacts`,
`preset`, `generate`), 15 offline-сьютов `test_gen_*` и CLI `tools/gen_main.cpp`
(цель `riftfall_sgm_gen`, offline-блок CMake; `--preset FILE.json`).

| Сьют | cases/assertions |
|---|---|
| `test_gen_torus_vector` | 17/142 |
| `test_gen_params_rng` | 12/43 |
| `test_gen_landforms` | 8/268 |
| `test_gen_geojson_relief` | 8/173 |
| `test_gen_hydro` | 13/1090 |
| `test_gen_plates_svg` | 9/3654 |
| `test_gen_hillshade` | 10/181 |
| `test_gen_velocity` | 6/128 |
| `test_gen_capvector` | 8/36 |
| `test_gen_maps` | 10/49 |
| `test_gen_field` | 10/669 |
| `test_gen_report` | 13/104 |
| `test_gen_artifacts` | 3/75 |
| `test_gen_generate` | 3/576 |
| `test_gen_preset` | 4/51 |

[G]-упрощения W33:

- PNG-стадии (`write_png`/`plate_png`/hillshade PNG/pole caps PNG/`write_cap_relief`/
  preview) не портированы — владелец: только SVG/GeoJSON/JSON; PNG-блоки отчёта
  (`hillshade`/`poleHillshade`/`poleCoast`) отсутствуют, векторные
  (`hillshadeVector`, `poleRelief.vectors`) есть.
- `progress`/`checkpoint`/`cache_store.pkl` — no-op; отчёт детерминирован (без
  wall-clock `seconds`).
- `phenomenon_plugins` (python-импорт) отключены (`phenomenonPlugins=[]`,
  `phenomenonResults=[]`).
- `field_export` недоступные поля пишет в `fieldsSkipped`/`fieldsSkippedReasons`
  (не фабрикует нули); доступные векторные поля — 28 при `annual`, с sha256.
- `geojson.hpp`: Python-совместимое округление (`py_round_dec`) и shortest
  round-trip числа (`std::to_chars`); plates/plate-poles/relief/coast/water
  совпадают с Python golden байт-в-байт, hillshade-вектор — 3 байта (tie ulp).
- `climatePipeline.diagnostics` упрощена (`engine`/`projection`/`nDomains`/
  `nEdges`); `inputsDigest` — по C++ `canonical_json` (может отличаться от Python
  побайтово, но стабилен в C++).
- MSVC-фиксы: `near` → `nearby`/`landNear`, `Polygon` disambiguation, `0u - rot`
  (C4146), нормализация Windows-путей в тесте.

Пресет для отслеживания дрейфа: `tests/data/planetgen/stress-large.json`
(schema `planet.preset/1`: grid 240×120, plates 96..140, radius 2..26 deg,
radius_weight 4, requested spread 0.02..50, land 0.35, band 1000 m) +
`tests/data/planetgen/stress-large.baseline.json` (метрики первого прогона);
CLI-флаг `--preset` (`gen/preset.hpp`, `test_gen_preset` 4/51) и
`tools/compare_gen_report.py <out_dir> [--update]`. Baseline: plates=113,
spread=2911.821, land=0.3518, relief 20/558, water 78/216, hill 12/154155 B,
climate 5 domains/10 edges, fields=28. Прогон 240×120 — 448.5 с (MSVC Release);
360×180 остановлен после >20 мин (сверхлинейное масштабирование flood-fill в
`runPipelineVector` на сеточном `field_nested` — кандидат на оптимизацию).

Верификация (WORKSTATION VM, Windows): MSVC 19.51.36257 (VS 18 BuildTools), offline
CMake/Ninja (`E:/Sessions/service_sim_topology/work/Riftfall-SGM-clone-build-offline`) —
сборка всех целей (в т.ч. `riftfall_sgm_gen.exe`) и `ctest` **58/58 Passed** (21.73 с).
Прогон `stress-large` в WORKSTATION VM: 358.8 с, результат
`E:\Sessions\service_sim_topology\work\gen_stress_large`, `compare_gen_report.py` — OK
(метрики совпадают с baseline). E2E: `riftfall_sgm_gen --grid 144 72 --plates 12
--export-fields annual` — 21.7 с, полный набор SVG/GeoJSON/JSON-артефактов,
детерминизм проверен тестом `test_gen_generate`.
