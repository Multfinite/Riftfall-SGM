---
id: docs.architecture.geologic-processes-uml
title: "UML: геологические процессы (генератор → сервис → симуляция → мод)"
type: diagram
status: draft
visibility: internal
version: "0.1.0"
updated: "2026-12-19"
question: "Какие геологические процессы существуют в системе, где каждый реализован и как данные текут между генератором, сервисом, симуляцией и модом?"
reader: "Владелец, разработчики planet-gen, world-sim, SGM и мода"
source: "Код: planetgen/{tectonics,plates,field}.py, worldsim/plugins/*, include/riftfall/sgm/*; контракты docs/contracts/*; решение владельца: все геологические процессы реализуются в симуляции [А]"
---

# UML: геологические процессы

Проектный документ перед реализацией. Термины: **GEN** — генератор мира
(начальные условия `t=0`), **SIM** — тик-симуляция, **SGM** — сервис
топологии/проекции, **MOD** — Minecraft-сторона.

## 0. Каталог процессов и где они живут

Один и тот же процесс может иметь разные роли на разных слоях: GEN задаёт
начальное состояние, SIM эволюционирует, SGM хранит/нарезает, MOD отображает.

| № | Процесс | Вид | GEN | SIM | SGM | MOD |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Движение плит (Эйлер) | тектоника | есть (`tectonics.py`) | читает историю | хранит L1/L3 | — |
| 2 | Рифтогенез / спрединг | тектоника | классификация границ | **нужно** | — | — |
| 3 | Субдукция | тектоника | классификация границ | **нужно** | — | — |
| 4 | Коллизия / орогенез | тектоника | классификация границ | **нужно** | — | — |
| 5 | Обдукция | тектоника | — | **нужно** | — | — |
| 6 | Трансформный сдвиг | тектоника | классификация | **нужно** | — | — |
| 7 | Вулканизм / плюмы | магматизм | есть (плагин `volcano`) | **нужно** | — | — |
| 8 | Метаморфизм (по T/P) | метаморфизм | — | **нужно (классификация)** | — | — |
| 9 | Гидротермальные процессы | магматизм | — | есть (`hydrosphere.hydrothermal_vents`) | — | — |
| 10 | Землетрясения / цунами | сейсмика | — | есть (`lithosphere.seismic_events`) | — | — |
| 11 | Эрозия | экзогенные | — | **нужно** | — | — |
| 12 | Перенос и осадконакопление | экзогенные | — | **нужно** | — | — |
| 13 | Выветривание / почвы | экзогенные | — | есть (`hydrosphere.soil_moisture`, `surface.material_state`) | — | — |
| 14 | Карст / пещеры | экзогенные | — | **нужно** | — | — |
| 15 | Ледники / мерзлота | криогенные | — | частично (`cryosphere.snowpack`) | — | — |
| 16 | Речной сток, озёра | гидрология | есть (`hydro.py`) | есть (`hydrology.drainage_routing`) | — | — |
| 17 | Деформации (сдвиги, уклоны) | тектоника | есть (статические поля) | **нужно (динамика)** | — | — |
| 18 | Изостазия | тектоника | — | **нужно** | — | — |

Цель владельца [А]: все процессы из таблицы, у которых в SIM стоит «нужно»,
должны быть реализованы в симуляции; GEN и SGM остаются начальным состоянием и
хранилищем, MOD только отображает.

## 1. Компонентная диаграмма

```mermaid
flowchart TB
  subgraph GEN["GEN: planet-gen"]
    PLATES["plates.py<br/>плиты, полюса, ω"]
    TEC["tectonics.py<br/>шаг по времени, границы"]
    FIELD["field.py<br/>рельеф, шельф"]
    STATE["state_export.py<br/>planet.state/1"]
    HIST["экспорт planet.plate-history/1"]
    PLATES --> TEC --> FIELD --> STATE
    TEC --> HIST
  end
  subgraph SIM["SIM: world-sim"]
    RT["runtime.py"]
    TECP["lithosphere.tectonic_forcing<br/>(новый)"]
    EROS["lithosphere.erosion<br/>(новый)"]
    SED["lithosphere.sedimentation<br/>(новый)"]
    VOLC["lithosphere.volcanism<br/>(новый)"]
    META["lithosphere.metamorphism<br/>(новый)"]
    SEIS["lithosphere.seismic_events"]
    HYDRO["hydrosphere.hydrothermal_vents"]
    DRAIN["hydrology.drainage_routing"]
    RT --> TECP --> EROS --> SED --> VOLC --> META
    RT --> SEIS
    RT --> HYDRO
    RT --> DRAIN
  end
  subgraph SGM["SGM: сервис"]
    UNI["SgmUniverse (L1)"]
    PROJ["ProjectionStore (L3)"]
  end
  subgraph MOD["MOD: Minecraft"]
    GENMOD["SgmChunkGenerator"]
    VIEW["SVG-просмотрщик"]
  end
  STATE --> RT
  HIST --> RT
  UNI --> PROJ
  PROJ --> GENMOD
  STATE --> GENMOD
  RT --> VIEW
```

