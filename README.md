# Riftfall-SGM — Сервер генерации мира (СГМ / S20)

Отдельный C++20-сервис экосистемы симуляции **Riftfall: The Lazarus Protocol**.

Векторная 3D-география, 5-уровневый граф топологии (TopologyGraph), планировка городов, бароклинная погода, течения, мастер-часы и писатель SHM-арен (IF-15, IF-18).

- **Код контура:** `S20` (`ServiceId::SGM`)
- **Порт по умолчанию:** `19120` (`HTTP + SSE`)
- **Домены (`DomainId`):** `topo`, `planet`, `mountains`, `settlement`, `climate`
- **Участие в обязательном барьере `SaveEpoch`:** `true`
- **Базовые контракты (Этап 0, `ABI v1`):** [`Multfinite/Riftfall-The-Lazarus-Protocol/contracts/`](https://github.com/Multfinite/Riftfall-The-Lazarus-Protocol/tree/main/contracts)
- **Стек C++20 (`Q-SW-84`):** `flecs` + `cpp-httplib` + `nlohmann/json` + `doctest`

## Быстрая проверка (Stage 0)

### Локально через `g++` (при наличии `Riftfall-The-Lazarus-Protocol/contracts`)

```bash
mkdir -p build
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Iinclude -I/path/to/Riftfall-The-Lazarus-Protocol/contracts/cpp/include src/main.cpp -o build/sgm_service
./build/sgm_service --self-check

g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Iinclude -I/path/to/Riftfall-The-Lazarus-Protocol/contracts/cpp/include tests/test_smoke.cpp -o build/sgm_smoke
./build/sgm_smoke
```

### Через `CMake`

```bash
cmake -S . -B build -DRIFTFALL_CONTRACTS_DIR=/path/to/Riftfall-The-Lazarus-Protocol/contracts
cmake --build build
ctest --test-dir build --output-on-failure
```

Для полной сборки с внешними зависимостями (`flecs`, `cpp-httplib`, `nlohmann_json`, `doctest`) добавьте `-DRIFTFALL_FETCH_DEPS=ON`.
