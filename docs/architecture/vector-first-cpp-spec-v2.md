# Riftfall-SGM — Проектный документ: Vector-First процедурная генерация рельефа

**Версия:** 2.0 (консолидированная)
**Адресат:** локальный агент-разработчик
**Стек:** C++20, flecs v4.0.4, SHM (`SGM_Vector_Arena`), цилиндрическая топология `CYLINDER_ANTIPODAL_1B`
**Ключевые ограничения:** vector-first (никаких сеток/растров), офлайн-генерация планеты допустима (часы), реки строятся поверх рельефа, подземные ходы (`SUBTERRANEAN`/`PORTAL` в `CONNECTS`) участвуют в стоке, шумовой стек декларативен (YAML + плагины), сид — из генератора.

---

## 1. Цели и границы

**Цель:** убрать «кляксы» и изотропность, получить дендритную речную сеть, острые хребты, осыпи, овраги и корректный сток через пещеры (понор → пещера → источник → океан). Шумовой стек должен быть **декларативным** (YAML), **расширяемым** (плагины) и **переиспользуемым** (именованные типы шума с override для карт).

**В границах:**
- Офлайн-пайплайн генерации планеты (часы).
- Рантайм-генерация чанка (детерминированная, chunk-local).
- Запекание макро-слоя в `SGM_Vector_Arena`.
- YAML-конфигурация шумового стека с плагинами.

**Вне границ:**
- Рендер, клиентская логика.
- Полная симуляция подземных вод (chemical deposition).
- Биомы, растительность, климат.

---

## 2. Жёсткие ограничения

| Ограничение | Следствие |
|---|---|
| Vector-first | Запрещены: heightmap, D8 на сетке, priority-flood на сетке, Eulerian shallow water, grid-based hydraulic erosion. TIN — допустим (вершины/рёбра/грани, не сетка). |
| Цилиндр `CYLINDER_ANTIPODAL_1B` | Все операции периодичны по долготе. Шов `lon=0/2π` — wrap-around. |
| flecs v4 | Плиты, `CONNECTS`-рёбра, речная сеть — сущности/компоненты flecs. |
| Офлайн допустим | Stream Power итеративно (10³–10⁴ итераций), particle erosion, streamline-уточнение — офлайн. |
| Реки поверх рельефа | Порядок: база → TIN → flow routing → аккумуляция → извлечение рек → stream power. |
| Сид из генератора | В YAML нет захардкоженных сидов. `seed` и `seed_mask` взаимоисключающи; default — pass-through генераторного сида. |
| Плагины | Алгоритмы шума — плагины (свой парсер, своя валидация). Ядро не знает про поля плагинов. |

---

## 3. Высокоуровневая архитектура

```mermaid
flowchart TB
    subgraph OFFLINE["Офлайн: генерация планеты (часы)"]
        A["Tectonic Base<br/>Voronoi на цилиндре"] --> B["NoiseStack<br/>YAML + плагины"]
        B --> C["TIN Builder"]
        C --> D["Flow Router<br/>steepest descent + breaching"]
        D --> E["Accumulation<br/>единый граф"]
        E --> F["River Extraction"]
        F --> G["Stream Power<br/>surface + subsurface"]
        G --> H["Thermal Erosion"]
        H --> I["Particle Erosion"]
        I --> J["Streamlines + Meanders"]
        J --> K["Sedimentation"]
        K --> L["Baker → SHM"]
    end

    CONN["CONNECTS graph<br/>LAND / WATER_SURFACE /<br/>ROAD / SUBTERRANEAN / PORTAL"]
    PLUG["Noise Plugin Registry"]

    subgraph RUNTIME["Рантайм: генерация чанка"]
        M["ChunkGen"]
        N["NoiseStackEvaluator<br/>evaluate_bake + evaluate_runtime"]
        O["SparseRBF<br/>erosion delta"]
        M --> N --> M
        M --> O --> M
    end

    L --> SHM[("SGM_Vector_Arena")]
    SHM --> M
    CONN -.orientation field.-> B
    CONN -.subterranean edges.-> D
    PLUG -.algorithms.-> B
    PLUG -.algorithms.-> N
```

**Потоки данных:**
- `CONNECTS` (flecs) → поле ориентации для Gabor, источник подземных рёбер стока.
- `Noise Plugin Registry` → алгоритмы шума (статически регистрируются).
- `SGM_Vector_Arena` → запечённый макро-слой (плиты, TIN, flow graph, реки, спарс-точки эрозии, `NoiseStackHash`).

---

## 4. Модель данных

### 4.1. Классы

