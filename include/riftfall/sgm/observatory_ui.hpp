#pragma once

#include <string>

namespace riftfall::sgm {

inline std::string build_observatory_html() {
    std::string html;
    html.reserve(18000);
    html += R"HTML(<!doctype html>
<html lang="ru">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width,initial-scale=1" />
<title>Riftfall СГМ (S20) — Обсерватория топологии и полигонов</title>
<style>
  :root {
    --bg: #0b1117;
    --panel: #131c26;
    --border: #243447;
    --text: #e6edf3;
    --muted: #8b9bb0;
    --accent: #38bdf8;
    --warn: #f59e0b;
    --danger: #f43f5e;
    --ok: #22c55e;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif;
    background: var(--bg); color: var(--text); height: 100vh; display: flex; flex-direction: column;
  }
  header {
    display: flex; flex-wrap: wrap; gap: 10px; align-items: center; justify-content: space-between;
    padding: 10px 16px; background: var(--panel); border-bottom: 1px solid var(--border);
  }
  .brand { font-weight: 700; font-size: 15px; display: flex; gap: 8px; align-items: center; }
  .pill { font-size: 12px; padding: 2px 8px; border-radius: 999px; background: #1e293b; border: 1px solid var(--border); color: var(--accent); }
  .toolbar { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
  button, select, input {
    background: #0f172a; color: var(--text); border: 1px solid var(--border);
    border-radius: 6px; padding: 5px 10px; font-size: 13px;
  }
  button { cursor: pointer; }
  button.active { border-color: var(--accent); background: #0c4a6e; }
  button:hover { border-color: var(--accent); }
  main { flex: 1; display: grid; grid-template-columns: 1fr 360px; min-height: 0; }
  .viewport { position: relative; overflow: hidden; background: #060a0f; }
  canvas { width: 100%; height: 100%; display: block; cursor: crosshair; }
  .hud {
    position: absolute; left: 12px; bottom: 12px; background: rgba(11,17,23,0.88);
    border: 1px solid var(--border); border-radius: 8px; padding: 8px 12px; font-size: 12px;
    pointer-events: none; line-height: 1.5;
  }
  aside {
    background: var(--panel); border-left: 1px solid var(--border); padding: 12px;
    overflow-y: auto; display: flex; flex-direction: column; gap: 12px; font-size: 13px;
  }
  .card {
    background: #0f172a; border: 1px solid var(--border); border-radius: 8px; padding: 10px;
  }
  .card h3 { margin: 0 0 8px 0; font-size: 13px; color: var(--accent); text-transform: uppercase; letter-spacing: 0.04em; }
  .kv { display: flex; justify-content: space-between; gap: 8px; margin: 3px 0; }
  .kv span:first-child { color: var(--muted); }
  .tag { display: inline-block; padding: 1px 6px; border-radius: 4px; font-size: 11px; background: #1e293b; border: 1px solid var(--border); margin: 2px 4px 2px 0; }
  .excess { border-color: var(--warn); background: rgba(245,158,11,0.08); }
  pre { margin: 6px 0 0 0; font-size: 11px; color: #cbd5e1; white-space: pre-wrap; word-break: break-word; }
</style>
</head>
<body>
<header>
  <div class="brand">
    <span>СГМ (S20) · Обсерватория мира</span>
    <span class="pill" id="sseBadge">SSE: подключение…</span>
    <span class="pill" id="clockBadge">День — · Сезон —</span>
  </div>
  <div class="toolbar">
    <select id="worldSelect"></select>
    <button id="mode2d" class="active" onclick="setMode('2d')">2D Цилиндр</button>
    <button id="mode3d" onclick="setMode('3d')">3D Цилиндр</button>
    <button id="modeSlice" onclick="setMode('slice')">Разрез A–B (Y)</button>
    <label style="font-size:12px;color:var(--muted)">Y: <input id="ySlider" type="range" min="-64" max="240" value="68" style="width:110px;vertical-align:middle" /> <span id="yVal">68</span></label>
    <button onclick="advanceClock(6000)">+6ч</button>
    <button onclick="advanceClock(24000)">+1д</button>
    <button onclick="advanceClock(720000)">+30д</button>
  </div>
</header>
<main>
  <div class="viewport">
    <canvas id="canvas"></canvas>
    <div class="hud" id="hud">Перетаскивайте для бесконечной прокрутки X · Клик — инспекция точки и ChunkBuildPlan</div>
  </div>
  <aside>
    <div class="card">
      <h3>Паспорт мира и топология</h3>
      <div id="worldPassport">Загрузка…</div>
    </div>
    <div class="card">
      <h3>Инспектор точки (Domain / Id)</h3>
      <div id="pointInspector">Кликните по карте для инспекции (x, y, z) и антипода 1Б.</div>
    </div>
    <div class="card">
      <h3>ChunkBuildPlan (IF-15)</h3>
      <div id="chunkPlan">Выберите точку на карте.</div>
    </div>
    <div class="card excess">
      <h3>Эксцессы мира (§57) и узлы графа</h3>
      <div id="excessList">Загрузка…</div>
    </div>
  </aside>
</main>
<script>
const state = {
  worlds: [],
  worldId: 'earth-0',
  data: null,
  topo: null,
  mode: '2d',
  y: 68,
  panX: 0,
  yaw3d: 0.4,
  dragging: false,
  lastMouseX: 0,
  hoverWorld: null,
  selectedPoint: null,
  sliceA: { x: 260, z: -200 },
  sliceB: { x: 860, z: 120 },
};

const canvas = document.getElementById('canvas');
const ctx = canvas.getContext('2d');
const COLORS = {
  OCEAN_BASIN: 'rgba(14, 116, 144, 0.38)',
  CONTINENT: 'rgba(34, 197, 94, 0.30)',
  MOUNTAIN_RANGE: 'rgba(148, 163, 184, 0.55)',
  SETTLEMENT: 'rgba(245, 158, 11, 0.50)',
  DISTRICT: 'rgba(251, 146, 60, 0.55)',
  SUBTERRANEAN_BIOME: 'rgba(168, 85, 247, 0.42)',
};

function resize() {
  const rect = canvas.parentElement.getBoundingClientRect();
  canvas.width = Math.max(320, Math.floor(rect.width * devicePixelRatio));
  canvas.height = Math.max(240, Math.floor(rect.height * devicePixelRatio));
  draw();
}
window.addEventListener('resize', resize);

function setMode(m) {
  state.mode = m;
  ['mode2d', 'mode3d', 'modeSlice'].forEach(id => document.getElementById(id).classList.remove('active'));
  document.getElementById(m === '2d' ? 'mode2d' : m === '3d' ? 'mode3d' : 'modeSlice').classList.add('active');
  draw();
}

document.getElementById('ySlider').addEventListener('input', (e) => {
  state.y = Number(e.target.value);
  document.getElementById('yVal').textContent = state.y;
  draw();
  if (state.selectedPoint) inspectPoint(state.selectedPoint.x, state.selectedPoint.z);
});

document.getElementById('worldSelect').addEventListener('change', (e) => {
  state.worldId = e.target.value;
  loadWorld();
});

function foldX(x, W) { return ((x % W) + W) % W; }

async function fetchJson(url, opts) {
  const res = await fetch(url, opts);
  if (!res.ok) throw new Error(await res.text());
  return res.json();
}

async function init() {
  const res = await fetchJson('/worlds');
  state.worlds = res.worlds || [];
  const sel = document.getElementById('worldSelect');
  sel.innerHTML = '';
  for (const w of state.worlds) {
    const opt = document.createElement('option');
    opt.value = w.worldId;
    opt.textContent = `${w.name} (${w.worldId}, ${w.widthChunks}x${w.heightChunks})`;
    sel.appendChild(opt);
  }
  if (state.worlds.length > 0) state.worldId = state.worlds[0].worldId;
  await loadWorld();
  connectSse();
  resize();
}

async function loadWorld() {
  const [polyData, topoData] = await Promise.all([
    fetchJson(`/worlds/${encodeURIComponent(state.worldId)}/polygons`),
    fetchJson(`/worlds/${encodeURIComponent(state.worldId)}/topology`),
  ]);
  state.data = polyData;
  state.topo = topoData;
  renderPassport();
  renderExcess();
  draw();
}

function renderPassport() {
  const w = state.data.world;
  document.getElementById('clockBadge').textContent =
    `Год ${w.clock.year} · День ${w.clock.dayOfYear} · ${w.clock.season} (${w.clock.worldTimeTicks}t)`;
  document.getElementById('worldPassport').innerHTML = `
    <div class="kv"><span>worldRef</span><code>${w.worldRef}</code></div>
    <div class="kv"><span>Топология</span><span>${w.topologyProfile}</span></div>
    <div class="kv"><span>Климат</span><span>${w.climateModel}</span></div>
    <div class="kv"><span>Размер</span><span>${w.widthChunks}×${w.heightChunks} чанков (${w.widthBlocks}×${w.heightBlocks} бл.)</span></div>
    <div class="kv"><span>Граф 5 ур.</span><span>${w.nodeCount} узлов · ${w.edgeCount} рёбер</span></div>
  `;
}

function renderExcess() {
  const ex = state.data.excessMarkers || [];
  const nodes = (state.topo && state.topo.nodes) ? state.topo.nodes.slice(0, 8) : [];
  let html = ex.map(e => `
    <div style="margin-bottom:8px">
      <strong>${e.pattern}</strong> <code>${e.reasonCode}</code><br/>
      <span style="color:var(--muted)">${e.summary}</span><br/>
      <span class="tag">@ (${e.x}, ${e.y}, ${e.z})</span>
      ${(e.relatedRefs || []).map(r => `<span class="tag">${r}</span>`).join('')}
    </div>
  `).join('');
  html += `<div style="margin-top:6px;color:var(--muted)">Примеры EntityRef графа:</div>`;
  html += nodes.map(n => `<span class="tag">L${n.level} ${n.shortRef}: ${n.name}</span>`).join('');
  document.getElementById('excessList').innerHTML = html;
}

async function inspectPoint(x, z) {
  state.selectedPoint = { x, z };
  const cx = Math.floor(x / 16);
  const cz = Math.floor(z / 16);
  const [pt, plan] = await Promise.all([
    fetchJson(`/worlds/${encodeURIComponent(state.worldId)}/point?x=${x}&y=${state.y}&z=${z}`),
    fetchJson(`/worlds/${encodeURIComponent(state.worldId)}/build-plan?cx=${cx}&cz=${cz}`),
  ]);
  const dom = pt.dominant ? `<strong>${pt.dominant.name}</strong> (<code>${pt.dominant.ref}</code>, ${pt.dominant.medium})` : 'Нет попадания';
  document.getElementById('pointInspector').innerHTML = `
    <div class="kv"><span>Коорд.</span><code>(${pt.inputX} → fold ${pt.foldedX}, y=${pt.y}, z=${pt.z})</code></div>
    <div class="kv"><span>Доминант</span><span>${dom}</span></div>
    <div class="kv"><span>Антипод 1Б</span><code>(${pt.antipodalX}, z=${pt.antipodalZ}) ${pt.nearPolarEdge ? '⚡ ПОЛЮС' : ''}</code></div>
    <div style="margin-top:6px">${pt.hits.map(h => `<span class="tag">${h.shortRef} [${h.yMin}..${h.yMax}]</span>`).join('')}</div>
  `;
  document.getElementById('chunkPlan').innerHTML = `
    <div class="kv"><span>Chunk</span><code>(${plan.cx}, ${plan.cz}) → foldedX=${plan.foldedCx}</code></div>
    <div class="kv"><span>cityStyle</span><code>${plan.cityStyle}</code></div>
    <pre>${JSON.stringify({ districts: plan.districts.length, corridors: plan.corridors.length, excessMarkers: plan.excessMarkers.length, networkAnchors: plan.networkAnchors.length }, null, 2)}</pre>
  `;
  draw();
}

async function advanceClock(ticks) {
  const res = await fetchJson(`/worlds/${encodeURIComponent(state.worldId)}/clock/advance`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ deltaTicks: ticks })
  });
  state.data.world.clock = res.clock;
  renderPassport();
}

function connectSse() {
  const badge = document.getElementById('sseBadge');
  const es = new EventSource('/events/stream');
  es.onopen = () => { badge.textContent = 'SSE: онлайн'; badge.style.color = '#22c55e'; };
  es.onerror = () => { badge.textContent = 'SSE: переподключение…'; badge.style.color = '#f59e0b'; };
  es.addEventListener('WorldClockTick', (ev) => {
    try {
      const d = JSON.parse(ev.data);
      if (state.data && d.worldId === state.worldId && d.clock) {
        state.data.world.clock = d.clock;
        renderPassport();
      }
    } catch (_) {}
  });
}

canvas.addEventListener('mousedown', (e) => {
  state.dragging = true;
  state.moved = false;
  state.lastMouseX = e.clientX;
});
window.addEventListener('mouseup', () => { state.dragging = false; });
canvas.addEventListener('mousemove', (e) => {
  const rect = canvas.getBoundingClientRect();
  if (state.dragging) {
    const dx = e.clientX - state.lastMouseX;
    if (Math.abs(dx) > 2) state.moved = true;
    state.lastMouseX = e.clientX;
    if (state.mode === '3d') {
      state.yaw3d += dx * 0.008;
    } else {
      state.panX += dx;
    }
    draw();
  }
  if (state.data && state.mode === '2d') {
    state.hoverWorld = screenToWorld2D(e.clientX - rect.left, e.clientY - rect.top, rect.width, rect.height);
    draw();
  }
});
canvas.addEventListener('click', (e) => {
  if (state.moved || !state.data || state.mode !== '2d') return;
  const rect = canvas.getBoundingClientRect();
  const pt = screenToWorld2D(e.clientX - rect.left, e.clientY - rect.top, rect.width, rect.height);
  if (pt) inspectPoint(Math.round(pt.x), Math.round(pt.z));
});

function screenToWorld2D(sx, sy, cw, ch) {
  const W = state.data.world.widthBlocks;
  const H = state.data.world.heightBlocks;
  const pad = 32;
  const scale = Math.min((cw - pad * 2) / W, (ch - pad * 2) / H);
  const ox = (cw - W * scale) / 2;
  const oy = ch / 2;
  const wx = foldX(Math.round((sx - ox - state.panX) / scale), W);
  const wz = Math.round((sy - oy) / scale);
  return { x: wx, z: Math.max(-H / 2, Math.min(H / 2, wz)) };
}

function draw() {
  if (!state.data) return;
  const cw = canvas.width / devicePixelRatio;
  const ch = canvas.height / devicePixelRatio;
  ctx.save();
  ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0, 0, cw, ch);
  if (state.mode === '2d') draw2D(cw, ch);
  else if (state.mode === '3d') draw3D(cw, ch);
  else drawSlice(cw, ch);
  ctx.restore();
}

function draw2D(cw, ch) {
  const W = state.data.world.widthBlocks;
  const H = state.data.world.heightBlocks;
  const halfH = H / 2;
  const pad = 32;
  const scale = Math.min((cw - pad * 2) / W, (ch - pad * 2) / H);
  const ox = (cw - W * scale) / 2 + foldX(Math.round(state.panX), Math.round(W * scale)) - W * scale;
  const oy = ch / 2;
  const toScr = (wx, wz, shift) => [ox + (wx + shift) * scale, oy + wz * scale];

  for (const shift of [0, W, 2 * W]) {
    const [sx0, sy0] = toScr(0, -halfH, shift);
    ctx.strokeStyle = '#334155';
    ctx.lineWidth = 1;
    ctx.strokeRect(sx0, sy0, W * scale, H * scale);

    for (const poly of state.data.polygons) {
      if (state.y < poly.yMin || state.y > poly.yMax) continue;
      ctx.beginPath();
      poly.vertices.forEach((v, idx) => {
        const [px, py] = toScr(v[0], v[1], shift);
        if (idx === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
      });
      ctx.closePath();
      ctx.fillStyle = COLORS[poly.kind] || 'rgba(148,163,184,0.3)';
      ctx.fill();
      ctx.strokeStyle = poly.subterranean ? '#c084fc' : 'rgba(226,232,240,0.5)';
      ctx.lineWidth = poly.subterranean ? 2 : 1;
      ctx.stroke();
    }

    for (const c of state.data.corridors) {
      ctx.beginPath();
      c.points.forEach((pt, idx) => {
        const [px, py] = toScr(pt[0], pt[1], shift);
        if (idx === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
      });
      ctx.strokeStyle = c.kind === 'RIVER' ? '#38bdf8' : '#fbbf24';
      ctx.lineWidth = Math.max(2, (c.halfWidth * scale) / 4);
      ctx.stroke();
    }

    for (const ex of state.data.excessMarkers) {
      const [px, py] = toScr(ex.x, ex.z, shift);
      ctx.fillStyle = '#f43f5e';
      ctx.beginPath(); ctx.arc(px, py, 5, 0, Math.PI * 2); ctx.fill();
      ctx.fillStyle = '#fecdd3'; ctx.font = '11px sans-serif';
      ctx.fillText('§57', px + 7, py + 4);
    }

    // Highlight seam X=0/W
    ctx.strokeStyle = '#38bdf8';
    ctx.setLineDash([4, 4]);
    ctx.beginPath(); ctx.moveTo(sx0, sy0); ctx.lineTo(sx0, sy0 + H * scale); ctx.stroke();
    ctx.setLineDash([]);
  }

  // Polar antipodal 1B visualizer
  const target = state.hoverWorld || state.selectedPoint;
  if (target && Math.abs(target.z) >= halfH - 80) {
    const antiX = foldX(target.x + Math.floor(W / 2), W);
    const poleY = target.z >= 0 ? halfH : -halfH;
    const [ax, ay] = toScr(target.x, target.z, W);
    const [bx, by] = toScr(antiX, target.z, W);
    const [, py] = toScr(target.x, poleY, W);
    ctx.strokeStyle = '#f43f5e';
    ctx.lineWidth = 2;
    ctx.setLineDash([5, 4]);
    ctx.beginPath();
    ctx.moveTo(ax, ay);
    ctx.quadraticCurveTo((ax + bx) / 2, py + (target.z >= 0 ? 36 : -36), bx, by);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = '#f43f5e';
    ctx.beginPath(); ctx.arc(ax, ay, 5, 0, Math.PI * 2); ctx.fill();
    ctx.beginPath(); ctx.arc(bx, by, 5, 0, Math.PI * 2); ctx.fill();
    document.getElementById('hud').textContent =
      `Полярный переход 1Б: (${target.x}, z=${target.z}) ⇄ антипод (${antiX}, z=${target.z}, yaw+180°)`;
  } else {
    document.getElementById('hud').textContent =
      `2D Цилиндр (Y=${state.y}) · Наведите к полюсам (±${halfH}) для траектории 1Б · Перетаскивайте шов X`;
  }
}

function draw3D(cw, ch) {
  const W = state.data.world.widthBlocks;
  const H = state.data.world.heightBlocks;
  const R = Math.min(cw, ch) * 0.28;
  const cx = cw / 2, cy = ch / 2;
  const proj = (wx, wz) => {
    const theta = (wx / W) * Math.PI * 2 + state.yaw3d;
    const zDepth = Math.cos(theta);
    const xScreen = cx + R * Math.sin(theta);
    const yScreen = cy + (wz / (H / 2)) * (R * 0.85) - zDepth * 14;
    return [xScreen, yScreen, zDepth];
  };
  ctx.strokeStyle = '#334155';
  ctx.strokeRect(cx - R, cy - R * 0.85, R * 2, R * 1.7);
  for (const poly of state.data.polygons) {
    if (poly.kind === 'OCEAN_BASIN') continue;
    const pts = poly.vertices.map(v => proj(v[0], v[1]));
    if (pts.every(p => p[2] < -0.15)) continue;
    ctx.beginPath();
    pts.forEach((p, i) => i === 0 ? ctx.moveTo(p[0], p[1]) : ctx.lineTo(p[0], p[1]));
    ctx.closePath();
    ctx.fillStyle = COLORS[poly.kind] || 'rgba(56,189,248,0.35)';
    ctx.fill();
    ctx.strokeStyle = '#94a3b8';
    ctx.stroke();
  }
  document.getElementById('hud').textContent = '3D Цилиндр · Перетаскивайте мышью для вращения планеты';
}

function drawSlice(cw, ch) {
  const pad = 48;
  const yMin = -64, yMax = 290;
  const mapY = (y) => ch - pad - ((y - yMin) / (yMax - yMin)) * (ch - pad * 2);
  ctx.strokeStyle = '#475569';
  ctx.beginPath(); ctx.moveTo(pad, mapY(68)); ctx.lineTo(cw - pad, mapY(68)); ctx.stroke();
  ctx.fillStyle = '#94a3b8'; ctx.font = '12px sans-serif';
  ctx.fillText('Уровень поверхности Y=68', pad, mapY(68) - 6);
  ctx.fillText('Текущий слайс Y=' + state.y, pad, mapY(state.y) - 6);
  ctx.strokeStyle = '#38bdf8';
  ctx.setLineDash([4, 4]);
  ctx.beginPath(); ctx.moveTo(pad, mapY(state.y)); ctx.lineTo(cw - pad, mapY(state.y)); ctx.stroke();
  ctx.setLineDash([]);

  const bands = state.data.polygons.filter(p => p.kind !== 'OCEAN_BASIN');
  const bandW = (cw - pad * 2) / Math.max(1, bands.length);
  bands.forEach((p, idx) => {
    const x = pad + idx * bandW + 6;
    const w = Math.max(24, bandW - 12);
    const top = mapY(Math.min(yMax, p.yMax));
    const bot = mapY(Math.max(yMin, p.yMin));
    ctx.fillStyle = COLORS[p.kind] || 'rgba(148,163,184,0.35)';
    ctx.fillRect(x, top, w, Math.max(4, bot - top));
    ctx.strokeStyle = p.subterranean ? '#c084fc' : '#e2e8f0';
    ctx.strokeRect(x, top, w, Math.max(4, bot - top));
    ctx.fillStyle = '#e2e8f0'; ctx.font = '11px sans-serif';
    ctx.fillText(`${p.shortRef} [${p.yMin}..${p.yMax}]`, x + 4, top + 14);
  });
  document.getElementById('hud').textContent = 'Вертикальный разрез A–B: ярусы [yMin..yMax] и подземные биомы SUBTERRANEAN';
}

init();
</script>
</body>
</html>
)HTML";
    return html;
}

} // namespace riftfall::sgm
