"""Сборка автономной страницы-просмотрщика экспортированных срезов `planet.field/1`.

Страница не требует сети: все документы полей встроены в HTML как JSON-блоки,
поэтому открывается двойным щелчком (fetch с file:// браузеры блокируют).

Использование:
    python -m planetgen.field_viewer --fields <dir/fields> --state <state.latest.json> --out viewer.html
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path


def _strip_doc(doc: dict) -> dict:
    return {
        "fieldId": doc.get("fieldId"),
        "kind": doc.get("kind"),
        "units": doc.get("units"),
        "grid": doc.get("grid"),
        "data": doc.get("data"),
    }


def _legend_from_state(state_path: Path | None) -> dict[str, dict]:
    """Легенды кодов из состояния планеты: climate.koppen и биомы."""
    legends: dict[str, dict] = {}
    if state_path is None or not state_path.is_file():
        return legends
    try:
        state = json.loads(state_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return legends
    diag = (state.get("layers") or {}).get("diagnostic") or {}
    koppen = diag.get("climate.koppen") or {}
    if isinstance(koppen, dict) and isinstance(koppen.get("legend"), dict):
        legends["classify.koppen"] = {str(k): str(v) for k, v in koppen["legend"].items()}
    return legends


def _biome_legend(unique_ids: set[int]) -> dict[str, str]:
    try:
        from .climate.classify import biome_name
    except Exception:  # noqa: BLE001 - просмотрщик не должен падать из-за импорта
        return {}
    out = {}
    for bid in sorted(unique_ids):
        try:
            out[str(bid)] = str(biome_name(int(bid)))
        except Exception:  # noqa: BLE001
            continue
    return out


def build_viewer(fields_dir: Path, out_html: Path, state_path: Path | None = None) -> dict:
    docs = []
    for path in sorted(fields_dir.glob("*.json")):
        try:
            doc = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if not isinstance(doc, dict) or "fieldId" not in doc:
            continue
        docs.append(_strip_doc(doc))

    legends = _legend_from_state(state_path)

    for doc in docs:
        if doc.get("fieldId") == "biome.id":
            ids = set()
            data = doc.get("data")
            rows = data.get("v") if isinstance(data, dict) else data
            if isinstance(rows, list):
                for row in rows:
                    if isinstance(row, list):
                        ids.update(int(x) for x in row if isinstance(x, (int, float)))
            legend = _biome_legend(ids)
            if legend:
                legends["biome.id"] = legend

    payload = json.dumps({"fields": docs, "legends": legends}, ensure_ascii=False)
    out_html.parent.mkdir(parents=True, exist_ok=True)
    out_html.write_text(_HTML.replace("__DATA__", payload), encoding="utf-8", newline="\n")
    return {"fields": len(docs), "out": str(out_html), "legends": sorted(legends)}


_HTML = """<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="utf-8">
<title>Карты планеты — просмотр срезов</title>
<style>
  :root { color-scheme: dark; }
  body { margin: 0; font: 14px/1.4 system-ui, sans-serif; background: #0f1216; color: #d8dee9;
         display: grid; grid-template-columns: 300px 1fr; height: 100vh; }
  aside { border-right: 1px solid #232a33; padding: 12px; overflow: auto; }
  main { padding: 12px; display: flex; flex-direction: column; gap: 10px; overflow: auto; }
  h1 { font-size: 15px; margin: 0 0 10px; font-weight: 600; }
  input { width: 100%; box-sizing: border-box; padding: 6px 8px; margin-bottom: 8px;
          background: #161b22; color: inherit; border: 1px solid #2b333d; border-radius: 6px; }
  .item { padding: 5px 7px; border-radius: 6px; cursor: pointer; }
  .item:hover { background: #1b222c; }
  .item.active { background: #23324a; }
  canvas { image-rendering: pixelated; border: 1px solid #2b333d; border-radius: 6px; max-width: 100%; }
  .meta { font: 12px/1.5 ui-monospace, monospace; color: #9aa7b5; }
  .legend { display: flex; flex-wrap: wrap; gap: 6px; font-size: 12px; }
  .chip { display: inline-flex; align-items: center; gap: 5px; padding: 2px 7px;
          border: 1px solid #2b333d; border-radius: 999px; }
  .sw { width: 11px; height: 11px; border-radius: 3px; display: inline-block; }
</style>
</head>
<body>
<aside>
  <h1>Карты планеты</h1>
  <input id="filter" placeholder="фильтр по имени…">
  <div id="list"></div>
</aside>
<main>
  <div id="title" class="meta">выберите поле слева</div>
  <canvas id="map" width="900" height="450"></canvas>
  <div id="meta" class="meta"></div>
  <div id="legend" class="legend"></div>
</main>
<script type="application/json" id="payload">__DATA__</script>
<script>
const payload = JSON.parse(document.getElementById('payload').textContent);
const fields = payload.fields, legends = payload.legends;
const listEl = document.getElementById('list');
const canvas = document.getElementById('map'), ctx = canvas.getContext('2d');
let active = null;

function rowsOf(doc) {
  const d = doc.data;
  if (d && typeof d === 'object' && !Array.isArray(d)) return d.v || d.data;
  return d;
}

function colorFor(v, min, max) {
  const t = max > min ? (v - min) / (max - min) : 0.5;
  const stops = [[68,1,84],[59,82,139],[33,145,140],[94,201,98],[253,231,37]];
  const x = Math.min(0.999, Math.max(0, t)) * (stops.length - 1);
  const i = Math.floor(x), f = x - i;
  const a = stops[i], b = stops[Math.min(stops.length - 1, i + 1)];
  return `rgb(${Math.round(a[0]+(b[0]-a[0])*f)},${Math.round(a[1]+(b[1]-a[1])*f)},${Math.round(a[2]+(b[2]-a[2])*f)})`;
}

function categoricalColor(code) {
  const h = (Math.imul(code || 1, 2654435761) >>> 0) % 360;
  return `hsl(${h} 65% 55%)`;
}

function draw(doc) {
  const rows = rowsOf(doc);
  if (!rows || !rows.length) { ctx.clearRect(0,0,canvas.width,canvas.height); return; }
  const ny = rows.length, nx = rows[0].length;
  const cellW = canvas.width / nx, cellH = canvas.height / ny;
  const legend = legends[doc.fieldId] || null;
  const isCode = doc.units === 'code' || !!legend;
  let min = Infinity, max = -Infinity, codes = new Set();
  for (const row of rows) for (const v of row) {
    if (typeof v !== 'number') continue;
    if (v < min) min = v;
    if (v > max) max = v;
    if (isCode) codes.add(Math.round(v));
  }
  for (let j = 0; j < ny; j++) {
    for (let i = 0; i < nx; i++) {
      const v = rows[j][i];
      ctx.fillStyle = (typeof v !== 'number') ? '#1b1f26'
        : isCode ? categoricalColor(Math.round(v)) : colorFor(v, min, max);
      ctx.fillRect(i * cellW, j * cellH, Math.ceil(cellW), Math.ceil(cellH));
    }
  }
  document.getElementById('meta').textContent =
    `${doc.fieldId} · ${doc.kind || ''} · ${doc.units || ''} · сетка ${nx}×${ny}` +
    (isCode ? '' : ` · диапазон ${min.toFixed(3)}…${max.toFixed(3)}`);
  const legendEl = document.getElementById('legend');
  legendEl.innerHTML = '';
  if (isCode) {
    [...codes].sort((a,b)=>a-b).forEach(code => {
      const chip = document.createElement('span');
      chip.className = 'chip';
      const sw = document.createElement('span');
      sw.className = 'sw'; sw.style.background = categoricalColor(code);
      chip.appendChild(sw);
      chip.appendChild(document.createTextNode(legend ? (legend[String(code)] || code) : code));
      legendEl.appendChild(chip);
    });
  }
}

function renderList(filter) {
  listEl.innerHTML = '';
  fields
    .filter(f => f.fieldId.toLowerCase().includes((filter || '').toLowerCase()))
    .forEach(f => {
      const el = document.createElement('div');
      el.className = 'item' + (active === f.fieldId ? ' active' : '');
      el.textContent = f.fieldId;
      el.onclick = () => {
        active = f.fieldId;
        document.getElementById('title').textContent = f.fieldId;
        renderList(document.getElementById('filter').value);
        draw(f);
      };
      listEl.appendChild(el);
    });
}

renderList('');
if (fields.length) {
  active = fields[0].fieldId;
  document.getElementById('title').textContent = active;
  renderList('');
  draw(fields[0]);
}
document.getElementById('filter').oninput = (e) => renderList(e.target.value);
</script>
</body>
</html>
"""


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Build a self-contained field-slice viewer")
    ap.add_argument("--fields", required=True, help="каталог maps/fields")
    ap.add_argument("--state", default=None, help="state.latest.json для легенд кодов")
    ap.add_argument("--out", required=True, help="путь к viewer.html")
    args = ap.parse_args(argv)
    report = build_viewer(Path(args.fields), Path(args.out),
                          Path(args.state) if args.state else None)
    print(json.dumps(report, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