```mermaid
classDiagram
    class CylCoord {
        +double lon
        +double lat
        +double z
        +wrap()
        +antipode()
        +distanceTo(other) float
    }

    class TinVertex {
        +uint32 id
        +CylCoord pos
        +float baseElevation
        +float erosionDelta
        +NodeKind kind
    }

    class TinFace { +uint32 v0, v1, v2 }

    class Tin {
        +vector~TinVertex~ vertices
        +vector~TinFace~ faces
        +steepestDescent(v) uint32
        +neighbors(v) span~uint32~
        +locateFace(p) optional~uint32~
    }

    class FlowNode {
        +uint32 id
        +CylCoord pos
        +float elevation
        +float accumulation
        +NodeKind kind
    }

    class FlowEdge {
        +uint32 from
        +uint32 to
        +FlowEdgeKind kind
        +float length
        +float slope
        +flecs::entity connectEdge
    }

    class FlowGraph {
        +vector~FlowNode~ nodes
        +vector~FlowEdge~ edges
        +topoSort() vector~uint32~
        +accumulate()
        +rebuildSlopes()
        +build(Tin, ConnectGraph) FlowGraph
    }

    class RiverReach {
        +uint32 upstream
        +uint32 downstream
        +vector~CylCoord~ polyline
        +int32 strahler
        +FlowEdgeKind kind
    }

    class RiverNetwork {
        +vector~RiverReach~ reaches
        +extractFromFlowGraph(g, A_crit)
    }

    class ErosionPoint {
        +CylCoord pos
        +float deltaZ
    }

    class AotBake {
        +vector~Plate~ plates
        +Tin tin
        +FlowGraph flow
        +RiverNetwork rivers
        +vector~ErosionPoint~ erosion
        +NoiseStackHash noiseHash
    }

    Tin --> TinVertex
    Tin --> TinFace
    FlowGraph --> FlowNode
    FlowGraph --> FlowEdge
    RiverNetwork --> RiverReach
    AotBake --> Tin
    AotBake --> FlowGraph
    AotBake --> RiverNetwork
    AotBake --> ErosionPoint
```

### 4.2. Типы узлов и рёбер

```cpp
enum class NodeKind : uint8_t {
    Regular, Ponor, Spring, Confluence, Ocean
};

enum class FlowEdgeKind : uint8_t {
    Surface,       // steepest descent по TIN
    Subterranean   // направленное ребро из CONNECTS (SUBTERRANEAN/PORTAL)
};
```

### 4.3. Схема SHM (`SGM_Vector_Arena`)

```mermaid
erDiagram
    PLATE ||--o{ PLATE_BOUNDARY : has
    TIN_VERTEX ||--o{ TIN_FACE : belongs
    FLOW_NODE ||--o{ FLOW_EDGE : "from/to"
    FLOW_EDGE ||--o| RIVER_REACH : maps_to
    RIVER_REACH ||--o{ POLYLINE_POINT : contains
    FLOW_NODE ||--o| EROSION_POINT : near

    PLATE { uint32 id; double seedLon, seedLat; float motionX, motionY, baseElev }
    PLATE_BOUNDARY { uint32 plateA, plateB, polylineOffset, polylineLen; uint8 convergence }
    TIN_VERTEX { uint32 id; double lon, lat; float elevation, erosionDelta; uint8 kind }
    TIN_FACE { uint32 v0, v1, v2 }
    FLOW_NODE { uint32 id; double lon, lat; float elevation, accumulation; uint8 kind }
    FLOW_EDGE { uint32 from, to; uint8 kind; float length, slope; uint32 connectEdgeId }
    RIVER_REACH { uint32 upstream, downstream, polylineOffset, polylineLen; int32 strahler; uint8 kind }
    POLYLINE_POINT { double lon, lat }
    EROSION_POINT { double lon, lat; float deltaZ }
```

**Отдельная секция `NOISE_STACK_HASH`:**

```cpp
struct NoiseStackHash {
    uint64_t yaml_hash;        // sha256 от итогового merged YAML
    uint64_t generator_seed;
    uint32_t version;          // = 2
    char     map_id[32];
};
```

**Инварианты SHM:**
- SoA, `uint32` индексы, offset+len для полилиний.
- `lon ∈ [0, 2π)`, `lat ∈ [-π/2, π/2]`. Полилинии через шов **не разрываются**.
- `PLATE_BOUNDARY` — только на границе плит.
- `TIN_VERTEX` хранятся только если `erosionDelta != 0` или `kind != Regular`; иначе восстанавливаются аналитически.
- `NoiseStackHash` обязателен; без него `ChunkGen` не стартует.

---

## 5. Пайплайн генерации

### Стадия 0. Тектоническая база (Voronoi на цилиндре)

**Вход:** `generator_seed`, `CONNECTS` (опционально).
**Выход:** `plates[]`, `boundaries[]`.

- **Сайты плит:** N точек на цилиндре, распределение с кластеризацией (крупные континентальные + мелкие).
- **Voronoi на цилиндре:** метрика `cyl_distance(p,q) = sqrt(Δlon² + Δlat²)`, где `Δlon = min(|lon₁−lon₂|, 2π − |lon₁−lon₂|)`. Delaunay на универсальном накрытии с идентификацией `lon` и `lon + 2π`.
- **Искривление границ:** `warp(p)` — направленный curl-noise (не изотропный), амплитуда 5–10% размера плиты.
- **Вектор движения плиты:** `motion_i ∈ ℝ²` на касательной. Относительное `Δm = motion_i − motion_j`. Конвергенция/дивергенция — знак проекции `Δm` на нормаль границы.
- **Базовая высота:** `h_tect(p) = baseElev(plate(p)) + ridged(dist_to_convergent_boundary) · |Δm| · K_tect`, где `ridged(d) = (1 − d/d_max)²` даёт линейный хребет вдоль границы.

**Шов:** wrap-around во всех метриках.

### Стадия 1. Шумовой стек (YAML + плагины)

> Заменяет жёстко зашитую формулу `tectonic + gabor + curl + ridged`. Полная спецификация — §6.

**Вход:** `CompiledPlan` (из YAML + `generator_seed`), `MaskContext`, `OrientationProvider`.
**Выход:** аналитическая функция `h₁(p) = h_tect(p) + noise_stack(p)`, разделённая на `bake` и `runtime` части.

