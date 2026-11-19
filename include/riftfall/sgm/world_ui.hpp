#pragma once

#include <string>

namespace riftfall::sgm {

// Страница превью мира: три графа (L1 сфера, L2 сфера с регионами чанков и швами,
// L3 развёртка), поток логов и панель управления. Внешних ресурсов нет.
inline std::string build_world_ui_html() {
    std::string html;
    html.reserve(34000);
    html += R"HTML(<!doctype html>
<html lang="ru">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width,initial-scale=1" />
<title>Riftfall СГМ (S20) — Карта мира: L1 · L2 · L3</title>
<style>
  :root {
    --bg:#0b1117; --panel:#131c26; --border:#243447; --text:#e6edf3; --muted:#8b9bb0;
    --accent:#38bdf8; --ok:#22c55e; --warn:#f59e0b; --danger:#f43f5e; --purple:#a78bfa;
  }
  * { box-sizing:border-box; }
  body { margin:0; font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;
         background:var(--bg); color:var(--text); height:100vh; display:flex; flex-direction:column; overflow:hidden; }
  header { display:flex; flex-wrap:wrap; gap:10px; align-items:center; justify-content:space-between;
           padding:8px 14px; background:var(--panel); border-bottom:1px solid var(--border); }
  .brand { font-weight:700; font-size:15px; display:flex; gap:8px; align-items:center; }
  .pill { font-size:12px; padding:2px 8px; border-radius:999px; background:#1e293b;
          border:1px solid var(--border); color:var(--accent); }
  .pill.ok { color:var(--ok); border-color:#14532d; }
  .pill.bad { color:var(--danger); border-color:#7f1d1d; }
  .toolbar { display:flex; flex-wrap:wrap; gap:6px; align-items:center; }
  button, select, input { background:#0f172a; color:var(--text); border:1px solid var(--border);
    border-radius:6px; padding:5px 9px; font-size:12.5px; }
  button { cursor:pointer; }
  button:hover { border-color:var(--accent); }
  button.on { border-color:var(--accent); background:#0c4a6e; }
  main { flex:1; display:grid; grid-template-columns:1fr 1fr 1fr 340px; min-height:0; }
  .panel { position:relative; overflow:hidden; background:#060a0f; border-right:1px solid var(--border); }
  .panel h2 { position:absolute; top:8px; left:10px; margin:0; font-size:12px; letter-spacing:.04em;
              text-transform:uppercase; color:var(--accent); z-index:2; pointer-events:none; }
  .panel .hint { position:absolute; bottom:8px; left:10px; right:10px; font-size:11px; color:var(--muted);
                 pointer-events:none; z-index:2; line-height:1.4; }
  canvas { width:100%; height:100%; display:block; cursor:crosshair; }
  aside { display:flex; flex-direction:column; min-height:0; background:var(--panel); }
  .logs { flex:1; display:flex; flex-direction:column; min-height:0; }
  .logs-head { display:flex; gap:6px; align-items:center; padding:8px 10px; border-bottom:1px solid var(--border); }
  .logs-head h3 { margin:0; font-size:12px; text-transform:uppercase; letter-spacing:.04em; color:var(--accent); flex:1; }
  #logList { flex:1; overflow-y:auto; font:11.5px/1.5 ui-monospace,Consolas,monospace; padding:6px 8px; }
  .log { display:flex; gap:6px; padding:1px 0; border-bottom:1px solid rgba(36,52,71,.45); }
  .log .t { color:#5b6b7d; flex:0 0 auto; }
  .log .lv { flex:0 0 46px; }
  .log .msg { flex:1; white-space:pre-wrap; word-break:break-word; }
  .lv.info { color:var(--ok); } .lv.warn { color:var(--warn); } .lv.error { color:var(--danger); }
  .lv.debug { color:var(--muted); }
  .controls { border-top:1px solid var(--border); padding:8px 10px; max-height:34%; overflow-y:auto; }
  .controls h3 { margin:0 0 6px; font-size:12px; text-transform:uppercase; letter-spacing:.04em; color:var(--accent); }
  .row { display:flex; flex-wrap:wrap; gap:6px; margin-bottom:6px; }
  .kv { display:flex; justify-content:space-between; gap:8px; font-size:11.5px; margin:2px 0; }
  .kv span:first-child { color:var(--muted); }
  .legend { display:flex; flex-wrap:wrap; gap:8px; font-size:11px; color:var(--muted); margin-top:6px; }
  .sw { display:inline-block; width:14px; height:8px; border-radius:2px; margin-right:4px; vertical-align:middle; }
</style>
</head>
<body>
<header>
  <div class="brand">
    <span>СГМ (S20) · Карта мира</span>
    <span class="pill" id="sseBadge">SSE: …</span>
    <span class="pill" id="readyBadge">ready: …</span>
    <span class="pill" id="clockBadge">день — · —</span>
  </div>
  <div class="toolbar">
    <select id="worldSelect" title="Мир L1"></select>
    <button id="tNodes" class="on">Узлы</button>
    <button id="tEdges" class="on">Связи</button>
    <button id="tGrid" class="on">Сетка</button>
    <button id="tPatches" class="on">ЧР и швы</button>
    <button id="tCaps" class="on">Крышки</button>
    <button id="btnRefresh">Обновить</button>
    <button id="btnAuto" class="on" title="Автообновление состояния">Авто</button>
  </div>
</header>
<main>
  <section class="panel">
    <h2>L1 · сфера</h2>
    <canvas id="cvL1"></canvas>
    <div class="hint">Перетаскивание — вращение · колесо — масштаб · клик — точка</div>
  </section>
  <section class="panel">
    <h2>L2 · сфера + регионы чанков</h2>
    <canvas id="cvL2"></canvas>
    <div class="hint">Рамки — привязки ЧР на сфере, ромбы — швы, пунктир — меридиан</div>
  </section>
  <section class="panel">
    <h2>L3 · развёртка (чанки)</h2>
    <select id="projSelect" style="position:absolute;top:6px;right:8px;z-index:3;font-size:11px;padding:2px 6px"></select>
    <canvas id="cvL3"></canvas>
    <div class="hint">Прямоугольники — привязки, линии — швы, квадраты — крышки</div>
  </section>
  <aside>
    <div class="logs">
      <div class="logs-head">
        <h3>Логи</h3>
        <select id="logFilter">
          <option value="">все</option>
          <option value="info">info</option>
          <option value="warn">warn</option>
          <option value="error">error</option>
        </select>
        <button id="btnClearLogs">Очистить</button>
      </div>
      <div id="logList"></div>
    </div>
    <div class="controls">
      <h3>Состояние</h3>
      <div id="stateKv"></div>
      <h3 style="margin-top:8px">Управление</h3>
      <div class="row">
        <button onclick="advanceClock(6000)">+6 ч</button>
        <button onclick="advanceClock(24000)">+1 д</button>
        <button onclick="advanceClock(720000)">+30 д</button>
      </div>
      <div class="row">
        <button onclick="checkProjection()">Проверить проекцию</button>
        <button onclick="reloadProjection()">Перечитать L3</button>
      </div>
      <div class="legend">
        <span><span class="sw" style="background:#38bdf8"></span>узел L1</span>
        <span><span class="sw" style="background:#a78bfa"></span>привязка</span>
        <span><span class="sw" style="background:#f59e0b"></span>шов</span>
        <span><span class="sw" style="background:#f43f5e"></span>крышка</span>
      </div>
    </div>
  </aside>
</main>
<script>
const S = {
  worldId: null,
  projWorld: null,
  data: null,
  logs: [],
  show: { nodes:true, edges:true, grid:true, patches:true, caps:true },
  auto: true,
  view: { yaw: 0.6, pitch: 0.35, zoom: 1 },
  picked: null,
  filter: ''
};

const el = (id) => document.getElementById(id);
const cv = { L1: el('cvL1'), L2: el('cvL2'), L3: el('cvL3') };
const ctxOf = (c) => c.getContext('2d');

// ---- геометрия ----------------------------------------------------------
function chunkToLatLon(cx, cz, W, H) {
  return { lon: (cx + 0.5) / W * 360 - 180, lat: 90 - (cz + 0.5) / H * 180 };
}
function latLonToChunk(lat, lon, W, H) {
  const cx = Math.floor(((lon + 180) / 360) * W);
  const cz = Math.floor(((90 - lat) / 180) * H);
  return { cx: Math.min(W - 1, Math.max(0, cx)), cz: Math.min(H - 1, Math.max(0, cz)) };
}
function project(lat, lon, w, h, view) {
  const la = lat * Math.PI / 180, lo = lon * Math.PI / 180;
  let x = Math.cos(la) * Math.cos(lo), y = Math.sin(la), z = Math.cos(la) * Math.sin(lo);
  const cy = Math.cos(view.yaw), sy = Math.sin(view.yaw);
  let x1 = x * cy - z * sy, z1 = x * sy + z * cy;
  const cp = Math.cos(view.pitch), sp = Math.sin(view.pitch);
  let y2 = y * cp - z1 * sp, z2 = y * sp + z1 * cp;
  const R = Math.min(w, h) * 0.42 * view.zoom;
  return { x: w / 2 + x1 * R, y: h / 2 - y2 * R, z: z2, R };
}

// ---- состояние ----------------------------------------------------------
async function fetchState() {
  const res = await fetch('/api/state');
  if (!res.ok) { addLog('error', 'state: HTTP ' + res.status); return; }
  S.data = await res.json();
  const worlds = S.data.worlds || [];
  if (!S.worldId && worlds.length) S.worldId = worlds[0].worldId;
  const sel = el('worldSelect');
  sel.innerHTML = worlds.map(w => `<option value="${w.worldId}">${w.name} (${w.widthChunks}×${w.heightChunks})</option>`).join('');
  if (S.worldId) sel.value = S.worldId;

  const proj = S.data.projection || {};
  el('readyBadge').textContent = 'ready: ' + (proj.ready ? 'да' : 'нет');  el('readyBadge').className = 'pill ' + (proj.ready ? 'ok' : 'bad');
  const clock = (S.data.clock && S.data.clock[0]) || null;
  el('clockBadge').textContent = clock ? ('день ' + clock.dayOfYear + ' · ' + clock.season) : 'день — · —';

  // селектор миров L3 (каждый ЧР — отдельный мир)
  const psel = el('projSelect');
  const tablesL3 = proj.tables || [];
  if (!S.projWorld && tablesL3.length) S.projWorld = tablesL3[0].world;
  psel.innerHTML = tablesL3.map(t => `<option value="${t.world}">${t.world}</option>`).join('');
  if (S.projWorld) psel.value = S.projWorld;

  const kvHtml = [
    ['миры L1', (S.data.worlds || []).length],
    ['узлы', (S.data.nodes || []).length],
    ['связи', (S.data.edges || []).length],
    ['миры L3', (proj.tables || []).length],
    ['привязки', (proj.bindings || []).length],
    ['швы', (proj.seams || []).length],
    ['крышки', (proj.caps || []).length]
  ].map(([k, v]) => `<div class="kv"><span>${k}</span><span>${v}</span></div>`).join('');
  // Перерисовка только при изменении: иначе кнопки «дрожат» под курсором.
  if (el('stateKv').innerHTML !== kvHtml) el('stateKv').innerHTML = kvHtml;

  if (!S.logs.length && S.data.logs) { S.logs = S.data.logs.slice(); renderLogs(); }
  draw();
}

// ---- логи ---------------------------------------------------------------
const LEVEL_CLASS = { info:'info', warn:'warn', error:'error', debug:'debug' };
function addLog(level, text, ts) {
  S.logs.push({ level: level || 'info', text: String(text), ts: ts || Date.now() });
  if (S.logs.length > 800) S.logs.splice(0, S.logs.length - 800);
  renderLogs();
}
function renderLogs() {
  const list = el('logList');
  const rows = S.logs.filter(l => !S.filter || l.level === S.filter);
  list.innerHTML = rows.map(l => {
    const t = new Date(l.tsMs ?? l.ts ?? Date.now()).toLocaleTimeString('ru-RU', { hour12:false });
    const cls = LEVEL_CLASS[l.level] || 'info';
    return `<div class="log"><span class="t">${t}</span><span class="lv ${cls}">${l.level}</span><span class="msg">${escapeHtml(l.text)}</span></div>`;
  }).join('');
  list.scrollTop = list.scrollHeight;
}
function escapeHtml(s) {
  return s.replace(/[&<>]/g, c => ({ '&':'&amp;', '<':'&lt;', '>':'&gt;' }[c]));
}

// ---- рисование ----------------------------------------------------------
function drawSphere(canvas, withPatches) {
  const ctx = ctxOf(canvas);
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (canvas.width !== Math.floor(w * dpr) || canvas.height !== Math.floor(h * dpr)) {
    canvas.width = Math.floor(w * dpr); canvas.height = Math.floor(h * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  const view = S.view;
  const center = project(0, 0, w, h, view);
  const R = center.R;

  // диск и контур
  const g = ctx.createRadialGradient(center.x - R * .3, center.y - R * .3, R * .1, center.x, center.y, R);
  g.addColorStop(0, '#12202c'); g.addColorStop(1, '#080e14');
  ctx.fillStyle = g;
  ctx.beginPath(); ctx.arc(center.x, center.y, R, 0, Math.PI * 2); ctx.fill();
  ctx.strokeStyle = '#243447'; ctx.lineWidth = 1; ctx.stroke();

  if (S.show.grid) {
    ctx.strokeStyle = 'rgba(56,189,248,0.18)'; ctx.lineWidth = 1;
    for (let lat = -60; lat <= 60; lat += 30) {
      ctx.beginPath(); let started = false;
      for (let lon = -180; lon <= 180; lon += 4) {
        const p = project(lat, lon, w, h, view);
        if (p.z <= 0) { started = false; continue; }
        started ? ctx.lineTo(p.x, p.y) : ctx.moveTo(p.x, p.y); started = true;
      }
      ctx.stroke();
    }
    for (let lon = -180; lon < 180; lon += 30) {
      ctx.beginPath(); let started = false;
      for (let lat = -88; lat <= 88; lat += 4) {
        const p = project(lat, lon, w, h, view);
        if (p.z <= 0) { started = false; continue; }
        started ? ctx.lineTo(p.x, p.y) : ctx.moveTo(p.x, p.y); started = true;
      }
      ctx.stroke();
    }
  }

  const world = (S.data && S.data.worlds || []).find(x => x.worldId === S.worldId);
  const W = world ? world.widthChunks : 128, H = world ? world.heightChunks : 64;
  const nodePos = new Map();

  if (S.show.patches && withPatches) {
    const proj = (S.data && S.data.projection) || {};
    const palette = ['rgba(167,139,250,.65)', 'rgba(56,189,248,.65)', 'rgba(34,197,94,.6)',
                     'rgba(244,114,182,.6)', 'rgba(245,158,11,.6)', 'rgba(125,211,252,.6)'];
    const order = (proj.tables || []).map(t => t.world);
    ctx.lineWidth = 1;
    for (const b of proj.bindings || []) {
      const idx = Math.max(0, order.indexOf(b.world));
      const a = chunkToLatLon(b.rect.cx0, b.rect.cz0, W, H);
      const c = chunkToLatLon(b.rect.cx1 - 1, b.rect.cz1 - 1, W, H);
      const p1 = project(a.lat, a.lon, w, h, view), p2 = project(c.lat, c.lon, w, h, view);
      if (p1.z <= 0 && p2.z <= 0) continue;
      ctx.strokeStyle = palette[idx % palette.length];
      ctx.strokeRect(Math.min(p1.x, p2.x), Math.min(p1.y, p2.y),
                     Math.abs(p2.x - p1.x), Math.abs(p2.y - p1.y));
    }
  }

  if (S.show.nodes && S.data) {
    for (const n of S.data.nodes || []) {
      const lat = 90 - n.centerZ * 180 / H;
      const lon = n.centerX * 360 / W - 180;
      const p = project(lat, lon, w, h, view);
      nodePos.set(n.ref, p);
      if (p.z <= 0 || !S.show.nodes) continue;
      const level = n.level || 1;
      const r = level >= 4 ? 3 : level === 3 ? 3.5 : 4.5;
      ctx.fillStyle = level >= 4 ? '#7dd3fc' : level === 3 ? '#38bdf8' : '#a78bfa';
      ctx.globalAlpha = p.z;
      ctx.beginPath(); ctx.arc(p.x, p.y, r, 0, Math.PI * 2); ctx.fill();
      ctx.globalAlpha = 1;
    }
  }

  if (S.show.edges && S.data) {
    ctx.lineWidth = 1;
    for (const e of S.data.edges || []) {
      const a = nodePos.get(e.fromRef), b = nodePos.get(e.toRef);
      if (!a || !b || a.z <= 0 || b.z <= 0) continue;
      ctx.strokeStyle = e.antipodalPole ? 'rgba(245,158,11,.75)' : 'rgba(125,211,252,.30)';
      ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
    }
  }

  if (S.picked) {
    const p = project(S.picked.lat, S.picked.lon, w, h, view);
    if (p.z > 0) {
      ctx.strokeStyle = '#f43f5e'; ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(p.x, p.y, 7, 0, Math.PI * 2); ctx.stroke();
    }
  }
}

function drawGrid() {
  const canvas = cv.L3, ctx = ctxOf(canvas);
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (canvas.width !== Math.floor(w * dpr) || canvas.height !== Math.floor(h * dpr)) {
    canvas.width = Math.floor(w * dpr); canvas.height = Math.floor(h * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  if (!S.data) return;

  const proj = S.data.projection || {};
  const tables = proj.tables || [];
  const table = tables.find(t => t.world === S.projWorld) || tables[0];
  if (!table) {
    ctx.fillStyle = '#5b6b7d'; ctx.font = '12px ui-monospace,Consolas,monospace';
    ctx.fillText('L3 не загружен: положите projection.json в каталог данных', 12, 24);
    return;
  }
  const W = table.widthChunks, H = table.heightChunks;
  const pad = 28;
  const k = Math.min((w - pad * 2) / W, (h - pad * 2) / H);
  const ox = (w - W * k) / 2, oy = (h - H * k) / 2;
  const map = (cx, cz) => ({ x: ox + cx * k, y: oy + cz * k });

  ctx.strokeStyle = '#1b2733'; ctx.lineWidth = 1;
  const step = Math.max(1, Math.round(Math.max(W, H) / 24));
  for (let c = 0; c <= W; c += step) {
    const p = map(c, 0), q = map(c, H);
    ctx.beginPath(); ctx.moveTo(p.x, p.y); ctx.lineTo(q.x, q.y); ctx.stroke();
  }
  for (let r = 0; r <= H; r += step) {
    const p = map(0, r), q = map(W, r);
    ctx.beginPath(); ctx.moveTo(p.x, p.y); ctx.lineTo(q.x, q.y); ctx.stroke();
  }
  ctx.strokeStyle = '#3f5b73'; ctx.lineWidth = 1.5;
  ctx.strokeRect(ox, oy, W * k, H * k);

  if (S.show.patches) {
    ctx.lineWidth = 1;
    for (const b of proj.bindings || []) {
      if (b.world !== table.world) continue;
      const p = map(b.rect.cx0, b.rect.cz0), q = map(b.rect.cx1, b.rect.cz1);
      ctx.strokeStyle = b.onSeam ? 'rgba(245,158,11,.8)' : 'rgba(167,139,250,.55)';
      ctx.strokeRect(p.x, p.y, q.x - p.x, q.y - p.y);
    }
  }

  if (S.show.caps) {
    for (const c of table.caps || []) {
      const half = c.capHalfSideChunks || 0;
      const ax = c.anchorCx || 0, az = c.anchorCz || 0;
      const p = map(ax, az), q = map(ax + half * 2, az + half * 2);
      ctx.fillStyle = 'rgba(244,63,94,.18)'; ctx.strokeStyle = 'rgba(244,63,94,.9)';
      ctx.fillRect(p.x, p.y, q.x - p.x, q.y - p.y);
      ctx.strokeRect(p.x, p.y, q.x - p.x, q.y - p.y);
    }
  }

  if (S.show.patches) {
    ctx.strokeStyle = 'rgba(245,158,11,.9)'; ctx.lineWidth = 1.5;
    // Швы тора: обе пары склеенных кромок, чтобы развёртка читалась как замкнутая.
    const edges = [
      [map(0, 0), map(0, H)], [map(W, 0), map(W, H)],
      [map(0, 0), map(W, 0)], [map(0, H), map(W, H)]
    ];
    for (const [p, q] of edges) {
      ctx.setLineDash([6, 4]);
      ctx.beginPath(); ctx.moveTo(p.x, p.y); ctx.lineTo(q.x, q.y); ctx.stroke();
    }
    ctx.setLineDash([]);
    ctx.fillStyle = 'rgba(245,158,11,.9)';
    ctx.font = '10px ui-monospace,Consolas,monospace';
    ctx.fillText('U ↔ U', ox - 2, oy + H * k + 14);
    ctx.fillText('V ↔ V', ox + W * k + 6, oy + H * k / 2);
  }

  if (S.picked) {
    const c = latLonToChunk(S.picked.lat, S.picked.lon, W, H);
    const p = map(c.cx + 0.5, c.cz + 0.5);
    ctx.strokeStyle = '#f43f5e'; ctx.lineWidth = 2;
    ctx.beginPath(); ctx.arc(p.x, p.y, 6, 0, Math.PI * 2); ctx.stroke();
  }

  ctx.fillStyle = '#5b6b7d'; ctx.font = '11px ui-monospace,Consolas,monospace';
  ctx.fillText(`${table.world} · ${W}×${H} чанков`, ox, oy - 8);
}

function draw() {
  drawSphere(cv.L1, false);
  drawSphere(cv.L2, true);
  drawGrid();
}

// ---- взаимодействие -----------------------------------------------------
function attachView(canvas) {
  let dragging = false, lastX = 0, lastY = 0, moved = 0;
  canvas.addEventListener('mousedown', e => { dragging = true; moved = 0; lastX = e.clientX; lastY = e.clientY; });
  window.addEventListener('mouseup', () => { dragging = false; });
  canvas.addEventListener('mousemove', e => {
    if (!dragging) return;
    const dx = e.clientX - lastX, dy = e.clientY - lastY;
    moved += Math.abs(dx) + Math.abs(dy);
    lastX = e.clientX; lastY = e.clientY;
    S.view.yaw -= dx * 0.008;
    S.view.pitch = Math.max(-1.4, Math.min(1.4, S.view.pitch + dy * 0.008));
    draw();
  });
  canvas.addEventListener('wheel', e => {
    e.preventDefault();
    S.view.zoom = Math.max(0.55, Math.min(2.5, S.view.zoom * (e.deltaY > 0 ? 0.92 : 1.08)));
    draw();
  }, { passive: false });
  canvas.addEventListener('click', e => {
    if (moved > 6) return;
    const rect = canvas.getBoundingClientRect();
    const w = rect.width, h = rect.height;
    const view = S.view;
    let best = null, bestD = 22;
    for (let lat = -88; lat <= 88; lat += 1) {
      for (let lon = -180; lon < 180; lon += 1) {
        const p = project(lat, lon, w, h, view);
        if (p.z <= 0) continue;
        const d = Math.hypot(p.x - (e.clientX - rect.left), p.y - (e.clientY - rect.top));
        if (d < bestD) { bestD = d; best = { lat, lon, z: p.z }; }
      }
    }
    if (best) {
      const world = (S.data && S.data.worlds || []).find(x => x.worldId === S.worldId);
      const W = world ? world.widthChunks : 128, H = world ? world.heightChunks : 64;
      const c = latLonToChunk(best.lat, best.lon, W, H);
      S.picked = { lat: best.lat, lon: best.lon };
      addLog('info', `точка: lat ${best.lat}°, lon ${best.lon}° → чанк ${c.cx}, ${c.cz}`);
      draw();
    }
  });
}

// ---- действия системы ---------------------------------------------------
async function advanceClock(ticks) {
  if (!S.worldId) return;
  const res = await fetch(`/worlds/${encodeURIComponent(S.worldId)}/clock/advance`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ deltaTicks: ticks })
  });
  addLog(res.ok ? 'info' : 'error', `часы: +${ticks} тиков → HTTP ${res.status}`);
  await fetchState();
}

async function checkProjection() {
  const res = await fetch('/projection/state');
  if (!res.ok) { addLog('error', 'проекция: HTTP ' + res.status); return; }
  const j = await res.json();
  addLog(j.ready ? 'info' : 'warn',
    `проекция: ready=${j.ready}, миров ${j.worlds}, привязок ${j.bindings}, порталов ${j.portals}` +
    (j.errors && j.errors.length ? ' · ошибки: ' + j.errors.join('; ') : ''));
}

async function reloadProjection() {
  const res = await fetch('/internal/projection/reload', { method: 'POST' });
  addLog(res.ok ? 'info' : 'warn', 'перечитывание L3: HTTP ' + res.status);
  await fetchState();
}

// ---- запуск -------------------------------------------------------------
function connectSse() {
  const es = new EventSource('/events/stream');
  es.onopen = () => { el('sseBadge').textContent = 'SSE: подключено'; el('sseBadge').className = 'pill ok'; };
  es.onerror = () => { el('sseBadge').textContent = 'SSE: нет связи'; el('sseBadge').className = 'pill bad'; };
  es.addEventListener('LogLine', ev => {
    try {
      const j = JSON.parse(ev.data);
      addLog(j.level, j.text, j.tsMs || Date.now());
    } catch (_) { }
  });
  for (const name of ['TopologyChanged', 'ProjectionChanged', 'ProjectionRejected']) {
    es.addEventListener(name, ev => {
      addLog(name === 'ProjectionRejected' ? 'error' : 'info', name + ': ' + (ev.data || '').slice(0, 300));
      fetchState();
    });
  }
}

el('worldSelect').addEventListener('change', e => { S.worldId = e.target.value; fetchState(); });
el('projSelect').addEventListener('change', e => { S.projWorld = e.target.value; drawGrid(); });
el('logFilter').addEventListener('change', e => { S.filter = e.target.value; renderLogs(); });
el('btnClearLogs').addEventListener('click', () => { S.logs = []; renderLogs(); });
el('btnRefresh').addEventListener('click', fetchState);
el('btnAuto').addEventListener('click', e => {
  S.auto = !S.auto; e.target.classList.toggle('on', S.auto);
});
for (const [btn, key] of [['tNodes','nodes'],['tEdges','edges'],['tGrid','grid'],['tPatches','patches'],['tCaps','caps']]) {
  el(btn).addEventListener('click', e => {
    S.show[key] = !S.show[key]; e.target.classList.toggle('on', S.show[key]); draw();
  });
}
attachView(cv.L1); attachView(cv.L2);
window.addEventListener('resize', draw);
cv.L3.addEventListener('click', e => {
  const table = ((S.data && S.data.projection && S.data.projection.tables) || [])[0];
  if (!table) return;
  const rect = e.target.getBoundingClientRect();
  const pad = 28, k = Math.min((rect.width - pad * 2) / table.widthChunks, (rect.height - pad * 2) / table.heightChunks);
  const ox = (rect.width - table.widthChunks * k) / 2, oy = (rect.height - table.heightChunks * k) / 2;
  const cx = Math.floor((e.clientX - rect.left - ox) / k);
  const cz = Math.floor((e.clientY - rect.top - oy) / k);
  if (cx < 0 || cz < 0 || cx >= table.widthChunks || cz >= table.heightChunks) return;
  const ll = chunkToLatLon(cx, cz, table.widthChunks, table.heightChunks);
  S.picked = { lat: Math.round(ll.lat * 100) / 100, lon: Math.round(ll.lon * 100) / 100 };
  addLog('info', `L3: чанк ${cx}, ${cz} → lat ${S.picked.lat}°, lon ${S.picked.lon}°`);
  draw();
});

connectSse();
fetchState().then(draw);
setInterval(() => { if (S.auto) fetchState(); }, 4000);
</script>
</body>
</html>
)HTML";
    return html;
}

} // namespace riftfall::sgm
