# Снимок планеты `0x5eed` на MapLibre и GeoJSON

Тот же мир, что в `../seed-5eed`, но карты теперь в двух видах: SVG (документ) и
GeoJSON (картографический рендерер), а превью рисует **MapLibre GL JS** вместо
собственного WebGL-кода.

| Файл | Что внутри |
| --- | --- |
| `preview.html` | страница превью: глобус MapLibre, переключение карт, контур земли, ось вращения, проекция глобус/плоско |
| `assets/maplibre/` | вшитая библиотека (1,1 МБ) и лицензия — страница работает без интернета |
| `report.json` | параметры, плиты, пояса, вода, метрика берега, плагины, шейдинг (`hillshade`, `hillshadeVector`, `poleHillshade`), полюса плит (`platePoles`), обводки шапок (`poleCoast`), каркас оверлеев (`overlays`) |
| `maps/wind-field.json` | канон приземного ветра v1 (STUB): сетка 72×37, `planet.wind/1` |
| `maps/wind-arrows.geojson` | дериват ветра: 684 пары «стержень + круг» (`wstem`/`whead`) |
| `maps/climate/temperature-annual.json` | канон годовой температуры (EBM): сетка 72×37, `planet.temperature/1` |
| `maps/climate/temperature-annual.geojson` | дериват температуры: fill-изогипсы 5 °C с легендой |
| `maps/overlays.json` | манифест слоёв по `tools/planet-gen/OVERLAYS.md`: hillshade, coast, meridians, parallels, wind.stems/heads (STUB), temperature.annual (EBM) (+ `maps/graticule/*.geojson`) |
| `maps/relief.svg` | рельеф поясами высот **изолиниями**, 6,2 МБ |
| `maps/relief.geojson` | те же полосы полигонами для MapLibre, 7,0 МБ |
| `maps/plates.geojson` | плиты с полюсом Эйлера, корой, средней высотой |
| `maps/plate-poles.geojson` | эйлеровы полюса плит точками (`plateId`, `crust`, `poleLat`, `poleLon`, `omegaDegMy`) — те же атрибуты, что в `plates.geojson` |
| `maps/coast.geojson` | берег линиями (порезан на меридиане ±180°) |
| `maps/water.geojson` | океан, озёра точками, реки линиями |
| `maps/tectonics.svg`, `maps/water.svg` | карты плит и воды в SVG |
| `maps/relief.png`, `maps/tectonics.png` | растры для снимков и внешних инструментов |
| `maps/pole-north.png`, `maps/pole-south.png` | шапки полюсов в азимутальной проекции: рельеф широт, которых не рисует Web-Mercator |
| `maps/pole-north-hillshade.png`, `maps/pole-south-hillshade.png` | тени тех же шапок (серый + альфа): та же азимутальная геометрия, ложится на `pole-*.png` режимом `multiply` при включённом шейдинге |
| `maps/pole-north-coast.png`, `maps/pole-south-coast.png` | обводка суши тех же шапок: берег `#e8efe6` ~2px на прозрачном фоне, та же азимутальная геометрия, видимость зеркалит чекбокс «Контур земли» |
| `globe.png` | как выглядит страница в настоящем Chrome |
| `pole.png` | северный полюс: шапка закрашена отдельно, край ровный |
| `coast.png` | плоско, зум 6: заливка и контур земли совпадают |

## Как открыть

```powershell
cd tools/planet-gen/snapshots/seed-5eed-geojson
python -m http.server 8765
# затем http://127.0.0.1:8765/preview.html в обычном браузере
```

Страница открывается и по `file://`, но во встроенном браузере VS Code MapLibre
не запускается (он блокирует веб-воркеры), и тогда включается запасной режим с
растром. Для проверки из командной строки есть скрипт:

```powershell
node scripts/chrome_shot.js http://127.0.0.1:8765/preview.html shot.png
```

## Как воспроизвести

```powershell
cd tools/planet-gen
python -m planetgen.cli --seed 0x5eed --out out/final --plate-north-pole --plate-south-pole --set rotation_axis_tilt_deg=23.4
```

Около 200 секунд на сетке `1440×720`; результат детерминирован.
Изолинии считаются по полной сетке (`band_grid_step = 1`) — на прореженной
втрое границы поясов шли отрезками по 0,75° и материки выглядели угловатыми.

## Что изменилось против прошлого снимка

| Метрика | `../seed-5eed` | здесь |
| --- | --- | --- |
| Пояса высот | прямоугольники ячеек | изолинии (полигоны) |
| `relief.svg` | 15,5 МБ | **2,7 МБ** |
| Растровые текстуры в превью | основа вида | только запасной режим |
| Рендерер сферы | свой WebGL | **MapLibre GL JS** |
| Приближение | ограничено 4096×2048 | вектор, без предела |
| Изолинии | сетка через 3 клетки, угловатые | по полной сетке, гладкие |
| Полюса | вырожденные полигоны, «пирог» | вектор до ±85°, шапка заливкой |

## Границы проекции

MapLibre, как и любой Web-Mercator, не рисует широты за ±85,0511°: там долгота
уходит в бесконечность, и полигон, доходящий до полюса, рвётся на клинья.
Поэтому вектор обрезается по 85° (`vector_lat_clamp_deg`), а шапку полюса
страница кладёт отдельным холстом поверх карты: диск считается по тому же
полю высот, что и карта (`planetgen/poles.py` — билинейная выборка высоты
в каждом пикселе и цвета тех же поясов, `maps/pole-north.png` /
`maps/pole-south.png` 1024×1024 по `pole_cap_texture`), край диска делится
на 72 сегмента и текстурируется веером от полюса. Полюс помечен точкой
дважды: слой MapLibre (`poles`, точки на ±89,5°) рисуется в карте, но его
перекрывает холст шапки, а видимый маркер ставит сама страница.