**Правила:**
- `h₁_bake(p)` включает слои `stage: bake` и `stage: both`. Вычисляется офлайн.
- `h₁_runtime(p)` включает слои `stage: runtime` и `stage: both`. Вычисляется в рантайме.
- `evaluate_bake + evaluate_runtime` = полная `h₁(p) + detail(p)`.
- Runtime-слои **не** влияют на flow routing / эрозию (применяются поверх TIN).

### Стадия 2. TIN

**Вход:** `h₁_bake(p)`, `generator_seed`.
**Выход:** `Tin` (вершины, грани, adjacency).

- Адаптивная триангуляция: плотность вершин ∝ кривизне `h₁_bake`.
- `Tin.neighbors(v)` — соседи по рёбрам (нужно для steepest descent).
- `Tin.steepestDescent(v)` — сосед с минимальной высотой (или `v`, если локальный минимум).
- Цилиндр: периодичность по `lon`. Грани через шов хранятся как обычные (wrap в `CylCoord::distanceTo`).

### Стадия 3. Единый граф стока (surface + subsurface)

**Вход:** `Tin`, `CONNECTS` (flecs).
**Выход:** `FlowGraph` с узлами `Regular/Ponor/Spring/Ocean`, рёбрами `Surface/Subterranean`.

```cpp
FlowGraph buildFlowGraph(const Tin& tin, const ConnectGraph& conn) {
    FlowGraph g;
    // 1. Узлы = вершины TIN (Regular)
    for (auto& v : tin.vertices)
        g.nodes.push_back({v.id, v.pos, v.baseElevation, 0.0f, NodeKind::Regular});

    // 2. Поверхностные рёбра: steepest descent
    for (uint32_t v = 0; v < tin.vertices.size(); ++v) {
        uint32_t u = tin.steepestDescent(v);
        if (u != v) {
            float len = tin.vertices[v].pos.distanceTo(tin.vertices[u].pos);
            g.edges.push_back({v, u, FlowEdgeKind::Surface, len, 0});
        }
    }

    // 3. Подземные рёбра из CONNECTS
    for (auto e : conn.subterraneanEdges()) {
        auto [a, b] = conn.endpoints(e);
        // Направление: явный flow_direction или из высот
        uint32_t from = (a.elev > b.elev) ? a.id : b.id;
        uint32_t to   = (from == a.id) ? b.id : a.id;
        g.edges.push_back({from, to, FlowEdgeKind::Subterranean,
                           conn.length(e), 0, e});
    }

    // 4. Узлы-переходы Ponor / Spring
    for (auto& e : g.edges) {
        if (e.kind == FlowEdgeKind::Subterranean) {
            if (g.outEdges[e.from].empty()) g.nodes[e.from].kind = NodeKind::Ponor;
            g.nodes[e.to].kind = NodeKind::Spring;
        }
    }

    // 5. Ocean: elevation <= SEA_LEVEL → сток теряется
    for (auto& n : g.nodes)
        if (n.elevation <= SEA_LEVEL) n.kind = NodeKind::Ocean;

    return g;
}
```

**Breaching депрессий (поверхностных):**
- Депрессия — вершина, где `steepestDescent(v) == v` и `kind ∉ {Ocean, Ponor}`.
- **Breaching по седлу:** для каждой депрессии ищем минимальное седло (ребро TIN, соединяющее депрессию с областью ниже). «Пробиваем» канал: добавляем flow-рёбра вдоль пути к седлу (виртуальное breaching — переориентация стока без изменения рельефа).
- Заполнение (не breaching) запрещено — создаёт плоские «озёра»-артефакты.
- На шве цилиндра седло может быть «через шов» — `Tin` умеет искать соседей через wrap.

**Подземные депрессии:** аналогично, по `SUBTERRANEAN`-рёбрам (обычно их нет — пещера уже имеет уклон).

### Стадия 4. Аккумуляция

```cpp
void FlowGraph::accumulate() {
    auto order = topoSort();   // поверхность: по высоте; подземелье: по flow_direction
    for (auto& n : nodes) n.accumulation = 1.0f;
    for (uint32_t v : order)
        for (uint32_t eIdx : outEdges[v])
            nodes[edges[eIdx].to].accumulation += nodes[v].accumulation;
}
```

**Топосортировка:** гибрид — по `(kind==Sub ? flowOrder : height)`. Подземные рёбра направлены (атрибут `flow_direction` на `CONNECTS`-ребре; если нет — выводим из высот и **фиксируем** один раз).

**Инвариант:** все пути ведут к `Ocean` (breaching гарантирует отсутствие замкнутых депрессий).

### Стадия 5. Извлечение речной сети

**Вход:** `FlowGraph` с `accumulation`.
**Выход:** `RiverNetwork` (полилинии + `Strahler` + `kind`).

- Порог `A > A_crit` (эмпирический, ~10–100).
- Последовательные рёбра одного порядка → полилиния.
- `Strahler`: слияние двух потоков порядка `n` → `n+1`; впадение `n` в `n+1` → `n+1`.
- **Смешанные реки:** `Surface → Ponor → Subterranean → Spring → Surface → Ocean`. `RiverReach.kind` хранит тип каждого участка.
- Полилинии через шов хранятся непрерывно; `lon` может выходить за `[0, 2π)` — при рендере wrap.

### Стадия 6. Stream Power (итеративно)

