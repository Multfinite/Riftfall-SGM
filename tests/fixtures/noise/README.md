# Noise stack fixtures (spec v2.0 §6.3–§6.4)

Канонические YAML-данные шумового стека Riftfall SGM (C++ core, M1).
Служат эталоном для C1/B1 YAML-адаптера и для сквозных тестов W4 (компилятор
`noise_stack_compiler.hpp`), W5 (валидатор `noise_validator.hpp`) и W6
(вычислитель `noise_evaluator.hpp`).

## Состав

| Файл | Что это | Ожидание |
|---|---|---|
| `base_noise_stack.yaml` | §6.3 base: типы `fold_gabor` (gabor), `micro_ridges` (ridged_simplex), `curl_warp` (curl); `domain_warp: [{type: curl_warp}]`; слои `base_folds` (bake, set, `seed_mask: plate_id xor 0xCAFE`), `ridge_boost` (bake, add 0.6, `params: {anisotropy: 3.0}`, `seed: 0x100`, маска `distance_to_boundary` convergent/800/quadratic), `micro_detail` (runtime, add 0.15, `seed: 0x200`, маска `elevation_range` 100..2500); `post`: terrace + clamp. | Компилируется, валидируется, вычисляется. |
| `europa_noise_stack.yaml` | §6.4 europa: `extends: ../base/noise_stack.yaml`, `map_id: europa`; новые типы `europa_ice` (gabor 0.06/4.0, ориентация `from_plates`) и `europa_detail` (perlin 0.05/4); `override_noise_types.fold_gabor` (frequency 0.04, merge); `replace_noise_types.micro_ridges` (octaves 7, frequency 0.02); `override_noise_stack.layers`: `ridge_boost -> europa_ice`, `new_ice_detail -> europa_detail` (runtime, add 0.05). | Сливается с base и компилируется; 4 слоя. |
| `invalid/gabor_runtime.yaml` | Нарушение §6.7 **rule 8**: плагин `gabor` (BakeOnly) на `stage: runtime`. | Compile/validate — ошибка rule 8. |
| `invalid/seed_and_seed_mask.yaml` | Нарушение §6.7 **rule 5**: у слоя заданы и `seed`, и `seed_mask`. | Compile/validate — ошибка rule 5. |
| `invalid/duplicate_layer_id.yaml` | Нарушение §6.7 **rule 11**: два слоя с одинаковым `id: dup`. | Compile/validate — ошибка rule 11. |

## Errata (осознанные отличия от примеров спецификации)

1. **terrace min/max (base, §6.3).** В примере §6.3 у `terrace` указаны только
   `steps: 8, weight: 0.3`. Вычислитель W6 требует явный диапазон `min`/`max`
   (высотный масштаб; дефолта `[0,1]` нет — Fix-R4 M1, `[G]`): без него
   `NoiseStackEvaluator::create()` падает. В фикстуре добавлены `min: 0,
   max: 4000` (шаг террасы 500 на 0..4000).
2. **europa runtime detail: gabor → perlin (europa, §6.4).** Пример §6.4
   определяет `europa_ice` как `gabor` (BakeOnly, §6.2) и ставит его на слой
   `new_ice_detail` со `stage: runtime`, что нарушает §6.7 rule 8
   (`allowed_stages().contains(stage)`). В фикстуре добавлен тип
   `europa_detail` = `perlin` (Both: Bake + Runtime), и `new_ice_detail`
   ссылается на него. Исходный вариант спецификации сохранён как негативный
   C++-тест в `tests/test_noise_stack_fixtures.cpp` («spec errata: original
   §6.4 …»): merge проходит, compile падает с `not allowed at stage
   'runtime'`.
3. **`extends: ../base/noise_stack.yaml`.** Это логический путь из §6.4
   (раскладка `base/noise_stack.yaml` + `maps/europa.yaml`). В фикстурах файлы
   лежат рядом (`base_noise_stack.yaml`, `europa_noise_stack.yaml`); резолвер
   тестов отображает `../base/noise_stack.yaml` на C++-эквивалент base-фикстуры.

Также §6.3 оборачивает конфиг в ключ `noise_stack:`, а §6.4 задаёт `extends`,
`map_id`, `noise_types`, ... на верхнем уровне — фикстуры повторяют примеры
спецификации буквально, включая это различие (C1/B1 должен поддержать оба
варианта).

## Роль C1/B1 (YAML-адаптер) и текущих тестов

yaml-cpp/fkYAML в зависимостях std-only сборки по-прежнему **отсутствуют**
(`parse_params(YAML::Node)` в плагинах — честные заглушки). C1/B1 закрыт W17:
std-only файловый путь `noise/yaml_subset.hpp` → `noise/map_config_loader.hpp`
→ `noise/plugin_params_adapter.hpp` читает эти же YAML-файлы с диска;
`tests/test_yaml_loader.cpp` и `tests/test_full_pipeline.cpp` парсят фикстуры
из файлов, паритет `yaml_hash` подтверждён (FNV-1a 64, owner Q1). Поэтому:

- фикстуры — это **данные/эталон** для C1/B1 file loader (W17);
- `tests/test_noise_stack_fixtures.cpp` по-прежнему их **не парсят** напрямую:
  он проверяет строковые инварианты (наличие ключей/значений, дрейф-чек) через
  `ifstream` и строит **точные C++-эквиваленты** `MapConfig` (AST
  `ParamValue`/`NoiseTypeSpec`/`NoiseLayerSpec` из `noise_stack_ast.hpp`),
  повторяющие эти файлы с учётом errata, и прогоняет на них полный конвейер:
  `NoiseStackCompiler::compile` (extends-резолвер, strict parse-hook
  `ParamValue -> Params`), `validate_plan`/`validate_merged` (W5),
  `NoiseStackEvaluator::create` + `evaluate_bake`/`evaluate_runtime`/`full`/
  `apply_stack_post` (W6);
- C++-эквиваленты в тесте — эталон паритета для C1/B1 file loader; данные и
  токены YAML-файлов не меняются (только комментарии), чтобы drift-тесты
  оставались зелёными.

Запуск: тест сам находит фикстуры по кандидатам: от `__FILE__`
(`tests/fixtures/noise/...`), подъёмом вверх от текущего каталога и от
каталога исполняемого файла (`argv[0]`, захватывается в `main`). Поэтому он
работает и из корня репозитория, и из копии `include` + `tests` во временном
каталоге (без CMake-дефайнов).
