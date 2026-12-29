---
id: docs.reference-seed
title: "Эталонный сид генерации Riftfall-SGM (0xdb9d7a95)"
type: reference
status: review
authority: none
visibility: internal
version: "1.2.0"
updated: "2026-12-29"
source: "решение пользователя 2026-12-28/29; tools/planet-gen/planetgen/params.py; tools/planet-gen/planetgen/rng.py; tools/planet-gen/planetgen/warp.py; tools/planet-gen/planetgen/wiki_palette.py; tools/planet-gen/planetgen/cli.py; scripts/export_maps.ps1; docs/testing.md"
---

# Эталонный сид генерации Riftfall-SGM

**Сид:** `0xdb9d7a95` (десятичное `3684530837`).
**Статус:** эталон для полных прогонов и визуальной приёмки карт на 2026-12-29
(до замены владельцем). Менять параметры этого сида «на ходу» нельзя: при
изменении контракта генерации или выборе нового эталона заводится новая запись.

## Обоснование выбора

Сид выбран 2026-12-28 как «сложный» по потоку `plates` (PCG32): при прежнем
диапазоне `plates_min=67 .. plates_max=123` он давал 123 плиты (максимум) и обе
полярные шапки. С 2026-12-29 жёсткий предел числа плит снят (требование
владельца): число плит — случайная величина по сиду (авторежим
`plates_min = plates_max = None`, геометрическое распределение, масштаб 336,
минимум 2). Для этого сида авторежим даёт **120 плит** и по-прежнему **обе
полярные шапки** (`+1` и `−1`); число плит не задаётся флагами и выводится из
потока сида. Форма плит — невыпуклая: общий гладкий диффеоморфизм `WarpGrid`
(`planetgen/warp.py`) с дефолтными параметрами `warp_cells=4`,
`warp_amplitude_deg=14`, `wiggle_cells=12`, `boundary_wiggle_deg=5`,
`polar_taper_deg=25`, `warp_seam_deg=45`, `warp_gradient_limit=0.78`.
Рёбра деформированных колец сгущаются с шагом `WARP_RING_SEGMENT_DEG = 0.2°`
(около 10× больше точек на полигон, чем прежние 2°): в эталонном прогоне
164–933 точки на плиту, в среднем 463. Цвета легенд — из
`planetgen/wiki_palette.py` (Википедия). Растровых артефактов нет: только
SVG/GeoJSON и числовые срезы полей.

Проверка выбора (авторежим):

```python
from planetgen.rng import create
from planetgen.plates import _auto_plate_count
r = create(0xdb9d7a95, "plates")
_auto_plate_count(r)      # 120
# далее random-шапки: +1 и -1 (обе)
```

## Контур генератора

| Поле | Значение |
| --- | --- |
| Репозиторий / ветка | `work/Riftfall-SGM-clone` @ `agent/l1-l3-work` |
| Коммит генератора | `agent/l1-l3-work` (2026-12-29; база — `f94c0fd` от 2026-12-28) |
| Генератор | `tools/planet-gen/planetgen/cli.py` (Python 3.11, numpy; `venv-sgm` не используется — он сломан на `C:\Python314`) |
| RNG | `pcg32` (умолчание `DEFAULT_ALGORITHM`) |
| Сетка | **1440×720** (`--grid 1440 720`; «пока 1440×*» — принятая ширина эталонных карт) |
| Климат | `--climate-mesh polygon` (полигональный Mesh, умолчание) |
| Экспорт полей | `--export-fields all` (все доступные слои, включая месячные и диагностические) |
| Формат полей | `json` (умолчание) |
| Влажностный prepass | `--moisture-prepass fast` (однопроходный; как в `scripts/export_maps.ps1`; **не идентичен** `full` — зафиксировано как эталонный режим 1440) |
| Число плит | авторежим (`plates_min=None`, `plates_max=None`, масштаб 336; флаги `--plates`/`--plates-range` не задаются) |
| Форма плит / деформация | `WarpGrid` по умолчанию: `warp_cells=4`, `warp_amplitude_deg=14`, `wiggle_cells=12`, `boundary_wiggle_deg=5`, `polar_taper_deg=25`, `warp_seam_deg=45`, `warp_gradient_limit=0.78`; шаг сгущения рёбер `WARP_RING_SEGMENT_DEG=0.2°` |
| Цвета легенд | `planetgen/wiki_palette.py` (Википедия: Topographic maps, Кёппен, биомы, ColorBrewer, течения, тип коры) |
| Растр | не выпускается: только SVG/GeoJSON и числовые срезы полей `planet.field/1` |
| Прочие параметры | умолчания `PlanetParams` без `--set`, без `--litoforms`/`--map`/`--plugins`, `--tectonic-steps 0`, `--land-fraction 0.30`, `--omega 0.05 0.60` |

## Команда полного прогона

Полный снимок 43 ключей `PlanetParams` из `report.json` этого прогона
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
вода и берег, шейдинг), климат/океан/ветер (Кёппен, биомы, осадки, температура,
течения, ветер, скорости) и панели 29 литоформ из `litoforms.svg`.
Галерея строит только векторные панели из GeoJSON; растровых изображений,
атласа полей и `<image>`/`data:image`/`.png` в ней нет — сборка проверяет это
явно. Легенды панелей используют цвета `wiki_palette`.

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
  `maps/velocity-arrows.geojson`, `maps/overlays.json`,
  `maps/pole-north|south-relief|hillshade|coast.geojson`, `maps/graticule/*`;
