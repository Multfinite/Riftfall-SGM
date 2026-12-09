# world-sim (SIM-0)

Симуляция мира `t -> t+dt` по контракту `docs/contracts/planet-state-contract.md`.

Статус: skeleton (C0/B1-B2 заготовка). Генерация начальных условий (`t=0`) живёт в `tools/planet-gen`.

## Назначение
- загрузить `planet.state/1` (`t=0`)
- выполнить тик(и) с плагинами явлений по сферам
- сохранить снимок `t+dt` + budget/provenance report

## Запуск (скелет)
```bash
python -m worldsim --state path/to/state.t000000.json --steps 1 --dt-seconds 86400 --out out/
```

## Плагинные явления
См. `docs/contracts/phenomenon-plugin-system.md`.
