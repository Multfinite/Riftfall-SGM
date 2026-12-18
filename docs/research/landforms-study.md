# Исследование: landforms для генератора Riftfall-SGM

Статус: черновик исследования (L1), вход для оформления дизайна/плана (L2).
Тектоника в эту задачу не входит.

## 1. Цель

Расширить генератор рельефа landform-плагинами (relief) и связанными формами
рельефа для ветра (terrain-flow), начиная с каталога по процессам/формам,
сопоставления с уже существующими плагинами и регистрации feature mask/class
для grid и Mesh.

## 2. Источники

- BGS Landforms (категории по физическим атрибутам и процессам).
- Glossary of landforms (Wikipedia) — список форм.
- pygplates FeatureType / GPlates Data Manual — типы форм (справка).
- Контракт `docs/contracts/phenomenon-plugin-system.md` — раздел «Минимальный
  контракт влияния рельефа»: поля height_m, slope/roughness, class/id формы;
  атмосфера использует height/slope; влага — орография/тень; симуляция —
  плагины добавляют формы/события.

## 3. Каталог форм рельефа (по процессам)

### 3.1 Литосфера / топография (relief)

| Форма | Процесс | Уже есть? | Примечание |
| --- | --- | --- | --- |
| Горы (mountain range) | тектоника/орогенез | частично (land_relief_m, uplift) | нет отдельного плагина/класса |
| Холмы (hills) | эрозия/денудация | частично (land_mound_m) | нет класса |
| Плато (plateau) | вулканизм/эрозия | да (plugin plateau, land_plateau_m) | есть плагин + параметры |
| Впадины/котловины (basin/depression) | тектоника/эрозия | частично (land_basin_depth_m) | нет плагина-объекта |
| Хребты (ridge) | тектоника/вулканизм | частично (land_fault_m) | нет плагина |
| Каньоны (canyon) | флювиальная эрозия | нет | новая форма |
| Вулканический конус (volcano) | вулканизм | да (plugin volcano) | есть плагин |
| Абиссальные холмы (abyssal hills) | спрединг | да (abyssal_hills_m) | есть в field.py |
| Срединный хребет (mid-ocean ridge) | спрединг | да (ridge) | есть в field.py |
| Жёлоб (trench) | субдукция | да (trench_depth_m) | есть в field.py |
| Рифт (rift valley) | рифтинг | да (rift_valley_m) | есть в field.py |
| Шельф (shelf) | пассивная окраина | да (shelf_level_m) | есть в field.py |

### 3.2 Формы, влияющие на ветер (terrain-flow)

Уже реализованы в `planetgen/climate/terrain_flow.py`:

- MountainBarrierPlugin — drag по высоте.
- HillSlopeDragPlugin — drag по уклону.
- DepressionBasinChannelPlugin — отклонение/каналирование.
- LowLevelBlockingPlugin — блокировка при малом Fr.
- OrographicGravityWaveDragPlugin — gravity-wave drag proxy.

Связь с landforms: формы рельефа (горы, холмы, плато, хребты, каньоны, впадины)
должны порождать/активировать соответствующие terrain-flow эффекты и маски.

## 4. Сопоставление с текущими relief-плагинами

- `plugins/plateau.py` — эталонный плагин: поднимает и выравнивает участок,
  неровная форма пятна, параметры count/uplift/radius/flatten/irregularity/rim.
- `plugins/volcano.py` — конусы на суше, активация по land mask, параметры
  count/height/radius/min_lat/max_lat/irregularity.
- Оба плагина работают через `PluginContext` (field, nx, ny, width, height, params,
  relief) и `apply_plugins` (сортировка по имени, ошибки логируются).

## 5. Регистрация feature mask/class

Сейчас feature mask/class отсутствует. Нужно добавить:

- Для grid (растровый путь): массив `landform_class` (uint8/int) размера
  `(ny, nx)` или `(ny+1, nx+1)` с кодами форм (0 = none/не классифицировано,
  1 = mountain, 2 = hill, 3 = plateau, 4 = basin, 5 = ridge, 6 = canyon,
  7 = volcano, 8 = abyssal_hill, ...). Плюс булевы маски `is_mountain`,
  `is_volcano` и т.д. для terrain-flow.
- Для Mesh: массивы по ячейкам `(N,)` — `landform_class` (uint8) и маски
  `is_*` (bool/uint8), согласованные с sampling (nearest/bilinear для непрерывных,
  nearest для категориальных).
- Контракт: landform_class — категориальное поле, сэмплировать только nearest;
  height_m/slope — непрерывные, bilinear.

Регистрация через phenomenon-plugin-system: каждый landform-плагин объявляет
PROVIDES (например `surface.landform_class`, `surface.is_mountain`) и WRITES;
конфликт WRITES ловится registry.

## 6. Параметры

Существующие параметры field.py (land_*) остаются как базовый рельеф. Плагины
добавляют свои PARAMETERS с overrides через `plugin.<name>.<key>=value`.
Новые плагины должны иметь параметры: count, размеры, высоты, широтные ограничения,
seed/irregularity.

## 7. Ветровые эффекты

- Каждая форма рельефа должна иметь связанный terrain-flow эффект (drag,
  deflection, channeling, blocking, GWD).
- Сейчас terrain_flow применяется к ветру (u, v) на сетке. Нужно, чтобы
  landform-плагины могли регистрировать дополнительные terrain-flow плагины
  или маски (например, каньон → channeling, плато → blocking).
- Для Mesh: terrain-flow пока не перенесён (wind.py Mesh использует Helmholtz).
  Нужно либо перенести terrain-flow на Mesh, либо оставить как grid-only с
  документированным ограничением. Решение — в дизайне.

## 8. Тесты

- test_plugins.py: расширить проверки на новые плагины (наличие, активация,
  изменение поля, overrides, ошибка не роняет).
- test_terrain_wind.py: проверки terrain-flow эффектов по маскам landform.
- test_relief.py: проверки высот/классов.
- Новые тесты: landform_class регистрация, sampling landform_class (nearest),
  Mesh landform_class.

## 9. Открытые вопросы

1. Нужен ли единый реестр landform_class или достаточно масок is_*?
2. Terrain-flow на Mesh: переносить или оставить grid-only?
3. Как связывать landform-плагин с terrain-flow: через маску, через отдельный
   плагин, через registry?
4. Нужны ли новые landform-плагины сверх plateau/volcano в этой волне, или
   сначала каталог + регистрация?

## 10. Следующий шаг

Оформить дизайн/план добавления landform-плагинов парами «рельеф + ветер +
регистрация», без тектоники, по аналогии с polygonal-climate-transition-plan.md.
После подтверждения пользователя — атомарная реализация волнами.
