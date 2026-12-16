# Отчёт V01: ревью волны «меш и точечные стадии» (задачи T01–T06)

Волна: «меш и точечные стадии». Задачи: T01 (контракт/каркас), T02 (генератор меша),
T03 (сэмплирование), T04 (точечные стадии: insolation/albedo/ebalance/surface),
T05 (classify на ячейках + регионы), T06 (solver). Контракт: `docs/contracts/climate-mesh-contract.md`;
план/карта: `docs/plans/polygonal-climate-transition-plan.md`, `docs/plans/polygonal-climate-transition-map.md`.

Среда ревью: Python 3.14.7, numpy 2.5.5 (в среде разработчика по контракту — Python 3.11.9, numpy 2.4.6).
Запуск тестов: `python3 tools/run_tests.py --include planet-gen --only <имя> [--verbose]` из корня воркфлоу.

## Вердикт

`принято`

Блокирующих замечаний нет. Дефекты не фиксируются (это задача F01). Ни `approved` не выставлено, отчёт не подписан владельцем.

## Замечания

| Место | Дефект / расхождение | Основание | Что исправить |
| --- | --- | --- | --- |
| `tools/planet-gen/planetgen/climate/mesh.py` (`to_dict` с `include_polygons=False`, `Mesh.from_dict`) | Расхождение: `to_dict(include_polygons=False)` опускает ключ `polygon`, но `from_dict` на таком dict бросает `ValueError` («без обязательного поля 'polygon'»). | Контракт §4.1 требует `cells[].polygon` как обязательное поле «для всех потребителей», но §4.1 также допускает опциональное исключение через `include_polygons=False`. | Согласовать контракт и код: либо убрать флаг `include_polygons=False`, либо разрешить `from_dict` отсутствие `polygon` (тогда сам контракт править). |
| `tools/planet-gen/tests/test_climate_solver.py` (5pt-тор, wide-тор, порог CG vs FFT) | Расхождение: в журнале плана (§8) заявлено `tor rel L2 CG vs FFT 5.9e-11`, но тест фиксирует порог `err <= 1e-8`. | План: «тесты 80/80 зелёные (tor rel L2 CG vs FFT 5.9e-11…)»; фактическое значение не воспроизводится/не зафиксировано в тесте. | Зафиксировать измеренное значение или обновить план/контракт. |
| `tools/planet-gen/tests/test_climate_mesh.py` (адаптивный freq=64, синтетическое поле) | Превышение ориентира времени: build ≈ 2.87 с при N=66 529, E=199 581 против ориентира «≤ 2 с» (план §6, шаг 8 T02). | Ориентир из плана; замер в тесте 2.87 s. | Калибровать `refine_threshold`/`freq` по реальным `refine_scores` (Q-MESH-02): цель ≤ 2 с. |
| `Mesh.cell_index` (индекс бинов 5°, замер в `test_climate_mesh.py`) | Замер 92.7 мкс/запрос (10k точек) — чуть ниже заявленного диапазона Q-MESH-03 (95–120 мкс). | Q-MESH-03 фиксирует «~95–120 мкс/запрос»; измерение дало 92.7 µs. | Перепрофилировать (бин 5°); целевая единица–десятки мкс. |
| `tools/planet-gen/spikes/mesh_strategy_spike.py` | Не воспроизводим в среде ревью: scipy отсутствует, стратегия A падает с `ModuleNotFoundError: scipy`. | Числа спайка (N=86 775, E=260 319, ~4.35 s против ориентира 2 s) возьмутся из запуска спайка на машине с scipy. | Замер на машине с scipy; зафиксировать. |
| Требования «surface Дейкстра/поправки» и «потенциал Гельмгольца» | Отсутствуют в коде T01–T06 (часть уточнена ниже: belts=36/5°, t_hat=(belts//2+1), region.polygon — конкатенация Cell.polygon без растворения). | Поиск по репозиторию; вероятно, относится к T07/T10. | Уточнить постановку у ПУО/владельца. |
| `save_fields` | Не проверяет длину при записи: пишет `meta.counts.cells` = фактической длине массива, поэтому ошибку длины видит только `load_fields` на файле, сформированном вручную. | Контракт §4.3: «При загрузке load_fields(path) проверяет длину массива (== meta.counts.cells)». | При записи сохранить ожидаемую длину N (из меша/метаданных) в `meta.counts.cells`. |
| `velocity_to_flux` / `flux_to_velocity` (LS roundtrip) | Число ~1.1% (погрешность обратного преобразования velocity ↔ flux) не найдено в репозитории. | Поиск по docs/ и коду. | Замерить на мешах T07 и зафиксировать. |

Дополнительно (не дефекты, но расхождения с заявленными числами): `to_dict(include_polygons=False)` → `from_dict` падает (см. первое замечание).

## Проверки контракта `planet.climate-mesh/1` (результаты прямых проверок)

Пробный меш `build_mesh(freq=8)` (без сгущения: N=642, E=1920, F=1280):

- Константы модуля совпадают с контрактом: `SCHEMA="planet.climate-mesh/1"`, `VERSION=1`, `GRID_STRATEGY="icosahedral_geodesic"`, `DEFAULT_FREQ=64`, `DEFAULT_REFINE_LEVELS=2`, `DEFAULT_REFINE_THRESHOLD=0.85`, `LOOKUP_METHOD="spherical-point-in-polygon"`, `NEAREST_METHOD="nearest-center"`, `TIE_RULE="min-cell-id"`, `SOLVER_DECISION="own-cg"`, `FIELD_DTYPES=("float64","uint8")`, бин `binDeg=5.0`.
- `validate()` возвращает все обязательные поля (§3.2), `ok=true`; отсутствуют ключи.
- `Σ area_m2 / (4πR²) = 1.0000000000000002` (отн. ошибка ~2e-16 ≤ 1e-9).
- Детерминизм: два `build_mesh(freq=8)` дают побитово равные `cells`/`edges`.
- Поиск: для центров всех ячеек `cell_index(center) == cell.id`; `nearest_center_index(center) == cell.id`.
- Полюса `lat=±90`: любой `lon` даёт одну и ту же ячейку; `lon=180` и `lon=-180` дают одинаковый результат (`cell_index(0,180) == cell_index(0,-180)`).
- Рёбра: все пары отсортированы, уникальны, `a<b`; `length_m>0`, `shared_length_m>0`; для 50 рёбер max относительная ошибка формулы `length_m = R·atan2(|a×b|, a·b)` = 5.7e-15.
- Сериализация: `to_dict → from_dict → to_dict` даёт бесконечно равные `cells` (id/center/areaM2/polygon/neighbors) и `edges` (a/b/lengthM/sharedLengthM); round-trip npz (`save_mesh`/`load_mesh`) сохраняет ячейки/рёбра и площади побитово; `save_fields`/`load_fields` работают для `float64`-поля длиной N; имя `T` и dtype `int32` отклоняются; `to_dict(fields=...)` даёт `"fields": {"t": {"dtype": "float64", "values": [...]}}`.
- Зависимости: в `planetgen/climate/{mesh,sampling,insolation,albedo,ebalance,surface,solver,classify,regions}.py` только stdlib + numpy (scipy/shapely не импортируются).

Проверено также по тестам: `split=15`, `polar=2` (разрез шва ±180° и полюса на малом меше), покрытие случайных точек (сумма попаданий = число точек).

## Математика стадий и solver (по тестам и коду)

- sampling (T03): nearest/bilinear с замыканием долготы, кламп широты; inverse-проверка на контрольных точках; консервность (средние/веса); моря/высотные/широтные поля переносятся на центры ячеек.
- Точечные стадии (T04): зональные пояса (ebalance по поясам, belt_index), альбедо-сглаживание (`smooth3x3`/`smooth_cells`), EBM 1D (steps-параметр влияет на результат; равновесие C_ocean vs C_land совпадает ±0,01 K); surface-правки (monthly temperatures: среднее по месяцам = T_sfc, полуамплитуда = A_season, фаза; coast distance по рёбрам меша, `d_coast_km` отсутствует → ValueError).
- Свёрка с растровой версией (допуск 5–10%): зональные средние T_sfc vs растр ≤ 5%, |ΔT| ≤ 2.0 K; зональные средние f_c/A_season vs растр ≤ 10%.
- solver (T06): дивергенция/градиент/взвешенный лапласиан на графе меша; дивергенция потока после проекции ≤ 1e-8 (относительно масштаба); проекция идемпотентна (повторная поправка ≤ 1e-8 масштаба); CG сошёлся на синтетических мешах; сверка с FFT-решателем на регулярной сетке (5pt-тор, wide-тор) — порог 1e-8, заявленное 5.9e-11 не воспроизводится.
- classify/regions (T05): на меше N=162, E=480 получено 19 регионов Кёппена, 49 биомов; слияние связных ячеек одного класса (максимальность), round-trip class_code → rebuild.

## Тесты (реальный прогон, rc и число проверок)

Все 16 файлов rc=0 (итог: 16/16, ~165.5 s суммарно; отдельные длительности: mesh 22.2 s, integration ~91.7 s, остальные < 2 s).

| Тест | rc | проверок | примечание |
| --- | --- | --- | --- |
| `test_climate_mesh.py` | 0 | 12 групп | accessors; small mesh (N=642, E=1920, split=15, polar=2); lookup small (центры, полюса, шов, границы, 3000 случайных точек, ValueError); adaptive16 (baseN=2562, adaptN=4314); default freq=64 (N=40962, E=122880, F=81920); default lookup (92.7 мкс/запрос, детерминизм); adaptive freq=64 (N=66529, E=199581, build=2.87 s); adaptive64 sampler; json roundtrip; npz (61248 B сжат, 241166 B без); validate invalid mesh |
| `test_climate_sampling.py` | 0 | 8 | 6×[ok] + inverse/conservation |
| `test_climate_pointwise_mesh.py` | 0 | 11 | 11×[ok] + итог |
| `test_climate_classify_mesh.py` | 0 | 8 | 8×[ok] + итог (N=162, E=480; регионов Кёппена=19, биомов=49) |
| `test_climate_solver.py` | 0 | 12 | 12×[ok] + ALL CLIMATE SOLVER TESTS OK |
| `test_climate_insolation.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_albedo.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_ebalance.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_surface.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_classify.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_polygons.py` | 0 | 5 | categorical, banded, write, clip, point |
| `test_climate_wind.py` | 0 | 10 | 10×[ok] + итог |
| `test_climate_weather.py` | 0 | 9 | 9×[ok] + итог |
| `test_climate_moisture.py` | 0 | 11 | 11×[ok] + итог |
| `test_climate_ocean.py` | 0 | 8 | 8×[ok] + 1 [skip] (native backend недоступен) |
| `test_climate_integration.py` | 0 | 6 | 6×[ok] + 1 [skip] (прод-сетка, CLIMATE_INTEGRATION_FULL не задан) |

Итого: 16/16 файлов пройдено, ~150 проверок (2 gated skip).

## Дополнения из КУО (проверено по коду)

- `ebalance.py`: `DEFAULT_BELTS = 36` (комментарий: «5°, как 36 строк растра»), `belt_index` распределяет ячейки по широтным поясам; состояние чекпоинта `t_hat` имеет форму `(belts//2+1)` = 19 при belts=36 (`ebalance.py:118, 374`).
- `regions.py` (`build_regions`): `region["polygon"]` строится конкатенацией `Cell.polygon` ячеек региона — MultiPolygon без растворения внутренних рёбер (общих границ между ячейками региона).
- Числа из КУО по T06 (`div ratio ~7.6e-11`, `CG vs FFT 5.9e-11/2.58e-13`) в тестах `test_climate_solver.py` не найдены; тест фиксирует пороги 1e-8. Заявленные числа требуют замера.

## Риски и открытые вопросы

- **Q-MESH-02** (время/бюджет адаптивного mеша): замер с синтетическим полем дал build ≈ 2.87 s при N=66 529 против ориентира ≤ 2 s; N в бюджете [40 000, 160 000]. Реальные `refine_scores` (маска воды/озёр, рельеф) недоступны — числа спайка (N=86 775, E=260 319, ~4.35 s) не воспроизводятся.
- **Q-MESH-03** (`cell_index`): замер 92.7 мкс/запрос, заявленный диапазон 95–120 мкс; требует перепрофилирования.
- **Q-T06-01**: по плану решён (Mesh не хранит треугольники; T07 использует поток/проекцию). Заявленное число `tor rel L2 CG vs FFT 5.9e-11` не подтверждено тестом (порог 1e-8).
- **LS roundtrip velocity ~1.1%**: число не найдено в репозитории; требует замера в T07.
- **Perf**: 40–160 тыс. ячеек × 4800 шагов влаги не измерялось в этой волне (T08); риск консервативности на нерегулярной сетке (тесты массы/энергии — вне волны).

## От кого адресована доработка

Замечания первого уровня (контракт-асимтронимность `include_polygons=False`/`from_dict`, нефиксированное число 5.9e-11, порог времени build, замер `cell_index`, `save_fields`) — адресованы исполнителю F01 и владельцу (контракт/план).