```cpp
void streamPowerIterate(FlowGraph& g, Tin& tin,
                        float K_surf, float K_sub,
                        float U_surf, float U_sub,
                        float m, float n, int iterations, float dt) {
    for (int it = 0; it < iterations; ++it) {
        g.rebuildSlopes();
        g.accumulate();

        for (auto& node : g.nodes) {
            if (node.kind == NodeKind::Ocean) continue;
            float S_avg = 0, wsum = 0;
            for (uint32_t eIdx : g.outEdges[node.id]) {
                auto& e = g.edges[eIdx];
                float w = (e.kind == FlowEdgeKind::Surface) ? 1.0f : 0.5f;
                S_avg += e.slope * w; wsum += w;
            }
            S_avg /= std::max(wsum, 1e-6f);

            float K = (node.kind == NodeKind::Regular || node.kind == NodeKind::Spring)
                      ? K_surf : K_sub;
            float U = (node.kind == NodeKind::Regular) ? U_surf : U_sub;

            node.elevation += dt * (U - K * pow(node.accumulation, m) * pow(S_avg, n));
            tin.vertices[node.id].baseElevation = node.elevation;
        }

        if (it % 100 == 0) {
            // re-route: steepest descent + breaching + Ponor/Spring
        }
    }
}
```

**Параметры:** `K_sub << K_surf` (пещера — готовая полость), `U_sub ≈ 0` (нет подъёма внутри). Ponor/Spring — переходы; stream power применяется с весами.

**Периодическая перестройка flow routing** — после врезания русел сток может найти новый понор/седло.

### Стадия 7. Thermal erosion (осыпи)

```cpp
void thermalErosion(Tin& tin, float criticalTan, int iters, float rate) {
    for (int it = 0; it < iters; ++it) {
        for (auto& edge : tin.edges()) {
            float dz = tin.vertices[edge.u].elevation - tin.vertices[edge.v].elevation;
            if (abs(dz) / edge.length > criticalTan) {
                float move = rate * (abs(dz) - criticalTan * edge.length);
                float sign = dz > 0 ? -1.0f : 1.0f;
                tin.vertices[edge.u].elevation += sign * move * 0.5f;
                tin.vertices[edge.v].elevation -= sign * move * 0.5f;
            }
        }
    }
}
```

Полностью локально, halo не нужен. Даёт талусы у подножия склонов.

### Стадия 8. Particle hydraulic erosion (Lagrangian, на TIN)

- `M` частиц (10⁵–10⁶), спавн по seed в случайных точках TIN.
- Скатывание по барицентрическому градиенту грани; переход через ребро при выходе за грань.
- `erosion = K_e · speed · slope · (1 − capacity)`, `deposition = K_d · speed · capacity`.
- Запись изменений в вершины грани с барицентрическими весами.
- 50–100 итераций (часы офлайн).
- Результат: `erosionDelta[]` — **спарс** (только там, где заметно).
- На шве цилиндра `lon` wrap'ится, `locateFace` находит грань на другой стороне.

### Стадия 9. Streamlines вдоль русел + меандры

- Частицы спавнятся **вдоль найденных полилиний** (не по всей карте), скатываются по аналитическому градиенту `h₁ + erosionDelta`.
- Скелетонизация не нужна.
- Меандры: синусоидальное смещение `w(s)` от центральной линии, амплитуда ∝ `A^(−1/2)`.
- Ширина канала: `W ∝ A^(0.5)`.
- Пойма: плоская область шириной ~2–3 W.

### Стадия 10. Sedimentation

- Вершины TIN в пределах `d` от русла выравниваются до базового уровня русла + малый градиент.
- Аллювий в низовьях и у побережий — контраст с резкими горами.
- Через шов — симметрично.

### Стадия 11. Bake в `SGM_Vector_Arena`

**Пишется:**
1. `PLATE[]`, `PLATE_BOUNDARY[]`.
2. `TIN_VERTEX[]` (только с `erosionDelta != 0` или `kind != Regular`), `TIN_FACE[]` (если TIN — часть макро-слоя).
3. `FLOW_NODE[]`, `FLOW_EDGE[]` (включая подземные).
4. `RIVER_REACH[]`, `POLYLINE_POINT[]`.
5. `EROSION_POINT[]`.
6. `NOISE_STACK_HASH` (`yaml_hash`, `generator_seed`, `version`, `map_id`).

**Не пишется:** `h₁(p)` — аналитична, воспроизводится по seed + плитам + YAML.

---

## 6. Шумовой стек: YAML + плагины + сид

### 6.1. Принципы

- **Плагины** — алгоритмы шума (gabor, simplex, ridged_simplex, curl, …). Ядро не знает про их параметры. Плагин сам парсит YAML и валидирует.
- **Типы шума** — именованные конфигурации (`noise_types`), переиспользуются везде.
- **Сид** — из генератора (`generator_seed`), не из YAML. `seed` и `seed_mask` у слоя взаимоисключающи. Default — pass-through (сентинел `0xFFFFFFFFFFFFFFFF`).
- **Override для карт** — `extends` + `override_noise_types` / `replace_noise_types` / `override_noise_stack`.

### 6.2. Плагины (интерфейс)

