---
id: plans.geologic-processes
title: "План: геологические процессы в симуляции (декомпозиция и раздача по агентам)"
type: plan
status: in-progress
visibility: internal
version: "0.1.0"
updated: "2026-12-19"
question: "Как разложить реализацию всех геологических процессов на независимые пакеты работ и кто их исполняет?"
reader: "Владелец, координатор, исполнители"
source: "docs/architecture/geologic-processes-uml.md; код клона; решение владельца: все геологические процессы реализуются в симуляции [А]"
---

# План: геологические процессы

Дизайн и каталог процессов: [docs/architecture/geologic-processes-uml.md](../architecture/geologic-processes-uml.md).

## 1. Принципы раздачи

- Один пакет = один агент = непересекающийся набор файлов (параллельная работа без конфликтов).
- Агенты **не** делают коммитов и не трогают git: интеграция и проверка за координатором.
- Каждый пакет обязан иметь тест и пройти его; без зелёного теста пакет не принят.
- Порядок волн: сначала контракты данных (зависимость всех), затем генератор, затем симуляция, затем интеграция.

## 2. Пакеты работ

| ID | Что | Файлы (владение) | Агент | Зависимости | Приёмка |
| --- | --- | --- | --- | --- | --- |
| WP-0 | Контракты: поля процессов в `planet.state/1`, типы границ в кадрах истории, категории дельт | `docs/contracts/planet-map-l1-l2-l3.md`, `docs/contracts/geology-data-contract.md` | координатор | — | новые поля и enum описаны, TODO закрыты |
| WP-1 | Бюджет коры в шаге тектоники: создано/изъято/утолщено/обдуцировано, по плитам | `tools/planet-gen/planetgen/tectonics.py`, `tools/planet-gen/tests/test_tectonics.py` | агент `gen-tectonics` | WP-0 | бюджет замыкается (сумма по плитам == итог), тест зелёный |
| WP-2 | История плит: тип каждой границы в кадре, эволюция типа по шагам | `tools/planet-gen/planetgen/tectonics.py` | тот же `gen-tectonics` (после WP-1) | WP-1 | кадр содержит границы, тест зелёный |
| WP-3 | SIM: тектоническая накачка (`lithosphere.tectonic_forcing`) и эрозия (`lithosphere.erosion`) | `tools/world-sim/plugins/lithosphere_tectonic_forcing.py`, `tools/world-sim/plugins/lithosphere_erosion.py`, `tools/world-sim/tests/test_geo_process_tectonics.py` | агент `sim-tectonics` | WP-0 | поднятие на конвергентных, опускание на дивергентных, эрозия уменьшает склоны; тест зелёный |
| WP-4 | SIM: осадконакопление (`lithosphere.sedimentation`), вулканизм (`lithosphere.volcanism`), метаморфизм (`lithosphere.metamorphism`) | `tools/world-sim/plugins/lithosphere_sedimentation.py`, `lithosphere_volcanism.py`, `lithosphere_metamorphism.py`, `tools/world-sim/tests/test_geo_process_surface.py` | агент `sim-surface` | WP-0 | осадки копятся в низинах, вулканы у границ/плюмов, фации по T/P; тест зелёный |
| WP-5 | SIM: карст/пещеры (`lithosphere.karst`) и мерзлота/ледники (`cryosphere_permafrost`) | `tools/world-sim/plugins/lithosphere_karst.py`, `cryosphere_permafrost.py`, `tools/world-sim/tests/test_geo_process_crustal.py` | агент `sim-crustal` | WP-0 | карст там, где осадки+вода; мерзлота от температуры; тест зелёный |
| WP-6 | Интеграция и проверка: полный прогон, регенерация планеты, SVG-просмотрщик | ветка `agent/l1-l3-work` | координатор | WP-1..WP-5 | полный набор тестов, .svg обновлён |

## 3. Волны

```text
Волна 0: WP-0 (контракты)                        координатор
Волна 1: WP-1 ∥ WP-3 ∥ WP-4 ∥ WP-5               4 агента параллельно
Волна 2: WP-2 (тот же файл, что WP-1)             gen-tectonics
Волна 3: WP-6 интеграция                         координатор
```

Волна 1 максимально параллельна: пакеты симуляции не пересекаются файлами с генератором.

## 4. Правила для агентов

1. Работать только в клоне `\\workstation\e\…\work\Riftfall-SGM-clone`, только в своих файлах.
2. Не выполнять `git add/commit/push`; не трогать чужие файлы.
3. Плагин SIM оформляется как все: `ID/NAME/VERSION/SPHERE/PHASES/DEPENDS_ON/PROVIDES/READS/WRITES/PARAMETERS`, `activate/init_state/step`, диагностика с `proxy=True`.
4. Читать только контрактные слои состояния; при отсутствии входа — `ctx.skip(...)` с причиной, не падать.
5. Тест писать как самостоятельный скрипт (`if __name__ == "__main__"`) в стиле соседних тестов.
6. Отчёт: что сделано, какие тесты запущены и их вывод, что не удалось.

## Проверено

План опирается на существующую структуру плагинов и тестов клона; контракты и приёмки соответствуют UML-документу. Код по этому плану вносится пакетами WP-1..WP-5 и проверяется в WP-6.
