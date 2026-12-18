"""Плагины рельефа: объекты ландшафта поверх плит.

Плагин — это «объект рельефа» с условием активации и применением. Он получает
поле высот (и сетку, и параметры) и может:

* **активироваться по условию** (`activate`) — например, только на океанической
  коре, только в тропиках или только рядом с хребтом;
* **править высоты** (`apply`) — плоскогорья, впадины, изломы, вулканы;
* **править изолинии** (`modify_isolines`) — для объектов, у которых контур
  важнее высоты (разломные уступы, кальдеры).

Два вида плагинов, контракт один:

* `plugins/*.py` — модуль Python с `NAME`, `PARAMETERS`, `activate`, `apply`,
  необязательным `modify_isolines`;
* `plugins/*.dll` / `*.so` — разделяемая библиотека с C ABI:

```c
typedef struct {
  int nx, ny;
  double *heights;      /* (ny+1) × (nx+1), построчно, метры */
  const char *params;   /* JSON с параметрами плагина */
  const double *lat;    /* широты строк, градусы */
  const double *lon;    /* долготы столбцов, градусы */
} rf_grid;

const char *rf_plugin_name(void);
int rf_plugin_activate(const rf_grid *grid);  /* 1 — применять */
int rf_plugin_apply(rf_grid *grid);           /* 0 — успех */
int rf_plugin_isolines(rf_grid *grid);        /* необязательный экспорт */
```

Ошибки плагина печатаются, а не глотаются: молча выключенный плагин выглядит
как «параметр не работает».
"""

from __future__ import annotations

import ctypes
import importlib.util
import json
import sys
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class PluginContext:
    """Что видит плагин: сетка поля, широты, долготы и его параметры."""

    field: list[list[float]]
    nx: int
    ny: int
    width: float
    height: float
    params: dict = field(default_factory=dict)
    relief: dict = field(default_factory=dict)

    def latitudes(self) -> list[float]:
        return [90.0 - 180.0 * j / self.ny for j in range(self.ny + 1)]

    def longitudes(self) -> list[float]:
        return [360.0 * i / self.nx - 180.0 for i in range(self.nx + 1)]


@dataclass
class Plugin:
    name: str
    kind: str           # "python" | "native"
    parameters: dict
    activate: object
    apply: object
    modify_isolines: object | None = None
    source: str = ""

    def summary(self) -> dict:
        return {"name": self.name, "kind": self.kind,
                "source": self.source, "parameters": dict(self.parameters)}