## 2. Диаграмма классов домена

```mermaid
classDiagram
  class Plate {
    +int plateId
    +tuple seedPoint
    +string crust
    +float poleLat
    +float poleLon
    +float omegaDegMy
    +float radiusDeg
    +float weight
    +float age
    +list cells
    +list outline
  }
  class BoundaryRecord {
    +int plateA
    +int plateB
    +string kind
    +string style
    +float relativeDegMy
    +float normalDegMy
    +float tangentialDegMy
    +int cells
  }
  class TectonicStep {
    +float tMy
    +list plates
    +list boundaries
    +dict boundarySummary
  }
  class CrustBudget {
    +string units
    +float createdArea
    +float consumedArea
    +float thickenedArea
    +float netArea
    +dict perStyle
  }
  class GeoProcess {
    +string id
    +string sphere
    +tuple reads
    +tuple writes
    +activate(ctx)
    +step(ctx)
  }
  class StateField {
    +string kind
    +string units
    +list data
    +bool proxy
  }
  class PlateHistoryFrame {
    +int tS
    +list plates
    +list boundaries
  }
  Plate "2" --> "*" BoundaryRecord : пара соседей
  TectonicStep "1" *-- "*" Plate
  TectonicStep "1" *-- "*" BoundaryRecord
  TectonicStep "1" --> "1" CrustBudget
  GeoProcess "1" --> "*" StateField : writes
  GeoProcess "1" --> "*" StateField : reads
  PlateHistoryFrame "1" --> "*" Plate
  PlateHistoryFrame "1" --> "*" BoundaryRecord
```

## 3. Сценарий: от генерации до мира

```mermaid
sequenceDiagram
  participant G as GEN
  participant H as plate-history
  participant S as SIM
  participant DB as PostgreSQL
  participant M as MOD
  G->>G: плиты → шаг тектоники (N раз) → границы → бюджет коры
  G->>G: рельеф по итоговым плитам → planet.state/1
  G->>H: кадры истории (плиты + границы + t)
  S->>H: читает историю (read-at-sim)
  S->>S: tectonic_forcing → erosion → sedimentation → volcanism → metamorphism
  S->>DB: дельты мира (причина обязательна)
  S->>M: планы чанков L2 + срезы полей
  M->>M: блоки, биомы, дельты игрока
```

## 4. Жизненный цикл границы плит

```mermaid
stateDiagram-v2
  [*] --> Rift: дивергенция
  Rift --> Spreading: океаническая кора
  Spreading --> PassiveMargin: перенос через континент
  PassiveMargin --> Subduction: смена знака сближения
  Subduction --> IslandArc: океаническая → континентальная
  IslandArc --> Collision: континент → континент
  Collision --> Suture: склеивание
  Suture --> Intraplate: новый разлом
  Rift --> Transform: сдвиг доминирует
  Transform --> Rift: смена поля
  Intraplate --> Rift: новый рифт
```

## 5. Контракты, которые затрагиваются

| Контракт | Что добавляется |
| --- | --- |
| `planet.state/1` (`docs/contracts/planet-state-contract.md`) | поля геологических процессов (эрозия, осадки, вулканизм, метаморфизм, бюджет коры) |
| `planet.plate-history/1` (`docs/contracts/geology-data-contract.md` §7) | типы границ в кадрах |
| `planet.map-plan-l2/1` | без изменений (потребляет поля) |
| `planet.delta/1` | категории процессов (причина обязательна) |

## 6. Принципы реализации

1. Каждый процесс — отдельный плагин SIM с `ID/SPHERE/READS/WRITES` и детерминированным порядком; никаких ветвлений «если процесс X» в общем коде.
2. Входы только из `planet.state/1` и контрактных ресурсов; SIM не перечитывает GEN.
3. Все записи в состояние несут `proxy`-флаг и причину.
4. Бюджеты: сумма созданной и уничтоженной коры фиксируется в отчёте (не молчаливая потеря массы).
5. Тесты на каждый процесс: физическая монотонность (эрозия уменьшает высоту на склонах), замыкание бюджета, детерминизм.

## Проверено

Документ основан на текущем коде клона: `tectonics.py` (движение, классификация границ), `plates.py`, `field.py`, список SIM-плагинов, контракты `docs/contracts/*`. Реализация процессов из таблицы §0 идёт по плану `docs/plans/geologic-processes-plan.md`; в этом документе ничего не объявлено сделанным сверх того, что уже есть в коде.