```cpp
class NoisePlugin {
public:
    virtual ~NoisePlugin() = default;
    virtual std::string_view id() const noexcept = 0;
    virtual Result<ParamsPtr> parse_params(const YAML::Node&) const = 0;
    virtual Result<void> validate(const Params&) const = 0;
    virtual float evaluate(const Params&, const CylCoord& p,
                           uint64_t seed, const OrientationProvider&) const = 0;
    virtual ParamsPtr default_params() const = 0;
    virtual StageMask allowed_stages() const noexcept = 0;
};

class NoisePluginRegistry {
public:
    static NoisePluginRegistry& instance();
    Result<void> register_plugin(std::unique_ptr<NoisePlugin>);
    const NoisePlugin* find(std::string_view id) const;
    std::vector<std::string> list() const;
};

#define REGISTER_NOISE_PLUGIN(PluginType) /* статическая регистрация */
```

**Правило:** новый плагин = новый файл, без правок ядра. Регистрация — через линковку (статическая инициализация).

**Встроенные плагины:** `gabor` (BakeOnly), `simplex` (Both), `value` (Both), `ridged_simplex` (Both), `perlin` (Both), `curl` (DomainWarpOnly).

### 6.3. Определение типов и использование

```yaml
# base/noise_stack.yaml
noise_stack:
  version: 2
  map_id: base

  noise_types:
    fold_gabor:
      plugin: gabor
      params:
        frequency: 0.02
        anisotropy: 2.5
        orientation: { source: connects_land, fallback: 0.0 }

    micro_ridges:
      plugin: ridged_simplex
      params: { frequency: 0.01, octaves: 5, lacunarity: 2.0, gain: 0.5 }

    curl_warp:
      plugin: curl
      params: { frequency: 0.005, amplitude: 50.0 }

  domain_warp:
    - type: curl_warp

  layers:
    - id: base_folds
      type: fold_gabor
      stage: bake
      seed_mask: { type: plate_id, op: xor, salt: 0xCAFE }
      apply: { mode: set }

    - id: ridge_boost
      type: fold_gabor
      params: { anisotropy: 3.0 }        # частичный override типа (merge)
      stage: bake
      seed: 0x100                         # взаимоисключающе с seed_mask
      apply:
        mode: add
        weight: 0.6
        mask:
          type: distance_to_boundary
          target: convergent
          max_distance: 800
          falloff: quadratic

    - id: micro_detail
      type: micro_ridges
      stage: runtime
      seed: 0x200
      apply:
        mode: add
        weight: 0.15
        mask: { type: elevation_range, min: 100, max: 2500 }

  post:
    - { op: terrace, steps: 8, weight: 0.3 }
    - { op: clamp, min: 0, max: 4000 }
```

**Ключевые правила:**
- `plugin` и `params` — **только** в `noise_types`, не в `layers`.
- `layers[].type` — ссылка на именованный тип.
- `layers[].params` — частичный override типа (рекурсивный merge YAML; `params_mode: replace` — полная замена).
- Первый слой в стеке — `apply.mode: set`.
- `stage: bake` идут раньше `stage: runtime`.
- `seed` XOR `seed_mask` — взаимоисключающи (валидатор).

### 6.4. Override для карт

```yaml
# maps/europa.yaml
extends: ../base/noise_stack.yaml
map_id: europa

noise_types:
  europa_ice:
    plugin: gabor
    params: { frequency: 0.06, anisotropy: 4.0, orientation: { source: from_plates } }

override_noise_types:
  fold_gabor:
    params: { frequency: 0.04 }        # merge с базовым

replace_noise_types:
  micro_ridges:
    plugin: ridged_simplex
    params: { frequency: 0.02, octaves: 7, lacunarity: 2.0, gain: 0.5 }

override_noise_stack:
  layers:
    - id: ridge_boost
      type: europa_ice                  # заменили тип
    - id: new_ice_detail
      type: europa_ice
      stage: runtime
      apply: { mode: add, weight: 0.05 }
```

**Порядок слияния:** `extends` → `noise_types` → `override_noise_types` → `replace_noise_types` → `override_noise_stack` → `replace_noise_stack`. Циклы в `extends` — ошибка.

### 6.5. Работа с сидом

**Три источника сида слоя (взаимоисключающие):**

| Источник | YAML | `layer_seed(p)` |
|---|---|---|
| Не задан (default) | — | `generator_seed` |
| Константный сид | `seed: 0xCAFE` | `generator_seed XOR 0xCAFE` |
| Seed-маска | `seed_mask: { ... }` | `generator_seed XOR mask(p)`; `mask(p)==0xFFFFFFFFFFFFFFFF` → `generator_seed` |

**Seed-маски:**

| Тип | Возвращает |
|---|---|
| `default` | `0xFFFFFFFFFFFFFFFF` (pass-through) |
| `plate_id` | `plate_id(p) ⊕ salt` |
| `plate_motion` | `hash(plate_motion(p)) ⊕ salt` |
| `chunk_coord` | `hash(chunk_coord(p)) ⊕ salt` (только `stage: runtime`) |
| `field` | `quantize(field(p)) ⊕ salt` |
| `region` | `region_id(p) ⊕ salt` |

**Комбинирование:** `op: xor | add | mul`.

**Инвариант:** `seed_mask.type == chunk_coord` запрещён на `stage: bake` (шов внутри планеты).

**Семантика `plate_id`:** внутри плиты сид константа (непрерывно), на границе плит скачок (geologically correct — разные террейны). При смене `generator_seed` — вся планета меняется, относительная разница между плитами сохраняется.

### 6.6. Маски и post-операции

**Пространственные маски:** `none`, `plate_id`, `plate_type`, `distance_to_boundary`, `distance_to_coast`, `elevation_range`, `latitude`, `biome`, `chunk_coord`, `field`. Композитные: `all` (AND), `any` (OR), `not`, `blend` (lerp).

