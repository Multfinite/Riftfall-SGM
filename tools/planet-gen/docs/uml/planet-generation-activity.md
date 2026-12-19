---
id: tools.planet_gen.uml.generation-activity
title: "Активность: порядок генерации карт планеты (planetgen)"
type: activity
status: review
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-07"
question: "Как устроен алгоритм генерации всех карт и что за чем идёт"
reader: "Разработчик planet-gen / СГМ; владелец"
notation: "Mermaid flowchart (activity-стиль), текст рядом с документом"
source: "tools/planet-gen/planetgen/cli.py (generate, main), ALGORITHMS.md §1, docs/climate-spec7-plan.md; срез HEAD 21b5b35, ветка agent/climate-spec7"
---

# Порядок генерации карт планеты

Диаграмма отражает фактический код на срезе HEAD `f62d21c`. Климатический
конвейер §7 (9 стадий) реализован в `planetgen/climate/*`, но **ещё не подключён**
к `generate()` — в потоке он отмечен пунктирным блоком; подключение — срез
CLIMATE-07. До тех пор экспортируются MVP-артефакты климата (`temperature.py`,
`wind.py`).

```mermaid
flowchart TD
    START([CLI: python -m planetgen.cli]) --> ARGS["Разбор аргументов main()<br/>--seed, --out, --set, --rng, --plates…"]
    ARGS --> DP{"--dump-params?"}
    DP -- да --> DUMP["Печать всех параметров<br/>dump_params()"] --> STOP([выход])
    DP -- нет --> PO{"--preview-only?"}
    PO -- да --> PREVIEW["Заглушка: страница вынесена<br/>в topology_preview_old<br/>(перерисовка — из архива)"] --> STOP
    PO -- нет --> GEN["generate(seed, out, params)"]

    subgraph PREP ["1. Подготовка"]
        VAL["params.validate()"] --> SOLVE["solve_planet(seed,…)<br/>plates.py + torus.py + field.py"]
        SOLVE --> PLATES["Плиты: зёрна → Вороной на торе<br/>кора, Эйлеров полюс, ω"]
        SOLVE --> FIELD["Поле высот: границы плит + fBm + warp;<br/>уровень моря под --land-fraction"]
        SOLVE --> PLUGINS["Плагины рельефа<br/>(plateau, volcano; python/ctypes)"]
    end

    GEN --> VAL
    PLUGINS --> CLAMP

    subgraph VECTOR ["2. Векторная основа"]
        CLAMP["vector.clamp_latitudes<br/>(no-op: дефолт — полная сфера ±90°;<br/>обрезка только по флагу<br/>vectorLatClampDeg<90)"]
        CLAMP --> COAST["coastlines: маршевые квадраты<br/>+ Дуглас—Пекер (полная сфера)"]
    end

    subgraph SVGMAPS ["3. SVG-карты"]
        COAST --> TECT["tectonics.svg<br/>(плиты, границы, ω)"]
        TECT --> BANDS{"band_geometry?"}
        BANDS -- "не rectangles" --> ISO["isobands.build_bands<br/>(изолинии поясов высот)"]
        BANDS -- rectangles --> RELIEF
        ISO --> RELIEF["relief.svg (+poleHeightsM,<br/>polarProfiles)"]
        RELIEF --> WATER["hydro: Priority-Flood → озёра<br/>→ D8-сток → реки → water.svg"]
    end

    subgraph GEO ["4. GeoJSON-слои"]
        WATER --> GEOJSON["write_geojson_maps:<br/>plates, пояса, берег, вода"]
    end

    subgraph RASTER ["5. Растры и тени"]
        GEOJSON --> RPNG["relief.png (маска озёр)"]
        RPNG --> HSPNG["relief-hillshade.png"]
        HSPNG --> SHADE["shade — поле тени считается<br/>ОДИН раз и переиспользуется"]
        SHADE --> HSVEC["relief-hillshade.geojson<br/>(векторный шейдинг)"]
    end

    subgraph POLES ["6. Полярные артефакты"]
        RELIEF --> PCAPS["write_pole_caps<br/>(pole-north/south.png)"]
        SHADE --> PHS["write_pole_hillshades"]
        SHADE --> PCVEC["write_cap_vectors<br/>(векторные шапки)"]
        COAST --> PCOAST["write_pole_coasts<br/>(из coast.geojson)"]
    end

    subgraph DYN ["7. Динамика"]
        SPINJSON["spin.json (ось вращения)"]
        SPINJSON --> VEL["velocity-field.json + стрелки<br/>(жёсткое вращение, v=ω×r)"]
    end

    subgraph CLIMATE ["8. Климат — MVP (сейчас) / конвейер §7 (CLIMATE-07)"]
        CA["write_climate_artifacts (MVP):<br/>temperature-annual.* (EBM, 72×37)<br/>wind-field.json + стрелки (стаб)"]
        CB["Целевой конвейер climate/* (реализован,<br/>не подключён): INSOLATION → ALBEDO →<br/>ENERGY_BALANCE → SURFACE → WIND →<br/>MOISTURE → OCEAN → CLASSIFY → WEATHER"]
    end

    subgraph OUT ["9. Манифест, отчёт, кэш"]
        OVER["write_overlays:<br/>maps/overlays.json (гратикула из<br/>overlay_registry + климат-слои)"]
        OVER --> REPORT["report.json<br/>(метрики + все параметры)"]
        REPORT --> CACHE["cache.pkl<br/>(field, mask, coast, river_lines,<br/>текстуры) — перерисовка превью<br/>без пересчёта мира"]
    end

    RELIEF --> PCAPS
    GEOJSON --> RPNG
    FIELD --> DYN
    VEL --> CA
    CA --> OVER
    CB -.->|"CLIMATE-07:<br/>заменит MVP-блок"| OVER
    PCVEC --> REPORT
    PCOAST --> REPORT
    PHS --> REPORT
    HSVEC --> REPORT
    CACHE --> DONE([готово: maps/, report.json, cache.pkl])
    GEN --> DONE
```

