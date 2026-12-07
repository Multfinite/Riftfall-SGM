---
id: tools.planet_gen.spec.progress-api
title: "Спецификация: прогресс генерации/симуляции и чекпоинты (planet.progress/1, planet.checkpoint/1)"
type: reference
status: draft
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-07"
question: "Как проверять прогресс генерации/симуляции и как реализовать чекпоинт/граф-алгоритм?"
reader: "Разработчики planet-gen и потребители прогресса (визуализатор Planet View / СГМ); владелец"
notation: "спецификация API + контракт состояния"
source: "Решение владельца 07.12.2026; Спека Г §7.10 (DAG), §8 (детерминизм/inputsDigest), §9 (поля); docs/field-export-format.md"
---

# Прогресс и чекпоинты: API + контракт состояния

Решение владельца (07.12.2026): генератор и симулятор должны иметь наблюдаемый прогресс
(HTTP/REST + SSE + файл) и механизм чекпоинтов с resume. Единый контракт — `planet.checkpoint/1`,
единый API прогресса — `planet.progress/1`.

## 1. Цель

- Проверять прогресс генерации и симуляции «вживую» (HTTP/REST + SSE), без паузы и без
  фиксированного `sleep`.
- Стартовать симуляцию/генерацию с точки останова (sub-checkpoint внутри итеративных стадий).

## 2. Единый контракт состояния: `planet.checkpoint/1`

Файл: `<out>/checkpoint.json` (цель `generator`); для симулятора — тот же документ поверх
epoch-снимков.

```json
{
  "schema": "planet.checkpoint/1",
  "kind": "checkpoint",
  "target": "generator",
  "seed": "0x5eed",
  "epoch": "0x5eed@c1",
  "stages": {
    "insolation": { "inputsDigest": "sha256:…", "status": "done",
                    "artifacts": ["maps/fields/relief.height@….json"], "seconds": 12.3 },
    "moisture":  { "inputsDigest": "sha256:…", "status": "running",
                    "step": 2140, "steps": 4800, "lastSubCheckpoint": "step=2000" },
    "ocean":     { "status": "pending" }
  }
}
```

- Поля стадии: `inputsDigest`, `status` (`pending|running|done|failed`), `artifacts[]`,
  `seconds?`, для итеративных — `step`, `steps`, `lastSubCheckpoint?`.
- Resume: пересчёт только стадий с неподходящим `inputsDigest`/отсутствующими артефактами;
  точечные `--from <stage>`, `--rerun <stage,…>`.

## 3. Sub-checkpoint для итеративных стадий

- Стадии с итерациями: EBM, MOISTURE, OCEAN (и др.).
- Sub-checkpoint каждые N шагов (дефолт 500): сохранять `iterState` (W, T, счётчик шага) и
  `lastSubCheckpoint: "step=N"`; resume продолжается с шага, а не с нуля.

## 4. API прогресса: `planet.progress/1`

- Флаг генератора: `--progress-port N` (default off).
- Эндпоинты: `GET /progress` (JSON статуса), `GET /progress/events` (SSE), файл
  `<out>/progress.json` (polling fallback).
- JSON статуса: `{schema: "planet.progress/1", status, target, stage, step, stages, epoch,
  startedAt, updatedAt, …}`.
- События SSE: `stage.started`, `stage.updated`, `stage.done`, `stage.failed`,
  `artifact.written`.

## 5. Граф-алгоритм

- DAG §7.10; волны топологической сортировки; независимые стадии параллельны
  (ProcessPoolExecutor); обмен данными — через файлы/bytes, не общую память.

## 6. Симулятор

- SaveEpoch (2-phase prepare→commit) — вариант A (full-epoch snapshots) сейчас; вариант B
  (snapshot + WAL `planet.delta/1`) — после того, как эпохи станут дорогими.
- Документ `planet.checkpoint/1` тот же для симулятора: `{epoch, tick, snapshots[], journal[], status}`.

## 7. Единый наблюдаемый слой

- Один контракт для генератора и симулятора; визуализатор читает `/progress` + финальные
  артефакты (`maps/fields/*`, `overlays.json`) + поля `planet.field/1` (`docs/field-export-format.md`).

## 8. Проверки

- P1: `/progress` согласован с `checkpoint.json`.
- P2: resume после sub-checkpoint воспроизводит результат (детерминизм §8 Спеки Г).
- P3: SSE работает при `--progress-port`; polling fallback — файл.