**Falloff:** `linear`, `quadratic`, `smoothstep`, `exp`.

**Режимы `apply.mode`:** `set` (только первый слой), `add`, `mul`, `blend` (lerp), `max`, `min`, `overlay`.

**Post-операции:** `invert`, `abs`, `ridge`, `pow`, `clamp`, `terrace`, `bump`, `smoothstep`, `scale`, `bias`. Параметр `weight ∈ [0, 1]` — сила операции.

**Порядок:** `layer.post` применяется до `apply.mode`; `noise_stack.post` — после всех слоёв.

### 6.7. C++ модель

```mermaid
classDiagram
    class NoisePlugin {
        <<interface>>
        +id() string_view
        +parse_params(YAML) Result~ParamsPtr~
        +validate(Params) Result~void~
        +evaluate(Params, CylCoord, uint64, OrientationProvider) float
        +default_params() ParamsPtr
        +allowed_stages() StageMask
    }

    class NoisePluginRegistry {
        +instance()
        +register_plugin(unique_ptr~NoisePlugin~) Result~void~
        +find(string_view) const NoisePlugin*
        +list() vector~string~
    }

    class MapConfig {
        +string map_id
        +optional~string~ extends
        +vector~NoiseTypeSpec~ noise_types
        +vector~NoiseTypeSpec~ override_noise_types
        +vector~NoiseTypeSpec~ replace_noise_types
        +vector~DomainWarpSpec~ domain_warp
        +vector~NoiseLayerSpec~ layers
        +vector~PostOpSpec~ post
    }

    class SeedSource {
        <<variant>>
        PassThrough
        | ConstantSeed(uint64)
        | Mask(SeedMaskSpec)
    }

    class CompiledLayer {
        +string id
        +Stage stage
        +const NoisePlugin* plugin
        +ParamsPtr params
        +SeedSource seed_source
        +ApplySpec apply
        +vector~PostOpSpec~ post
    }

    class CompiledPlan {
        +string map_id
        +uint64 generator_seed
        +vector~CompiledLayer~ layers
        +vector~DomainWarpSpec~ warps
        +vector~PostOpSpec~ post
        +uint64 yaml_hash
    }

    NoisePluginRegistry --> NoisePlugin
    MapConfig --> CompiledPlan
    CompiledPlan --> CompiledLayer
    CompiledLayer --> NoisePlugin
    CompiledLayer --> SeedSource
```

```cpp
class NoiseStackCompiler {
public:
    static Result<CompiledPlan> compile(
        const std::filesystem::path& map_yaml, uint64_t generator_seed);
};

class SeedResolver {
public:
    uint64_t resolve(const SeedSource&, const CylCoord& p) const;
private:
    uint64_t gen_seed_;
    const MaskContext& ctx_;
};

class NoiseStackEvaluator {
public:
    float evaluate_bake(const CylCoord& p) const;      // bake + both
    float evaluate_runtime(const CylCoord& p) const;   // runtime + both
private:
    CompiledPlan plan_;
    MaskContext ctx_;
    SeedResolver seed_resolver_;
};
```

**Компилятор:**
1. Загрузить map.yaml + extends-цепочку → `MapConfig`.
2. Разрешить типы (`noise_types` + override + replace).
3. Скомпилировать слои: найти плагин по `type_name`, merge `params`, `parse_params` + `validate` (через плагин), построить `SeedSource`, проверить `stage` vs `allowed_stages`.
4. Смержить `post`.
5. Записать `yaml_hash` (sha256).

**Валидатор ядра (после компиляции):**
1. `version == 2`.
2. `layers` непуст; первый слой — `apply.mode: Set`; `Set` только у первого.
3. `stage: Bake` идут раньше `stage: Runtime`.
4. `type_name` существует после merge.
5. `seed` и `seed_mask` — не оба заданы.
6. `seed_mask.type == ChunkCoord` ⇒ `stage != Bake`.
7. `seed_mask.type == Field` ⇒ `field` не пуст и существует в flecs.
8. Плагин слоя: `allowed_stages().contains(stage)`.
9. Плагин `domain_warp`: `allowed_stages().contains_warp()`.
10. `params_mode_replace` ⇒ `params` задан полностью.
11. `id` слоёв уникальны; `extends` без циклов.

**Ядро не знает про поля плагинов** — валидация полей в `plugin.validate`.

---

## 7. Рантайм: генерация чанка

```mermaid
sequenceDiagram
    participant Client
    participant Chunk as ChunkGen
    participant SHM as SGM_Vector_Arena
    participant Eval as NoiseStackEvaluator
    participant RBF as SparseRBF

    Client->>Chunk: requestChunk(chunkCoord)
    Chunk->>SHM: readMacroSlice(chunkCoord)
    SHM-->>Chunk: erosionPoints[], rivers[], plates[], noiseHash
    Chunk->>Chunk: verify noiseHash (yaml_hash + generator_seed)
    loop each vertex
        Chunk->>Eval: evaluate_bake(p)
        Eval-->>Chunk: h_base
        Chunk->>Eval: evaluate_runtime(p)
        Eval-->>Chunk: h_detail
        Chunk->>RBF: evaluate(p)
        RBF-->>Chunk: h_erosion
        Chunk->>Chunk: h = h_base + h_erosion + h_detail
    end
    Chunk->>Chunk: attach river polylines + caves
    Chunk-->>Client: TIN mesh + rivers + caves
```

