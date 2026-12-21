# Автотесты: как запускать

Единая точка входа — [tools/run_tests.py](../tools/run_tests.py). Он запускает каждый
тестовый файл отдельным процессом (тесты написаны как самостоятельные скрипты),
собирает результаты и печатает сводку.

## Полный прогон одной командой

```powershell
pwsh -File scripts/run_full_checks.ps1            # Python + C++ + мод, что доступно
pwsh -File scripts/run_full_checks.ps1 -WithPg    # плюс PostgreSQL в Docker
pwsh -File scripts/run_full_checks.ps1 -WithGameSelftest  # плюс живой сервер мода
```

Скрипт запускает секции по очереди и печатает сводку `OK/SKIP/FAIL`:
отсутствующий инструмент — `SKIP`, а не провал; `FAIL` даёт код возврата 1.
Параметры: `-RepoRoot`, `-CppBuildDir`, `-ModRepo`, `-PythonExe`, `-SkipPython`,
`-SkipCpp`, `-SkipMod`, `-WithPg`, `-PgPort`.

Python берётся из соседнего `venv-sgm\Scripts\python.exe`, если он есть
(нужны `numpy`, `pyyaml`, `psycopg[binary]`), иначе из `python` в PATH.

## Быстрый прогон

```bash
python tools/run_tests.py                     # world-sim (30 файлов, ~2 мин)
python tools/run_tests.py --include planet-gen  # planet-gen (28 файлов, ~7 мин)
python tools/run_tests.py --only map_l1_l3 delta_import world_store
```

Флаги: `--include` (группа, можно повторять), `--only` (подстроки имён),
`--with-slow` (gated E2E: реальный planet-gen, climate), `--verbose`.

## PostgreSQL-тесты

Тесты хранилища и импорта дельт включаются переменной окружения:

```powershell
docker run -d --name riftfall-pg-test -e POSTGRES_PASSWORD=RiftfallTest123 `
  -e POSTGRES_USER=riftfall -e POSTGRES_DB=riftfall_test -p 55432:5432 postgres:18-alpine
$env:RIFTFALL_TEST_PG_DSN = 'postgresql://riftfall:RiftfallTest123@127.0.0.1:55432/riftfall_test'
python tools/run_tests.py --only world_store delta_import
```

Без DSN эти тесты сами печатают `skip` и не считаются провалом.

## Экспорт всех карт (полное разрешение) и просмотрщик

Большой экспорт — сетка **1440×720** (как эталонные карты), скрипт по умолчанию
её уже использует:

```powershell
pwsh -File scripts/export_maps.ps1            # 1440x720, все срезы и векторные карты
```

Климат в векторных картах — полигонами: `maps/climate/koppen.geojson` (по
полигону на класс Кёппена), `biomes.geojson`, `precipitation-annual.geojson`,
плюс прежний `temperature-annual.geojson`. Сетка — внутреннее представление
модели; на карту поля кладутся изополями (isobands), см.
`planetgen/climate/polygons.py`.

Векторная карта океанских течений — `maps/currents-lines.geojson` (линии токов
из годовых `ocean.u/v` с цветом по `ocean.current_kind`: 1 тёплое — красный,
2 холодное — синий, 3 нейтральное — чёрный) и слой `currents.lines` в
`maps/overlays.json`; пишется в `generate` и `--export-only` для grid и
polygon (в т.ч. при `--export-fields none`), контракт —
`docs/contracts/climate-map-format.md` §10, тест —
`tools/planet-gen/tests/test_currents_lines.py`.

Шаг сетки затравок линий течений задаётся опцией `--currents-seed-step DEG`
(градусы по широте и долготе, конечное число > 0; дефолт **25°** — более
чистый рисунок; меньшее значение, например 15°, даёт больше линий). Опция
работает и в `generate`, и в `--export-only`:

```powershell
cd tools/planet-gen
# перестроить только карты из готового кэша, не меняя поля/state
python -m planetgen.cli --out Q:\Temp\Multfinite\riftfall_maps_clean `
  --export-only --from-cache Q:\Temp\Multfinite\riftfall_maps `
  --export-fields none --currents-seed-step 25
