---
id: tools.planet_gen.spec.field-export
title: "Спецификация: экспорт скалярных и векторных полей (planet.field/1)"
type: reference
status: review
authority: none
visibility: internal
version: "0.1.0"
updated: "2026-12-07"
question: "В каком формате генератор экспортирует скалярные и векторные поля"
reader: "Разработчик planet-gen и потребителей полей (Planet View, СГМ); владелец"
notation: "спецификация формата + реестр полей"
source: "Решение владельца 07.12.2026: «векторные поля и скалярные поля экспортировать в формате .json/.yaml»; Спека Г §9 (поля — кэш, детерминизм §8); docs/climate-spec7-plan.md"
---

# Экспорт полей: формат `planet.field/1`

Решение владельца (07.12.2026): скалярные и векторные поля конвейера экспортируются
файлами `.json` (основной) и `.yaml` (опция). Формат текстовый, без бинарных
вложений; побайтовая воспроизводимость — обязательна (Спека Г §8/§10 п.1).

## 1. Расположение и имена

```text
<out>/maps/fields/<fieldId>@<epoch>.json     # основной формат
<out>/maps/fields/<fieldId>@<epoch>.yaml     # только по флагу --field-format yaml
```

- `fieldId` — реестр §3; `epoch` — метка прогона (сид + версия конвейера,
  например `0x5eed@c1`).
- Один файл — одно поле; векторное поле — один файл с компонентами `u`, `v`.

## 2. Схема файла

```json
{
  "schema": "planet.field/1",
  "fieldId": "wind.month.7",
  "kind": "vector",                       // "scalar" | "vector"
  "grid": {
    "nx": 720, "ny": 360,
    "spacingDeg": 0.5,
    "originLon": -180.0,                  // столбец 0 = −180°
    "originLat": 90.0,                    // строка 0 = +90° (север); строки идут к югу
    "coverage": "sphere"                  // "sphere" (±90) | "clamped" (см. §5)
  },
  "units": "m/s",                         // единицы значения; для vector — обеих компонент
  "dtype": "float32",
  "precision": "repr",                    // IEEE-754 round-trip: repr()-печать числа
  "provenance": {
    "seed": "0x5eed", "rng": "pcg32",
    "climateVersion": 1,
    "producer": "planetgen.cli",
    "inputsDigest": "sha256:…",           // свёртка входов (Спека Г §8.2)
    "epoch": "0x5eed@c1"
  },
  "data": {                               // scalar: { "v": … }; vector: { "u": …, "v": … }
    "u": [[…ny строк…], …],               // row-major: data[строка][столбец] = значение
    "v": [[…], …]
  }
}
```

Правила:

1. `data` — строго `[ny][nx]`; никаких `null` (полная сфера без дыр; значения за
   пределами — ошибка генерации, не `missing`).
2. Значения — числа JSON с `repr()`-точностью (круговое преобразование
   IEEE-754 без потерь); запрет округления при печати.
3. Порядок обхода фиксирован: строка сверху вниз (+90 → −90), столбец слева
   направо (−180 → +180). Потребитель читает за O(1) по индексам.
4. `.yaml` — та же структура (только ключи/значения; якоря и алиасы запрещены —
   иначе ломается побайтовое сравнение). Требует PyYAML; при его отсутствии —
   честная ошибка использования, не тихий откат к JSON.
5. Детерминизм: два прогона дают побайтово равные файлы (§10 п.1); ключи JSON
   печатаются в фиксированном порядке.

## 3. Реестр полей (экспортируемые)

| fieldId | kind | units | Откуда | Срез |
| --- | --- | --- | --- | --- |
| `relief.height` | scalar | m | поле высот (SOURCE) | always |
| `temperature.annual` | scalar | degC | ENERGY_BALANCE → SURFACE_CORRECTIONS | always |
| `temperature.month.<m>` (m=1..12) | scalar | degC | SURFACE_CORRECTIONS | `--export-fields all` |
| `albedo.annual` | scalar | 1 | ALBEDO (последняя итерация) | always |
| `precipitation.annual` | scalar | mm/year | MOISTURE | always |
| `precipitation.month.<m>` | scalar | mm | MOISTURE | `--export-fields all` |
| `evaporation.annual` | scalar | mm/year | MOISTURE | always |
| `moisture.W.annual` | scalar | mm | MOISTURE | always |
| `cloudiness.annual` | scalar | 1 | MOISTURE | always |
| `wind.annual` | vector | m/s | WIND (u, v годовые) | always |
| `wind.month.<m>` | vector | m/s | WIND (месячные срезы) | `--export-fields all` |
| `currents.annual` | vector | m/s | OCEAN (u, v ветровые+термохалинные) | always |
| `currents.tAnomaly` | scalar | degC | OCEAN (t_anomaly) | always |
| `spin.velocity` | vector | m/s | velocity (v = ω×r) | always |

Месячные срезы по умолчанию не экспортируются (×12 к объёму, Q-SW-118);
включаются флагом. Реестр расширяется записью в этот раздел — код не источник.

## 4. CLI

```text
--export-fields annual|all|none     # default: annual
--field-format json|yaml            # default: json
```

- `none` — поля не экспортируются (канонические артефакты и cache.pkl остаются).
- Экспорт выполняется после конвейера, до записи cache.pkl; не валиден экспорт
  при незавершённом конвейере.
- `report.json` получает блок `fields`: список `{fieldId, file, bytes, sha256}`.

## 5. Покрытие и зажим

Поле наследует покрытие входной сетки: при дефолте — `sphere` (±90, FULLSPHERE-01);
если задан `vectorLatClampDeg<90`, `grid.coverage = "clamped"`, `grid.originLat`/
нижняя широта выводятся явно, чтобы потребитель знал границы.

## 6. Объёмы (оценка, сетка 720×360)

| Набор | Оценка |
| --- | --- |
| Одно скалярное поле (repr) | ≈ 2,5–4 МБ |
| Векторное поле (u+v) | ≈ 5–8 МБ |
| Годовой набор по умолчанию (13 позиций §3) | ≈ 30–45 МБ |
| С `all` (+ 24 месячных) | ≈ 150–220 МБ |

JSON выбран осознанно (решение владельца): обмен без бинарных зависимостей;
рост размера против f32-бинарника ~×3–4 принят как плата за текстовость.

## 7. Проверки

| # | Проверка | Критерий |
| --- | --- | --- |
| F1 | Детерминизм | два прогона — побайтово равные файлы полей |
| F2 | Геометрия | `len(data[0])==nx`, `len(data)==ny`, все значения числа |
| F3 | Круговой обход | прочитанное значение == записанное (repr-точность) |
| F4 | Реестр | экспортированный fieldId ∈ §3; неизвестный — ошибка, не тихий пропуск |
| F5 | Диапазоны | температура в [−120, 120] °C, \|V\| ≤ 100 м/с, P ≥ 0 (§10 п.8) |
| F6 | Валидатор | re-read файла и сверка с manifest `fields` (sha256) |
