# Riftfall-SGM — Сервер генерации мира (СГМ / S20)

Отдельный C++20-сервис экосистемы симуляции **Riftfall: The Lazarus Protocol** (Этап 1 v1).

- **Код контура:** `S20` (`ServiceId::SGM`)
- **Порт по умолчанию:** `19120` (`HTTP + SSE` + Web-обсерватория на `/`)
- **Домены (`DomainId`):** `topo`, `planet`, `mountains`, `settlement`, `climate`
- **Обязательный участник 2-фазного `SaveEpoch`:** `true` (`.staging/epoch-<N>/` → `epochs/epoch-<N>/` + `CURRENT_EPOCH`)
- **Базовые контракты (`ABI v1`):** [`Multfinite/Riftfall-The-Lazarus-Protocol/contracts/`](https://github.com/Multfinite/Riftfall-The-Lazarus-Protocol/tree/main/contracts)
- **Стек C++20 (`Q-SW-84`):** `flecs v4.0.4` + `cpp-httplib v0.18.1` + `nlohmann/json v3.11.3` + `doctest v2.4.11`

## Реализовано в Этапе 1

1. **5-уровневый граф топологии (`TopologyGraph`, `flecs::world`):**
   - `EntityRef` (`Domain / Id`) выдаётся нативно через `flecs::entity`, `ref.index()` индексирует плотный массив слотов с защитой `generation()`.
   - Связи `CONTAINS` (без циклов, строгое возрастание уровней `1..5`) и `CONNECTS` (`MediumType`: `LAND`, `WATER_SURFACE`, `ROAD`, `SUBTERRANEAN`, `PORTAL`), 3D-пещеры со строгими `[yMin, yMax]` и эксцессы §57 (`TWIN_RIVAL_SHOPS`).
2. **Цилиндр `P-0014` (`CYLINDER_ANTIPODAL_1B`) + произвольные размеры (`2:1` и др.):**
   - `fold_coord`, полярные антиподы `1Б` (`foldX(x + W/2)`, `yaw + 180°`), обрезка полигонов через шов `X = 0 / W`, расчёт `ChunkBuildPlan` (`IF-15`) для `Lost Cities` и `NetworkAnchor` для `СИТ`.
3. **Мастер-часы вселенной + `SSE` (`/events/stream`):**
   - Календарь, сезоны и поток `WorldClockTick` (`id: <epoch>:<seq>` с поддержкой `Last-Event-ID`).
4. **POSIX `mmap` `SGM_Vector_Arena` (`IF-18`):**
   - Запись `ShmArenaHeader` + `ShmVectorArenaDescriptor` + `ShmPolygonRecord[]` + `ShmVertex2i[]` + `ShmSpatialBucket[]` и проверка независимым читателем `ShmVectorArenaReader`.
5. **Браузерная Web-обсерватория мира (`S20.7`, `GET /`):**
   - 2D-цилиндр с бесконечной прокруткой шва `X`, интерактивная подсветка полярных антиподов `1Б`, 3D-проекция цилиндра, вертикальный разрез A–B (орография и подземные биомы), инспектор точки и `ChunkBuildPlan`.

## Сборка и тестирование

### Через `CMake`

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

При оффлайн-сборке укажите `-DRIFTFALL_CONTRACTS_DIR=/path/to/contracts -DRIFTFALL_DEPS_DIR=/path/to/deps`.

### Прямой прогон `gcc` / `g++`

```bash
gcc -O2 -c /path/to/flecs/distr/flecs.c -o /tmp/flecs.o
g++ -std=c++20 -O2 -pthread -Wall -Wextra -Wpedantic -Werror \
  -Iinclude -I/path/to/contracts/cpp/include \
  -isystem /path/to/flecs/distr -isystem /path/to/httplib -isystem /path/to/nlohmann_json/single_include -isystem /path/to/doctest \
  src/topology.cpp src/shm_vector_writer.cpp src/save_store.cpp src/http_server.cpp tests/test_sgm_stage1.cpp /tmp/flecs.o \
  -o /tmp/sgm_stage1_tests && /tmp/sgm_stage1_tests
```

## HTTP + SSE эндпоинты

- `GET /`, `GET /observatory` — Web-обсерватория мира и полигонов
- `GET /healthz`, `GET /readyz`
- `GET /internal/save-epoch/status`, `POST /internal/save-epoch/{prepare,commit,abort}`
- `GET /events/stream` — SSE-поток событий (`SgmStreamReady`, `WorldClockTick`, `TopologyChanged`)
- `GET /worlds`, `POST /worlds`
- `GET /worlds/{worldId}/topology`, `GET /worlds/{worldId}/polygons`
- `GET /worlds/{worldId}/point?x=...&y=...&z=...`, `GET /worlds/{worldId}/antipode?x=...&z=...&yaw=...`
- `GET /worlds/{worldId}/build-plan?cx=...&cz=...`
- `POST /worlds/{worldId}/clock/advance`, `POST /worlds/{worldId}/shm/sync`