# или при генерации: --currents-seed-step 15 (гуще), 30 (реже)
```

Небольшой просмотрщик (для быстрого обзора полей) — на сетке ~64×32:

```powershell
cd tools/planet-gen
python -m planetgen.cli --seed 0x5eed --out Q:\Temp\Multfinite\riftfall_maps `
  --grid 64 32 --export-fields all --moisture-prepass fast
python -m planetgen.field_viewer --fields Q:\Temp\Multfinite\riftfall_maps\maps\fields `
  --state Q:\Temp\Multfinite\riftfall_maps\state.latest.json `
  --out Q:\Temp\Multfinite\riftfall_maps\viewer.html
```

`viewer.html` автономный (данные встроены, сеть не нужна): слева список полей,
справа карта; коды (Кёппен, биомы) показываются с легендой. Экспорт содержит
114 срезов, включая `classify.koppen` и `biome.id`.

## Импорт дельт сервиса в PostgreSQL

```powershell
python -m worldsim.delta_watch --dsn <DSN> --data-dir Q:\Temp\sgm-data --once
python -m worldsim.delta_watch --dsn <DSN> --data-dir Q:\Temp\sgm-data --interval 30
```

Наблюдатель читает `<data-dir>/deltas/<world>.jsonl` (их пишет сервис на
`POST /worlds/{id}/deltas`), проверяет причинность и дописывает в схему мира;
повторный проход не дублирует записи (водяной знак и `deltaId`).

Планы для мода пересобираются из состояния одной командой (после смены полей):

```powershell
python -m worldsim.plan_export --state <state.latest.json> --out <config/riftfall_topology/plans/earth-0>
```

## Климат в точке (включая океан)

```powershell
cd tools/planet-gen
python -m planetgen.climate.point --export Q:\Temp\Multfinite\riftfall_export_1440 --lat 0 --lon -140
```

Полигональные слои климата обрезаны по суше; для океана/морей ответ даёт
`maps/climate/climate-points.json` (см. docs/contracts/climate-map-format.md).

## Служба импорта дельт (delta_watch)

Наблюдатель можно поставить как постоянную задачу Windows (журналы
`deltas/*.jsonl` сервиса -> PostgreSQL):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/install_delta_watch_task.ps1 `
  -DataDir <dataDir SGM> -Dsn '<DSN>' `
  -PythonExe 'E:\Sessions\service_sim_topology\venv-sgm\Scripts\python.exe'
Start-ScheduledTask -TaskName 'Riftfall-SGM-DeltaWatch'
```

Задача стартует при загрузке, перезапускается при сбое; водяной знак и
`deltaId` делают повторный проход идемпотентным.

## C++ сервис

Сборка и тесты — на машине с MSVC (`scripts/build_env.ps1`):

```powershell
pwsh -File scripts/build_env.ps1 build
& <build>/riftfall_sgm_stage1_tests.exe        # 8 тестов, включая импорт L1
& <build>/riftfall_sgm_projection_tests.exe    # 15 тестов проекции
& <build>/riftfall_sgm_service.exe --self-check
```

Ожидание: `SUCCESS!` в doctest и `SELF_CHECK_OK`.

## Live C++ → PostgreSQL smoke (прямая запись дельт)

Проверено 2026-12-21. Связка: хост `Multfinite-PC` (`192.168.100.1`) — Docker
`riftfall-pg-test` (`0.0.0.0:55432->5432`, БД/юзер `riftfall_test`/`riftfall`),
сборочная `WORKSTATION` (`192.168.100.11`) — MSVC, `build-sgm`, libpq из
PostgreSQL 18. С WORKSTATION контейнер доступен по адресу хоста
`192.168.100.1:55432`; `127.0.0.1:55432` на WORKSTATION — это не Docker (там
локальный PG18 на порту 5433). Сборка нужна обычная вендорная
(`scripts/build_env.ps1 build`, прямой PG-store в `bf6e307`); отдельный
vcpkg-тулчейн для smoke не требуется.

Пароль передаётся только через env сессии и в файлы/историю не пишется
(локальные тестовые креды — как в разделе PostgreSQL-тестов выше).

На WORKSTATION:

```powershell
$env:SGM_PG_DSN = 'postgresql://riftfall:<PGPASSWORD>@192.168.100.1:55432/riftfall_test?sslmode=disable'
$env:PATH = 'C:\Program Files\PostgreSQL\18\bin;' + $env:PATH   # libpq.dll
$data = 'E:\Sessions\service_sim_topology\smoke-pg-data'
New-Item -ItemType Directory -Force -Path $data | Out-Null
$exe = 'E:\Sessions\service_sim_topology\build-sgm\riftfall_sgm_service.exe'
# фоново; stdout сервера буферизуется, о готовности суди по порту 19130
Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) `
  -ArgumentList '--up','--host','127.0.0.1','--port','19130','--data-dir',$data
$null = Test-NetConnection 127.0.0.1 -Port 19130   # TcpTestSucceeded=True
```

