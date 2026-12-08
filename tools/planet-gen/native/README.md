# planet-gen native kernels (D4)

Опциональные C++/ctypes ядра для горячих циклов `tools/planet-gen`.

## Состав

- `include/planetgen_kernels.h` - C ABI (`extern "C"`), статусы, версия ABI.
- `src/point_in_polygon.cpp` - batch point-in-polygon (CPU scalar reference),
  семантика эквивалентна `planetgen.torus.point_in_polygon`.
- `src/moisture.cpp` - `pg_moisture_step_range` (CPU scalar reference): шаг/диапазон
  шагов `moisture_budget` (semi-lagrangian advection + P/E источник/сток), fixed-order.
- `src/ocean.cpp` - `pg_ocean_step_range` (CPU scalar reference): streamfunction
  (wind stress -> vorticity -> DFT Poisson + Jacobi, Dirichlet psi=0 на суше) +
  thermohaline (default S0, k_th default) + advection/diffusion/relaxation
  температуры по диапазону шагов `[step_from, step_to)`.
- `src/kernels.cpp` - `pg_abi_version`.
- `CMakeLists.txt` - сборка shared library `planetgen_kernels`.

Python-обвязка: `planetgen/native_kernels.py` (ctypes, fallback на чистый Python).

## Сборка (пример)

```powershell
cmake -S tools/planet-gen/native -B Q:\Temp\Multfinite\opencode\pg-native-build -DCMAKE_BUILD_TYPE=Release
cmake --build Q:\Temp\Multfinite\opencode\pg-native-build --config Release
```

Артефакт: `planetgen_kernels.dll` (Windows) / `libplanetgen_kernels.so` (Linux) /
`libplanetgen_kernels.dylib` (macOS).

## Контракт

- Массивы row-major contiguous.
- Статус `int32_t`: `0 = PG_OK`, ненулевой = ошибка.
- Выходные буферы выделяет вызывающий.
- Любой backend обязан проходить golden-сравнение против Python.

## Ядра

- `pg_point_in_polygon_batch` - реализован (CPU scalar reference).
- `pg_moisture_step_range` - реализован (CPU scalar reference, float64).
  - Контракт: выполняет шаги `[step_from, step_to)` (0-based) по телу цикла
    `moisture_budget`; меняет `w` и аккумуляторы `p_ls/p_conv/p_oro/evap` in-place.
    Инициализация `w = 0.5*w_sat` и обнуление аккумуляторов - на вызывающей стороне
    (как в Python перед циклом). Финальная глобальная ребалансировка испарения,
    годовая нормировка и `rh/cloudiness` остаются в Python.
  - Детерминизм: fixed-order row-major reductions (mass rebalance, j outer, i inner),
    без atomics/fast-math перестановок.
  - Golden тест (24x48, 20 шагов, native vs python reference): `max_abs_diff <= 1e-9`
    по `w,p_ls,p_conv,p_oro,evap`; наблюдаемый фактический дрейф ~1e-13 (разный libm
    exp/floor между MSVC и numpy). Range-split native (0..k + k..N) бит-в-бит == full (0..N).
- `pg_ocean_step_range` - реализован (CPU scalar reference, float64).
  - Контракт: выполняет шаги `[step_from, step_to)` (0-based). `t_ocean` in/out —
    состояние температуры (вызывающая сторона инициализирует `t_ocean = t_sfc.copy()`
    перед первым диапазоном, как в Python `advect_temperature`/`ocean_circulation`).
    `psi` пересчитывается детерминированно из ветрового стресса на каждый вызов.
  - Семантика: wind stress/vorticity -> frictional Stommel (`r*nabla^2 psi = zeta_tau`,
    DFT Poisson начальное приближение + Jacobi с `psi=0` на суше) -> ветровые течения
    + термохалинная добавка (по умолчанию `S=S0`, `E-P=0`, `k_th=2e4`) -> advection
    (semi-lagrangian bilinear, periodic) + диффузия (явный лапласиан) + релаксация к
    `t_sfc` (неявно по T). Land-mask `t_ocean=t_sfc` на суше — пост-обработка вызывающей стороны
    (как в `ocean_circulation`), чтобы range-split оставался идентичным полному прогону.
  - Сравнение native vs python reference (24x48, 20 шагов): `max_abs_diff <= 1e-8`
    по `psi,t_ocean` (допуск учитывает DFT-vs-FFT округление; обычно ~1e-12..1e-10).
    Range-split native (0..k + k..N) идентичен full (0..N).


## D4 acceleration (this branch)

- **OpenMP**: hot per-element loops in moisture.cpp / ocean.cpp are parallelized with
  #pragma omp parallel for schedule(static) (guarded by _OPENMP). The mass-rebalance
  reduction in moisture stays serial (fixed-order, j outer / i inner) to preserve
  bit-identical results. Build with /openmp (default in uild_native.cmd).
- **AVX2**: moisture_avx2.cpp (compiled with /arch:AVX2) provides an AVX2
  rate/update loop for moisture; moisture.cpp dispatches to it via runtime CPUID
  (AVX2+OSXSAVE+XMM/YMM) with scalar fallback. Same arithmetic per element; bit-identical
  expected with /fp:precise.
- **Precompute/alloc**: moisture step reuses buffers (no per-step derivative/divergence
  allocations); divergence computes only du_dx + dv_dy in one pass.
- **Vulkan scaffold (optional, not in default build)**: src/vulkan_moisture.cpp +
  src/moisture_step.comp.glsl provide a minimal host-side Vulkan dispatch skeleton
  (instance/device/queue/command pool) and a simplified compute shader for the per-cell
  rate/update. The TU compiles without Vulkan SDK (returns PG_ERR_NOT_IMPLEMENTED);
  with -DPLANETGEN_HAS_VULKAN it compiles the Vulkan path (context init scaffold,
  full buffer/pipeline dispatch not wired). Not included in uild_native.cmd;
  CMake: -DPLANETGEN_ENABLE_VULKAN=ON (requires Vulkan SDK). This machine: Vulkan SDK
  not installed/verified, so only isolated compilation was targeted.

Build (Windows, VS2019 x64): 
ative\build_native.cmd (produces 
ative\bin\planetgen_kernels.dll).