**Формула:** `h(p) = evaluate_bake(p) + RBF(p) + evaluate_runtime(p)`.

- `RBF` — Shepard/гауссово ядро/multiquadric по `EROSION_POINT[]`.
- Реки — из SHM, готовые полилинии.
- Пещеры — `SUBTERRANEAN`-рёбра из SHM; клиент рендерит подземную геометрию отдельно по `FLOW_EDGE.kind == Subterranean`.

**Инвариант:** `evaluate_bake + evaluate_runtime` даёт ту же `h₁(p)`, что и при bake. `yaml_hash` и `generator_seed` в SHM должны совпадать с текущей компиляцией.

---

## 8. Детерминизм и seeding

| Компонент | Источник детерминизма |
|---|---|
| Плиты | `generator_seed` |
| Типы шума | `generator_seed` + `seed_mask` / `seed` слоя |
| Gabor | `layer_seed(p)` + поле ориентации из `CONNECTS` |
| TIN | Delaunay при фиксированном порядке вставки (по `generator_seed`) |
| Flow routing | Tie-break по `id` вершины |
| Топосортировка | Tie-break по `(kind_priority, elevation, id)` |
| Particle erosion | `generator_seed` + фиксированный порядок спавна |
| Streamlines | `generator_seed` + фиксированный порядок |
| Runtime detail | `generator_seed` + `chunkCoord` + `seed_mask` |

**Инвариант:** `hash(generator_seed, chunkCoord)` → одинаковый результат при любом порядке запроса чанков.

**Автоподбор `generator_seed`:** если не задан — сгенерировать случайный и **залогировать**. В `NoiseStackHash` сохраняется итоговый `generator_seed` для воспроизводимости по SHM.

---

## 9. Тестирование

### 9.1. Unit (doctest)

- `CylCoord::distanceTo` — wrap, antipodal.
- `Tin::steepestDescent` — на синтетическом TIN.
- `FlowGraph::topoSort` — с подземными рёбрами (цикл запрещён).
- `FlowGraph::accumulate` — сохранение массы (`Σ A(Ocean) == |V|`).
- `Ponor`/`Spring` — детекция.
- `StreamPower` — стационарное `U = K·A^m·S^n`.
- `Thermal` — угол > критического → перенос.
- `NoisePluginRegistry::register_plugin` — повторная регистрация → `Err`.
- `GaborPlugin::validate` — все ветки ошибок.
- `SeedResolver::resolve` — три варианта, включая sentinel.
- `SeedResolver` с `plate_id` — разный сид на разных плитах, одинаковый внутри.
- `NoiseStackCompiler::compile` — merge `params_override`, `params_mode_replace`, `override_noise_types`, `extends`.
- Валидатор — каждое правило §6.7.

### 9.2. Интеграционные

- Планета с `base.yaml` → нет замкнутых депрессий, реки дендритные, подземные реки через Ponor/Spring.
- Шов цилиндра: река через шов → полилиния непрерывна, аккумуляция корректна.
- Детерминизм: два запуска с одним `generator_seed` + YAML → побайтово одинаковый SHM.
- Один `generator_seed` → детерминированный `h₁`; другой → другой `h₁`, но **структура** (плиты, маски) та же.
- `seed_mask: plate_id` → внутри плиты `h₁` непрерывна, на границе — скачок.
- Плагин, зарегистрированный в тесте, доступен через `plugin: test_...` в YAML.
- `europa.yaml` поверх `base.yaml` → `CompiledPlan` с ожидаемыми типами/параметрами.

### 9.3. Визуальные (Web-обсерватория)

- `h₁` как 2D-карта на цилиндре → визуально нет «клякс», есть хребты и складки.
- Переключение `seed_mask` → разница между плитами видна.
- Переключение `generator_seed` → планета меняется, структура сохраняется.
- Речная сеть: дендритность, слияния, меандры.
- Пещеры: Ponor/Spring видны, поток через них.

---

## 10. Вехи

| Веха | Содержание | Критерий готовности |
|---|---|---|
| **M1** | Плагины + YAML-парсер + компилятор + валидатор | `base.yaml` компилируется; плагины регистрируются; валидатор проходит |
| **M2** | Tectonic base + NoiseStack (gabor + curl + ridged) → `h₁(p)` | Визуально: нет изотропии, есть хребты и складки |
| **M3** | TIN + steepest descent + breaching + аккумуляция | Речная сеть извлечена, дендритная, все пути к Ocean |
| **M4** | Unified flow graph с `CONNECTS` (Ponor/Spring/Subterranean) | Река уходит в понор, выходит из источника, впадает в океан |
| **M5** | Stream Power итеративно (surface + subsurface) | Речные долины врезаны, `K`/`U` различаются |
| **M6** | Thermal erosion на TIN | Осыпи у подножия склонов |
| **M7** | Particle erosion на TIN | Овраги, острые гребни, конусы выноса |
| **M8** | Streamlines вдоль русел + меандры | Плавные изгибы, ширина канала |
| **M9** | Sedimentation + Bake в SHM | SHM заполнена, инварианты соблюдены |
| **M10** | Runtime ChunkGen (аналитика + RBF + detail) | Чанк генерируется детерминированно, реки/пещеры видны |

---

## 11. Открытые вопросы

