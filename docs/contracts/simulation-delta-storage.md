---
id: contracts.simulation-delta-storage
title: "Контракт: хранение симуляции снимками и дельтами"
type: contract
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-09"
question: "Как хранить историю симуляции компактно, но так, чтобы можно было восстановить state и экспортировать срезы для глобуса"
reader: "Разработчики SIM-0, визуализации и хранения прогонов"
source: "Решение владельца 2026-12-09: использовать дельты (можно коммитами в git), но для визуализации изменений на глобусе нужны экспортированные срезы"
---

# Контракт хранения симуляции: full snapshots + deltas

## Цель

Не хранить каждый тик как полный дубликат `planet.state/1`, если меняется часть полей.
Поддержать хранение через дельты от `t0` и/или от контрольных точек (full snapshots).

Ограничение владельца (обязательное): для визуализации изменения планеты на глобусе
нужны экспортированные полевые срезы (`planet.field/1`) на нужные кадры. Дельта state
не заменяет field-slice для рендера глобуса.

## Форматы

- `planet.state/1` — полный снимок состояния (истина состояния на момент `t`).
  См. `docs/contracts/planet-state-contract.md`.
- `planet.state-delta/1` — дельта между базовым снимком и целевым состоянием.
- `planet.field/1` — экспорт 2D-поля для визуализации/анализа (полный срез поля).

### `planet.state-delta/1` (схема)

```json
{
  "schema": "planet.state-delta/1",
  "baseRef": "state.t000000000.json",
  "t": 86400,
  "dtSeconds": 86400,
  "meta": { "op": "obj", "changes": { "t": {"op":"set","value":86400} } },
  "layers": {
    "initial": {
      "op": "obj",
      "changes": {
        "atmosphere.surface_temp_c": {
          "op": "obj",
          "changes": {
            "data": {
              "op": "sparse",
              "len": 2,
              "changes": [
                { "i": 0, "d": { "op": "sparse", "len": 2, "changes": [ { "i": 1, "d": {"op":"set","value":11.2} } ] } }
              ]
            }
          }
        }
      }
    },
    "diagnostic": { "op": "obj", "changes": { } }
  },
  "provenance": { "op": "obj", "changes": { "step": {"op":"add","value":1} } }
}
```

Поля:
- `schema` — обязательно, `planet.state-delta/1`.
- `baseRef` — обязательно. Путь/имя базового полного `planet.state/1` снимка относительно каталога прогона (например `state.t000000000.json` или `snapshots/state.t000172800.json`).
- `t` — целевой момент времени (секунды симуляции) после применения дельты.
- `dtSeconds` — dt тика симуляции (из state/meta).
- `layers` — патчи по слоям (`static`, `initial`, `diagnostic`) при наличии изменений.
- `meta` — опциональный патч meta.
- `provenance` — опциональный патч provenance.

## Операции дельты

Дельта — JSON-объект с `op`:

| op | Назначение | Форма |
| --- | --- | --- |
| `set` | заменить значение целиком | `{ "op":"set", "value": <any> }` |
| `add` | добавить/задать значение (в объекте) | `{ "op":"add", "value": <any> }` |
| `remove` | удалить ключ из объекта | `{ "op":"remove" }` |
| `obj` | рекурсивный патч объекта | `{ "op":"obj", "changes": { "<key>": <delta|add|remove> } }` |
| `sparse` | sparse-патч списка/массива по индексам | `{ "op":"sparse", "len": <n>, "changes":[{"i":<index>,"d":<delta>}, ...] }` |

Правила:
- Неизменённые поля не записываются.
- `sparse` применяется к спискам (в т.ч. вложенным спискам 2D-сеток). Если изменений слишком много, реализация может выбрать `set` (полная замена) как более простой вариант.
- `obj`/`add`/`remove` применяются к JSON-объектам.
- Числа сравниваются по значению; `NaN/Inf` в state недопустимы.

## Политика хранения (рекомендуемая)

- `t0` (`state.t000000.json`) — всегда полный снимок.
- Контрольные точки — полные снимки (`--snapshot-every N`).
- Между контрольными точками — дельты (`--delta-every M`) от:
  - `t0` (`--delta-base t0`) — проще восстановление, но дельты со временем растут;
  - последней контрольной точки (`--delta-base checkpoint`) — меньше размер дельт, восстановление от ближайшего checkpoint.

Рекомендуемый layout прогона:

```text
<out>/
  state.latest.json
  state.t000000000.json          # t0/контрольная точка
  snapshots/state.t000172800.json
  deltas/delta.t000086400.json
  field-slices/t000086400/*.json # planet.field/1 для визуализации глобуса
  field-slices/index.t000086400.json
  run-index.jsonl                # построчный индекс: t, delta, snapshot, fieldSlice
  budget-history.jsonl
  progress.json
  sim-checkpoint.json
```

## Восстановление

1. Загрузить базовый full snapshot (`baseRef`) как `planet.state/1`.
2. Применить `apply_state_delta(base, delta)`.
3. Получить эквивалент полного `planet.state/1` для момента `t`.
4. При необходимости экспортировать field slices (`planet.field/1`) для глобуса.

Реализация: `tools/world-sim/worldsim/delta.py` (`make_state_delta`, `apply_state_delta`).

## Git-хранение

Допустимо хранить историю прогона в git-репозитории (коммитами):
- дельты/контрольные точки удобно коммитить как компактную историю состояния;
- field-slices для глобуса коммитить выборочно (на ключевые кадры) или в отдельный data/git-lfs репозиторий, т.к. это полные 2D поля.

Важно: git-коммит хранит файлы, но не является заменой контракта формата. Контракт
`planet.state-delta/1` остаётся обязательным для машинного восстановления.

## Визуализация на глобусе

Для рендера/анимации на глобусе нужны экспортированные 2D-поля (`planet.field/1`) на кадр.
Использовать:
- world-sim: `--export-fields-every N [--export-fields-changed-only]`
- planet-gen: `--export-fields all|...` (для начального t=0)

Дельты подходят для хранения/восстановления состояния и расчётов; globe viewer читает field slices.

## Ограничения текущей версии

- Дельта работает на JSON-представлении state (подходит для текущих grid-полей/метаданных).
- Для очень больших полей в будущем возможен бинарный формат (Zarr/NetCDF/HDF5/chunked blobs) с тем же контрактом базового снимка + дельты.
- `sparse` сейчас оптимален для JSON-списков; для плотных float-массивов лучше chunked-бинарный backend.
