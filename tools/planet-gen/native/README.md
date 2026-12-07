# planet-gen native kernels (D4 skeleton)

Минимальный C++/ctypes скелет для горячих ядер `tools/planet-gen`.

## Состав

- `include/planetgen_kernels.h` — C ABI (`extern "C"`), статусы, версия ABI.
- `src/point_in_polygon.cpp` — первый порт (нулевой климат-риск): batch point-in-polygon,
  семантика эквивалентна `planetgen.torus.point_in_polygon`.
- `src/kernels.cpp` — `pg_abi_version` и заглушки `step_from/step_to` для moisture/ocean
  (`PG_ERR_NOT_IMPLEMENTED`, ABI зафиксирован заранее).
- `CMakeLists.txt` — сборка shared library `planetgen_kernels`.

Python-обёртка: `planetgen/native_kernels.py` (ctypes, fallback на чистый Python).

## Сборка (пример)

```powershell
cmake -S tools/planet-gen/native -B Q:\Temp\Multfinite\opencode\pg-native-build -DCMAKE_BUILD_TYPE=Release
cmake --build Q:\Temp\Multfinite\opencode\pg-native-build --config Release
```

Результат: `planetgen_kernels.dll` (Windows) / `libplanetgen_kernels.so` (Linux) /
`libplanetgen_kernels.dylib` (macOS).

## Контракт

- Массивы row-major contiguous.
- Возврат `int32_t`: `0 = PG_OK`, ненулевой = ошибка.
- Выходные буферы выделяет вызывающий.
- Любой backend обязан проходить golden-эквивалентность против Python.

## Статус

- `pg_point_in_polygon_batch` — реализован (CPU scalar reference).
- `pg_moisture_step_range` — сигнатура/заглушка (not implemented).
- `pg_ocean_step_range` — сигнатура/заглушка (not implemented).