## Что чем потребляется (поток объектов)

| Артефакт | Производится | Потребляется |
| --- | --- | --- |
| `plates`, `field` | `solve_planet` | все карты, отчёт, кэш |
| `coast` (вектор) | `vector.coastlines` | relief.geojson, pole-coasts, кэш |
| пояса высот | `isobands.build_bands` | relief.svg и relief.geojson — один набор полигонов |
| `shade` | `hillshade.smooth_shade` | векторный шейдинг + полярные шапки (один проход) |
| `report.json` | `generate` | манифест оверлеев, метрики, превью-страница |
| `cache.pkl` | `generate` | `--preview-only` (перерисовка страницы без пересчёта мира) |

## Вспомогательные инструменты (вне основного потока)

- `svg2geojson.py` — офлайн-конвертер SVG→GeoJSON (чужие карты, проверка
  круглого обхода); вызывается вручную, в конвейер не входит.
- Встроенные landform-формы (`plateau`, `volcano`, …) живут в
  `planetgen/landforms/forms/` и применяются через `planetgen.landforms`
  (`load_landforms`/`apply_landforms`) в `solve_planet` (шаг 1); каталог
  `plugins/` — только точка расширения для внешних `*.py`/`*.dll` (тонких
  re-export обёрток над встроенными формами нет, решение владельца 2026-12-19).
- `planetgen/climate/*` (9 стадий §7) — реализованы, ждут интеграции CLIMATE-07.

## Ветвления и условия

| Решение | Условие | Ветви |
| --- | --- | --- |
| `--dump-params` | флаг CLI | печать параметров → выход |
| `--preview-only` | флаг CLI | заглушка-перенаправление в архив |
| `band_geometry` | параметр | изолинии (по умолчанию) / прямоугольники ячеек (режим сравнения) |
| `vector_lat_clamp_deg` | параметр | 90 (дефолт, полная сфера, no-op) / <90 (обрезка для старых потребителей) |
| плагины | наличие в манифесте | применяются внутри `solve_planet` до всех карт |
