---
id: docs.reference-seed
title: "Эталонный сид генерации Riftfall-SGM (0xdb9d7a95)"
type: reference
status: review
authority: none
visibility: internal
version: "1.0.0"
updated: "2026-12-28"
source: "решение пользователя 2026-12-28; tools/planet-gen/planetgen/params.py; tools/planet-gen/planetgen/rng.py; tools/planet-gen/planetgen/cli.py; scripts/export_maps.ps1; docs/testing.md"
---

# Эталонный сид генерации Riftfall-SGM

**Сид:** `0xdb9d7a95` (десятичное `3684530837`).
**Статус:** эталон для полных прогонов и визуальной приёмки карт на 2026-12-28
(до замены владельцем). Менять параметры этого сида «на ходу» нельзя: при
изменении контракта генерации или выборе нового эталона заводится новая запись.

## Обоснование выбора

Сид выбран как «сложный» по потоку `plates` (PCG32): при штатном диапазоне
`plates_min=67 .. plates_max=123` он даёт **123 плиты** (максимум диапазона) и
**обе полярные шапки** (`polar_plates=random` → `+1` и `−1`). Это максимальная
тектоническая фрагментация среди штатных сидов и богатый набор векторных
особенностей; остальные параметры — штатные умолчания `PlanetParams`.

Проверка выбора (до полного прогона):

```python
from planetgen.rng import create
r = create(0xdb9d7a95, "plates")
r.randint(67, 123)        # 123
# далее random-шапки: +1 и -1 (обе)
```

## Контур генератора

| Поле | Значение |
| --- | --- |
| Репозиторий / ветка | `work/Riftfall-SGM-clone` @ `agent/l1-l3-work` |
| Коммит генератора | `26776b5c02d67f8cafd3a5dd30236ad1409aba55` (2026-12-27) |
| Генератор | `tools/planet-gen/planetgen/cli.py` (Python 3.11, numpy; `venv-sgm` не используется — он сломан на `C:\Python314`) |
| RNG | `pcg32` (умолчание `DEFAULT_ALGORITHM`) |
| Сетка | **1440×720** (`--grid 1440 720`; «пока 1440×*» — принятая ширина эталонных карт) |
| Климат | `--climate-mesh polygon` (полигональный Mesh, умолчание) |
| Экспорт полей | `--export-fields all` (все доступные слои, включая месячные и диагностические) |
| Формат полей | `json` (умолчание) |
| Влажностный prepass | `--moisture-prepass fast` (однопроходный; как в `scripts/export_maps.ps1`; **не идентичен** `full` — зафиксировано как эталонный режим 1440) |
| Прочие параметры | умолчания `PlanetParams` без `--set`, без `--litoforms`/`--map`/`--plugins`, `--tectonic-steps 0`, `--plates-range 67 123`, `--land-fraction 0.30`, `--omega 0.05 0.60` |

## Команда полного прогона

Полный снимок 45 параметров `PlanetParams` из `report.json` этого прогона
зафиксирован рядом: `docs/reference-seed-0xdb9d7a95.params.json`.

Запуск из `tools/planet-gen` (рабочий каталог генератора; `--out` — каталог
артефактов сессии, не репозиторий):

```powershell
cd E:\Sessions\service_sim_topology\work\Riftfall-SGM-clone\tools\planet-gen

python -X utf8 -m planetgen.cli `
  --seed 0xdb9d7a95 `
  --out E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440 `
  --grid 1440 720 `
  --export-fields all `
  --moisture-prepass fast `
  --climate-mesh polygon `
  --rng pcg32
```

Просмотрщик литосферных особенностей (один автономный SVG из состояния):

```powershell
python -X utf8 -m planetgen.litoform_view `
  --state E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440\state.latest.json `
  --out E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440\litoforms.svg `
  --title "Riftfall-SGM reference 0xdb9d7a95 — карты планеты"
```

## Итоговый SVG (все карты)

Один автономный SVG со всеми картами прогона собирает `planetgen.all_maps_view`
(`tools/planet-gen/planetgen/all_maps_view.py`): основные карты (плиты, рельеф,
вода, шейдинг, лёд), климат/океан/ветер (Кёппен, биомы, осадки, температура,
течения, ветер, скорости, толщина льда), панели 29 литоформ из `litoforms.svg`
и атлас всех не-месячных полей `maps/fields/*.json`. Тяжёлые полноразмерные
SVG остаются отдельными артефактами; галерея строит компактные панели из
данных прогона.

```powershell
python -X utf8 -m planetgen.all_maps_view `
  --run E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440 `
  --litoforms E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440\litoforms.svg `
  --out E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440\all-maps.svg `
  --title "Riftfall-SGM reference 0xdb9d7a95 — все карты (1440×720)"
```

## Ожидаемые артефакты

В каталоге `--out`:

