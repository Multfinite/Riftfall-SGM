# world-sim (SIM-0)

Симуляция мира `t -> t+dt` по контракту `docs/contracts/planet-state-contract.md`.

Статус: skeleton (C0/B1-B2 заготовка). Генерация начальных условий (`t=0`) живёт в `tools/planet-gen`.

## Назначение
- загрузить `planet.state/1` (`t=0`)
- выполнить тик(и) с плагинами явлений по сферам
- сохранить снимок `t+dt` + budget/provenance report

## Запуск
```bash
python -m worldsim --state path/to/state.t000000.json --steps 1 --dt-seconds 86400 --out out/
```

### Хранение (дельты / контрольные точки)
Для длинных прогонов можно не писать полный `state` на каждый тик:

```bash
python -m worldsim --state state.t000000.json --out out/ --steps 100 \
  --snapshot-every 10 --delta-every 1 --delta-base checkpoint
```

- `--snapshot-every N` — полные snapshots (`state.t*.json`, `snapshots/`) каждые N тиков.
- `--delta-every N` — дельты `planet.state-delta/1` (`deltas/delta.t*.json`).
- `--delta-base t0|checkpoint` — база дельты: от `t0` или от последнего snapshot/checkpoint.

Контракт: `docs/contracts/simulation-delta-storage.md` (`planet.state-delta/1`, операции, восстановление, layout).

Восстановление полного состояния из дельты:

```bash
python -m worldsim.delta_apply --base out/state.t000000000.json --delta out/deltas/delta.t000086400.json --out /tmp/state.rebuilt.json
```

Дельты компактны для хранения состояния, но **для визуализации на глобусе нужны экспортированные полевые срезы** (полные 2D поля), а не только delta.

### Экспорт срезов для визуализации глобуса
```bash
python -m worldsim --state state.t000000.json --out out/ --steps 100 \
  --delta-every 1 --snapshot-every 10 \
  --export-fields-every 1 --export-fields all
```

- `--export-fields-every N` — экспортировать 2D slices (`planet.field/1`) каждые N тиков.
- `--export-fields-dir` — каталог (по умолчанию `<out>/field-slices`).
- `--export-fields all|id1,id2,...` — какие поля экспортировать.
- `--export-fields-changed-only` — писать только изменившиеся поля (экономия места; первый срез содержит выбранные поля).

Результат: `field-slices/t000.../` содержит `*.json` поля формата `planet.field/1` + `export-manifest.json`.
`run-index.jsonl` фиксирует по строке на кадр: `t`, delta, snapshot, fieldSlice (удобно для визуализатора/проигрывателя).

Можно хранить `out/` (или отдельный data-repo) в git: коммитами удобно фиксировать контрольные точки/срезы; дельты уменьшают объём состояния, но визуализатору globe нужны именно field slices.

## Плагинные явления
См. `docs/contracts/phenomenon-plugin-system.md`.

### Диагностика пропусков и деградированных входов
Плагин, который не может примениться (поле из `READS` отсутствует или его сетка пуста),
вызывает `ctx.skip(reason, **details)` и сразу возвращается из `step`/`init_state`.
Если опциональное поле есть, но его сетка не совпадает с ведущей, плагин вызывает
`ctx.degrade(...)` и продолжает с умалчиваемым значением — это не молчаливый no-op.
Коды причин: `missing-input`, `empty-grid`, `shape-mismatch`.

Записи попадают в `provenance.lastTick.plugins` (`status`, `reason`, `skipEvents`,
`degradedInputs`), а сводка — в `provenance.lastTick.skipped/degraded` и
`provenance.budget.context.skippedPlugins/degradedPlugins`.