Отправка дельты. `deltaId` всегда новый: таблица `public.deltas` append-only
с PK по `delta_id`, повтор даёт duplicate key, и сервис молча уходит в
JSONL-fallback (ответ `accepted=1` приходит в обоих путях).

```powershell
$id = 'smoke-pg-' + [guid]::NewGuid().ToString('N').Substring(0,12)
$json = '{"deltas":[{"deltaId":"' + $id + '","category":"BLOCK_CHANGE","t":12345,"epoch":1,' +
  '"actor":{"kind":"player","id":"smoke-tester"},' +
  '"cause":{"kind":"player_action","refId":"smoke","reasonCode":"TEST","reasonText":"live pg smoke"},' +
  '"target":{"x":8,"y":64,"z":8,"blockAfter":"minecraft:stone"}}]}'
Invoke-RestMethod -Uri 'http://127.0.0.1:19130/worlds/earth-0/deltas' -Method Post `
  -ContentType 'application/json' -Body $json    # accepted=1 rejected=0
```

Критерий успеха — ОБА признака; одного `accepted` недостаточно:

```powershell
# 1) строка легла в PG (с хоста, где виден docker; пароль внутри контейнера не нужен)
docker exec riftfall-pg-test psql -U riftfall -d riftfall_test -c "select delta_id, category, target_kind, x,y,z, payload_json from public.deltas where delta_id='$id';"
# 2) JSONL-fallback не создан: <data>\deltas\earth-0.jsonl не существует
Test-Path (Join-Path $data 'deltas\earth-0.jsonl')   # False
```

Ожидание: одна строка с `payload_json` вида
`{"x":8,"y":64,"z":8,"blockAfter":"minecraft:stone"}` и `False` по JSONL.
Остановка:

```powershell
Stop-Process -Name riftfall_sgm_service -Force -ErrorAction SilentlyContinue
```

Без `SGM_PG_DSN`, при недоступной PG или ошибке INSERT `PgDeltaStore`
переходит в локальный JSONL (`isEnabled()=false`; ошибка вставки возвращается
в HTTP-слой и запись тоже падает в файл). Поэтому проверка таблицы и
отсутствия JSONL обязательны. Временный каталог `smoke-pg-data` содержит только
shm и лежит вне репозитория; smoke-строки append-only и не удаляются
триггером `reject_deltas_mutation`.

## Мод (Minecraft)

```bash
cd Riftfall-Topology-Planet
./gradlew build                                # компиляция и jar
./gradlew runServer -Driftfall.topology.selftest=true
```

Самопроверка генерирует океан/равнину/горы в измерении `riftfall_topology:planet`,
печатает `[RIFTFALL_SELFTEST]` и останавливает сервер.

## Что покрыто

| Область | Тесты |
| --- | --- |
| Уровни L1/L2/L3 | `test_map_l1_l3.py` (валидность L1, сэмплирование, план, кэш, экспорт) |
| Хранилище мира | `test_world_store.py` (причинность, append-only, upsert, конфликт закреплений, DSL) |
| Импорт дельт | `test_delta_import.py` (частичный импорт, водяной знак, живой PostgreSQL) |
| Просмотр карт | `test_field_viewer.py` (автономный HTML, легенды кодов) |
| Плагины SIM | `test_drainage_routing.py`, `test_seismic_and_resources_plugins.py`, `test_snowpack.py`, `test_wind_advection.py` |
| Генерация/симуляция | `test_cli_gen_to_sim_smoke.py`, `test_e2e_gen_to_sim_globe.py`, `test_determinism.py` |
| Плиты/история | `test_plate_history*.py`, `test_gplates_convert*.py` |
| Сервис C++ | `test_sgm_stage1.cpp`, `test_sgm_projection.cpp` |
| Мод | сборка + `TopologySelftest` в живом сервере |