def _load_python(path: Path, overrides: dict) -> Plugin:
    spec = importlib.util.spec_from_file_location(f"riftfall_plugin_{path.stem}", path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"не удалось загрузить плагин {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    name = getattr(module, "NAME", path.stem)
    parameters = dict(getattr(module, "PARAMETERS", {}))
    parameters.update(overrides.get(name, {}))
    apply = getattr(module, "apply", None)
    activate = getattr(module, "activate", lambda ctx: True)
    if apply is None:
        raise RuntimeError(f"плагин {name}: нет функции apply")
    return Plugin(name=name, kind="python", parameters=parameters,
                  activate=activate, apply=apply,
                  modify_isolines=getattr(module, "modify_isolines", None),
                  source=str(path))


def _load_native(path: Path, overrides: dict) -> Plugin:
    library = ctypes.CDLL(str(path))
    name_of = library.rf_plugin_name
    name_of.restype = ctypes.c_char_p
    name = name_of().decode("utf-8") if name_of() else path.stem
    parameters = dict(overrides.get(name, {}))

    def make_grid(ctx: PluginContext):
        rows = ctx.ny + 1
        cols = ctx.nx + 1
        flat = (ctypes.c_double * (rows * cols))()
        for j, row in enumerate(ctx.field):
            for i, value in enumerate(row):
                flat[j * cols + i] = value
        lats = (ctypes.c_double * rows)(*ctx.latitudes())
        lons = (ctypes.c_double * cols)(*ctx.longitudes())

        class Grid(ctypes.Structure):
            _fields_ = [
                ("nx", ctypes.c_int), ("ny", ctypes.c_int),
                ("heights", ctypes.POINTER(ctypes.c_double)),
                ("params", ctypes.c_char_p),
                ("lat", ctypes.POINTER(ctypes.c_double)),
                ("lon", ctypes.POINTER(ctypes.c_double)),
            ]

        grid = Grid(cols - 1, rows - 1, flat, json.dumps(parameters).encode("utf-8"),
                    lats, lons)
        return grid, flat, rows, cols

    def activate(ctx: PluginContext) -> bool:
        if not hasattr(library, "rf_plugin_activate"):
            return True
        grid, _flat, _rows, _cols = make_grid(ctx)
        return bool(library.rf_plugin_activate(ctypes.byref(grid)))

    def apply(ctx: PluginContext) -> None:
        grid, flat, rows, cols = make_grid(ctx)
        code = library.rf_plugin_apply(ctypes.byref(grid))
        if code != 0:
            raise RuntimeError(f"плагин {name}: rf_plugin_apply вернул {code}")
        for j in range(rows):
            ctx.field[j] = [flat[j * cols + i] for i in range(cols)]

    def modify_isolines(ctx: PluginContext) -> None:
        if not hasattr(library, "rf_plugin_isolines"):
            return
        grid, _flat, _rows, _cols = make_grid(ctx)
        library.rf_plugin_isolines(ctypes.byref(grid))

    return Plugin(name=name, kind="native", parameters=parameters,
                  activate=activate, apply=apply,
                  modify_isolines=(modify_isolines
                                   if hasattr(library, "rf_plugin_isolines") else None),
                  source=str(path))


def load_plugins(directory: Path | str | None, overrides: dict | None = None) -> list[Plugin]:
    """Загружает все плагины каталога: сначала .py, затем .dll/.so.

    `overrides` — словарь `{имя плагина: {параметр: значение}}`, собранный из
    `--set plugin.<имя>.<параметр>=…`. Порядок применения — по имени, чтобы
    результат не зависел от порядка файлов в каталоге.
    """
    overrides = overrides or {}
    if directory is None:
        return []
    root = Path(directory)
    if not root.exists():
        return []
    plugins: list[Plugin] = []
    for path in sorted(root.glob("*.py")):
        if path.name.startswith("_"):
            continue
        try:
            plugins.append(_load_python(path, overrides))
        except Exception as error:            # noqa: BLE001 - печатаем и идём дальше
            print(f"плагин {path.name} не загружен: {error}")
    suffixes = (".dll", ".so", ".dylib")
    for path in sorted(p for p in root.iterdir() if p.suffix.lower() in suffixes):
        try:
            plugins.append(_load_native(path, overrides))
        except Exception as error:            # noqa: BLE001
            print(f"плагин {path.name} не загружен: {error}")
    plugins.sort(key=lambda item: item.name)
    return plugins


def parse_overrides(items: list[str]) -> dict:
    """`plugin.<имя>.<ключ>=значение` → `{имя: {ключ: значение}}`."""
    result: dict[str, dict] = {}
    for item in items:
        name, separator, rest = item.partition("=")
        if not separator:
            raise ValueError(f"ожидается plugin.<имя>.<ключ>=значение, получено {item!r}")
        parts = name.split(".")
        if len(parts) != 3 or parts[0] != "plugin":
            raise ValueError(f"ожидается plugin.<имя>.<ключ>=значение, получено {item!r}")
        key, raw = parts[1], parts[2]
        text = rest.strip()
        lowered = text.lower()
        if lowered in ("true", "false", "yes", "no", "on", "off", "да", "нет"):
            value: object = lowered in ("true", "yes", "on", "да")
        else:
            try:
                value = int(text)
            except ValueError:
                try:
                    value = float(text)
                except ValueError:
                    value = text
        result.setdefault(key, {})[raw] = value
    return result


def apply_plugins(plugins: list[Plugin], ctx: PluginContext) -> list[str]:
    """Применяет плагины по порядку; возвращает имена сработавших."""
    applied = []
    for plugin in plugins:
        try:
            # Параметры плагина — его собственные; контекст общий.
            ctx.params = dict(plugin.parameters)
            if not plugin.activate(ctx):
                continue
            plugin.apply(ctx)
            applied.append(plugin.name)
        except Exception as error:            # noqa: BLE001
            print(f"плагин {plugin.name} упал: {error}")
    return applied