- `report.json` — полный отчёт прогона (включает `params`, `plateCount`,
  `landFraction`, `climatePipeline`, `fields`); снимок `params` —
  `docs/reference-seed-0xdb9d7a95.params.json`; `run-manifest.json`;
  `budget-report.json`; `state.latest.json` / `state.t000000.json`;
- `maps/tectonics.svg`, `maps/relief.svg`, `maps/water.svg` — основные
  векторные карты;
- `maps/relief.geojson`, `maps/plates.geojson`, `maps/plate-poles.geojson`,
  `maps/coast.geojson`, `maps/water.geojson`, `maps/relief-hillshade.geojson`,
  `maps/currents-lines.geojson`, `maps/wind-arrows.geojson`,
  `maps/velocity-arrows.geojson`, `maps/overlays.json`, `maps/layers.json`,
  `maps/pole-*`, `maps/graticule/*`;
- `maps/climate/koppen.geojson`, `biomes.geojson`,
  `precipitation-annual.geojson`, `temperature-annual.geojson`,
  `temperature-annual.json`, `climate-points.json`, `climate-points-mesh.json`,
  `layers.json`;
- `maps/fields/*.json` — срезы полей `planet.field/1`;
- `litoforms.svg` — сводный просмотрщик (31 панель: рельеф+скорости, возраст
  коры и 29 типов литоформ) из `state.latest.json`;
- `all-maps.svg` — один итоговый SVG со всеми картами прогона (сборка
  галереи; см. раздел «Итоговый SVG»).

## Результат эталонного прогона (2026-12-28)

Полный прогон выполнен успешно: `EXIT=0`, wall-clock **1129.7 с** (~18.8 мин),
каталог артефактов — `E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440`
(247 файлов, **9.42 ГБ**). Внутренний `climatePipeline.perf.totalSeconds` =
404.978 с (mesh 40962 ячеек, freq=64).

Контрольные значения `report.json`:

| Показатель | Значение |
| --- | --- |
| `seed` / `rng` | `0xdb9d7a95` / `pcg32` |
| `params.grid` | `[1440, 720]` |
| `plateCount` / `tracedPlates` | **123** / 123 (`plateGeometry=traced`) |
| `landFraction` | **0.3025** |
| `areaFraction` / `coverage` | 1.0 / ровно одна плита в 100.00% точек |
| рельеф | −6473.2 … 3454.6 м; 80 поясов, 3630 полигонов |
| вода | 27 крупных озёр (всего 8568), 331 река; океан в (229.625, 127.625) |
| берег | 3449 цепочек, 32199 сегментов |
| течения | 57 линий: warm 17 / cold 32 / neutral 8 |
| климат | `koppen` 9 фич, `biomes` 12, `precipitation` 8, `temperature` 22 |
| поля `maps/fields` | 180 файлов, 2.08 ГБ (84 не-месячных, 0.82 ГБ) |
| `state.latest.json` | 1 577 939 188 байт |
| `cache.pkl` | 3 953 784 883 байт |

Основные артефакты:

| Файл | Размер |
| --- | ---: |
| `maps/tectonics.svg` | 40 059 |
| `maps/relief.svg` | 11 475 089 |
| `maps/water.svg` | 31 188 839 |
| `maps/relief.geojson` | 42 750 726 |
| `maps/water.geojson` | 3 420 513 |
| `maps/coast.geojson` | 922 870 |
| `maps/climate/koppen.geojson` | 3 031 692 |
| `maps/climate/biomes.geojson` | 3 032 358 |
| `maps/climate/precipitation-annual.geojson` | 3 031 895 |
| `maps/climate/temperature-annual.geojson` | 2 451 771 |
| `litoforms.svg` | 30 205 145 (31 панель, 113 стрелок, 45.1 с) |
| `all-maps.svg` | 22 984 948 (1888×8526; 6+8+29+78 панелей, 27.3 с) |

SHA-256 (2026-12-28, после прогона):

- `report.json`: `d98bfff14acaf27f197fa3122fad5d292a9f80237c817200e51d4707f7dfcac1`
- `litoforms.svg`: `ae8d23175e5e7cc51ce124ac0f109e76762b3d1780b3f0b00359915abea5c863`
- `all-maps.svg`: `ded67af6a9cf9c68c7ab9f38608328622af3933d08047e36d3463f4f3e026ca0`

## Проверка воспроизводимости

- Запуск детерминирован по `(seed, rng, grid, params)`; `--out` влияет только
  на пути в отчёте.
- Полный повторный прогон 1440×720 в этой сессии не выполнялся; контрольные
  значения и хеши зафиксированы для сверки при следующем прогоне.
- `litoforms.svg` строится из `state.latest.json` (векторные слои состояния);
  `all-maps.svg` — из `maps/fields/*.json`, `maps/*.geojson` и `litoforms.svg`.