- `maps/climate/koppen.geojson`, `biomes.geojson`,
  `precipitation-annual.geojson`, `temperature-annual.geojson`,
  `temperature-annual.json`, `climate-points.json`, `climate-points-mesh.json`,
  `layers.json`;
- `maps/fields/*.json` — срезы полей `planet.field/1`;
- `litoforms.svg` — сводный просмотрщик (31 панель: рельеф+скорости, возраст
  коры и 29 типов литоформ) из `state.latest.json`;
- `all-maps.svg` — один итоговый SVG со всеми картами прогона (сборка
  галереи; см. раздел «Итоговый SVG»).

## Результат эталонного прогона (2026-12-29)

Полный прогон выполнен успешно: `EXIT=0`, каталог артефактов —
`E:\Sessions\service_sim_topology\work\output\reference-db9d7a95-1440`
(238 файлов, **10.21 ГБ** = 10 209 153 240 байт). Прогон с 120 плитами и
шагом рёбер 0.2° прервался на записи `state.t000000.json` (1,6 ГБ) с
`OSError: [Errno 22]` при записи одной строкой по UNC; `write_t0_state`
переведён на потоковый `json.dump`, после чего прогон возобновлён по
`checkpoint.json` (стадии `source`/`relief`/`climate` уже были готовы):
возобновлённый этап `artifacts`+`finalize` занял **502 с**, внутренний
`climatePipeline.perf.totalSeconds` = 404.046 с.

Контрольные значения `report.json`:

| Показатель | Значение |
| --- | --- |
| `seed` / `rng` | `0xdb9d7a95` / `pcg32` |
| `params.grid` | `[1440, 720]` |
| `params.plates` | `min=null, max=null, mode=auto, polarPlates=random` |
| `plateCount` / `tracedPlates` | **120** / 120 (`plateGeometry=traced`) |
| полярные шапки | обе (`+1` и `−1`) |
| форма плит | 120/120 невыпуклых (WarpGrid), `area/hull` min 0.831, mean 0.949 |
| точки на плиту | 164–933, в среднем 463 (`platePoints.min/max` = 164/933) |
| `landFraction` | **0.3025** |
| `areaFraction` / `coverage` | 1.0 / ровно одна плита в 100.00% точек (8100/8100) |
| `landFreeboardM` | −785.2 м |
| рельеф | −8177.5 … 3315.6 м; 80 поясов, 2079 полигонов |
| вода | 48 крупных озёр (всего 1377), 469 рек; океан в (304.625, 62.375) |
| берег | 615 цепочек, 9535 сегментов; >3° — 0.99%, max 4.31° |
| течения | 60 линий: warm 26 / cold 25 / neutral 9 |
| климат | `koppen` 10 фич, `biomes` 12, `precipitation` 8, `temperature` 25 |
| поля `maps/fields` | 180 файлов, 2.23 ГБ (84 не-месячных, 0.88 ГБ); пропущены 3 mesh-поля |
| `state.latest.json` | 1 607 288 149 байт |
| `cache.pkl` | 3 953 288 413 байт |

Основные артефакты:

| Файл | Размер |
| --- | ---: |
| `maps/tectonics.svg` | 942 043 |
| `maps/relief.svg` | 7 468 091 |
| `maps/water.svg` | 59 898 238 |
| `maps/relief.geojson` | 16 047 765 |
| `maps/water.geojson` | 1 013 759 |
| `maps/coast.geojson` | 234 414 |
| `maps/climate/koppen.geojson` | 2 814 213 |
| `maps/climate/biomes.geojson` | 2 814 700 |
| `maps/climate/precipitation-annual.geojson` | 2 814 239 |
| `maps/climate/temperature-annual.geojson` | 2 292 821 |
| `litoforms.svg` | 23 066 101 (31 панель, 120 стрелок, 45.1 с) |
| `all-maps.svg` | 28 255 205 (1888×5506; 4+7+29 панелей, 5.3 с, только вектор) |

SHA-256 (2026-12-29, после прогона):

- `report.json`: `c0a7bc04ccfaed32454d2c74036c14e41a45df1ecf8adace3256c4997bfc79aa`
- `litoforms.svg`: `fbf68e6e2af8614ceb801b9022cb9cb47c4c553743b60922e62734c70ec2177b`
- `all-maps.svg`: `8327290acc294ce51d03d36c2098565c2541082225728c77ff7944d741a33777`
- `state.latest.json`: `44a8c736948dd34bda47a3bdf9d28bf9fdc2a6f5a952977b5675c3f823d954b0`

## Проверка воспроизводимости

- Запуск детерминирован по `(seed, rng, grid, params)`; `--out` влияет только
  на пути в отчёте.
- В каталоге прогона нет растровых файлов (проверено: 0 PNG/JPG/WEBP/GIF/BMP);
  `all-maps.svg` и `litoforms.svg` не содержат `<image>`, `data:image` и
  упоминаний `.png`.
- `litoforms.svg` строится из `state.latest.json` (векторные слои состояния);
  `all-maps.svg` — только из `maps/*.geojson`, `maps/climate/*.geojson` и
  `litoforms.svg` (растровых панелей и атласа `maps/fields/*` нет).
- Снимок параметров (`report.json` → `params`, 43 ключа) зафиксирован рядом:
  `docs/reference-seed-0xdb9d7a95.params.json`.