1. **Формат `CONNECTS`-ребра `SUBTERRANEAN`/`PORTAL`:** есть ли явный `flow_direction`? Если нет — выводить из высот и **фиксировать** при первой генерации.
2. **Поведение понора при перестройке flow routing:** если после врезания русел понор «закрылся» (стал не локальным минимумом) — переклассифицировать в `Regular`, и наоборот.
3. **Порог `A_crit`:** эмпирически на тестовой планете; возможно, зависимость от масштаба (площадь континента).
4. **RBF для `delta`:** Shepard vs. гауссово vs. multiquadric — по скорости в рантайме. Радиус влияния — параметр чанка.
5. **TIN в SHM vs. аналитика:** хранить только дельты (`EROSION_POINT[]`), TIN восстанавливать адаптивно по кривизне `h₁` + дельтам. Рекомендация: **хранить только дельты**.
6. **Кэш `OrientationProvider`:** предвычислять поле в `CompiledPlan` (grid-free BVH по `CONNECTS`-рёбрам) или запрашивать flecs на лету. Рекомендация: кэшировать в `CompiledPlan`.
7. **`allowed_stages` для `gabor`:** `BakeOnly` по умолчанию; если пользователь хочет в runtime — явно разрешить через плагин.
8. **Сентинел сида:** `0xFFFFFFFFFFFFFFFF` (64-битный) вместо 32-битного `0xFFFFFFFF`. В логах показывать полностью.
9. **`override_noise_stack.layers[]`:** merge по `id` или по позиции. Рекомендация: по `id`; новые — в конец.
10. **`noise_threshold` маска:** использовать именованный тип шума как основу маски. Отложить до следующей итерации.

---

## Приложение A: сводка ключевых интерфейсов

```cpp
// ---- CylCoord ----
struct CylCoord {
    double lon, lat, z;
    void wrap();
    CylCoord antipode() const;
    double distanceTo(const CylCoord& o) const;
};

// ---- Tin ----
class Tin {
public:
    std::span<const TinVertex> vertices() const;
    std::span<const TinFace>   faces() const;
    std::span<const uint32_t>  neighbors(uint32_t v) const;
    uint32_t steepestDescent(uint32_t v) const;
    std::optional<uint32_t> locateFace(const CylCoord& p) const;
};

// ---- FlowGraph ----
class FlowGraph {
public:
    std::vector<uint32_t> topoSort() const;
    void accumulate();
    void rebuildSlopes();
    static FlowGraph build(const Tin&, const ConnectGraph&);
};

// ---- StreamPower ----
struct StreamPowerParams {
    float K_surface, K_subterranean;
    float U_surface, U_subterranean;
    float m, n;
    int iterations;
    float dt;
};
void streamPowerIterate(FlowGraph&, Tin&, const StreamPowerParams&);

// ---- Erosion ----
void thermalErosion(Tin&, float criticalTan, int iters, float rate);
void particleErosion(Tin&, int particles, int iters, uint64_t seed);
void streamlinesRefine(RiverNetwork&, const Tin&, uint64_t seed);
void sedimentation(Tin&, const RiverNetwork&);

// ---- Noise stack ----
class NoisePlugin { /* §6.2 */ };
class NoisePluginRegistry { /* §6.2 */ };
class NoiseStackCompiler {
public:
    static Result<CompiledPlan> compile(
        const std::filesystem::path& map_yaml, uint64_t generator_seed);
};
class NoiseStackEvaluator {
public:
    float evaluate_bake(const CylCoord& p) const;
    float evaluate_runtime(const CylCoord& p) const;
};

// ---- Bake ----
void bakeToArena(const AotBake&, SGMVectorArena&);
```

---

## Приложение B: инварианты (проверять в тестах)

1. `∀ v ∈ Tin: kind == Regular ⇒ steepestDescent(v) != v OR kind ∈ {Ponor, Ocean}` (нет мёртвых локальных минимумов).
2. `∀ n ∈ FlowGraph: ∃ путь n → Ocean` (нет замкнутых депрессий).
3. `∀ e ∈ FlowGraph: e.kind == Subterranean ⇒ e.connectEdge != null`.
4. `FlowGraph.accumulate`: `Σ A(Ocean) == |V|` (сохранение массы).
5. `CylCoord.lon ∈ [0, 2π)` для всех TIN/FlowNode.
6. Полилинии через шов: `∃ k: |polyline[k+1].lon − polyline[k].lon| < π`.
7. SHM: `count(erosionDelta != 0) < 0.1 · |TIN_VERTEX|`.
8. `NoiseStackHash` в SHM: `yaml_hash` + `generator_seed` совпадают с текущей компиляцией.
9. В YAML нет `seed` на уровне `noise_stack`/`noise_types`.
10. `seed` и `seed_mask` у слоя взаимоисключающи.
11. `seed_mask.type == ChunkCoord ⇒ stage != Bake`.
12. `layer_seed = generator_seed` при sentinel `0xFFFFFFFFFFFFFFFF`; иначе `generator_seed XOR mask(p)`.
13. `plugin`/`params` — только в `noise_types`.
14. Ядро не знает про поля плагинов; валидация — в `plugin.validate`.
15. `allowed_stages` плагина проверяется ядром для каждого слоя.
16. `evaluate_bake + evaluate_runtime == h₁(p) + detail(p)`.
17. Runtime-слои не влияют на flow routing / эрозию.
18. `yaml_hash` в SHM совпадает с текущим YAML; иначе `ChunkGen` не стартует.

---

*Конец документа.*